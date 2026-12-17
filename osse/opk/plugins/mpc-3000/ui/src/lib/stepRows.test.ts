/** @vitest-environment jsdom */
import { describe, expect, it } from 'vitest';
import {
  buildChopRows,
  buildPadRows,
  buildSongRows,
  grooveKey,
  stepRowMode,
} from './stepRows';
import type { HostedPluginState, PadState, Pattern, Slice } from '../types/protocol';

function padState(sliceIndex: number | null = null): PadState {
  return { pad: 0, active: false, voices: 0, sliceIndex };
}

function pattern(id: string, name: string, laneKind: Pattern['laneKind'], notes: Pattern['notes'] = []): Pattern {
  return { id, name, color: '#fff', lengthBeats: 16, channelId: 'drums', laneKind, notes };
}

describe('stepRowMode', () => {
  it('song mode wins over slices', () => {
    expect(stepRowMode('song', 8)).toBe('song');
  });
  it('slices mean chops in pattern mode', () => {
    expect(stepRowMode('pattern', 8)).toBe('chops');
  });
  it('drum program without slices means pads', () => {
    expect(stepRowMode('pattern', 0)).toBe('pads');
  });
  it('groove keys scope bound rows per pattern', () => {
    expect(grooveKey('pat-1', 3)).toBe('pat-1:3');
    expect(grooveKey(null, 3)).toBe('active:3');
  });
});

describe('buildPadRows', () => {
  it('builds 16 pad rows with bank labels', () => {
    const rows = buildPadRows('A', Array.from({ length: 128 }, () => padState()), {});
    expect(rows).toHaveLength(16);
    expect(rows[0].label).toBe('A01');
    expect(rows[0].notePitch).toBe(0);
    expect(rows[0].patternId).toBeNull();
    expect(rows[0].auditionPad).toBe(0);
  });
  it('prefers remembered sound names and keeps slice suffixes', () => {
    const pads = Array.from({ length: 128 }, () => padState());
    pads[1] = padState(2);
    const rows = buildPadRows('A', pads, { 1: 'kick_808.wav' });
    expect(rows[1].label).toBe('kick_808.wav S3');
  });
  it('labels the last bank and tolerates missing pad state', () => {
    const rows = buildPadRows('H', [], {});
    expect(rows).toHaveLength(16);
    expect(rows[0].label).toBe('H01');
    expect(rows[15].label).toBe('H16');
    expect(rows[15].auditionPad).toBe(127);
    expect(rows[15].soundPad).toBe(127);
  });
});

describe('buildChopRows', () => {
  it('builds one row per slice', () => {
    const slices: Slice[] = [
      { index: 0, startFrame: 0, endFrame: 4410, confidence: 1 },
      { index: 1, startFrame: 4410, endFrame: 8820, confidence: 1, name: 'snare' },
    ];
    const rows = buildChopRows('A', slices, 44100);
    expect(rows).toHaveLength(2);
    expect(rows[0].label).toBe('S1');
    expect(rows[1].label).toBe('snare');
    expect(rows[0].auditionSlice).toBe(0);
    expect(rows[0].auditionPad).toBeNull();
    expect(rows[1].soundPad).toBe(1);
  });
  it('maps rows past 16 chops onto the pads they really bake to', () => {
    const slices: Slice[] = Array.from({ length: 18 }, (_, i) => ({
      index: i, startFrame: i * 100, endFrame: (i + 1) * 100, confidence: 1,
    }));
    const rows = buildChopRows('A', slices, 44100);
    expect(rows[16].soundPad).toBe(16);
    expect(rows[16].title).toContain('B01');
    expect(rows[17].title).toContain('B02');
  });
  it('stops mapping chops after H16', () => {
    const slices: Slice[] = Array.from({ length: 130 }, (_, i) => ({
      index: i, startFrame: i * 100, endFrame: (i + 1) * 100, confidence: 1,
    }));
    const rows = buildChopRows('A', slices, 44100);
    expect(rows[127].soundPad).toBe(127);
    expect(rows[127].title).toContain('H16');
    expect(rows[128].soundPad).toBeNull();
    expect(rows[128].title).not.toContain('bake chops');
  });
});

describe('buildSongRows', () => {
  const hosted = (name: string): HostedPluginState => ({
    instanceId: name, pluginId: name, name, vendor: 'v', category: 'Instrument',
    role: 'instrument', status: 'loaded', bypassed: false, latencySamples: 0, latencyMs: 0, editorOpen: false,
  });
  it('binds each pattern row to its own pattern', () => {
    const rows = buildSongRows({
      patterns: [
        pattern('p1', 'Drums', 'drum', [{ id: 'n', pitch: 4, startBeat: 0, lengthBeat: 0.25, velocity: 100 }]),
        pattern('p2', 'Bass', 'melodic', [{ id: 'm', pitch: 40, startBeat: 0, lengthBeat: 1, velocity: 100 }]),
      ],
      instruments: [hosted('Serum')],
      focusPadInBank: 0,
      focusPadAbs: 0,
    });
    expect(rows).toHaveLength(3);
    expect(rows[0].patternId).toBe('p1');
    expect(rows[0].notePitch).toBe(0);
    expect(rows[0].auditionPad).toBe(0);
    expect(rows[1].patternId).toBe('p2');
    expect(rows[1].notePitch).toBe(40);
    expect(rows[1].auditionNote).toEqual({ note: 40, channelId: 'drums' });
    expect(rows[1].soundPad).toBeNull();
    const inst = rows[2];
    expect(inst.patternId).toBeNull();
    expect(inst.auditionPad).toBeNull();
    expect(inst.gridPitch).toBe(2);
    expect(inst.hostInstanceId).toBe('Serum');
    expect(inst.auditionNote).toEqual({ note: 60, channelId: 'Serum' });
    expect(inst.bypassed).toBe(false);
    expect(rows[0].hostInstanceId).toBeNull();
  });
  it('falls back to middle C for an empty melodic pattern', () => {
    const rows = buildSongRows({
      patterns: [pattern('p3', 'Lead', 'melodic')],
      instruments: [],
      focusPadInBank: 2,
      focusPadAbs: 34,
    });
    expect(rows[0].notePitch).toBe(60);
    expect(rows[0].auditionNote).toEqual({ note: 60, channelId: 'drums' });
    expect(rows[0].title).toContain('0 notes');
  });
  it('drops the audition target for bypassed instruments', () => {
    const bypassed: HostedPluginState = {
      instanceId: 'inst-b', pluginId: 'inst-b', name: 'Bypassed', vendor: 'v', category: 'Instrument',
      role: 'instrument', status: 'loaded', bypassed: true, latencySamples: 0, latencyMs: 0, editorOpen: false,
    };
    const rows = buildSongRows({ patterns: [], instruments: [bypassed], focusPadInBank: 0, focusPadAbs: 0 });
    expect(rows).toHaveLength(1);
    expect(rows[0].auditionNote).toBeNull();
    expect(rows[0].bypassed).toBe(true);
    expect(rows[0].title).toMatch(/bypassed/);
  });
});
