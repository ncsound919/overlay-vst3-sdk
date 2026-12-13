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
// uses, so browser development cannot drift from the C++ side. It previews
// the first registered plugin; the live bridge selects by pluginId.
const mockEntry = PLUGINS[PLUGIN_IDS[0]];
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

// A slow meter animation plus periodic host automation, so meter and
// host->UI design work in a plain browser.
function mockMeters(): void {
  if (!mockListener) return;
  const t = performance.now() / 1000;
  mockTick++;

  // Every second, pretend the host automated the level parameter.
  let changed: MetersMessage['changed'];
  if (mockTick % 20 === 0) {
    const value = -12 + 6 * Math.sin(t);
    changed = [{ id: 'level', value, normalized: (value + 24) / 30 }];
  }

  mockListener({
    type: 'meters',
    values: {
      'out.l': -20 + 14 * Math.abs(Math.sin(t * 1.7)),
      'out.r': -20 + 14 * Math.abs(Math.sin(t * 1.7 + 0.6)),
    },
    changed,
  });
  setTimeout(mockMeters, 50);
}

function mockSend(message: ToNative): void {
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
  if (webview) {
    webview.addEventListener('message', (event) => listener(event.data));
    return;
  }
  mockListener = listener;
  setTimeout(
    () =>
      listener({
        type: 'init',
        pluginId: mockEntry?.meta.uniqueId ?? 0,
        params: mockParams.map((p) => ({ ...p })),
        meters: mockEntry?.meters ? [...mockEntry.meters] : [],
        stateVersion: 1,
      }),
    0,
  );
  if (!mockMetersStarted) {
    mockMetersStarted = true;
    setTimeout(mockMeters, 50);
  }
}

export function send(message: ToNative): void {
  if (webview) {
    webview.postMessage(JSON.stringify(message));
  } else {
    mockSend(message);
  }
}
