// Typed OPK <-> plugin bridge.
//
// UI -> native:  window.chrome.webview.postMessage(JSON.stringify(message))
// native -> UI:  window.chrome.webview message event with a parsed object
//                (WebView2 PostWebMessageAsJson).
//
// In a normal browser the mock bridge stands in for the plugin, so React work
// needs no DAW and no native build.

import { PLUGIN_IDS, PLUGINS } from './generated/opk-registry.generated';
import type { MeterDescriptor } from './meters';
import {
  applyMockMixerAction,
  createMockMixer,
  type MixerState,
} from './plugins/smokinmelodyMixer';

export interface ParamInfo {
  id: string;
  name: string;
  unit: string;
  min: number;
  max: number;
  default: number;
  value: number;
  normalized: number;
}

export interface InitMessage {
  type: 'init';
  pluginId: number;
  params: ParamInfo[];
  meters: MeterDescriptor[];
  stateVersion: number;
  /** Optional program (preset) list and the current index. */
  programs?: string[];
  program?: number;
  /** Optional plugin-specific payload (surface extras, IR info, ...). */
  plugin?: unknown;
}

export interface ParamChangedMessage {
  type: 'param.changed';
  id: string;
  value: number;
  normalized: number;
}

export interface MetersMessage {
  type: 'meters';
  values: Record<string, number>;
  scope?: { frames: number; data: number[] };
  response?: { points: [number, number][] };
  // Host automation that moved parameters since the last tick.
  changed?: { id: string; value: number; normalized: number }[];
}

export interface BridgeErrorMessage {
  type: 'bridge.error';
  message: string;
}

export interface PluginStateMessage {
  type: 'plugin.state';
  data: unknown;
  programs?: string[];
  program?: number;
}

export type ToUi =
  | InitMessage
  | ParamChangedMessage
  | MetersMessage
  | PluginStateMessage
  | BridgeErrorMessage;

export type ToNative =
  | { type: 'ui.ready' }
  | { type: 'param.begin'; id: string }
  | { type: 'param.set'; id: string; value: number }
  | { type: 'param.end'; id: string }
  | { type: 'note.on'; note: number; velocity: number }
  | { type: 'note.off'; note: number }
  | { type: 'action'; id: string; payload?: string; file?: boolean };

interface WebViewMessageEvent {
  data: ToUi;
}

interface WebView2 {
  postMessage(message: string): void;
  addEventListener(type: 'message', handler: (event: WebViewMessageEvent) => void): void;
}

const webview = (window as unknown as { chrome?: { webview?: WebView2 } }).chrome?.webview;

export const hosted = !!webview;

// ------------------------------------------------------------------ mock --

// The mock mirrors the real parameter set from the same schema the plugin
// uses, so browser development cannot drift from the C++ side. It previews the
// first registered plugin unless ?plugin=<id> selects another one.
function previewEntry() {
  const wanted = new URLSearchParams(window.location.search).get('plugin');
  if (wanted) {
    for (const id of PLUGIN_IDS) {
      const entry = PLUGINS[id];
      if (entry?.id === wanted) return entry;
    }
  }
  return PLUGINS[PLUGIN_IDS[0]];
}

export const mockEntry = previewEntry();
const mockParams: ParamInfo[] = (mockEntry?.params ?? []).map((param) => ({
  id: param.id,
  name: param.name,
  unit: param.unit,
  min: param.min,
  max: param.max,
  default: param.default,
  value: param.default,
  normalized: param.max > param.min ? (param.default - param.min) / (param.max - param.min) : 0,
}));

let mockListener: ((message: ToUi) => void) | null = null;
let mockMetersStarted = false;
let mockTick = 0;
// Browser preview of the SmokinMelody mixer payload (native owns the truth).
const mockMixer: MixerState = createMockMixer();

// HMR re-evaluates this module while old timers keep running. Each module
// instance owns a generation; stale chains see the mismatch and stop, so two
// animations can never alternate and make the UI jump.
const mockGeneration = (() => {
  const host = window as typeof window & { __opkMockGeneration?: number };
  host.__opkMockGeneration = (host.__opkMockGeneration ?? 0) + 1;
  return host.__opkMockGeneration;
})();

// ---------------------------------------------------------------- history --
// UI-side undo for gesture-complete parameter edits. The plugin never writes
// history itself; each param.begin/set/end group becomes one entry.

