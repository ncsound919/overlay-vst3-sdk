// OPK UI bridge for DrumO's own SuperSynth-based editor bundle.
//
// Native -> UI: WebView2 PostWebMessageAsJson, delivered as a parsed object.
// UI -> native: window.chrome.webview.postMessage(JSON.stringify(message)).
//
// In a normal browser the mock below stands in for the plugin so the panel can
// be developed and previewed without a DAW.

import { useSyncExternalStore } from 'react';
import { MOCK_KITS, MOCK_PARAMS } from './mockData';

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

export interface MeterDescriptor {
  id: string;
  name: string;
  unit: string;
  min: number;
  max: number;
}

interface InitMessage {
  type: 'init';
  pluginId?: number;
  params: ParamInfo[];
  meters: MeterDescriptor[];
  stateVersion?: number;
  plugin?: unknown;
}

interface ParamChangedMessage {
  type: 'param.changed';
  id: string;
  value: number;
  normalized: number;
}

interface MetersMessage {
  type: 'meters';
  values: Record<string, number>;
  changed?: { id: string; value: number; normalized: number }[];
}

interface PluginStateMessage {
  type: 'plugin.state';
  data: unknown;
}

interface BridgeErrorMessage {
  type: 'bridge.error';
  message: string;
}

type FromNative =
  | InitMessage
  | ParamChangedMessage
  | MetersMessage
  | PluginStateMessage
  | BridgeErrorMessage;

interface WebView2 {
  postMessage(message: string): void;
  addEventListener(type: 'message', handler: (event: { data: FromNative }) => void): void;
}

const webview = (window as unknown as { chrome?: { webview?: WebView2 } }).chrome?.webview;
export const hosted = !!webview;

export function send(message: Record<string, unknown>): void {
  if (webview) {
    webview.postMessage(JSON.stringify(message));
  } else {
    mockSend(message);
  }
}

export function paramGesture(id: string, normalized: number): void {
  send({ type: 'param.begin', id });
  send({ type: 'param.set', id, value: normalized });
  send({ type: 'param.end', id });
}

export function noteOn(note: number, velocity = 0.9): void {
  send({ type: 'note.on', note, velocity });
}

export function action(id: string, payload?: string, file = false): void {
  send({ type: 'action', id, payload, file });
}

// ---------------------------------------------------------------- store --

interface UiStore {
  params: Record<string, ParamInfo>;
  meterInfo: Record<string, MeterDescriptor>;
  meterValues: Record<string, number>;
  plugin: unknown;
  presetMessage: string;
}

let store: UiStore = {
  params: {},
  meterInfo: {},
  meterValues: {},
  plugin: null,
  presetMessage: '',
};
const listeners = new Set<() => void>();

function publish(next: Partial<UiStore>): void {
  store = { ...store, ...next };
  listeners.forEach((listener) => listener());
}

function subscribe(listener: () => void): () => void {
  listeners.add(listener);
  return () => listeners.delete(listener);
}

export function useOpkStore(): UiStore {
  return useSyncExternalStore(subscribe, () => store);
}

export function useMeterValue(id: string): number {
  const { meterValues } = useOpkStore();
  return meterValues[id] ?? Number.NEGATIVE_INFINITY;
}

// --------------------------------------------------------------- native --

