// Host bridge for the embedded ChipString UI.
//
// The original ChipString app is a complete React studio-rack interface with its
// own design system. It ships unchanged as `chipstring.html` and is loaded in a
// same-origin iframe. Its own JUCE bridge (`window.__JUCE__`) is pointed at this
// object, so every knob, preset, keybed note and meter request lands on the MPC
// engine instead of a second WebAudio synth.
//
// The mapping is intentionally explicit: the embedded UI has more front-panel
// controls (chip models, dual LFOs, filter, granular) than the MPC ChipString
// engine exposes. Supported controls are translated; the rest stay as UI state
// only and never write an invalid parameter id into the engine.

import { engineActions } from '../hooks/useEngine';
import { clamp } from './format';
import { getState } from '../state/store';
import type { SynthParamDef } from '../types/protocol';

type UiValue = number | string | boolean;
type UiBag = Record<string, UiValue>;

type BridgeListener = (payload: unknown) => void;

interface JuceHostBridge {
  functions: string[];
  addEventListener: (id: string, cb: BridgeListener) => number;
  removeEventListener: (token: number) => void;
  emitEvent: (id: string, payload: unknown) => void;
}

declare global {
  interface Window {
    __MPC_JUCE_BRIDGE__?: JuceHostBridge;
  }
}

const FUNCTIONS = [
  'allNotesOff',
  'getFullState',
  'getUiState',
  'noteOff',
  'noteOn',
  'setAutomationsJson',
  'setBpm',
  'setParamsJson',
];

const WAVES_1 = ['PULSE', 'TRI', 'SAW', 'CHIP'];
const WAVES_2 = ['PULSE', 'TRI', 'SAW', 'SUB'];
const NOISE_MODES = ['WHITE', 'NES93', 'METAL', 'CRUSH'];
const EXCITERS = ['PLUCK', 'BOW', 'CHIPS', 'PICK'];

const choice = (value: UiValue, list: string[]) => {
  const index = typeof value === 'string' ? list.indexOf(value) : Number(value);
  return Number.isFinite(index) ? clamp(index, 0, list.length - 1) : 0;
};

/** UI normalised 0..1 → engine time in seconds (matches the engine defaults). */
const attackSeconds = (v: number) => 0.001 + v * v * 1.999;
const decaySeconds = (v: number) => 0.005 + v * v * 2.995;
const releaseSeconds = (v: number) => 0.005 + v * v * 3.995;
const inverseTime = (seconds: number, floor: number, span: number) =>
  Math.sqrt(clamp((seconds - floor) / span, 0, 1));

function engineParamMap(): Map<string, SynthParamDef> {
  const synth = getState().synths.synths.find((s) => s.id === 'chipstring');
  return new Map((synth?.params ?? []).map((p) => [p.id, p]));
}

