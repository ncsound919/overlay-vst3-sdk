#!/usr/bin/env python3
"""Real-DAW automation pass through Lemon Studio.

Builds a project in Lemon Studio's control plane, automates one parameter of an
OPK plugin, saves it, renders it with Lemon Studio's offline renderer, and
proves the automation changed the audio.

This is the pass described in docs/DAW-AUTOMATION-PASS.md, automated through a
real DAW instead of a standalone host. It needs:

  * a built Lemon Studio (`lemonstudio.exe`, default
    C:\\Users\\Asus\\Lemon-Studio\\target\\release\\lemonstudio.exe),
  * an OPK release build (`opk/build/msvc-release`).

Lemon Studio 0.0.1 panics while shutting its render threads down after a render
(even with its own built-in plugins), so the render process can exit non-zero
after writing a complete WAV. This tool accepts that only when the WAV exists
and parses, and records the host exit code.

Usage:
  python tools/opk-daw-pass/lemon_pass.py --plugin "KR-106" --param "VCF Cutoff"
"""

from __future__ import annotations

import argparse
import json
import os
import re
import socket
import struct
import subprocess
import sys
import time
from pathlib import Path


class Rpc:
    """One JSON-RPC 2.0 line connection to Lemon Studio's control plane."""

    def __init__(self, port: int, token: str):
        deadline = time.time() + 60
        self.sock = None
        while time.time() < deadline:
            try:
                self.sock = socket.create_connection(("127.0.0.1", port), timeout=2)
                break
            except OSError:
                time.sleep(0.25)
        if self.sock is None:
            raise RuntimeError(f"Lemon Studio did not listen on port {port}")
        self.file = self.sock.makefile("rw", encoding="utf-8", newline="\n")
        self.next_id = 0
        self.call("hello", {"name": "opk-daw-pass", "token": token})

    def call(self, method: str, params=None):
        self.next_id += 1
        request = {"jsonrpc": "2.0", "id": self.next_id, "method": method}
        if params is not None:
            request["params"] = params
        self.file.write(json.dumps(request) + "\n")
        self.file.flush()
        answer = json.loads(self.file.readline())
        if "error" in answer:
            raise RuntimeError(f"{method}: {answer['error']}")
        return answer.get("result")

    def apply(self, commands, name="OPK pass"):
        return self.call("apply", {"commands": commands, "name": name})

    def close(self):
        self.file.close()
        self.sock.close()


def parse_moduleinfo(bundle: Path) -> dict:
    text = (bundle / "Contents" / "Resources" / "moduleinfo.json").read_text(encoding="utf-8-sig")
    # moduleinfo.json is JSON5: drop trailing commas before the real parse.
    return json.loads(re.sub(r",(\s*[}\]])", r"\1", text))


def write_plugin_cache(user_dir: Path, vst3_dir: Path) -> list[str]:
    files = []
    names = []
    for bundle in sorted(vst3_dir.glob("*.vst3")):
        info = parse_moduleinfo(bundle)
        cls = info["Classes"][0]
        features = cls.get("Sub Categories") or []
        kind = "instrument" if any(f.startswith("Instrument") for f in features) else "effect"
        names.append(cls["Name"])
        files.append({
            "path": str(bundle),
            "format": "vst3",
            "size": 0,
            "modified": 0,
            "status": "ok",
            "error": "",
            "plugins": [{
                "id": cls["CID"],
                "name": cls["Name"],
                "vendor": cls.get("Vendor", ""),
                "version": cls.get("Version", ""),
                "features": features,
                "kind": kind,
            }],
        })
    user_dir.mkdir(parents=True, exist_ok=True)
    (user_dir / "plugin_cache.json").write_text(
        json.dumps({"version": 1, "files": files}, indent=1), encoding="utf-8")
    return names


def free_port() -> int:
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        return probe.getsockname()[1]


def read_wav_f32(path: Path) -> list[float]:
    data = path.read_bytes()
    position = 12
    fmt = None
    while position + 8 <= len(data):
        chunk_id = data[position:position + 4]
        size = struct.unpack_from("<I", data, position + 4)[0]
        body = data[position + 8:position + 8 + size]
        if chunk_id == b"fmt ":
            fmt = body
        elif chunk_id == b"data":
            if fmt is None or struct.unpack_from("<H", fmt, 0)[0] != 3:
                raise RuntimeError(f"{path}: not a 32-bit float WAV")
            return list(memoryview(body).cast("f"))
        position += 8 + size + (size & 1)
    raise RuntimeError(f"{path}: no data chunk")


