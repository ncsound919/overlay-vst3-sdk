import { describe, expect, it } from 'vitest';
import type { MixerChannelState, MixerState, Pattern, SequencerState } from '../types/protocol';
import { describeChannelRouting, getRouteTargets, patternsForMixerChannel, resolveMixerChannelId } from './routing';

function channel(id: string, name: string, source = 'Pad A01'): MixerChannelState {
  return {
    id, name, color: '#fff', source, gainDb: 0, pan: 0, mute: false, solo: false,
    insertBypass: false, eqBypass: false, sendA: 0, sendB: 0,
    peakL: 0, peakR: 0, rmsL: 0, rmsR: 0, inserts: [],
  };
}

function mixer(): MixerState {
  const channels = [
    channel('ch-1', 'Kick'),
    channel('ch-2', 'Snare'),
    channel('ch-3', 'Hat'),
    channel('ch-4', 'Perc'),
    channel('ch-5', 'Keys'),
    channel('ch-6', 'SynthLead'),
    channel('ch-7', 'Vox'),
    channel('ch-8', 'FX Ret'),
  ];
  const buses = [channel('bus-a', 'Bus A', 'Bus')];
  return { channels, buses, master: channel('master', 'Master', 'Stereo Out'), selectedChannelId: 'ch-1' };
}

function pattern(id: string, name: string, channelId: string): Pattern {
  return { id, name, color: '#fff', lengthBeats: 16, channelId, laneKind: 'drum', notes: [] };
}

function sequencer(patterns: Pattern[]): SequencerState {
  return { patterns, clips: [], trackCount: 8, selectedPatternId: null, selectedClipId: null, snapBeat: 0.25 };
}

describe('getRouteTargets', () => {
  it('lists every channel, bus and the master with kinds', () => {
    const targets = getRouteTargets(mixer());
    expect(targets).toHaveLength(8 + 1 + 1);
    expect(targets[0]).toEqual({ id: 'ch-1', label: 'Kick (ch-1)', kind: 'channel' });
    expect(targets[8]).toEqual({ id: 'bus-a', label: 'Bus A', kind: 'bus' });
    expect(targets[9]).toEqual({ id: 'master', label: 'Master', kind: 'master' });
  });
});

describe('resolveMixerChannelId', () => {
  it('resolves a direct channel id', () => {
    expect(resolveMixerChannelId('ch-3', mixer())).toBe('ch-3');
  });

  it('does not resolve bus or master ids to themselves', () => {
    const m = mixer();
    expect(resolveMixerChannelId('bus-a', m)).not.toBe('bus-a');
    expect(resolveMixerChannelId('master', m)).toBeNull();
  });

  it('looks channels up by name case-insensitively', () => {
    expect(resolveMixerChannelId('snare', mixer())).toBe('ch-2');
    expect(resolveMixerChannelId('SNARE', mixer())).toBe('ch-2');
  });

  it('resolves track-N aliases to channel index', () => {
    const m = mixer();
    expect(resolveMixerChannelId('track-1', m)).toBe('ch-1');
    expect(resolveMixerChannelId('track 3', m)).toBe('ch-3');
    expect(resolveMixerChannelId('track_8', m)).toBe('ch-8');
    expect(resolveMixerChannelId('track-99', m)).toBeNull();
  });

  it('resolves drums/pads/synth/midi aliases', () => {
    const m = mixer();
    expect(resolveMixerChannelId('drums', m)).toBe('ch-1');
    expect(resolveMixerChannelId('pads', m)).toBe('ch-1');
    expect(resolveMixerChannelId('synth', m)).toBe('ch-6');
    expect(resolveMixerChannelId('midi', m)).toBe('ch-5');
  });

  it('falls back to trackIndex and then null', () => {
    const m = mixer();
    expect(resolveMixerChannelId(undefined, m, 2)).toBe('ch-3');
    expect(resolveMixerChannelId(undefined, m)).toBeNull();
    expect(resolveMixerChannelId('nope', m)).toBeNull();
    expect(resolveMixerChannelId(undefined, m, 99)).toBeNull();
  });
});

describe('patternsForMixerChannel', () => {
  it('matches patterns by resolved alias or raw channel id', () => {
    const m = mixer();
    const seq = sequencer([
      pattern('p1', 'A', 'drums'),
      pattern('p2', 'B', 'ch-1'),
      pattern('p3', 'C', 'ch-2'),
    ]);
    const ids = patternsForMixerChannel('ch-1', seq, m).map((p) => p.id);
    expect(ids).toEqual(['p1', 'p2']);
  });
});

describe('describeChannelRouting', () => {
  it('falls back to source or Unrouted with no patterns', () => {
    const m = mixer();
    expect(describeChannelRouting(m.channels[0], sequencer([]), m)).toBe('Pad A01');
    expect(describeChannelRouting(channel('ch-x', '', ''), sequencer([]), m)).toBe('Unrouted');
  });

  it('joins one or two pattern names and truncates longer lists', () => {
    const m = mixer();
    const ch = m.channels[0];
    expect(describeChannelRouting(ch, sequencer([pattern('p1', 'A', 'ch-1')]), m)).toBe('A');
    expect(
      describeChannelRouting(ch, sequencer([pattern('p1', 'A', 'ch-1'), pattern('p2', 'B', 'ch-1')]), m),
    ).toBe('A, B');
    expect(
      describeChannelRouting(
        ch,
        sequencer([pattern('p1', 'A', 'ch-1'), pattern('p2', 'B', 'ch-1'), pattern('p3', 'C', 'ch-1')]),
        m,
      ),
    ).toBe('A, B +1');
  });
});
