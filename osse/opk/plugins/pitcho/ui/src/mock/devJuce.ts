// Browser stand-in for the JUCE WebView backend so the UI can be developed with
// `npm run dev` outside the plugin. Import it first in main.tsx: the JUCE
// frontend library reads window.__JUCE__ at module load time.
// Inside the plugin the real backend already exists and this is a no-op.

type Listener = (payload?: any) => void;

interface SliderMeta {
  name: string;
  label?: string;
  start: number;
  end: number;
  interval: number;
  def: number;
}

const sliderMeta: Record<string, SliderMeta> = {
  pitch: { name: "Pitch", label: "st", start: -24, end: 24, interval: 0.01, def: 0 },
  formant: { name: "Formant", label: "st", start: -12, end: 12, interval: 0.01, def: 0 },
  rightOffset: { name: "Right offset", label: "st", start: -24, end: 24, interval: 0.01, def: 0 },
  spring: { name: "Spring", start: 0, end: 1, interval: 0.001, def: 0.6 },
  mass: { name: "Mass", start: 0, end: 1, interval: 0.001, def: 0.3 },
  damping: { name: "Damping", start: 0, end: 1, interval: 0.001, def: 0.7 },
  lfoRate: { name: "LFO rate", label: "Hz", start: 0.01, end: 20, interval: 0.01, def: 2 },
  lfoDepth: { name: "LFO depth", label: "st", start: 0, end: 12, interval: 0.01, def: 0 },
  lfoSyncBeats: { name: "LFO sync", label: "beats", start: 0, end: 8, interval: 0.01, def: 0 },
  mix: { name: "Mix", start: 0, end: 1, interval: 0.001, def: 1 },
  outputGain: { name: "Output", label: "dB", start: -24, end: 12, interval: 0.1, def: 0 },
  glideMs: { name: "Pitch glide", label: "ms", start: 0.5, end: 500, interval: 0.1, def: 10 },
  bendRange: { name: "Bend range", label: "st", start: 0.5, end: 48, interval: 0.1, def: 2 },
  transpose: { name: "Transpose", label: "st", start: -24, end: 24, interval: 1, def: 0 },
  referenceNote: { name: "Reference note", start: 0, end: 127, interval: 1, def: 60 },
  glide: { name: "Glide", start: 0, end: 1, interval: 0.001, def: 0.3 },
  spread: { name: "Stereo spread", start: 0, end: 1, interval: 0.001, def: 0.6 },
  attack: { name: "Attack", label: "ms", start: 1, end: 200, interval: 0.1, def: 8 },
  release: { name: "Release", label: "ms", start: 5, end: 1000, interval: 0.1, def: 120 },
};

const toggleMeta: Record<string, { name: string; def: boolean }> = {
  preserve: { name: "Preserve formants", def: false },
  granularAlign: { name: "Granular align", def: true },
  gesture: { name: "Gesture", def: true },
  semitoneSnap: { name: "Semitone snap", def: true },
  snapMidi: { name: "Snap MIDI to scale", def: false },
  snapDiatonic: { name: "Snap harmony to scale", def: true },
  hold: { name: "Hold", def: false },
  mpe: { name: "MPE", def: false },
  primeCap: { name: "Prime cap", def: true },
};

const comboMeta: Record<string, { name: string; choices: string[]; def: number }> = {
  engine: { name: "Engine", choices: ["Phase Vocoder", "Granular"], def: 0 },
  stereoMode: { name: "Stereo mode", choices: ["Linked", "Independent"], def: 0 },
  lfoShape: { name: "LFO shape", choices: ["Sine", "Triangle", "Saw", "Square"], def: 0 },
  mode: { name: "Mode", choices: ["Shifter", "Harmonizer"], def: 0 },
  harmMode: { name: "Harmony mode", choices: ["MIDI", "Diatonic"], def: 0 },
  scaleRoot: {
    name: "Scale root",
    choices: ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"],
    def: 0,
  },
  scaleType: {
    name: "Scale",
    choices: [
      "Chromatic",
      "Major",
      "Natural minor",
      "Harmonic minor",
      "Dorian",
      "Phrygian",
      "Lydian",
      "Mixolydian",
      "Major pentatonic",
      "Minor pentatonic",
      "Blues",
    ],
    def: 1,
  },
  midiChannel: { name: "MIDI channel", choices: ["All", ...Array.from({ length: 16 }, (_, i) => String(i + 1))], def: 0 },
  syncRole: { name: "Sync", choices: ["Off", "Master", "Follow"], def: 0 },
  quality: { name: "Quality", choices: ["Fast", "Normal", "High"], def: 1 },
};