interface HistoryEntry {
  id: string;
  from: number;
  to: number;
}

const knownValues: Record<string, number> = {};
const activeGestures = new Map<string, number>();
const undoEntries: HistoryEntry[][] = [];
const redoEntries: HistoryEntry[][] = [];
const historyListeners = new Set<() => void>();
let historyRevision = 0;
let replaying = false;
let historyGroup: HistoryEntry[] | null = null;

function bumpHistory(): void {
  historyRevision++;
  historyListeners.forEach((listener) => listener());
}

export function subscribeHistory(listener: () => void): () => void {
  historyListeners.add(listener);
  return () => historyListeners.delete(listener);
}

export function historyVersion(): number {
  return historyRevision;
}

export function canUndo(): boolean {
  return undoEntries.length > 0;
}

export function canRedo(): boolean {
  return redoEntries.length > 0;
}

/** Group several gestures (a section preset) into one undo step. */
export function beginHistoryGroup(): void {
  historyGroup = [];
}

export function endHistoryGroup(): void {
  if (!historyGroup) return;
  const entries = historyGroup;
  historyGroup = null;
  if (entries.length === 0) return;
  undoEntries.push(entries);
  while (undoEntries.length > 200) undoEntries.shift();
  redoEntries.length = 0;
  bumpHistory();
}

function rememberValues(values: Record<string, number>): void {
  for (const [id, value] of Object.entries(values)) knownValues[id] = value;
}

function replay(entry: HistoryEntry, value: number): void {
  replaying = true;
  send({ type: 'param.begin', id: entry.id });
  send({ type: 'param.set', id: entry.id, value });
  send({ type: 'param.end', id: entry.id });
  replaying = false;
}

export function undo(): void {
  const batch = undoEntries.pop();
  if (!batch) return;
  for (const entry of [...batch].reverse()) replay(entry, entry.from);
  redoEntries.push(batch);
  bumpHistory();
}

export function redo(): void {
  const batch = redoEntries.pop();
  if (!batch) return;
  for (const entry of batch) replay(entry, entry.to);
  undoEntries.push(batch);
  bumpHistory();
}

function trackHistory(message: ToNative): void {
  if (replaying) return;
  if (message.type === 'param.begin') {
    activeGestures.set(message.id, knownValues[message.id] ?? 0);
  } else if (message.type === 'param.set') {
    knownValues[message.id] = message.value;
  } else if (message.type === 'param.end') {
    const from = activeGestures.get(message.id);
    if (from === undefined) return;
    activeGestures.delete(message.id);
    const to = knownValues[message.id] ?? from;
    if (Math.abs(to - from) <= 1.0e-6) return;
    const entry = { id: message.id, from, to };
    if (historyGroup) {
      historyGroup.push(entry);
      return;
    }
    undoEntries.push([entry]);
    if (undoEntries.length > 200) undoEntries.shift();
    redoEntries.length = 0;
    bumpHistory();
  }
}

// Mirror of the native factory program names so the preview browser is real.
const VOCAL_PREP_PROGRAMS = [
  'Init Unity', 'Clean Vocal', 'Modern Pop Lead', 'Pop Double', 'Rap Lead',
  'Trap Vocal', 'R&B Silky', 'Indie Folk', 'Acoustic Ballad', 'Rock Lead',
  'Rock Scream', 'Metal Clean', 'Podcast Voice', 'Broadcast VO', 'Audiobook',
  'Voice Memo Cleanup', 'ASMR Whisper', 'Choir Ensemble', 'Vintage Ribbon',
  'Lo-Fi Telephone', 'Smart Vocal', 'Smooth Vox', 'Tame Harsh',
];

