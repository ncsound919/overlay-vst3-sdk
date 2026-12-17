// Contract tests for the OPK bridge: the message protocol in both directions,
// relay-state maths and the camelCase -> snake_case parameter aliases.
import test from "node:test";
import assert from "node:assert/strict";

const posted: any[] = [];
let hostListener: ((event: { data: string }) => void) | undefined;

(globalThis as any).window = {
  chrome: {
    webview: {
      postMessage: (text: string) => posted.push(JSON.parse(text)),
      addEventListener: (_type: string, fn: (event: { data: string }) => void) => {
        hostListener = fn;
      },
    },
  },
};

const bridge = await import("../src/opkBridge.ts");

function host(message: object) {
  hostListener?.({ data: JSON.stringify(message) });
}

function lastPosted(type: string) {
  return posted.filter((m) => m.type === type).at(-1);
}

test("the bridge announces itself with ui.ready", () => {
  assert.deepEqual(posted[0], { type: "ui.ready" });
});

test("init populates relay properties and values", () => {
  host({
    type: "init",
    params: [
      { id: "pitch", name: "Pitch", unit: "st", min: -24, max: 24, default: 0, value: 0, normalized: 0.5 },
      { id: "output_gain", name: "Output", unit: "dB", min: -24, max: 12, default: 0, value: 0, normalized: 0.667 },
      { id: "quality", name: "Quality", unit: "", min: 0, max: 2, default: 1, value: 1, normalized: 0.5 },
      { id: "v0on", name: "Voice 1", unit: "", min: 0, max: 1, default: 1, value: 1, normalized: 1 },
    ],
    meters: [],
  });

  const pitch = bridge.getSliderState("pitch");
  assert.equal(pitch.properties.start, -24);
  assert.equal(pitch.properties.end, 24);
  assert.equal(pitch.properties.label, "st");
  assert.equal(pitch.properties.name, "Pitch");
  assert.equal(pitch.getScaledValue(), 0);
  assert.equal(pitch.getNormalisedValue(), 0.5);

  // camelCase ids are transparently aliased onto OPK's lowercase schema.
  const gain = bridge.getSliderState("outputGain");
  assert.equal(gain.properties.end, 12);
  assert.ok(Math.abs(gain.getNormalisedValue() - 0.667) < 1e-3);

  const combo = bridge.getComboBoxState("quality");
  assert.equal(combo.getChoiceIndex(), 1);
  assert.deepEqual(combo.properties.choices, ["Fast", "Normal", "High"]);

  const toggle = bridge.getToggleState("v0on");
  assert.equal(toggle.getValue(), true);
});

test("slider gestures post begin/set/end with the OPK id", () => {
  const state = bridge.getSliderState("pitch");
  state.sliderDragStarted();
  state.setNormalisedValue(0.75);
  state.sliderDragEnded();

  assert.deepEqual(lastPosted("param.begin"), { type: "param.begin", id: "pitch" });
  assert.deepEqual(lastPosted("param.set"), { type: "param.set", id: "pitch", value: 0.75 });
  assert.deepEqual(lastPosted("param.end"), { type: "param.end", id: "pitch" });
  // Optimistic local update, before the host confirms.
  assert.equal(state.getScaledValue(), 12);
});

test("toggle and combo changes map onto normalised parameter sets", () => {
  bridge.getToggleState("v0on").setValue(false);
  assert.deepEqual(lastPosted("param.set"), { type: "param.set", id: "v0on", value: 0 });

  bridge.getComboBoxState("quality").setChoiceIndex(2);
  assert.deepEqual(lastPosted("param.set"), { type: "param.set", id: "quality", value: 1 });
});

test("host automation updates arrive through the meters tick", () => {
  const state = bridge.getSliderState("pitch");
  let changed = 0;
  state.valueChangedEvent.addListener(() => ++changed);

  host({ type: "meters", values: {}, changed: [{ id: "pitch", value: -6, normalized: 0.375 }] });

  assert.equal(state.getScaledValue(), -6);
  assert.equal(state.getNormalisedValue(), 0.375);
  assert.equal(changed, 1);
});

test("plugin.state dispatches named events and resolves native calls", async () => {
  const seen: any[] = [];
  const handle = bridge.backend.addEventListener("midiMap", (payload: any) => seen.push(payload));

  const promise = bridge.getNativeFunction("getMidiMap")();
  assert.deepEqual(lastPosted("action"), { type: "action", id: "getMidiMap", payload: "[]" });

  host({ type: "plugin.state", data: { midiMap: { pitch: 1 } } });

  assert.deepEqual(seen[0], { pitch: 1 });
  assert.deepEqual(await promise, { pitch: 1 });
  bridge.backend.removeEventListener(handle);
});

test("native calls resolve to the shape the UI expects", async () => {
  const ab = bridge.getNativeFunction("getAB")();
  host({ type: "plugin.state", data: { ab: 1, learning: null, midiMap: {} } });
  assert.equal(await ab, 1);
});

test("meter values feed the named level and readout events", () => {
  const levels: number[][] = [];
  const pitches: number[] = [];
  const notes: number[] = [];
  const handles = [
    bridge.backend.addEventListener("levels", (payload: number[]) => levels.push(payload)),
    bridge.backend.addEventListener("actualPitch", (payload: number) => pitches.push(payload)),
    bridge.backend.addEventListener("detectedNote", (payload: number) => notes.push(payload)),
  ];

  host({
    type: "meters",
    values: { "in.l": 0, "in.r": -6, "out.l": -12, "out.r": -60, "pitch.actual": 7.5, "note.detected": 64 },
    changed: [],
  });

  assert.equal(levels.length, 1);
  assert.equal(levels[0].length, 4);
  assert.ok(Math.abs(levels[0][0] - 1) < 1e-6);
  assert.ok(Math.abs(levels[0][1] - Math.pow(10, -6 / 20)) < 1e-6);
  assert.deepEqual(pitches, [7.5]);
  assert.deepEqual(notes, [64]);

  for (const handle of handles) bridge.backend.removeEventListener(handle);
});

test("preset native calls route to the adapter's file actions", () => {
  void bridge.getNativeFunction("savePreset")("My Preset", "");
  assert.deepEqual(lastPosted("action"), { type: "action", id: "preset.save", file: true });
});

test("a single native argument travels as its own string", () => {
  void bridge.getNativeFunction("startMidiLearn")("pitch");
  assert.deepEqual(lastPosted("action"), { type: "action", id: "startMidiLearn", payload: "pitch" });
});