/** UI params → engine params. Only changed values are queued. */
function translateUiToEngine(ui: UiBag): Map<string, number> {
  const out = new Map<string, number>();
  const num = (key: string, fallback = 0) =>
    typeof ui[key] === 'number' ? (ui[key] as number) : fallback;
  const put = (key: string, value: number) => {
    if (Number.isFinite(value)) out.set(key, value);
  };

  // Oscillators
  put('o1_wave', choice(ui.osc1Wave, WAVES_1));
  put('o1_duty', clamp(num('osc1Duty', 0.5), 0.05, 0.95));
  put('o1_oct', Math.round(clamp(num('osc1Oct'), -2, 2)));
  put('o1_semi', Math.round(clamp(num('osc1Semi'), -12, 12)));
  put('o1_fine', clamp(num('osc1Detune'), -100, 100));
  put('o1_lvl', clamp(num('osc1Level'), 0, 1));
  put('o2_wave', choice(ui.osc2Wave, WAVES_2));
  put('o2_duty', clamp(num('osc2Duty', 0.5), 0.05, 0.95));
  put('o2_oct', Math.round(clamp(num('osc2Oct'), -2, 2)));
  put('o2_semi', Math.round(clamp(num('osc2Semi'), -12, 12)));
  put('o2_fine', clamp(num('osc2Detune'), -100, 100));
  put('o2_lvl', clamp(num('osc2Level'), 0, 1));

  // Noise (engine has white/LFSR noise, rate, key-track, level)
  const noiseIndex = choice(ui.noiseMode, NOISE_MODES);
  put('n_mode', noiseIndex >= 1 ? 1 : 0);
  put('n_rate', clamp(num('noiseColor', 0.5), 0, 1));
  put('n_lvl', clamp(num('noiseLevel'), 0, 1));
  put('n_track', clamp(num('noiseDecay', 0), 0, 1));

  // String model
  put('s_mix', clamp(num('strBlend'), 0, 1));
  put('s_mode', choice(ui.strExciter, EXCITERS) === 1 ? 1 : 0);
  put('s_decay', clamp(1 - num('strDamp', 0.5), 0, 1));
  put('s_bright', clamp(num('strBody', 0.5), 0, 1));
  put('s_stiff', clamp(num('strStiff', 0), 0, 1));
  put('s_exc', clamp(num('strSustain', 0.5), 0, 1));

  // Envelope (engine times are seconds; UI is normalised)
  put('a_att', attackSeconds(clamp(num('envAttack', 0), 0, 1)));
  put('a_dec', decaySeconds(clamp(num('envDecay', 0), 0, 1)));
  put('a_sus', clamp(num('envSustain'), 0, 1));
  put('a_rel', releaseSeconds(clamp(num('envRelease', 0), 0, 1)));

  // FX (on/off is represented by the wet mix in the MPC engine)
  put('d_time', clamp(num('fxDelayTime'), 0.02, 1));
  put('d_fb', clamp(num('fxDelayFdbk'), 0, 0.9));
  put('d_mix', ui.fxDelayOn ? Math.max(0.02, clamp(num('fxDelayMix'), 0, 1)) : 0);
  put('r_size', clamp(num('fxReverbSize'), 0, 1));
  put('r_damp', clamp(num('fxReverbDamp'), 0, 1));
  put('r_mix', ui.fxReverbOn ? Math.max(0.02, clamp(num('fxReverbMix'), 0, 1)) : 0);
  put('m_mode', ui.fxPhaserMode === 'FLANGER' ? 1 : 0);
  put('m_rate', 0.05 * Math.pow(200, clamp(num('fxPhaserRate'), 0, 1)));
  put('m_depth', clamp(num('fxPhaserDepth'), 0, 1));
  put('m_mix', ui.fxPhaserOn ? Math.max(0.02, clamp(num('fxPhaserMix'), 0, 1)) : 0);
  put('v_len', clamp(num('fxReverseWindow'), 0.05, 1));
  put('v_mix', ui.fxReverseOn ? Math.max(0.02, clamp(num('fxReverseMix'), 0, 1)) : 0);

  // Output
  put('vol', clamp(num('masterGain', 0.7), 0, 1));
  return out;
}