/** Approximate EQ magnitude for the preview, from the mock parameter values. */
function mockEqResponseDb(hz: number): number {
  const value = (id: string) => mockParams.find((param) => param.id === id)?.value ?? 0;
  let db = 0;
  for (let band = 1; band <= 8; band++) {
    if (value(`eq${band}_on`) < 0.5) continue;
    const type = Math.round(value(`eq${band}_type`));
    const f0 = Math.max(20, value(`eq${band}_freq`));
    const gain = value(`eq${band}_gain`);
    const q = Math.max(0.1, value(`eq${band}_q`));
    const octaves = Math.log2(hz / f0);
    if (type === 0) {
      db += gain * Math.exp(-0.5 * Math.pow(octaves / (0.5 / Math.sqrt(q)), 2));
    } else if (type === 1) {
      db += gain / (1 + Math.pow(2, 2 * octaves));
    } else if (type === 2) {
      db += gain / (1 + Math.pow(2, -2 * octaves));
    } else if (type === 3 || type === 4) {
      const order = type === 3 ? 2 : 4;
      db += -10 * Math.log10(1 + Math.pow(f0 / Math.max(1, hz), 2 * order));
    } else if (type === 5 || type === 6) {
      const order = type === 5 ? 2 : 4;
      db += -10 * Math.log10(1 + Math.pow(Math.max(1, hz) / f0, 2 * order));
    } else {
      db += -24 * Math.exp(-0.5 * Math.pow(octaves / (0.3 / Math.sqrt(q)), 2));
    }
  }
  return db;
}

// A slow meter animation plus periodic host automation, so meter and
// host->UI design work in a plain browser.
function mockMeters(): void {
  if (mockGeneration !== (window as typeof window & { __opkMockGeneration?: number }).__opkMockGeneration)
    return;
  if (!mockListener) return;
  const t = performance.now() / 1000;
  mockTick++;
  // The preview has no audio input: keep the meters at rest unless a demo
  // signal is requested with ?demo=1.
  const demo = new URLSearchParams(window.location.search).get('demo') === '1';

  const values: Record<string, number> = {
    'out.l': demo ? -20 + 14 * Math.abs(Math.sin(t * 1.7)) : -60,
    'out.r': demo ? -20 + 14 * Math.abs(Math.sin(t * 1.7 + 0.6)) : -60,
  };

  // SmokinMelody mixer strip meters: one level per track (dBFS).
  if (mockEntry?.id === 'smokinmelody') {
    const levels: Record<string, number[]> = {
      progression: [8, 2.3],
      bass: [11, 1.1],
      accents: [15, 3.4],
      rhythm: [18, 0.7],
      vocals: [22, 2.9],
    };
    Object.entries(levels).forEach(([id, [speed, phase]]) => {
      const pulse = Math.max(0, Math.sin(t * speed + phase));
      values[`${id}.lvl`] = demo ? -30 + 26 * Math.pow(pulse, 0.7) : -60;
    });
  }

  // Vocal Prep gets a full animation only in demo mode so its editor can be
  // reviewed in a plain browser. Without ?demo=1 the preview has no audio and
  // every plugin meter stays at rest.
  if (mockEntry?.id === 'vocal-prep') {
    if (demo) {
      values['in.l'] = -26 + 8 * Math.abs(Math.sin(t * 1.3));
      values['in.r'] = -26 + 8 * Math.abs(Math.sin(t * 1.3 + 0.4));
      values['ride_gain'] = 4 * Math.sin(t * 0.9);
      values['stage_level'] = -24 + 4 * Math.sin(t * 0.7);
      values['noise_floor'] = -52 + 3 * Math.sin(t * 0.5);
      const bands: [number, number][] = [
        [220, 8],
        [480, 5],
        [1200, 11],
        [2400, 6],
        [3800, 9],
      ];
      for (let index = 0; index < 12; index++) {
        const band = bands[index];
        values[`res_f${index + 1}`] = band ? band[0] * (1 + 0.02 * Math.sin(t * 1.3 + index)) : 0;
        values[`res_c${index + 1}`] = band ? -(band[1] + 2 * Math.sin(t * 2 + index)) : 0;
      }
      values['res_bands'] = bands.length;
      values['res_reduction'] = -11;
      values['comp1_gr'] = 3 + 4 * Math.abs(Math.sin(t * 1.1));
      values['comp2_gr'] = 1.5 + 3 * Math.abs(Math.sin(t * 0.7 + 1));
    } else {
      values['in.l'] = -60;
      values['in.r'] = -60;
      values['ride_gain'] = 0;
      values['stage_level'] = -60;
      values['noise_floor'] = -90;
      for (let index = 0; index < 12; index++) {
        values[`res_f${index + 1}`] = 0;
        values[`res_c${index + 1}`] = 0;
      }
      values['res_bands'] = 0;
      values['res_reduction'] = 0;
      values['comp1_gr'] = 0;
      values['comp2_gr'] = 0;
    }

    // Smart activity is a meter, so the analyze glow can be reviewed here too.
    const smartOn = (mockParams.find((param) => param.id === 'smart')?.value ?? 0) >= 0.5;
    values['smart_active'] = smartOn ? 0.5 + 0.5 * Math.sin(t * 3) : 0;
  }

  // Every second, pretend the host automated the level parameter.
  let changed: MetersMessage['changed'];
  if (mockTick % 20 === 0) {
    const value = -12 + 6 * Math.sin(t);
    changed = [{ id: 'level', value, normalized: (value + 24) / 30 }];
  }

  // A shared animation for the scope and response visualizers. The preview
  // signal is a small harmonic stack so spectra and floor trackers have
  // something voice-like to chew on.
  const voice = (phase: number) =>
    Math.sin(phase) * 0.42 +
    Math.sin(phase * 2.02 + 0.7) * 0.16 +
    Math.sin(phase * 3.11 + 1.9) * 0.09 +
    Math.sin(phase * 5.3 + 0.3) * 0.05 +
    (Math.random() - 0.5) * 0.015;
  const frames = 128;
  const data: number[] = [];
  for (let i = 0; i < frames; i++) {
    if (!demo) {
      data.push(0, 0);
      continue;
    }
    const phase = (i / frames) * Math.PI * 6 + t * 4;
    data.push(voice(phase), voice(phase * 0.97 + 0.4));
  }
  const points: [number, number][] = Array.from({ length: 64 }, (_, i) => {
    const hz = 20 * Math.pow(1000, i / 63);
    const db =
      mockEntry?.id === 'vocal-prep'
        ? mockEqResponseDb(hz)
        : 12 - 24 * Math.log10(1 + (hz / 1200) ** 2);
    return [hz, db];
  });

  mockListener({
    type: 'meters',
    values,
    changed,
    scope: { frames, data },
    response: { points },
  });
  setTimeout(mockMeters, 50);
}