// Eight harmony voices: v0on/v0degree/v0detune/v0pan/v0level ... v7level.
const voiceDefaults = [2, 4, -2, 0, 0, 0, 0, 0];
const voiceOnDefaults = [true, true, true, false, false, false, false, false];
for (let v = 0; v < 8; v++) {
  toggleMeta[`v${v}on`] = { name: `Voice ${v + 1}`, def: voiceOnDefaults[v] };
  sliderMeta[`v${v}degree`] = {
    name: `Voice ${v + 1} interval`,
    label: "deg",
    start: -7,
    end: 7,
    interval: 1,
    def: voiceDefaults[v],
  };
  sliderMeta[`v${v}level`] = { name: `Voice ${v + 1} level`, start: 0, end: 1, interval: 0.001, def: 1 };
  sliderMeta[`v${v}detune`] = { name: `Voice ${v + 1} detune`, label: "ct", start: -100, end: 100, interval: 0.1, def: 0 };
  sliderMeta[`v${v}pan`] = { name: `Voice ${v + 1} pan`, start: -1, end: 1, interval: 0.001, def: 0 };
}

function install() {
  const sliderValues: Record<string, number> = {};
  const toggleValues: Record<string, boolean> = {};
  const comboValues: Record<string, number> = {};
  const midiMap: Record<string, number> = {};
  let pendingLearn: string | null = null;
  let abSlot = 0;
  for (const [name, meta] of Object.entries(sliderMeta)) sliderValues[name] = meta.def;
  for (const [name, meta] of Object.entries(toggleMeta)) toggleValues[name] = meta.def;
  for (const [name, meta] of Object.entries(comboMeta))
    comboValues[name] = meta.choices.length > 1 ? meta.def / (meta.choices.length - 1) : 0;

  const registry = new Map<number, { eventId: string; fn: Listener }>();
  let nextListenerId = 1;

  // Mirrors JUCE: the handle is a [eventId, id] tuple, not a bare number.
  const addEventListener = (eventId: string, fn: Listener): [string, number] => {
    const id = nextListenerId++;
    registry.set(id, { eventId, fn });
    return [eventId, id];
  };

  const removeEventListener = ([, id]: [string, number]) => {
    registry.delete(id);
  };

  const dispatch = (eventId: string, payload?: any) => {
    for (const { eventId: id, fn } of [...registry.values()]) if (id === eventId) fn(payload);
  };

  const nativeImpl: Record<string, (...args: any[]) => any> = {
    getPresetList: () => ["Init", "Bright Shimmer", "Deep Formant", "Wide Chorus"],
    savePreset: () => true,
    loadPreset: () => true,
    resetParameters: () => true,
    switchAB: () => (abSlot = 1 - abSlot),
    getAB: () => abSlot,
    getMidiMap: () => ({ ...midiMap }),
    clearMidiLearn: (id: string) => {
      delete midiMap[id];
      dispatch("midiMap", { ...midiMap });
      return true;
    },
    startMidiLearn: (id: string) => {
      pendingLearn = id;
      window.setTimeout(() => {
        if (pendingLearn !== id) return;
        pendingLearn = null;
        midiMap[id] = 74;
        dispatch("midiMap", { ...midiMap });
      }, 900);
      return true;
    },
  };

  const handleRelayEvent = (eventId: string, payload: any) => {
    const eventType = payload?.eventType;

    if (eventType === "requestInitialUpdate") {
      if (eventId.startsWith("__juce__slider")) {
        const name = eventId.slice("__juce__slider".length);
        const meta = sliderMeta[name];
        if (!meta) return;
        dispatch(eventId, {
          eventType: "propertiesChanged",
          name: meta.name,
          label: meta.label ?? "",
          start: meta.start,
          end: meta.end,
          skew: 1,
          interval: meta.interval,
          numSteps: Math.round((meta.end - meta.start) / meta.interval),
          parameterIndex: 0,
        });
        dispatch(eventId, { eventType: "valueChanged", value: sliderValues[name] });
      } else if (eventId.startsWith("__juce__toggle")) {
        const name = eventId.slice("__juce__toggle".length);
        const meta = toggleMeta[name];
        if (!meta) return;
        dispatch(eventId, { eventType: "propertiesChanged", name: meta.name, parameterIndex: 0 });
        dispatch(eventId, { eventType: "valueChanged", value: toggleValues[name] });
      } else if (eventId.startsWith("__juce__comboBox")) {
        const name = eventId.slice("__juce__comboBox".length);
        const meta = comboMeta[name];
        if (!meta) return;
        dispatch(eventId, {
          eventType: "propertiesChanged",
          name: meta.name,
          choices: meta.choices,
          parameterIndex: 0,
        });
        dispatch(eventId, { eventType: "valueChanged", value: comboValues[name] });
      }
      return;
    }

    if (eventType === "valueChanged") {
      if (eventId.startsWith("__juce__slider")) sliderValues[eventId.slice("__juce__slider".length)] = payload.value;
      if (eventId.startsWith("__juce__toggle")) toggleValues[eventId.slice("__juce__toggle".length)] = payload.value;
      if (eventId.startsWith("__juce__comboBox")) comboValues[eventId.slice("__juce__comboBox".length)] = payload.value;
    }
  };

  const emitEvent = (eventId: string, payload?: any) => {
    if (eventId === "__juce__invoke") {
      const impl = nativeImpl[payload?.name];
      const result = impl ? impl(...(payload.params ?? [])) : null;
      window.setTimeout(() => dispatch("__juce__complete", { promiseId: payload.resultId, result }), 0);
      return;
    }
    handleRelayEvent(eventId, payload);
    dispatch(eventId, payload);
  };

  window.__JUCE__ = {
    backend: { addEventListener, removeEventListener, emitEvent },
    initialisationData: {
      __juce__platform: [],
      __juce__functions: Object.keys(nativeImpl),
      __juce__registeredGlobalEventIds: [],
      __juce__sliders: Object.keys(sliderMeta),
      __juce__toggles: Object.keys(toggleMeta),
      __juce__comboBoxes: Object.keys(comboMeta),
    },
  };

  // Simulated 30 Hz audio telemetry, matching PitchOEditor::timerCallback().
  let t = 0;
  window.setInterval(() => {
    t += 0.05;
    const pitch = sliderValues.pitch ?? 0;
    dispatch("actualPitch", pitch + Math.sin(t * 1.3) * 0.15);
    dispatch("levels", [
      Math.abs(0.3 + 0.2 * Math.sin(t * 2)),
      Math.abs(0.25 + 0.2 * Math.sin(t * 2.3 + 1)),
      Math.abs(0.4 + 0.3 * Math.sin(t * 1.7)),
      Math.abs(0.35 + 0.3 * Math.sin(t * 1.9 + 0.8)),
    ]);
    dispatch("channelCount", 2);
    dispatch("detectedNote", [60, 62, 64, 65, 67, 69, 71, 72][Math.floor(t) % 8]);
    dispatch("syncState", [sliderValues.pitch ?? 0, sliderValues.transpose ?? 0, 0, 1]);
  }, 33);
}

if (!window.__JUCE__?.backend) install();
