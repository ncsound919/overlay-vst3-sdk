import { beforeEach, describe, expect, test } from "bun:test";
import { readFileSync } from "node:fs";
import { join } from "node:path";
import {
  bridgeAvailable,
  onFromNative,
  sendToNative,
  type FromNative,
  type ToNative,
} from "./index";

type AnyWindow = Window & {
  selfsynth_native?: (json: string) => void;
  __selfSynthBridge?: { postMessage: (msg: string) => void };
  __selfSynthBridgeReceive?: (msg: string) => void;
};

if (typeof (globalThis as any).window === "undefined") {
  (globalThis as any).window = globalThis;
}
const w = globalThis as unknown as AnyWindow;

function resetWindow() {
  delete w.selfsynth_native;
  delete w.__selfSynthBridge;
  delete w.__selfSynthBridgeReceive;
}

describe("bridge contract", () => {
  beforeEach(() => {
    resetWindow();
  });

  test("bridgeAvailable reflects native transports", () => {
    expect(bridgeAvailable()).toBe(false);
    w.selfsynth_native = () => {};
    expect(bridgeAvailable()).toBe(true);
    resetWindow();
    w.__selfSynthBridge = { postMessage: () => {} };
    expect(bridgeAvailable()).toBe(true);
  });

  test("sendToNative prefers selfsynth_native and falls back to postMessage", () => {
    const calls: string[] = [];
    w.selfsynth_native = (json) => calls.push(`native:${json}`);
    w.__selfSynthBridge = { postMessage: (json) => calls.push(`post:${json}`) };

    sendToNative({ type: "next" });
    expect(calls).toHaveLength(1);
    expect(calls[0]).toStartWith("native:");
    expect(JSON.parse(calls[0].slice("native:".length))).toEqual({ type: "next" });

    calls.length = 0;
    delete w.selfsynth_native;
    sendToNative({ type: "requestSnapshot" });
    expect(calls).toEqual([`post:${JSON.stringify({ type: "requestSnapshot" })}`]);
  });

  test("onFromNative receives valid frames and ignores malformed frames", () => {
    const received: FromNative[] = [];
    const unsub = onFromNative((msg) => received.push(msg));

    w.__selfSynthBridgeReceive?.(JSON.stringify({ type: "notice", message: "ok" }));
    w.__selfSynthBridgeReceive?.("not json");
    w.__selfSynthBridgeReceive?.(JSON.stringify({ nope: true }));
    w.__selfSynthBridgeReceive?.(JSON.stringify({ type: "error", message: "bad" }));

    expect(received).toEqual([
      { type: "notice", message: "ok" },
      { type: "error", message: "bad" },
    ]);
    unsub();
  });

  test("ToNative contract fixtures serialize with expected type tags", () => {
    const fixtures: ToNative[] = [
      { type: "next" },
      { type: "pause", paused: true },
      { type: "keep" },
      { type: "feedback", button: "mix" },
      { type: "setParam", name: "seed", value: 42 },
      { type: "portIn", id: "session-1", ratio: 0.5 },
      { type: "editChord", bar: 0, root: "C", quality: "maj7" },
      { type: "regenerateBar", bar: 1 },
      { type: "setPartGain", part: "pad", value: 0.8 },
      { type: "setPartPan", part: "keys", value: -0.2 },
      { type: "togglePartMute", part: "bass" },
      { type: "togglePartSolo", part: "lead" },
      { type: "setPartSound", part: "drums", id: "kit-1" },
      { type: "setMasterGain", value: 0.9 },
      { type: "setPartDelaySend", part: "pad", value: 0.3 },
      { type: "setMasterStrip", patch: { lowDb: 1, highDb: -1 } },
      { type: "setFeel", feel: { swing: 0.55, push: true } },
      { type: "setEngine", engine: "dexed" },
      { type: "export", target: "midi" },
      { type: "audition", part: "guitar" },
      { type: "uploadOneShot", drum: "kick", name: "k.wav", data: "YmFzZTY0" },
      { type: "ingestSource", id: "ref-1", name: "ref.mid", mime: "audio/midi", data: "YmFzZTY0" },
      { type: "setMacro", name: "brightness", value: 0.7 },
      { type: "setModSlot", index: 0, src: 1, dst: 2, amt: 0.5, enabled: true, locked: false },
      { type: "setLfoOverride", index: 0, rate: 1.5, shape: 2, depth: 0.4, enabled: true, locked: false },
      { type: "loadPatch", id: "patch-1" },
      { type: "importReference" },
      { type: "requestPack" },
      { type: "requestMixer" },
      { type: "requestSnapshot" },
    ];

    const types = fixtures.map((f) => f.type);
    expect(new Set(types).size).toBe(fixtures.length);
    for (const f of fixtures) {
      const roundTrip = JSON.parse(JSON.stringify(f)) as ToNative;
      expect(roundTrip.type).toBe(f.type);
    }

    // Guard against accidental drift from known protocol surface.
    const expected = [
      "next","pause","keep","feedback","setParam","portIn","editChord","regenerateBar",
      "setPartGain","setPartPan","togglePartMute","togglePartSolo","setPartSound","setMasterGain",
      "setPartDelaySend","setMasterStrip","setFeel","setEngine","export","audition","uploadOneShot",
      "ingestSource","setMacro","setModSlot","setLfoOverride","loadPatch","importReference",
      "requestPack","requestMixer","requestSnapshot",
    ];
    expect(types).toEqual(expected);
  });

  test("FromNative golden fixtures match protocol shape", () => {
    const dir = join(import.meta.dir, "../../../../tests/golden/bridge");
    const files: Array<{ name: string; type: FromNative["type"] }> = [
      { name: "snapshot.json", type: "snapshot" },
      { name: "mixer.json", type: "mixer" },
      { name: "pack.json", type: "pack" },
      { name: "visual.json", type: "visual" },
      { name: "notice.json", type: "notice" },
      { name: "ingest.json", type: "ingest" },
      { name: "error.json", type: "error" },
    ];

    const seen = new Set<string>();
    for (const { name, type } of files) {
      const raw = readFileSync(join(dir, name), "utf8");
      const msg = JSON.parse(raw) as FromNative;
      expect(msg.type).toBe(type);
      seen.add(msg.type);

      if (msg.type === "snapshot") {
        expect(msg.data.version).toBe(1);
        expect(typeof msg.data.sessionId).toBe("string");
        expect(typeof msg.data.seed).toBe("number");
        expect(typeof msg.data.bpm).toBe("number");
        expect(Array.isArray(msg.data.sessionIds)).toBe(true);
      } else if (msg.type === "mixer") {
        expect(Array.isArray(msg.data.tracks)).toBe(true);
        expect(typeof msg.data.masterGain).toBe("number");
        expect(typeof msg.data.masterStrip.eqEnabled).toBe("boolean");
        expect(typeof msg.data.fx.enabled).toBe("boolean");
      } else if (msg.type === "pack") {
        expect(typeof msg.data.id).toBe("string");
        expect(Array.isArray(msg.data.patches)).toBe(true);
        expect(Array.isArray(msg.data.libraries)).toBe(true);
      } else if (msg.type === "visual") {
        expect(Array.isArray(msg.data.bands)).toBe(true);
        expect(Array.isArray(msg.data.wave)).toBe(true);
        expect(Array.isArray(msg.data.partPeaks)).toBe(true);
        expect(Array.isArray(msg.data.partRms)).toBe(true);
        expect(typeof msg.data.frame).toBe("number");
      } else if (msg.type === "notice") {
        expect(typeof msg.message).toBe("string");
      } else if (msg.type === "ingest") {
        expect(typeof msg.id).toBe("string");
        expect(["analysing", "analysed", "failed", "unsupported"]).toContain(msg.status);
        expect(typeof msg.detail).toBe("string");
      } else if (msg.type === "error") {
        expect(typeof msg.message).toBe("string");
      }
    }

    expect([...seen].sort()).toEqual([
      "error",
      "ingest",
      "mixer",
      "notice",
      "pack",
      "snapshot",
      "visual",
    ]);
  });
});