function mockSend(message: ToNative): void {
  if (message.type === 'action' && message.id === 'program.set') {
    mockListener?.({
      type: 'plugin.state',
      data: {},
      programs: VOCAL_PREP_PROGRAMS,
      program: Number(message.payload) || 0,
    });
    return;
  }
  if (message.type === 'action' && message.id.startsWith('mixer.')) {
    if (message.id === 'mixer.slot' || message.id === 'mixer.reset') {
      applyMockMixerAction(mockMixer, message.id, message.payload ?? '');
    }
    mockListener?.({ type: 'plugin.state', data: { mixer: mockMixer } });
    return;
  }
  if (message.type !== 'param.set') return;
  const param = mockParams.find((p) => p.id === message.id);
  if (!param) return;
  param.normalized = message.value;
  param.value = param.min + message.value * (param.max - param.min);
  mockListener?.({
    type: 'param.changed',
    id: param.id,
    value: param.value,
    normalized: param.normalized,
  });
}

// -------------------------------------------------------------- transport --

export function connect(listener: (message: ToUi) => void): void {
  const onMessage = (message: ToUi) => {
    if (message.type === 'init') {
      rememberValues(
        Object.fromEntries(message.params.map((param) => [param.id, param.normalized])),
      );
    } else if (message.type === 'param.changed') {
      knownValues[message.id] = message.normalized;
    } else if (message.type === 'meters') {
      for (const change of message.changed ?? []) knownValues[change.id] = change.normalized;
    }
    listener(message);
  };

  if (webview) {
    webview.addEventListener('message', (event) => onMessage(event.data));
    return;
  }
  mockListener = onMessage;
  setTimeout(
    () =>
      onMessage({
        type: 'init',
        pluginId: mockEntry?.meta.uniqueId ?? 0,
        params: mockParams.map((p) => ({ ...p })),
        meters: mockEntry?.meters ? [...mockEntry.meters] : [],
        stateVersion: 1,
        programs: mockEntry?.id === 'vocal-prep' ? VOCAL_PREP_PROGRAMS : undefined,
        program: 0,
        plugin: mockEntry?.id === 'smokinmelody' ? { mixer: mockMixer } : undefined,
      }),
    0,
  );
  if (!mockMetersStarted) {
    mockMetersStarted = true;
    setTimeout(mockMeters, 50);
  }
}

export function send(message: ToNative): void {
  trackHistory(message);
  if (webview) {
    webview.postMessage(JSON.stringify(message));
  } else {
    mockSend(message);
  }
}
