import { beforeEach, describe, expect, it, vi } from 'vitest';
import type { MixerChannelState } from '../types/protocol';

vi.mock('../state/store', () => ({ getState: vi.fn() }));
vi.mock('../hooks/useEngine', () => ({
  engineActions: { setMixerChannel: vi.fn(), selectMixerChannel: vi.fn(), synthChannel: vi.fn() },
}));

import { getState } from '../state/store';
import { engineActions } from '../hooks/useEngine';
import { assignSoundToMixer, labelProgramChannel } from './mixerAssign';

const mockedGetState = vi.mocked(getState);
const mockedSet = vi.mocked(engineActions.setMixerChannel);
const mockedSelect = vi.mocked(engineActions.selectMixerChannel);
const mockedSynthCh = vi.mocked(engineActions.synthChannel);

function channel(id: string, name: string, source: string): MixerChannelState {
  return {
    id, name, color: '#fff', source, gainDb: 0, pan: 0, mute: false, solo: false,
    insertBypass: false, eqBypass: false, sendA: 0, sendB: 0,
    peakL: 0, peakR: 0, rmsL: 0, rmsR: 0, inserts: [],
  };
}

function eightChannels(): MixerChannelState[] {
  return [
    channel('ch-1', 'Kick', 'Pad A01'),
    channel('ch-2', 'Ch 2', 'Program'),
    channel('ch-3', 'Ch 3', 'Program'),
    channel('ch-4', 'Ch 4', 'Program'),
    channel('ch-5', 'Ch 5', 'Program'),
    channel('ch-6', 'Ch 6', 'Program'),
    channel('ch-7', 'Ch 7', 'Program'),
    channel('ch-8', 'Ch 8', 'Program'),
  ];
}

beforeEach(() => {
  vi.clearAllMocks();
});

describe('assignSoundToMixer', () => {
  it('returns 0 and touches nothing when the console is empty', () => {
    mockedGetState.mockReturnValue({ mixer: { channels: [] } } as never);
    expect(assignSoundToMixer('Lead', 'builtin')).toBe(0);
    expect(mockedSet).not.toHaveBeenCalled();
    expect(mockedSelect).not.toHaveBeenCalled();
    expect(mockedSynthCh).not.toHaveBeenCalled();
  });

  it('reuses the strip that already owns the same sound', () => {
    const channels = eightChannels();
    channels[2] = channel('ch-3', 'Lead', 'Built-in · ChipString');
    mockedGetState.mockReturnValue({ mixer: { channels } } as never);
    expect(assignSoundToMixer('Lead', 'builtin')).toBe(2);
    expect(mockedSet).toHaveBeenCalledWith('ch-3', { name: 'Lead', source: 'Built-in · ChipString' });
    expect(mockedSelect).toHaveBeenCalledWith('ch-3');
    expect(mockedSynthCh).toHaveBeenCalledWith(2);
  });

  it('reuses another strip with the same source before claiming a free one', () => {
    const channels = eightChannels();
    channels[4] = channel('ch-5', 'Old', 'VST3 · Acme');
    mockedGetState.mockReturnValue({ mixer: { channels } } as never);
    expect(assignSoundToMixer('New', 'vst3', 'Acme')).toBe(4);
    expect(mockedSet).toHaveBeenCalledWith('ch-5', { name: 'New', source: 'VST3 · Acme' });
  });

  it('claims the first free strip after channel 1 and truncates long names', () => {
    mockedGetState.mockReturnValue({ mixer: { channels: eightChannels() } } as never);
    expect(assignSoundToMixer('AVeryLongSoundName123', 'vst3', 'Acme')).toBe(1);
    expect(mockedSet).toHaveBeenCalledWith('ch-2', { name: 'AVeryLongSound', source: 'VST3 · Acme' });
  });

  it('shares the first synth strip when the console is full', () => {
    const channels = eightChannels().map((c, i) => (i === 0 ? c : channel(c.id, `Taken${i}`, 'Pad A01')));
    mockedGetState.mockReturnValue({ mixer: { channels } } as never);
    expect(assignSoundToMixer('Lead', 'builtin')).toBe(1);
    expect(mockedSet).toHaveBeenCalledWith('ch-2', { name: 'Lead', source: 'Built-in · ChipString' });
  });
});

describe('labelProgramChannel', () => {
  it('ignores empty names and a missing channel 1', () => {
    mockedGetState.mockReturnValue({ mixer: { channels: [] } } as never);
    labelProgramChannel(undefined);
    labelProgramChannel('');
    labelProgramChannel('break.wav');
    expect(mockedSet).not.toHaveBeenCalled();
  });

  it('labels a default channel 1 and strips the extension', () => {
    mockedGetState.mockReturnValue({ mixer: { channels: [channel('ch-1', 'Ch 1', 'Program')] } } as never);
    labelProgramChannel('label-me.wav');
    expect(mockedSet).toHaveBeenCalledWith('ch-1', { name: 'label-me', source: 'Sample · Program' });
  });

  it('leaves user renames alone', () => {
    mockedGetState.mockReturnValue({ mixer: { channels: [channel('ch-1', 'My Kit', 'Pad A01')] } } as never);
    labelProgramChannel('other-rename-guard.wav');
    expect(mockedSet).not.toHaveBeenCalled();
  });
});