/** Engine params → UI params, used once when the iframe boots. */
function translateEngineToUi(): UiBag {
  const map = engineParamMap();
  const val = (key: string, fallback: number) => map.get(key)?.value ?? fallback;
  const ui: UiBag = {
    osc1Wave: WAVES_1[clamp(Math.round(val('o1_wave', 0)), 0, 3)],
    osc1Duty: val('o1_duty', 0.5),
    osc1Oct: Math.round(val('o1_oct', 0)),
    osc1Semi: Math.round(val('o1_semi', 0)),
    osc1Detune: val('o1_fine', 0),
    osc1Level: val('o1_lvl', 0.8),
    osc2Wave: WAVES_2[clamp(Math.round(val('o2_wave', 0)), 0, 3)],
    osc2Duty: val('o2_duty', 0.5),
    osc2Oct: Math.round(val('o2_oct', 0)),
    osc2Semi: Math.round(val('o2_semi', 0)),
    osc2Detune: val('o2_fine', 0),
    osc2Level: val('o2_lvl', 0),
    noiseMode: NOISE_MODES[val('n_mode', 0) >= 0.5 ? 1 : 0],
    noiseColor: val('n_rate', 0.5),
    noiseDecay: val('n_track', 0),
    noiseLevel: val('n_lvl', 0),
    strExciter: EXCITERS[val('s_mode', 0) >= 0.5 ? 1 : 0],
    strDamp: 1 - val('s_decay', 0.5),
    strStiff: val('s_stiff', 0),
    strBody: val('s_bright', 0.5),
    strSustain: val('s_exc', 0.5),
    strBlend: val('s_mix', 0),
    envAttack: inverseTime(val('a_att', 0.001), 0.001, 1.999),
    envDecay: inverseTime(val('a_dec', 0.005), 0.005, 2.995),
    envSustain: val('a_sus', 0.7),
    envRelease: inverseTime(val('a_rel', 0.005), 0.005, 3.995),
    fxDelayOn: val('d_mix', 0) > 0.001,
    fxDelayTime: val('d_time', 0.3),
    fxDelayFdbk: val('d_fb', 0.35),
    fxDelayMix: val('d_mix', 0) > 0.001 ? val('d_mix', 0) : 0.28,
    fxReverbOn: val('r_mix', 0) > 0.001,
    fxReverbSize: val('r_size', 0.5),
    fxReverbDamp: val('r_damp', 0.5),
    fxReverbMix: val('r_mix', 0) > 0.001 ? val('r_mix', 0) : 0.25,
    fxPhaserOn: val('m_mix', 0) > 0.001,
    fxPhaserMode: val('m_mode', 0) >= 0.5 ? 'FLANGER' : 'PHASER',
    fxPhaserRate: clamp(Math.log(Math.max(0.05, val('m_rate', 0.5)) / 0.05) / Math.log(200), 0, 1),
    fxPhaserDepth: val('m_depth', 0.5),
    fxPhaserMix: val('m_mix', 0) > 0.001 ? val('m_mix', 0) : 0.42,
    fxReverseOn: val('v_mix', 0) > 0.001,
    fxReverseWindow: val('v_len', 0.35),
    fxReverseMix: val('v_mix', 0) > 0.001 ? val('v_mix', 0) : 0.35,
    masterGain: val('vol', 0.7),
  };
  return ui;
}

// Coalesce knob drags into one UI frame so the bridge is not flooded.
const pending = new Map<string, number>();
const lastSent = new Map<string, number>();
let flushHandle = 0;

function queueEngineParam(key: string, value: number) {
  pending.set(key, value);
  if (flushHandle) return;
  flushHandle = window.requestAnimationFrame(() => {
    flushHandle = 0;
    const batch: Record<string, number> = {};
    for (const [param, next] of pending) {
      const previous = lastSent.get(param);
      if (previous !== undefined && Math.abs(previous - next) < 1e-4) continue;
      lastSent.set(param, next);
      batch[param] = next;
    }
    pending.clear();
    if (Object.keys(batch).length > 0) engineActions.setSynthParams('chipstring', batch);
  });
}

function applyUiParams(raw: unknown) {
  if (!raw || typeof raw !== 'object') return;
  const translated = translateUiToEngine(raw as UiBag);
  for (const [key, value] of translated) queueEngineParam(key, value);
}

function synthLevel(): number {
  const master = getState().mixer.master;
  return clamp(Math.max(master.peakL ?? 0, master.peakR ?? 0), 0, 1);
}

