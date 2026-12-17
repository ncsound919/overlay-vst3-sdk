import { describe, expect, it } from 'vitest';
import { mixerBanks, padFromSource, stripAccent } from './stripAccent';
import type { MixerChannelState, MixerState, Pattern, SequencerState } from '../types/protocol';

function channel(id: string, name: string, source: string, color = '#808080'): MixerChannelState {
  return {
    id, name, color, source, gainDb: 0, pan: 0, mute: false, solo: false,
    insertBypass: false, eqBypass: false, sendA: 0, sendB: 0,
    peakL: 0, peakR: 0, rmsL: 0, rmsR: 0, inserts: [],
  };
}

function makeMixer(
  channels: MixerChannelState[],
  buses: MixerChannelState[] = [],
  master = channel('master', 'Master', 'Stereo Out'),
): MixerState {
  return {
    channels, buses, master, selectedChannelId: channels[0]?.id ?? master.id,
  } as unknown as MixerState;
}

function makeSequencer(patterns: Pattern[] = []): SequencerState {
  return {
    patterns, clips: [], tracks: [], trackCount: 8,
    selectedPatternId: patterns[0]?.id ?? null, selectedClipId: null, snapBeat: 0.25,
  } as unknown as SequencerState;
}

function pattern(id: string, color: string, channelId: string): Pattern {
  return { id, name: id, color, channelId, lengthBeats: 16, laneKind: 'drum', notes: [] };
}

describe('padFromSource', () => {
  it('maps pad sources to absolute pad indices', () => {
    expect(padFromSource('Pad A01')).toBe(0);
    expect(padFromSource('Pad A03')).toBe(2);
    expect(padFromSource('pad b04')).toBe(19);
    expect(padFromSource('Pad H16')).toBe(127);
    expect(padFromSource('Pad A1')).toBe(0);
  });

  it('rejects non-pad sources and out-of-range slots', () => {
    expect(padFromSource('Program')).toBeNull();
    expect(padFromSource('Pattern')).toBeNull();
    expect(padFromSource('Pad A00')).toBeNull();
    expect(padFromSource('Pad A17')).toBeNull();
    expect(padFromSource(undefined)).toBeNull();
  });
});

describe('stripAccent', () => {
  it('gives pad channels their bank colour, like Perform', () => {
    const ch = channel('ch-3', 'Hat', 'Pad A03');
    const accent = stripAccent(ch, makeSequencer(), makeMixer([ch]));
    expect(accent.kind).toBe('pad');
    expect(accent.color).toContain('bank-a');
    expect(accent.tag).toBe('A03');
  });

  it('follows the bank for pads beyond A', () => {
    const ch = channel('ch-9', 'Chop', 'Pad B02');
    const accent = stripAccent(ch, makeSequencer(), makeMixer([ch]));
    expect(accent.color).toContain('bank-b');
    expect(accent.tag).toBe('B02');
  });

  it('wears the routed pattern colour for program channels', () => {
    const ch = channel('ch-5', 'Sample', 'Program', '#111111');
    const mixer = makeMixer([ch]);
    const accent = stripAccent(ch, makeSequencer([pattern('pat-1', '#e8a33d', 'ch-5')]), mixer);
    expect(accent.kind).toBe('program');
    expect(accent.color).toBe('#e8a33d');
    expect(accent.tag).toBe('PRG');
  });

  it('keeps console colours for buses and master', () => {
    const bus = channel('bus-a', 'Bus A', 'Bus', '#222222');
    const master = channel('master', 'Master', 'Stereo Out', '#333333');
    const mixer = makeMixer([channel('ch-1', 'Kick', 'Pad A01')], [bus], master);
    const seq = makeSequencer();
    expect(stripAccent(bus, seq, mixer).tag).toBe('BUS');
    expect(stripAccent(master, seq, mixer).tag).toBe('MST');
    expect(stripAccent(master, seq, mixer).color).toBe('#333333');
  });

  it('falls back to the channel colour when nothing is routed', () => {
    const ch = channel('ch-7', 'Vox', 'Bus In', '#444444');
    const accent = stripAccent(ch, makeSequencer(), makeMixer([ch]));
    expect(accent.kind).toBe('plain');
    expect(accent.color).toBe('#444444');
  });
});

describe('mixerBanks', () => {
  it('always offers the 48-channel console in banks of 8', () => {
    const banks = mixerBanks(8);
    expect(banks.map((b) => b.label)).toEqual(['1–8', '9–16', '17–24', '25–32', '33–40', '41–48']);
    expect(banks[0].allocated).toBe(true);
    expect(banks[1].allocated).toBe(false);
  });

  it('marks banks that the engine actually fills', () => {
    const banks = mixerBanks(17);
    expect(banks[1].allocated).toBe(true);
    expect(banks[2].allocated).toBe(true);
    expect(banks[3].allocated).toBe(false);
  });

  it('grows past 48 when more channels exist', () => {
    const banks = mixerBanks(50);
    expect(banks).toHaveLength(7);
    expect(banks[6].label).toBe('49–56');
  });
});