function handleNative(message: FromNative): void {
  if (message.type === 'init') {
    const params = Object.fromEntries(message.params.map((param) => [param.id, param]));
    const meterInfo = Object.fromEntries(message.meters.map((meter) => [meter.id, meter]));
    publish({ params, meterInfo, plugin: message.plugin ?? null });
  } else if (message.type === 'param.changed') {
    const current = store.params[message.id];
    if (!current) return;
    publish({
      params: {
        ...store.params,
        [message.id]: { ...current, value: message.value, normalized: message.normalized },
      },
    });
  } else if (message.type === 'meters') {
    const merged = { ...store.meterValues, ...message.values };
    if (message.changed?.length) {
      const params = { ...store.params };
      for (const change of message.changed) {
        const current = params[change.id];
        if (current) params[change.id] = { ...current, value: change.value, normalized: change.normalized };
      }
      publish({ meterValues: merged, params });
    } else {
      publish({ meterValues: merged });
    }
  } else if (message.type === 'plugin.state') {
    const data = message.data as Record<string, unknown> | null;
    if (data && typeof data === 'object' && 'preset' in data) {
      // Adapter preset file result (not plugin state): show it as a toast and
      // ask the plugin for a fresh state snapshot.
      const fileName = String(data.preset ?? '').split(/[\\/]/).filter(Boolean).pop() ?? '';
      const text = data.error
        ? String(data.error)
        : `${data.saved ? 'Saved' : data.loaded ? 'Loaded' : 'Preset'}: ${fileName}`;
      publish({ presetMessage: text });
      send({ type: 'action', id: 'ui.refresh', payload: '' });
    } else {
      publish({ plugin: message.data });
    }
  }
}

export function connectBridge(): void {
  if (webview) {
    webview.addEventListener('message', (event) => handleNative(event.data));
  } else {
    mockConnect(handleNative);
  }
  send({ type: 'ui.ready' });
}

// ----------------------------------------------------------------- mock --

interface MockKit {
  label: string;
  pads: { label: string; role: string; note: number; hz: number }[];
}

type MockPattern = number[][];
const emptyPattern = (): MockPattern =>
  Array.from({ length: 16 }, () => new Array<number>(16).fill(0));

const mock = {
  params: Object.fromEntries(
    MOCK_PARAMS.map((param) => [
      param.id,
      {
        ...param,
        value: param.default,
        normalized: param.max > param.min ? (param.default - param.min) / (param.max - param.min) : 0,
      },
    ]),
  ) as Record<string, ParamInfo>,
  meters: [
    { id: 'out.l', name: 'Output L', unit: 'dB', min: -60, max: 6 },
    { id: 'out.r', name: 'Output R', unit: 'dB', min: -60, max: 6 },
    { id: 'voices', name: 'Active Voices', unit: '', min: 0, max: 32 },
    { id: 'seq.step', name: 'Sequence Step', unit: '', min: -1, max: 15 },
    { id: 'seq.clock', name: 'Sequence Running', unit: '', min: 0, max: 1 },
    { id: 'fx.gr', name: 'FX Gain Reduction', unit: 'dB', min: 0, max: 24 },
  ],
  kit: 0,
  pattern: emptyPattern(),
  accents: 0,
  playing: false,
  step: -1,
  sampleFolder: '',
  fxFolder: '',
  preset: -1,
  undoStack: [] as { pattern: MockPattern; accents: number }[],
  redoStack: [] as { pattern: MockPattern; accents: number }[],
  timer: 0 as number | undefined,
};

const kitLabelAt = (index: number) => Object.keys(MOCK_KITS)[index] ?? Object.keys(MOCK_KITS)[0];
const kitAt = (index: number): MockKit => MOCK_KITS[kitLabelAt(index)];

function mockPluginState() {
  const kit = kitAt(mock.kit);
  return {
    kit: mock.kit,
    kitName: kitLabelAt(mock.kit),
    kitLabel: kit.label,
    playing: mock.playing,
    length: Math.round(mock.params['length'].value),
    pads: kit.pads,
    pattern: mock.pattern,
    accents: mock.accents,
    fxPads: [
      { label: 'FX 01', role: 'fx', note: 71 },
      { label: 'FX 02', role: 'fx', note: 72 },
      { label: 'FX 03', role: 'fx', note: 73 },
      { label: 'FX 04', role: 'fx', note: 74 },
      { label: 'FX 05', role: 'fx', note: 75 },
      { label: 'FX 06', role: 'fx', note: 76 },
      { label: 'FX 07', role: 'fx', note: 77 },
      { label: 'FX 08', role: 'fx', note: 78 },
    ],
    sampleFolder: mock.sampleFolder,
    sampleError: '',
    userPads: mock.sampleFolder ? 4 : 0,
    fxRoot: mock.fxFolder,
    canUndo: mock.undoStack.length > 0,
    canRedo: mock.redoStack.length > 0,
    preset: mock.preset,
    presets: [
      'Tr-808 Initial',
      'Amen 808',
      'Funky Drummer 909',
      'Impeach MPC',
      'Levee CR-78',
      'Boom Bap SP-12',
      'Jungle Break',
      'Minipops Groove',
    ],
  };
}

