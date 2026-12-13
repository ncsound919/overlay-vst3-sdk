// Self-Synth bridge protocol — AGPL-3.0-or-later
//
// Versioned, typed message schema between the React UI and the native C++ core.
// The bridge is the ONLY contract shells and UI share — shells contain bindings,
// never UI logic.

// ─── Snapshot types ──────────────────────────────────────────────────────────

export interface TasteBias {
  harmonicColour: number;
  rootMotion: number;
  chordDensity: number;
  keyLift: number;
  swing: number;
  brightness: number;
  width: number;
  temperature: number;
}

export interface ProfileEntry {
  weight: number;
  bias: TasteBias;
}

export interface ChordSnapshot {
  /** 0-based bar index */
  bar: number;
  /** e.g. "C", "F#" */
  root: string;
  /** e.g. "", "m", "maj7", "dom7" */
  quality: string;
  /** duration in bars */
  duration: number;
}

export interface ProgressionSnapshot {
  ordinal: number;
  kept: boolean;
  pinned: boolean;
  bars: number;
  chords: ChordSnapshot[];
}

export interface SessionSnapshot {
  version: 1;
  sessionId: string;
  seed: number;
  state: "idle" | "running" | "paused" | "stopped";
  bar: number;
  bpm: number;
  key: string;
  progression: ProgressionSnapshot | null;
  upcomingOrdinal: number;
  taste: TasteBias;
  profileEntries: ProfileEntry[];
  /** Session IDs for the log/browser panel */
  sessionIds: string[];
  /** Log IDs associated with the session. */
  logIds?: string[];
}

// ─── Mixer ───────────────────────────────────────────────────────────────────

/** The fixed musical parts of a generated arrangement. */
/// Whole-instrument voice architecture. `dexed` is the 6-operator FM model,
/// `helm` the dual-wavetable model; both are native implementations.
export type SynthEngine = "native" | "dexed" | "helm";

/** What the export button writes. */
export type ExportTarget =
  | "loops"
  | "midi"
  | "state"
  | "session"
  | "drums"
  | "presets";

export type PartId =
  | "pad"
  | "keys"
  | "bass"
  | "lead"
  | "drums"
  | "guitar"
  | "strings";

/** One replaceable sound on a part. */
export interface SoundOption {
  id: string;
  label: string;
}

/**
 * One stacked voice on a part. The primary is always `layers[0]`; a plain part
 * has exactly one entry. `transpose` is in semitones and `detuneCents` adds
 * fine beating on top of the sound's own unison.
 */
export interface LayerInfo {
  soundId: string;
  label: string;
  /** 0..2; the primary is normally 1. */
  gain: number;
  /** -1..1 */
  pan: number;
  transpose: number;
  detuneCents: number;
}

export interface MixerTrack {
  id: PartId;
  /** Display name for the strip, e.g. "PAD". */
  name: string;
  soundId: string;
  /** Every sound this part can be swapped to. */
  sounds: SoundOption[];
  /** 0..1.5 */
  gain: number;
  /** -1..1 */
  pan: number;
  muted: boolean;
  soloed: boolean;
  /** Feed into the master delay bus, 0..1. */
  delaySend: number;
  /** The installed stack, primary first. */
  layers: LayerInfo[];
}

/** The engine's global rack. Values are the ones the audio thread holds. */
export interface FxSettings {
  /** A patch with this false leaves the board's rack untouched. */
  enabled: boolean;
  chorusMix: number;
  chorusRate: number;
  tapeMix: number;
  tapeDrive: number;
  crusher: boolean;
  crusherBits: number;
  crusherHold: number;
  hiss: number;
  hum: number;
  reverbMix: number;
  reverbSize: number;
  reverbDamping: number;
  /** Flanger: mix 0 is a hard bypass. */
  flangerMix: number;
  flangerRate: number;
  flangerDepth: number;
  flangerFeedback: number;
  /** Phaser: mix 0 is a hard bypass. */
  phaserMix: number;
  phaserRate: number;
  phaserDepth: number;
  phaserFeedback: number;
  /** Mid/side width, 0..2; exactly 1 leaves the image untouched. */
  width: number;
}

