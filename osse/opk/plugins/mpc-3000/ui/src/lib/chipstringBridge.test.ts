// @vitest-environment jsdom
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';

vi.mock('../state/store', () => ({ getState: vi.fn() }));
vi.mock('../hooks/useEngine', () => ({
  engineActions: { setSynthParams: vi.fn(), synthNote: vi.fn(), synthPanic: vi.fn() },
}));

import { getState } from '../state/store';
import { engineActions } from '../hooks/useEngine';
import { installChipStringBridge } from './chipstringBridge';

const mockedGetState = vi.mocked(getState);
const mockedSetParams = vi.mocked(engineActions.setSynthParams);
const mockedNote = vi.mocked(engineActions.synthNote);
const mockedPanic = vi.mocked(engineActions.synthPanic);

type RafCb = (t: number) => void;
let rafCb: RafCb | null = null;

function baseState(engineParams: Record<string, number> = {}) {
  return {
    synths: {
      synths: [
        {
          id: 'chipstring',
          patchName: 'Init',
          params: Object.entries(engineParams).map(([id, value]) => ({ id, value })),
        },
      ],
    },
    transport: { tempo: 120 },
    mixer: { master: { peakL: 0.5, peakR: 0.3 } },
  } as never;
}

let uninstall: (() => void) | null = null;

function bridge() {
  return (window as unknown as { __MPC_JUCE_BRIDGE__?: any }).__MPC_JUCE_BRIDGE__;
}

function invoke(name: string, params: unknown[] = [], resultId?: number) {
  let completed: unknown = null;
  if (typeof resultId === 'number') {
    bridge().addEventListener('__juce__complete', (p: any) => {
      completed = p;
    });
  }
  bridge().emitEvent('__juce__invoke', { name, params, resultId });
  return completed as any;
}

function flushRaf() {
  const cb = rafCb;
  rafCb = null;
  cb?.(0);
}

beforeEach(() => {
  vi.clearAllMocks();
  rafCb = null;
  vi.stubGlobal(
    'requestAnimationFrame',
    ((cb: RafCb) => {
      rafCb = cb;
      return 1;
    }) as unknown as typeof requestAnimationFrame,
  );
  vi.stubGlobal('cancelAnimationFrame', () => {});
  mockedGetState.mockReturnValue(baseState());
  uninstall = installChipStringBridge();
});

afterEach(() => {
  uninstall?.();
  uninstall = null;
  delete (window as unknown as { __MPC_JUCE_BRIDGE__?: unknown }).__MPC_JUCE_BRIDGE__;
  vi.unstubAllGlobals();
});