def build_project(lemon: Path, env: dict, user_dir: Path, plugin: str, param_name: str,
                  work_dir: Path) -> dict:
    port = free_port()
    token = "opk-daw-pass"
    server = subprocess.Popen(
        [str(lemon), "--serve", str(port), "--control-token", token, "--control-level", "edit"],
        env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        rpc = Rpc(port, token)
        channel = rpc.apply([{"op": "add_channel", "plugin": plugin, "name": plugin}],
                            "Add plugin")["results"][0]["channel"]
        pattern = rpc.apply([{"op": "add_pattern", "name": "OPK notes", "color": ""}],
                            "Add pattern")["results"][0]["pattern"]
        rpc.apply([{
            "op": "add_notes",
            "pattern": pattern,
            "notes": [
                {"channel": channel, "position": 0, "length": 192, "key": 48, "velocity": 110},
                {"channel": channel, "position": 192, "length": 192, "key": 55, "velocity": 110},
                {"channel": channel, "position": 384, "length": 192, "key": 60, "velocity": 110},
            ],
        }], "Add notes")

        row = next(c["row"] for c in rpc.call("state")["channels"] if c["id"] == channel)
        # The plugin is hosted asynchronously after add_channel.
        parameters = []
        deadline = time.time() + 30
        while time.time() < deadline:
            try:
                parameters = rpc.call("params", {"owner": channel})["params"]
                if parameters:
                    break
            except RuntimeError:
                pass
            time.sleep(0.2)
        if not parameters:
            raise RuntimeError(f"no parameters for {plugin} after 30 s")
        matches = [i for i, p in enumerate(parameters)
                   if param_name.lower() in str(p.get("name", "")).lower()]
        if not matches:
            names = ", ".join(str(p.get("name", "")) for p in parameters)
            raise RuntimeError(f"parameter {param_name!r} not found; available: {names}")
        param_index = matches[0]
        target = (row << 16) | (0x8000 | param_index)

        automation = rpc.apply([{
            "op": "add_channel",
            "kind": "automation",
            "name": f"{parameters[param_index]['name']} Auto",
            "target": target,
            "points": [{"beat": 0, "value": 0.1}, {"beat": 6, "value": 0.1}],
        }], "Add automation")["results"][0]["channel"]

        rpc.apply([
            {"op": "add_clip", "track": 1, "position": 0, "length": 576, "pattern": pattern},
            {"op": "add_clip", "track": 1, "position": 0, "length": 576, "channel": automation},
        ], "Place clips")

        flat = work_dir / "flat.lemon"
        ramp = work_dir / "ramp.lemon"
        rpc.call("save", {"path": str(flat)})
        rpc.apply([{
            "op": "set_points",
            "channel": automation,
            "points": [
                {"beat": 0, "value": 0.1},
                {"beat": 3, "value": 0.5},
                {"beat": 6, "value": 0.9},
            ],
        }], "Ramp automation")
        rpc.call("save", {"path": str(ramp)})
        rpc.close()
        return {
            "plugin": plugin,
            "parameter": parameters[param_index]["name"],
            "parameterIndex": param_index,
            "target": target,
            "flatProject": str(flat),
            "rampProject": str(ramp),
        }
    finally:
        server.terminate()
        try:
            server.wait(timeout=10)
        except subprocess.TimeoutExpired:
            server.kill()


def render(lemon: Path, env: dict, project: Path, rate: int, seconds: float) -> dict:
    wav = project.with_suffix(".wav")
    result = subprocess.run(
        [str(lemon), "--render", str(project), str(wav), "--rate", str(rate),
         "--seconds", str(seconds)],
        check=False, env=env, capture_output=True, text=True)
    summary = next((line for line in result.stderr.splitlines() if line.startswith("RENDERED")),
                   "")
    return {"wav": str(wav), "hostExit": result.returncode, "summary": summary}


def run(args) -> dict:
    lemon = Path(args.lemon)
    build_dir = Path(args.build_dir)
    vst3_dir = build_dir / "VST3" / "Release"
    if not lemon.exists():
        raise SystemExit(f"lemonstudio.exe not found: {lemon}")
    if not vst3_dir.is_dir():
        raise SystemExit(f"no VST3 bundles: {vst3_dir}")

    work_dir = Path(args.work_dir)
    user_dir = work_dir / "user"
    out_dir = work_dir / "out"
    out_dir.mkdir(parents=True, exist_ok=True)
    names = write_plugin_cache(user_dir, vst3_dir)
    if args.plugin not in names:
        raise SystemExit(f"plugin {args.plugin!r} is not in {vst3_dir}")
    env = dict(os.environ, OPENSTUDIO_USER_DIR=str(user_dir))

    report = build_project(lemon, env, user_dir, args.plugin, args.param, out_dir)
    flat = render(lemon, env, Path(report["flatProject"]), args.rate, args.seconds)
    ramp = render(lemon, env, Path(report["rampProject"]), args.rate, args.seconds)
    report.update({"rate": args.rate, "seconds": args.seconds, "flat": flat, "ramp": ramp})

    flat_audio = read_wav_f32(Path(flat["wav"]))
    ramp_audio = read_wav_f32(Path(ramp["wav"]))
    peak = lambda samples: max((abs(v) for v in samples), default=0.0)
    count = min(len(flat_audio), len(ramp_audio))
    difference = max((abs(flat_audio[i] - ramp_audio[i]) for i in range(count)), default=0.0)
    report.update({
        "flatPeak": peak(flat_audio),
        "rampPeak": peak(ramp_audio),
        "flatSamples": len(flat_audio),
        "rampSamples": len(ramp_audio),
        "maxDifference": difference,
    })
    report["pass"] = (
        len(flat_audio) > 0
        and len(flat_audio) == len(ramp_audio)
        and report["flatPeak"] > 1e-3
        and report["rampPeak"] > 1e-3
        and difference > 1e-3
    )
    return report


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--lemon", default=os.environ.get(
        "LEMON_STUDIO_EXE", r"C:\Users\Asus\Lemon-Studio\target\release\lemonstudio.exe"))
    parser.add_argument("--build-dir", default=str(Path(__file__).resolve().parents[2] / "build" / "msvc-release"))
    parser.add_argument("--plugin", default="KR-106")
    parser.add_argument("--param", default="VCF Cutoff")
    parser.add_argument("--work-dir", default=str(
        Path(os.environ.get("TEMP", ".")) / "opk-lemon-pass"))
    parser.add_argument("--rate", type=int, default=48000)
    parser.add_argument("--seconds", type=float, default=5.0)
    parser.add_argument("--json", help="write the report JSON here")
    args = parser.parse_args()

    report = run(args)
    text = json.dumps(report, indent=2)
    print(text)
    if args.json:
        Path(args.json).parent.mkdir(parents=True, exist_ok=True)
        Path(args.json).write_text(text + "\n", encoding="utf-8")
    return 0 if report["pass"] else 1


if __name__ == "__main__":
    sys.exit(main())