/** Everything the user can change on the master strip (EQ, glue, ceiling). */
export interface MasterStripSettings {
  eqEnabled: boolean;
  lowDb: number;
  midDb: number;
  highDb: number;
  compEnabled: boolean;
  thresholdDb: number;
  ratio: number;
  makeupDb: number;
  limiterEnabled: boolean;
  ceilingDb: number;
}

/** Settings plus the gain reduction the audio thread is currently applying. */
export interface MasterStripSnapshot extends MasterStripSettings {
  /** Glue compressor gain reduction, dB (positive number). */
  reductionDb: number;
  /** Safety limiter gain reduction, dB (positive number). */
  limiterReductionDb: number;
}

export interface MixerSnapshot {
  tracks: MixerTrack[];
  masterGain: number;
  masterPeak: number;
  /** Post-fader master RMS for the last block; pairs with `masterPeak`. */
  masterRms: number;
  masterStrip: MasterStripSnapshot;
  /** The engine currently voicing the synth parts. */
  engine: SynthEngine;
  /** The live global rack. */
  fx: FxSettings;
}

/** Timing feel. Swing is 0..1 straight→shuffle; nudge delays the drums, in ms. */
export interface FeelSettings {
  swing: number;
  push: boolean;
  laidBack: boolean;
  nudgeMs: number;
}

export type DrumSlot = "kick" | "snare" | "hat" | "clap";

// ─── Ingestion ───────────────────────────────────────────────────────────────

/** What a dropped reference turned out to be, from its extension. */
export type IngestKind = "audio" | "midi" | "text" | "image" | "other";

/** Lifecycle of one reference as reported by the host. */
export type IngestStatus = "analysing" | "analysed" | "failed" | "unsupported";

/** The styles a macro knob can drive on the native side. */
export type MacroName = "brightness" | "width" | "character" | "space";

// ─── Packs & patches ─────────────────────────────────────────────────────────

/** A patch layer, tagged with the part it belongs to. */
export interface PatchLayerInfo extends LayerInfo {
  part: PartId;
  role: "primary" | "overlay";
}

/** A patch is a complete mixer state: every part's sound, level, pan and tilt. */
export interface PatchInfo {
  id: string;
  name: string;
  bank: string;
  bpm: number;
  key: string;
  /** Every voice the patch installs, flattened across parts. */
  layers?: PatchLayerInfo[];
  /** The patch's global rack; disabled means the board is left alone. */
  fx?: FxSettings;
}

export interface LibraryInfo {
  id: string;
  name: string;
  count: number;
}

export interface PackSnapshot {
  id: string;
  name: string;
  version: string;
  license: string;
  /** Patch the engine currently has installed. */
  activePatchId: string;
  patches: PatchInfo[];
  libraries?: LibraryInfo[];
}

// ─── Visualiser ──────────────────────────────────────────────────────────────

export interface VisualFrame {
  /** Normalised log-spaced spectrum, 0..1. */
  bands: number[];
  /** Peak-preserving waveform, -1..1. */
  wave: number[];
  rms: number;
  peak: number;
  /** Post-fader peaks for pad, keys, bass, lead, drums — drives the meters. */
  partPeaks: number[];
  /** Post-fader RMS per part, in the same order as `partPeaks`. */
  partRms: number[];
  /** Monotonic frame counter; lets the view detect a stalled engine. */
  frame: number;
}

// ─── Messages FROM JS → native ───────────────────────────────────────────────