function mockMeters() {
  const value = mock.step >= 0 ? mock.step : -1;
  return {
    'seq.step': value,
    'seq.clock': mock.playing ? 1 : 0,
    voices: mock.playing ? 4 : 0,
    'out.l': mock.playing ? -18 : -60,
    'out.r': mock.playing ? -18 : -60,
    'fx.gr': mock.playing ? 2.5 : 0,
  };
}

function mockTick() {
  mock.step = (mock.step + 1) % 16;
  handler?.({ type: 'meters', values: mockMeters() });
  mock.timer = window.setTimeout(mockTick, 125);
}

let handler: ((message: FromNative) => void) | null = null;

function mockSend(message: Record<string, unknown>): void {
  const type = String(message.type ?? '');
  if (type === 'param.set') {
    const id = String(message.id);
    const param = mock.params[id];
    if (!param) return;
    const normalized = Number(message.value);
    const plain = param.min + normalized * (param.max - param.min);
    mock.params[id] = { ...param, normalized, value: plain };
    handler?.({ type: 'param.changed', id, normalized, value: plain });
    if (id === 'kit') {
      mock.kit = Math.round(normalized * (Object.keys(MOCK_KITS).length - 1));
      handler?.({ type: 'plugin.state', data: mockPluginState() });
    }
  } else if (type === 'action') {
    const id = String(message.id);
    const payload = String(message.payload ?? '');
    const snapshot = () => ({ pattern: mock.pattern.map((row) => [...row]), accents: mock.accents });
    if (id === 'undo' || id === 'redo') {
      const from = id === 'undo' ? mock.undoStack : mock.redoStack;
      const to = id === 'undo' ? mock.redoStack : mock.undoStack;
      const previous = from.pop();
      if (previous) {
        to.push(snapshot());
        mock.pattern = previous.pattern;
        mock.accents = previous.accents;
      }
    } else if (id === 'preset.save' || id === 'preset.load') {
      handler?.({
        type: 'plugin.state',
        data: { preset: 'mock-preset.opkpreset', [id === 'preset.save' ? 'saved' : 'loaded']: true },
      });
      return;
    } else {
      if (id.startsWith('pattern.') || id.startsWith('pad.')) mock.undoStack.push(snapshot());
      if (id === 'pattern.toggle') {
      const [pad, step] = payload.split(',').map(Number);
      mock.pattern[step][pad] = mock.pattern[step][pad] > 0 ? 0 : 12;
    } else if (id === 'pattern.cycle') {
      const [pad, step] = payload.split(',').map(Number);
      const value = mock.pattern[step][pad];
      mock.pattern[step][pad] = value === 0 ? 6 : value === 6 ? 10 : value === 10 ? 14 : 0;
    } else if (id === 'pattern.shift.left') {
      mock.pattern.push(mock.pattern.shift() as number[]);
      mock.accents = ((mock.accents >> 1) | ((mock.accents & 1) << 15)) & 0xffff;
    } else if (id === 'pattern.shift.right') {
      mock.pattern.unshift(mock.pattern.pop() as number[]);
      mock.accents = ((mock.accents << 1) | (mock.accents >> 15)) & 0xffff;
    } else if (id === 'pattern.reverse') {
      mock.pattern.reverse();
      mock.accents = Number.parseInt(
        mock.accents.toString(2).padStart(16, '0').split('').reverse().join(''),
        2,
      );
    } else if (id === 'pattern.euclid') {
      const [pad, pulses] = payload.split(',').map(Number);
      for (let step = 0; step < 16; step += 1) {
        mock.pattern[step][pad] = (step * pulses) % 16 < pulses ? 12 : 0;
      }
    } else if (id === 'pattern.accent') {
      mock.accents ^= 1 << Number(payload);
    } else if (id === 'pattern.clear') {
      mock.pattern = emptyPattern();
      mock.accents = 0;
    } else if (id === 'pattern.demo') {
      mock.pattern = emptyPattern();
      const add = (pad: number, step: number) => {
        mock.pattern[step][pad] = 12;
      };
      for (let step = 0; step < 16; step += 4) add(0, step);
      [4, 12].forEach((step) => add(1, step));
      for (let step = 0; step < 16; step += 2) add(4, step);
      add(3, 7);
      add(4, 14);
      mock.accents = 0x1111;
    } else if (id === 'tune.toKey') {
      const root = Number(payload);
      const kit = kitAt(mock.kit);
      kit.pads.forEach((pad, index) => {
        if (!pad.hz) return;
        const paramId = `pad.${String(index + 1).padStart(2, '0')}.tune`;
        const param = mock.params[paramId];
        if (!param) return;
        const midi = 69 + 12 * Math.log2(pad.hz / 440);
        let delta = ((root - (((Math.round(midi) % 12) + 12) % 12)) + 12) % 12;
        if (delta > 6) delta -= 12;
        const normalized = (delta - param.min) / (param.max - param.min);
        mock.params[paramId] = { ...param, value: delta, normalized };
        handler?.({ type: 'param.changed', id: paramId, value: delta, normalized });
      });
    } else if (id === 'transport.toggle') {
      mock.playing = !mock.playing;
      if (mock.playing) {
        mock.step = -1;
        mockTick();
      } else {
        window.clearTimeout(mock.timer);
        mock.step = -1;
        handler?.({ type: 'meters', values: mockMeters() });
      }
    } else if (id === 'transport.stop') {
      mock.playing = false;
      window.clearTimeout(mock.timer);
      mock.step = -1;
      handler?.({ type: 'meters', values: mockMeters() });
    } else if (id === 'samples.folder') {
      // The hosted build opens a native folder chooser; the mock fakes one.
      mock.sampleFolder = 'C:/Users/you/Music/my drum one-shots';
    } else if (id === 'samples.clear') {
      mock.sampleFolder = '';
    } else if (id === 'pad.swing' || id === 'pad.nudge') {
      const [padIndex, value] = payload.split(',').map(Number);
      const entry = kitAt(mock.kit).pads[padIndex] as { swing?: number; nudge?: number };
      if (entry) entry[id === 'pad.swing' ? 'swing' : 'nudge'] = value;
    } else if (id === 'pattern.break') {
      // Fake a break: anchors, hat continuity and a sprinkle of ghost notes.
      mock.pattern = emptyPattern();
      const put = (padIndex: number, step: number, velocity = 12) => {
        mock.pattern[step][padIndex] = velocity;
      };
      put(0, 0, 13);
      put(1, 4, 13);
      put(1, 12, 13);
      put(0, 2, 11);
      put(0, 10, 11);
      put(0, 11, 10);
      for (let step = 0; step < 16; step += 2) put(4, step, 8);
      for (let step = 0; step < 16; step += 1) {
        if (step !== 4 && step !== 12 && Math.random() < 0.18) put(1, step, 4);
      }
      mock.accents = 0x1111;
    } else if (id === 'fx.folder') {
      mock.fxFolder = 'C:/Users/you/Music/fx one-shots';
    } else if (id === 'fx.clear') {
      mock.fxFolder = '';
    } else if (id.startsWith('fx.pick.')) {
      mock.fxFolder = 'C:/Users/you/Music/fx one-shots';
    } else if (id === 'preset.factory') {
      mock.preset = Number(payload);
      mock.pattern = emptyPattern();
      mock.pattern[0][0] = 13;
      mock.pattern[4][4] = 13;
      mock.pattern[12][12] = 13;
      for (let step = 0; step < 16; step += 2) mock.pattern[step][4] = 8;
      mock.accents = 0x1111;
    }
    }
    handler?.({ type: 'plugin.state', data: mockPluginState() });
  }
}

function mockConnect(onMessage: (message: FromNative) => void): void {
  handler = onMessage;
  onMessage({
    type: 'init',
    params: Object.values(mock.params),
    meters: mock.meters,
    plugin: mockPluginState(),
  });
}
