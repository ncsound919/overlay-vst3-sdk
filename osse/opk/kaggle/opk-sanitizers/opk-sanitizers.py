"""OPK Linux sanitizer + libFuzzer job.

Runs on Kaggle as a script kernel with internet enabled and the OPK source
mounted from the `opk-source` dataset. Builds OPK three ways with Clang:

  1. AddressSanitizer      - build + ctest
  2. UndefinedBehaviorSan.  - build + ctest
  3. libFuzzer (fuzzer,address,undefined) - bounded fuzz run on the state corpus

Everything is written to /kaggle/working/out (summary.md with the verdicts).
"""

import os
import pathlib
import shutil
import subprocess
import sys
import tarfile
import time
import zipfile

WORK = pathlib.Path("/kaggle/working")
INPUT = pathlib.Path("/kaggle/input/opk-source")
OUT = WORK / "out"
OUT.mkdir(parents=True, exist_ok=True)


def log(message):
    print(f"[opk] {message}", flush=True)


def run(command, env=None, check=True):
    log(command)
    result = subprocess.run(command, shell=True, env=env)
    if check and result.returncode != 0:
        raise SystemExit(f"command failed ({result.returncode}): {command}")
    return result.returncode


def dataset_root():
    """Kaggle mounts datasets either directly or under input/datasets/<owner>."""
    direct = pathlib.Path("/kaggle/input/opk-source")
    if direct.exists():
        return direct
    base = pathlib.Path("/kaggle/input")
    if base.exists():
        for path in base.rglob("opk-source"):
            if path.is_dir():
                return path
    return direct


def materialize_input():
    """The dataset is uploaded as archives; extract them once."""
    root = dataset_root()
    archives = []
    if root.exists():
        archives = sorted(
            list(root.glob("*.zip")) + list(root.glob("*.tar")) + list(root.glob("*.tar.gz"))
        )
    if not archives:
        return root
    target = WORK / "input"
    target.mkdir(parents=True, exist_ok=True)
    for archive in archives:
        log(f"extracting {archive}")
        if archive.suffix == ".zip":
            with zipfile.ZipFile(archive) as bundle:
                bundle.extractall(target)
        else:
            with tarfile.open(archive) as bundle:
                bundle.extractall(target)
    return target


SOURCE_ROOT = None


def find_opk_source():
    root = SOURCE_ROOT
    for candidate in (root / "opk", root):
        if (candidate / "CMakeLists.txt").exists() and (candidate / "include" / "opk").exists():
            return candidate
    for path in root.rglob("CMakeLists.txt"):
        if (path.parent / "include" / "opk").exists():
            return path.parent
    log(f"looking under: {root} (exists={root.exists()})")
    for path in sorted(root.glob("*"))[:40]:
        log(f"  {path.name}{'/' if path.is_dir() else ''}")
    kaggle_input = pathlib.Path("/kaggle/input")
    if kaggle_input.exists():
        log("/kaggle/input contains:")
        for path in sorted(kaggle_input.glob("*"))[:40]:
            log(f"  {path.name}{'/' if path.is_dir() else ''}")
        for path in sorted(kaggle_input.rglob("*")):
            if path.name == "opk-source" or path.suffix in (".zip", ".tar", ".gz"):
                log(f"  deeper: {path}")
    raise SystemExit("OPK source not found under /kaggle/input/opk-source")


def find_synth_foundation():
    root = SOURCE_ROOT
    for candidate in (root / "synth-foundation", root / "opk" / "synth-foundation"):
        if (candidate / "include" / "synth_foundation" / "ParamMeta.h").exists():
            return candidate
    for path in root.rglob("ParamMeta.h"):
        if path.parent.name == "synth_foundation":
            return path.parent.parent
    raise SystemExit("synth-foundation not found under /kaggle/input/opk-source")


def main():
    global SOURCE_ROOT
    started = time.strftime("%Y-%m-%d %H:%M:%S")

    SOURCE_ROOT = materialize_input()

    opk = WORK / "opk"
    synth_foundation = WORK / "synth-foundation"
    shutil.copytree(find_opk_source(), opk, dirs_exist_ok=True)
    shutil.copytree(find_synth_foundation(), synth_foundation, dirs_exist_ok=True)
    log(f"source: {opk}")
    log(f"synth-foundation: {synth_foundation}")

    if shutil.which("clang++") is None or shutil.which("ninja") is None:
        run("apt-get update -qq && apt-get install -y -qq clang ninja-build")

    jobs = int(os.cpu_count() or 4)
    common = (
        f"-DOPK_SYNTH_FOUNDATION_DIR={synth_foundation} "
        "-DOPK_BUILD_VST3=OFF -DOPK_BUILD_CLAP=OFF -DOPK_BUILD_AAX=OFF "
        "-DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ "
    )

    results = {}

    def job(name, action):
        log(f"=== {name} ===")
        try:
            action()
            results[name] = "PASS"
        except SystemExit as error:
            results[name] = f"FAIL: {error}"
        log(f"=== {name}: {results[name]} ===")

    def sanitizer(build_name, option):
        build = WORK / build_name

        def action():
            run(
                f"cmake -S {opk} -B {build} -G Ninja -DCMAKE_BUILD_TYPE=Debug "
                f"{common} -D{option}=ON"
            )
            run(f"cmake --build {build} -j{jobs}")
            run(f"ctest --test-dir {build} --output-on-failure")

        return action

    def fuzz():
        build = WORK / "build-fuzz"
        run(
            f"cmake -S {opk} -B {build} -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo "
            f"{common} -DOPK_BUILD_FUZZERS=ON"
        )
        run(f"cmake --build {build} --target opk_state_fuzzer -j{jobs}")
        fuzzer = build / "fuzz" / "opk_state_fuzzer"
        run(
            f"{fuzzer} -max_total_time=180 -rss_limit_mb=4096 -print_final_stats=1 "
            f"{opk / 'fuzz' / 'corpus' / 'state'}"
        )

    job("asan", sanitizer("build-asan", "OPK_ENABLE_ASAN"))
    job("ubsan", sanitizer("build-ubsan", "OPK_ENABLE_UBSAN"))
    job("fuzz", fuzz)

    lines = [
        "# OPK sanitizer run",
        "",
        f"- Started: {started}",
        f"- Finished: {time.strftime('%Y-%m-%d %H:%M:%S')}",
        f"- Compiler: {subprocess.check_output('clang++ --version', shell=True, text=True).splitlines()[0]}",
        "",
        "| Job | Verdict |",
        "|---|---|",
    ]
    for name, verdict in results.items():
        lines.append(f"| {name} | {verdict} |")
    summary = "\n".join(lines) + "\n"
    (OUT / "summary.md").write_text(summary)
    print(summary, flush=True)

    # Kaggle archives all of /kaggle/working: drop the build trees so the
    # pulled output stays small (only out/ is useful).
    for name in ("opk", "synth-foundation", "input", "build-asan", "build-ubsan", "build-fuzz"):
        shutil.rmtree(WORK / name, ignore_errors=True)

    if any(not verdict.startswith("PASS") for verdict in results.values()):
        sys.exit(1)


if __name__ == "__main__":
    main()