export type ToNative =
  | { type: "next" }
  | { type: "pause"; paused: boolean }
  | { type: "keep" }
  | { type: "feedback"; button: "mix" | "vibe" | "chords" | "bop" | "feel" }
  | { type: "setParam"; name: "seed"; value: number }
  | { type: "portIn"; id: string; ratio: number }
  | { type: "editChord"; bar: number; root: string; quality: string }
  | { type: "regenerateBar"; bar: number }
  | { type: "setPartGain"; part: PartId; value: number }
  | { type: "setPartPan"; part: PartId; value: number }
  | { type: "togglePartMute"; part: PartId }
  | { type: "togglePartSolo"; part: PartId }
  | { type: "setPartSound"; part: PartId; id: string }
  | { type: "setMasterGain"; value: number }
  | { type: "setPartDelaySend"; part: PartId; value: number }
  | { type: "setMasterStrip"; patch: Partial<MasterStripSettings> }
  | { type: "setFeel"; feel: Partial<FeelSettings> }
  | { type: "setEngine"; engine: SynthEngine }
  | { type: "export"; target: ExportTarget }
  | { type: "audition"; part: PartId }
  | { type: "uploadOneShot"; drum: DrumSlot; name: string; data: string }
  | { type: "ingestSource"; id: string; name: string; mime: string; data: string }
  | { type: "setMacro"; name: MacroName; value: number }
  | {
      type: "setModSlot";
      index: number;
      src: number;
      dst: number;
      amt: number;
      enabled: boolean;
      locked: boolean;
    }
  | {
      type: "setLfoOverride";
      index: number;
      rate: number;
      shape: number;
      depth: number;
      enabled: boolean;
      locked: boolean;
    }
  | { type: "loadPatch"; id: string }
  | { type: "importReference" }
  | { type: "requestPack" }
  | { type: "requestMixer" }
  | { type: "requestSnapshot" };

// ─── Messages FROM native → JS ───────────────────────────────────────────────

export type FromNative =
  | { type: "snapshot"; data: SessionSnapshot }
  | { type: "mixer"; data: MixerSnapshot }
  | { type: "pack"; data: PackSnapshot }
  | { type: "visual"; data: VisualFrame }
  | { type: "notice"; message: string }
  | { type: "ingest"; id: string; status: IngestStatus; detail: string }
  | { type: "error"; message: string };

// ─── Bridge surface ───────────────────────────────────────────────────────────

declare global {
  interface Window {
    __selfSynthBridge?: { postMessage(msg: string): void };
    __selfSynthBridgeReceive?: (msg: string) => void;
    /** JUCE 8 WebBrowserComponent native function. */
    selfsynth_native?: (json: string) => void;
  }
}

type Handler = (msg: FromNative) => void;

const handlers = new Set<Handler>();
let receiverInstalled = false;

function dispatchRaw(raw: unknown): void {
  if (typeof raw !== "string" || raw.length === 0) {
    return;
  }
  let parsed: unknown;
  try {
    parsed = JSON.parse(raw);
  } catch {
    return; // Malformed frame — ignore; the shell must send valid JSON.
  }
  if (typeof parsed !== "object" || parsed === null || !("type" in parsed)) {
    return;
  }
  for (const handler of handlers) {
    handler(parsed as FromNative);
  }
}

function installReceiver(): void {
  if (receiverInstalled) {
    return;
  }
  receiverInstalled = true;

  window.__selfSynthBridgeReceive = dispatchRaw;

  // JUCE path: the editor evaluates
  //   window.dispatchEvent(new MessageEvent('message', { data: jsonString }))
  window.addEventListener("message", (event: MessageEvent) => {
    dispatchRaw(event.data);
  });
}

/**
 * Register a handler for messages arriving from the native host. Every
 * subscriber is kept: the mixer and the visualiser each listen independently.
 * Returns an unsubscribe function.
 */
export function onFromNative(handler: Handler): () => void {
  handlers.add(handler);
  installReceiver();
  return () => {
    handlers.delete(handler);
  };
}

/**
 * Send a typed message to the native host. Prefers the JUCE native function and
 * falls back to the WebView bridge object. Safe when neither exists (browser
 * development): the message is dropped so the UI still renders in dev mode.
 */
export function sendToNative(msg: ToNative): void {
  const json = JSON.stringify(msg);
  if (typeof window.selfsynth_native === "function") {
    window.selfsynth_native(json);
    return;
  }
  window.__selfSynthBridge?.postMessage(json);
}

/** True when any native transport has been injected by a shell. */
export function bridgeAvailable(): boolean {
  return (
    typeof window.selfsynth_native === "function" ||
    typeof window.__selfSynthBridge?.postMessage === "function"
  );
}
