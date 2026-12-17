// opkBridge.ts - clean-room stand-in for the juce-framework-frontend surface
// this UI uses, implemented on OPK's WebView2 message protocol.
//
// OPK protocol (see opk/ui_host.h and adapters/vst3/OpkVst3Processor.cpp):
//   UI -> host: {type:"ui.ready"}
//               {type:"param.begin"|"param.end", id}
//               {type:"param.set", id, value /* normalised */}
//               {type:"action", id, payload, file?}
//   host -> UI: {type:"init", params:[{id,name,unit,min,max,default,value,normalized}], meters:[...]}
//               {type:"meters", values:{...}, changed:[{id,value,normalized}]}
//               {type:"plugin.state", data:{...}}
//
// No JUCE code is copied: only the API shape the app already calls is kept.

type Json = any;

interface HostParam {
  id: string;
  name: string;
  unit: string;
  min: number;
  max: number;
  value: number;
  normalized: number;
  skew: number;
}

// Parameter ids that OPK's lowercase schema renamed from the original camelCase.
const ID_ALIASES: Record<string, string> = {
  rightOffset: "right_offset",
  stereoMode: "stereo_mode",
  granularAlign: "granular_align",
  lfoShape: "lfo_shape",
  lfoRate: "lfo_rate",
  lfoDepth: "lfo_depth",
  lfoSyncBeats: "lfo_sync_beats",
  outputGain: "output_gain",
  semitoneSnap: "semitone_snap",
  glideMs: "glide_ms",
  bendRange: "bend_range",
  syncRole: "sync_role",
  midiChannel: "midi_channel",
  harmMode: "harm_mode",
  scaleRoot: "scale_root",
  scaleType: "scale_type",
  referenceNote: "reference_note",
  snapMidi: "snap_midi",
  snapDiatonic: "snap_diatonic",
  primeCap: "prime_cap",
};

// Choice labels live in the C++ registry; the init message does not carry them,
// so the UI keeps its own copy (mirrors params.json).
const CHOICES: Record<string, string[]> = {
  engine: ["Phase Vocoder", "Granular"],
  stereo_mode: ["Linked", "Independent"],
  lfo_shape: ["Sine", "Triangle", "Saw", "Square"],
  sync_role: ["Off", "Master", "Follow"],
  quality: ["Fast", "Normal", "High"],
  midi_channel: ["All", "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12", "13", "14", "15", "16"],
  mode: ["Shifter", "Harmonizer"],
  harm_mode: ["MIDI", "Diatonic"],
  scale_root: ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"],
  scale_type: [
    "Chromatic", "Major", "Natural minor", "Harmonic minor", "Dorian", "Phrygian",
    "Lydian", "Mixolydian", "Major pentatonic", "Minor pentatonic", "Blues",
  ],
};

const toOpkId = (id: string): string => ID_ALIASES[id] ?? id;

export { toOpkId };

const clamp01 = (x: number): number => Math.max(0, Math.min(1, x));

class ListenerList {
  private listeners = new Map<number, (payload?: Json) => void>();
  private nextId = 1;

  addListener(fn: (payload?: Json) => void): number {
    const id = this.nextId++;
    this.listeners.set(id, fn);
    return id;
  }

  removeListener(id: number): void {
    this.listeners.delete(id);
  }

  callListeners(payload?: Json): void {
    for (const fn of [...this.listeners.values()]) fn(payload);
  }
}

// ---------------------------------------------------------------------------
// Transport
// ---------------------------------------------------------------------------

function post(message: Json): void {
  const webview = (window as Json).chrome?.webview;
  if (webview) webview.postMessage(JSON.stringify(message));
}

const paramCache = new Map<string, HostParam>();
const paramListeners = new Map<string, Set<() => void>>();
const eventListeners = new Map<string, ListenerList>();
interface PendingAction {
  name: string;
  resolve: (result: Json) => void;
  timer?: number;
}
const pendingActions: PendingAction[] = [];

function onParam(id: string, fn: () => void): () => void {
  let set = paramListeners.get(id);
  if (!set) paramListeners.set(id, (set = new Set()));
  set.add(fn);
  return () => set?.delete(fn);
}

function notifyParam(id: string): void {
  paramListeners.get(id)?.forEach((fn) => fn());
}

function normalisedOf(param: HostParam): number {
  if (typeof param.normalized === "number") return clamp01(param.normalized);
  return param.max > param.min ? clamp01((param.value - param.min) / (param.max - param.min)) : 0;
}

function updateParam(entry: { id: string; value?: number; normalized?: number }): void {
  const param = paramCache.get(entry.id);
  if (!param) return;
  if (typeof entry.value === "number") param.value = entry.value;
  param.normalized =
    typeof entry.normalized === "number" ? entry.normalized : normalisedOf(param);
  notifyParam(param.id);
}