function scopeFrame(level: number): { scope: number[]; freq: number[] } {
  const scope = new Array<number>(256);
  const freq = new Array<number>(256);
  const t = performance.now() / 1000;
  const amp = Math.max(0.015, level);
  for (let i = 0; i < 256; i++) {
    const phase = (i / 256) * Math.PI * 2;
    const wobble = Math.sin(phase * 3 + t * 2.1) * 0.5 + Math.sin(phase * 7 - t * 3.3) * 0.25;
    scope[i] = clamp(wobble * amp, -1, 1);
    freq[i] = clamp(amp * Math.exp(-i / 70) * (0.6 + 0.4 * Math.sin(i * 0.15 + t)), 0, 1);
  }
  return { scope, freq };
}

function createBridge(): { bridge: JuceHostBridge; reset: () => void } {
  const listeners = new Map<number, { id: string; cb: BridgeListener }>();
  let nextToken = 1;
  let stateServed = false;

  const complete = (promiseId: number, result: unknown) => {
    for (const entry of listeners.values()) {
      if (entry.id !== '__juce__complete') continue;
      try {
        entry.cb({ promiseId, result });
      } catch {
        // an iframe-side listener error must not break the host bridge
      }
    }
  };

  const handle = (name: string, params: unknown[]): unknown => {
    switch (name) {
      case 'getFullState':
        stateServed = true;
        return {
          params: translateEngineToUi(),
          bpm: getState().transport.tempo,
          presetName: getState().synths.synths.find((s) => s.id === 'chipstring')?.patchName,
        };
      case 'setParamsJson':
        // The App pushes its default params before the boot gesture. Ignore those
        // and only adopt edits after the engine state has been sent to the UI.
        if (stateServed) applyUiParams(typeof params[0] === 'string' ? JSON.parse(params[0] as string) : params[0]);
        return null;
      case 'setAutomationsJson':
        return null;
      case 'setBpm':
        // The project tempo owns the transport; the embedded BPM readout follows it.
        return null;
      case 'noteOn': {
        const note = clamp(Math.round(Number(params[0])), 0, 127);
        const velocity = clamp(Math.round(Number(params[1] ?? 0.85) * 127), 1, 127);
        engineActions.synthNote(note, velocity, true);
        return null;
      }
      case 'noteOff': {
        const note = clamp(Math.round(Number(params[0])), 0, 127);
        engineActions.synthNote(note, 0, false);
        return null;
      }
      case 'allNotesOff':
        engineActions.synthPanic();
        return null;
      case 'getUiState': {
        const level = synthLevel();
        const { scope, freq } = scopeFrame(level);
        return { level, scope, freq, mods: {} };
      }
      default:
        return null;
    }
  };

  const bridge: JuceHostBridge = {
    functions: FUNCTIONS,
    addEventListener(id, cb) {
      const token = nextToken++;
      listeners.set(token, { id, cb });
      return token;
    },
    removeEventListener(token) {
      listeners.delete(token);
    },
    emitEvent(id, payload) {
      if (id !== '__juce__invoke' || !payload || typeof payload !== 'object') return;
      const call = payload as { name?: string; params?: unknown[]; resultId?: number };
      if (!call.name) return;
      try {
        const result = handle(call.name, Array.isArray(call.params) ? call.params : []);
        if (typeof call.resultId === 'number') complete(call.resultId, result);
      } catch (error) {
        console.warn('[chipstring-host] bridge call failed', call.name, error);
        if (typeof call.resultId === 'number') complete(call.resultId, null);
      }
    },
  };

  return {
    bridge,
    reset: () => {
      if (flushHandle) {
        window.cancelAnimationFrame(flushHandle);
        flushHandle = 0;
      }
      pending.clear();
      lastSent.clear();
      listeners.clear();
    },
  };
}

export function installChipStringBridge(): () => void {
  const { bridge, reset } = createBridge();
  window.__MPC_JUCE_BRIDGE__ = bridge;
  return () => {
    reset();
    if (window.__MPC_JUCE_BRIDGE__ === bridge) delete window.__MPC_JUCE_BRIDGE__;
  };
}