describe('installChipStringBridge', () => {
  it('exposes the iframe host functions', () => {
    expect(bridge().functions).toEqual([
      'allNotesOff',
      'getFullState',
      'getUiState',
      'noteOff',
      'noteOn',
      'setAutomationsJson',
      'setBpm',
      'setParamsJson',
    ]);
  });

  it('getFullState translates engine params, tempo and patch name', () => {
    mockedGetState.mockReturnValue(
      baseState({ o1_wave: 2, o1_duty: 0.7, vol: 0.9, m_mode: 1, d_mix: 0.3 }),
    );
    const done = invoke('getFullState', [], 7);
    expect(done).toMatchObject({ promiseId: 7 });
    const state = (done as any).result as { params: Record<string, unknown>; bpm: number; presetName: string };
    expect(state.bpm).toBe(120);
    expect(state.presetName).toBe('Init');
    expect(state.params.osc1Wave).toBe('SAW');
    expect(state.params.osc1Duty).toBeCloseTo(0.7, 5);
    expect(state.params.masterGain).toBeCloseTo(0.9, 5);
    expect(state.params.fxPhaserMode).toBe('FLANGER');
    expect(state.params.fxDelayOn).toBe(true);
  });

  it('ignores UI defaults pushed before boot, then adopts edits after state served', () => {
    // Before getFullState: boot gesture not done, defaults ignored.
    bridge().emitEvent('__juce__invoke', { name: 'setParamsJson', params: [{ osc1Wave: 'SAW' }] });
    flushRaf();
    expect(mockedSetParams).not.toHaveBeenCalled();

    // Serve state once, then edits flow.
    invoke('getFullState');
    bridge().emitEvent('__juce__invoke', {
      name: 'setParamsJson',
      params: [JSON.stringify({ osc1Wave: 'SAW', masterGain: 0.7 })],
    });
    flushRaf();
    expect(mockedSetParams).toHaveBeenCalledTimes(1);
    const [synthId, batch] = mockedSetParams.mock.calls[0];
    expect(synthId).toBe('chipstring');
    expect(batch.o1_wave).toBe(2);
    expect(batch.vol).toBeCloseTo(0.7, 5);
  });

  it('maps waves, noise and exciter choices with clamping', () => {
    invoke('getFullState');
    bridge().emitEvent('__juce__invoke', {
      name: 'setParamsJson',
      params: [{ osc1Wave: 'CHIP', osc2Wave: 'SUB', noiseMode: 'NES93', strExciter: 'BOW' }],
    });
    flushRaf();
    const batch = mockedSetParams.mock.calls[0][1];
    expect(batch.o1_wave).toBe(3);
    expect(batch.o2_wave).toBe(3);
    expect(batch.n_mode).toBe(1);
    expect(batch.s_mode).toBe(1);

    // Unknown choice falls back to index 0 (PULSE / WHITE / PLUCK→0).
    uninstall?.();
    uninstall = installChipStringBridge();
    invoke('getFullState');
    mockedSetParams.mockClear();
    bridge().emitEvent('__juce__invoke', {
      name: 'setParamsJson',
      params: [{ osc1Wave: 'NOPE', noiseMode: 'WHITE', strExciter: 'PLUCK' }],
    });
    flushRaf();
    const batch2 = mockedSetParams.mock.calls[0][1];
    expect(batch2.o1_wave).toBe(0);
    expect(batch2.n_mode).toBe(0);
    expect(batch2.s_mode).toBe(0);
  });

  it('clamps duties, octaves, detune and envelope times', () => {
    invoke('getFullState');
    bridge().emitEvent('__juce__invoke', {
      name: 'setParamsJson',
      params: [{ osc1Duty: 9, osc1Oct: 9, osc1Detune: -500, envAttack: 1, envRelease: 0, masterGain: 5 }],
    });
    flushRaf();
    const batch = mockedSetParams.mock.calls[0][1];
    expect(batch.o1_duty).toBeCloseTo(0.95, 5);
    expect(batch.o1_oct).toBe(2);
    expect(batch.o1_fine).toBe(-100);
    expect(batch.a_att).toBeCloseTo(2.0, 3);
    expect(batch.a_rel).toBeCloseTo(0.005, 5);
    expect(batch.vol).toBe(1);
  });

  it('gates wet mixes on the on/off switches and maps the phaser rate exponentially', () => {
    invoke('getFullState');
    bridge().emitEvent('__juce__invoke', {
      name: 'setParamsJson',
      params: [{ fxDelayMix: 0.5, fxReverbMix: 0.4, fxPhaserMode: 'FLANGER', fxPhaserRate: 1 }],
    });
    flushRaf();
    const off = mockedSetParams.mock.calls[0][1];
    expect(off.d_mix).toBe(0);
    expect(off.r_mix).toBe(0);
    expect(off.m_mix).toBe(0);
    expect(off.m_mode).toBe(1);
    expect(off.m_rate).toBeCloseTo(10, 2);

    // Same mixes with switches on pass through (floored at 0.02).
    mockedSetParams.mockClear();
    bridge().emitEvent('__juce__invoke', {
      name: 'setParamsJson',
      params: [{ fxDelayOn: 1, fxDelayMix: 0.5, fxPhaserOn: 1, fxPhaserMix: 0, fxPhaserMode: 'X' }],
    });
    flushRaf();
    const on = mockedSetParams.mock.calls[0][1];
    expect(on.d_mix).toBeCloseTo(0.5, 5);
    expect(on.m_mix).toBeCloseTo(0.02, 5);
    expect(on.m_mode).toBe(0);
  });

  it('clamps notes and routes panic', () => {
    invoke('noteOn', [200, 1]);
    expect(mockedNote).toHaveBeenCalledWith(127, 127, true);
    invoke('noteOff', [300]);
    expect(mockedNote).toHaveBeenCalledWith(127, 0, false);
    invoke('allNotesOff');
    expect(mockedPanic).toHaveBeenCalledTimes(1);
  });

  it('getUiState reports clamped level plus 256-sample scope and spectrum', () => {
    mockedGetState.mockReturnValue({
      synths: { synths: [{ id: 'chipstring', patchName: 'Init', params: [] }] },
      transport: { tempo: 100 },
      mixer: { master: { peakL: 9, peakR: -2 } },
    } as never);
    const done = invoke('getUiState', [], 3);
    const ui = (done as any).result as { level: number; scope: number[]; freq: number[] };
    expect(ui.level).toBe(1);
    expect(ui.scope).toHaveLength(256);
    expect(ui.freq).toHaveLength(256);
    for (const v of ui.scope) expect(Math.abs(v)).toBeLessThanOrEqual(1);
    for (const v of ui.freq) {
      expect(v).toBeGreaterThanOrEqual(0);
      expect(v).toBeLessThanOrEqual(1);
    }
  });

  it('ignores non-invoke events, unknown calls and bad JSON without crashing', () => {
    expect(() => bridge().emitEvent('other-id', { name: 'noteOn', params: [60] })).not.toThrow();
    expect(mockedNote).not.toHaveBeenCalled();
    expect(() => bridge().emitEvent('__juce__invoke', { params: [] })).not.toThrow();
    const done = invoke('setBpm', [140], 11);
    expect((done as any).result).toBeNull();
    expect(invoke('setAutomationsJson', ['{}'], 12)).toMatchObject({ promiseId: 12, result: null });

    invoke('getFullState');
    expect(() =>
      bridge().emitEvent('__juce__invoke', { name: 'setParamsJson', params: ['{bad'] }),
    ).not.toThrow();
  });

  it('unsubscribes complete listeners and uninstall removes the bridge', () => {
    const seen: unknown[] = [];
    const token = bridge().addEventListener('__juce__complete', (p: unknown) => seen.push(p));
    bridge().removeEventListener(token);
    invoke('getUiState', [], 99);
    expect(seen).toHaveLength(0);
    uninstall?.();
    uninstall = null;
    expect((window as unknown as { __MPC_JUCE_BRIDGE__?: unknown }).__MPC_JUCE_BRIDGE__).toBeUndefined();
  });
});