function resolveAction(data: Json): void {
  // Responses carry no action id. A preset action answers with {saved|loaded|
  // preset}, every plugin uiAction with its state object; match on that shape
  // instead of blindly resolving the oldest pending promise (a slow file
  // dialog must not consume an unrelated action's response).
  const presetPayload = Boolean(data && typeof data === "object" &&
    ("saved" in data || "loaded" in data || "preset" in data));
  const index = pendingActions.findIndex(
    (pending) => (pending.name === "savePreset" || pending.name === "loadPreset") === presetPayload,
  );
  if (index < 0) return;
  const [pending] = pendingActions.splice(index, 1);
  if (pending.timer !== undefined) clearTimeout(pending.timer);

  switch (pending.name) {
    case "savePreset":
      pending.resolve(data?.saved ?? false);
      break;
    case "loadPreset":
      pending.resolve(data?.loaded ?? false);
      break;
    case "switchAB":
    case "getAB":
      pending.resolve(typeof data?.ab === "number" ? data.ab : 0);
      break;
    case "getMidiMap":
      pending.resolve(data?.midiMap ?? {});
      break;
    case "getPresetList":
      pending.resolve(Array.isArray(data?.presets) ? data.presets : []);
      break;
    case "getPresetTags":
      pending.resolve(typeof data?.tags === "string" ? data.tags : "");
      break;
    default:
      pending.resolve(data);
      break;
  }
}

function handleHostMessage(data: Json): void {
  if (!data || typeof data !== "object") return;

  if (data.type === "init") {
    for (const param of data.params ?? []) {
      paramCache.set(param.id, {
        id: param.id,
        name: param.name ?? param.id,
        unit: param.unit ?? "",
        min: param.min ?? 0,
        max: param.max ?? 1,
        value: param.value ?? 0,
        normalized: param.normalized ?? 0,
        skew: param.skew ?? 1,
      });
    }
    for (const id of paramCache.keys()) notifyParam(id);
    // The init payload carries the meters too; seed the named events so the
    // readouts show their defaults before the first tick.
    const meters = data.meters ?? [];
    if (meters.length > 0) eventListeners.get("channelCount")?.callListeners(2);
  } else if (data.type === "meters") {
    for (const changed of data.changed ?? []) updateParam(changed);

    // The host publishes meter values by id; the UI consumes named events
    // (levels in linear amplitude, pitch in semitones, note as MIDI number).
    const values: Record<string, number> = data.values ?? {};
    const amplitude = (db: number | undefined) =>
      typeof db === "number" ? Math.pow(10, db / 20) : 0;
    if (Object.keys(values).length > 0) {
      const levels = ["in.l", "in.r", "out.l", "out.r"].map((id) => amplitude(values[id]));
      eventListeners.get("levels")?.callListeners(levels);
    }
    if (typeof values["pitch.actual"] === "number")
      eventListeners.get("actualPitch")?.callListeners(values["pitch.actual"]);
    if (typeof values["note.detected"] === "number")
      eventListeners.get("detectedNote")?.callListeners(values["note.detected"]);
  } else if (data.type === "plugin.state") {
    resolveAction(data.data ?? {});
    const payload = data.data ?? {};
    for (const key of Object.keys(payload)) eventListeners.get(key)?.callListeners(payload[key]);
  }
}

function install(): void {
  const webview = (window as Json).chrome?.webview;
  if (webview) {
    webview.addEventListener("message", (event: { data: Json }) => {
      const data = typeof event.data === "string" ? safeParse(event.data) : event.data;
      handleHostMessage(data);
    });
  }
  post({ type: "ui.ready" });
}

function safeParse(text: string): Json {
  try {
    return JSON.parse(text);
  } catch {
    return null;
  }
}

if (typeof window !== "undefined") install();

// ---------------------------------------------------------------------------
// Relay states (the API the components call)
// ---------------------------------------------------------------------------

function paramFor(name: string): HostParam {
  const id = toOpkId(name);
  let param = paramCache.get(id);
  if (!param) {
    param = { id, name: id, unit: "", min: 0, max: 1, value: 0, normalized: 0, skew: 1 };
    paramCache.set(id, param);
  }
  return param;
}

function postParam(type: "param.begin" | "param.set" | "param.end", id: string, value?: number): void {
  const message: Json = { type, id: toOpkId(id) };
  if (value !== undefined) message.value = clamp01(value);
  post(message);
}

class SliderState {
  name: string;
  valueChangedEvent = new ListenerList();
  propertiesChangedEvent = new ListenerList();
  private unsubscribe: () => void;

  constructor(name: string) {
    this.name = name;
    this.unsubscribe = onParam(toOpkId(name), () => {
      this.valueChangedEvent.callListeners();
    });
    void this.unsubscribe;
  }

  get properties() {
    const param = paramFor(this.name);
    return {
      start: param.min,
      end: param.max,
      skew: param.skew ?? 1,
      name: param.name,
      label: param.unit,
      numSteps: 100,
      interval: 0,
      parameterIndex: -1,
    };
  }

  getScaledValue(): number {
    return paramFor(this.name).value;
  }

  getNormalisedValue(): number {
    return normalisedOf(paramFor(this.name));
  }

  setNormalisedValue(value: number): void {
    const param = paramFor(this.name);
    const normalised = clamp01(value);
    param.value = param.min + normalised * (param.max - param.min);
    param.normalized = normalised;
    notifyParam(param.id);
    postParam("param.set", this.name, normalised);
  }

  sliderDragStarted(): void {
    postParam("param.begin", this.name);
  }

  sliderDragEnded(): void {
    postParam("param.end", this.name);
  }
}

class ToggleState {
  name: string;
  valueChangedEvent = new ListenerList();
  propertiesChangedEvent = new ListenerList();

  constructor(name: string) {
    this.name = name;
    onParam(toOpkId(name), () => this.valueChangedEvent.callListeners());
  }

  get properties() {
    const param = paramFor(this.name);
    return { name: param.name, parameterIndex: -1 };
  }

  getValue(): boolean {
    return paramFor(this.name).value >= 0.5;
  }

  setValue(on: boolean): void {
    const param = paramFor(this.name);
    param.value = on ? 1 : 0;
    param.normalized = on ? 1 : 0;
    notifyParam(param.id);
    postParam("param.begin", this.name);
    postParam("param.set", this.name, on ? 1 : 0);
    postParam("param.end", this.name);
  }
}

class ComboBoxState {
  name: string;
  valueChangedEvent = new ListenerList();
  propertiesChangedEvent = new ListenerList();

  constructor(name: string) {
    this.name = name;
    onParam(toOpkId(name), () => this.valueChangedEvent.callListeners());
  }

  get properties() {
    const param = paramFor(this.name);
    return {
      name: param.name,
      parameterIndex: -1,
      choices: CHOICES[param.id] ?? [],
    };
  }

  getChoiceIndex(): number {
    const choices = this.properties.choices.length;
    const normalised = normalisedOf(paramFor(this.name));
    return choices > 1 ? Math.round(normalised * (choices - 1)) : 0;
  }

  setChoiceIndex(index: number): void {
    const count = this.properties.choices.length;
    const normalised = count > 1 ? index / (count - 1) : 0;
    const param = paramFor(this.name);
    param.value = index;
    param.normalized = normalised;
    notifyParam(param.id);
    postParam("param.begin", this.name);
    postParam("param.set", this.name, normalised);
    postParam("param.end", this.name);
  }
}

const sliderStates = new Map<string, SliderState>();
const toggleStates = new Map<string, ToggleState>();
const comboBoxStates = new Map<string, ComboBoxState>();

export function getSliderState(name: string): SliderState {
  if (!sliderStates.has(name)) sliderStates.set(name, new SliderState(name));
  return sliderStates.get(name) as SliderState;
}

export function getToggleState(name: string): ToggleState {
  if (!toggleStates.has(name)) toggleStates.set(name, new ToggleState(name));
  return toggleStates.get(name) as ToggleState;
}

export function getComboBoxState(name: string): ComboBoxState {
  if (!comboBoxStates.has(name)) comboBoxStates.set(name, new ComboBoxState(name));
  return comboBoxStates.get(name) as ComboBoxState;
}

// ---------------------------------------------------------------------------
// Native functions (the plugin's uiAction)
// ---------------------------------------------------------------------------

// Names routed to the adapter's own file-based preset actions instead of the
// plugin's uiAction.
const PRESET_ACTIONS: Record<string, string> = {
  savePreset: "preset.save",
  loadPreset: "preset.load",
};

export function getNativeFunction(name: string): (...args: Json[]) => Promise<Json> {
  return (...args: Json[]) => {
    const presetAction = PRESET_ACTIONS[name];
    if (presetAction) {
      post({ type: "action", id: presetAction, file: true });
    } else {
      // One argument travels as its own string; the plugin parses the rest.
      const payload = args.length === 0 ? "[]" : args.length === 1 ? String(args[0]) : JSON.stringify(args);
      post({ type: "action", id: name, payload });
    }

    return new Promise<Json>((resolve) => {
      const pending: PendingAction = { name, resolve };
      pendingActions.push(pending);
      // An action the plugin does not implement yet must not leak a promise.
      // A file dialog can stay open for minutes, so preset actions get a much
      // longer leash than the state-returning ones.
      const timer = setTimeout(() => {
        const index = pendingActions.indexOf(pending);
        if (index >= 0) {
          pendingActions.splice(index, 1);
          resolve(undefined);
        }
      }, presetAction ? 120_000 : 2_000);
      // In Node (the UI unit tests) a pending timer would keep the process
      // alive until it fires; the browser returns a plain number.
      (timer as unknown as { unref?: () => void }).unref?.();
      pending.timer = timer;
    });
  };
}

// ---------------------------------------------------------------------------
// Backend events (named events pushed by plugin.state)
// ---------------------------------------------------------------------------

export const backend = {
  addEventListener(eventId: string, fn: (payload?: Json) => void): [string, number] {
    let list = eventListeners.get(eventId);
    if (!list) eventListeners.set(eventId, (list = new ListenerList()));
    return [eventId, list.addListener(fn)];
  },

  removeEventListener([eventId, id]: [string, number]): void {
    eventListeners.get(eventId)?.removeListener(id);
  },

  emitEvent(eventId: string, payload?: Json): void {
    eventListeners.get(eventId)?.callListeners(payload);
  },
};
