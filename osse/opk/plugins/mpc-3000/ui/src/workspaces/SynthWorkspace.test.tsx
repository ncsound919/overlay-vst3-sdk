// @vitest-environment jsdom
import { act, cleanup, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';

const actions = vi.hoisted(() => ({
  selectSynth: vi.fn(),
  setSynthParam: vi.fn(),
  synthPresetAction: vi.fn(),
  synthPanic: vi.fn(),
  setVst3Editor: vi.fn(),
  scanVst3: vi.fn(),
  cancelVst3Scan: vi.fn(),
  loadVst3: vi.fn(),
  setMixerChannel: vi.fn(),
  selectMixerChannel: vi.fn(),
  synthChannel: vi.fn(),
}));

vi.mock('../hooks/useEngine', () => ({ engineActions: actions, useEngine: () => {} }));

vi.mock('../components/chipstring/ChipStringOverlay', () => ({
  ChipStringOverlay: ({ onClose }: { onClose: () => void }) => (
    <div>
      chip overlay
      <button type="button" onClick={onClose}>
        close overlay
      </button>
    </div>
  ),
}));

vi.mock('../components/editor/SampleFxControls', () => ({
  SampleFxControls: ({ instanceId, onClose }: { instanceId: string; onClose: () => void }) => (
    <div>
      hosted controls {instanceId}
      <button type="button" onClick={onClose}>
        hide controls
      </button>
    </div>
  ),
}));

import type { PluginHostState, SynthInfo, SynthParamDef, SynthState } from '../types/protocol';
import { applyEvent } from '../state/store';
import { SynthWorkspace } from './SynthWorkspace';

afterEach(() => cleanup());

const chipParams = (): SynthParamDef[] => [
  { id: 'vol', name: 'Volume', min: 0, max: 1, defaultValue: 0.8, value: 0.8, group: 'Amp', text: '0.80' },
  {
    id: 'wave',
    name: 'Wave',
    min: 0,
    max: 3,
    defaultValue: 0,
    value: 1,
    isDiscrete: true,
    numSteps: 4,
    choices: ['Pulse', 'Saw', 'Triangle', 'Sine'],
    group: 'Osc',
  },
  {
    id: 'oct',
    name: 'Octave',
    min: 0,
    max: 2,
    defaultValue: 0,
    value: 0.5,
    isDiscrete: true,
    numSteps: 3,
    group: 'Osc',
  },
  { id: 'small', name: 'Fine', min: 0, max: 2, defaultValue: 0, value: 1.2345, group: 'Osc' },
];

function synths(over: Partial<SynthState> = {}): SynthState {
  const chip: SynthInfo = {
    id: 'chipstring',
    name: 'ChipString',
    type: 'builtin',
    vendor: 'BeatHouse',
    active: true,
    features: ['chiptune-osc', 'waveguide-string'],
    patchName: 'Init',
    params: chipParams(),
    presets: [
      { id: '0', name: 'Init', category: 'Base' },
      { id: 'u:1', name: 'Mine', category: 'User' },
    ],
  };
  const pluck: SynthInfo = {
    id: 'synth-pluck',
    name: 'Pluck',
    type: 'builtin',
    vendor: 'BeatHouse',
    active: false,
    features: ['string-model'],
    patchName: 'Nylon',
    params: chipParams().map((p) => ({ ...p })),
    presets: [{ id: 'p:1', name: 'Nylon', category: 'String' }],
  };
  const dexed: SynthInfo = {
    id: 'synth-dexed',
    name: 'Dexed',
    type: 'vst3',
    vendor: 'Digital Suburban',
    active: false,
    features: ['vst3-instrument'],
    patchName: 'EP',
    params: [],
  };
  return { activeSynthId: 'chipstring', synths: [chip, pluck, dexed], ...over };
}

function host(over: Partial<PluginHostState> = {}): PluginHostState {
  return {
    scanned: true,
    scanning: false,
    scanProgress: 1,
    plugins: [
      {
        id: 'vst3:dexed',
        name: 'Dexed',
        vendor: 'Digital Suburban',
        version: '0.9.6',
        category: 'FM Synth',
        path: 'C:/VST3/Dexed.vst3',
        isInstrument: true,
        source: 'Common Files',
      },
      {
        id: 'vst3:supersynth',
        name: 'SuperSynth',
        vendor: 'SuperSynth',
        version: '1.0',
        category: 'Synth',
        path: 'C:/VST3/SuperSynth.vst3',
        isInstrument: true,
      },
      {
        id: 'vst3:pro-q',
        name: 'Pro-Q 3',
        vendor: 'FabFilter',
        version: '3.24',
        category: 'EQ',
        path: 'C:/VST3/Pro-Q 3.vst3',
        isInstrument: false,
      },
    ],
    hosted: [
      {
        instanceId: 'synth-dexed-1',
        pluginId: 'vst3:dexed',
        name: 'Dexed',
        vendor: 'Digital Suburban',
        category: 'FM Synth',
        role: 'instrument',
        status: 'loaded',
        bypassed: false,
        latencySamples: 0,
        latencyMs: 0,
        editorOpen: false,
      },
      {
        instanceId: 'synth-broken',
        pluginId: 'vst3:missing',
        name: 'Ghost',
        vendor: 'Nobody',
        category: 'Synth',
        role: 'instrument',
        status: 'failed',
        bypassed: false,
        latencySamples: 0,
        latencyMs: 0,
        editorOpen: false,
        error: 'load failed',
      },
    ],
    lastScanAt: Date.UTC(2026, 0, 2, 3, 4),
    folderStats: [
      { path: 'C:/VST3', label: 'Common Files VST3', pluginCount: 3, instrumentCount: 2, effectCount: 1 },
    ],
    ...over,
  };
}

function reset(nextSynths: SynthState = synths(), nextHost: PluginHostState = host()): void {
  applyEvent({ type: 'SYNTH_STATE', synths: nextSynths });
  applyEvent({ type: 'PLUGIN_HOST_STATE', state: nextHost });
}

beforeEach(() => {
  vi.clearAllMocks();
  reset();
});

const range = (name: string) => {
  const label = screen.getByText(name).closest('label') as HTMLElement;
  return label.querySelector('input[type="range"]') as HTMLInputElement;
};

describe('SynthWorkspace rack', () => {
  it('renders the rack, cards and the active synth', () => {
    render(<SynthWorkspace />);
    expect(screen.getAllByText('Synth Rack').length).toBeGreaterThan(0);
    expect(screen.getByText('3 loaded')).toBeTruthy();
    expect(screen.getAllByText('ChipString').length).toBeGreaterThan(0);
    expect(screen.getAllByText('Dexed').length).toBeGreaterThan(0);
    expect(screen.getByText('BeatHouse · Init')).toBeTruthy();
    expect(screen.getByText('Digital Suburban · EP')).toBeTruthy();
  });

  it('selects a synth card', () => {
    render(<SynthWorkspace />);
    fireEvent.click(screen.getAllByText('Dexed')[0]);
    expect(actions.selectSynth).toHaveBeenCalledWith('synth-dexed');
  });

  it('assigns ChipString to a mixer strip when it is the active synth', () => {
    render(<SynthWorkspace />);
    expect(actions.selectSynth).toHaveBeenCalledWith('chipstring');
    expect(actions.setMixerChannel).toHaveBeenCalled();
    expect(actions.selectMixerChannel).toHaveBeenCalled();
    expect(actions.synthChannel).toHaveBeenCalled();
  });

  it('shows a placeholder when no synth exists', () => {
    reset({ activeSynthId: null, synths: [] });
    render(<SynthWorkspace />);
    expect(screen.getByText('No synth available.')).toBeTruthy();
    expect(screen.getByText('No Synth')).toBeTruthy();
  });
});

describe('SynthWorkspace built-in params', () => {
  it('renders grouped parameters with their formatted values', () => {
    render(<SynthWorkspace />);
    fireEvent.click(screen.getByText('Pluck'));
    expect(screen.getAllByText('Osc').length).toBeGreaterThan(0);
    expect(screen.getByText('Amp')).toBeTruthy();
    expect(screen.getByText('0.80')).toBeTruthy();
    expect(screen.getByText('1.234')).toBeTruthy();
    expect(screen.getByText('4')).toBeTruthy();
  });

  it('sends continuous, choice and numeric discrete parameter edits', () => {
    render(<SynthWorkspace />);
    fireEvent.click(screen.getByText('Pluck'));

    fireEvent.change(range('Volume'), { target: { value: '0.6' } });
    expect(actions.setSynthParam).toHaveBeenLastCalledWith('synth-pluck', 'vol', 0.6);

    const wave = screen.getByText('Wave').closest('label')!.querySelector('select')!;
    fireEvent.change(wave, { target: { value: '2' } });
    expect(actions.setSynthParam).toHaveBeenLastCalledWith('synth-pluck', 'wave', 2 / 3);

    fireEvent.change(range('Octave'), { target: { value: '1.5' } });
    expect(actions.setSynthParam).toHaveBeenLastCalledWith('synth-pluck', 'oct', 1.5);

    fireEvent.change(range('Fine'), { target: { value: '0.25' } });
    expect(actions.setSynthParam).toHaveBeenLastCalledWith('synth-pluck', 'small', 0.25);
  });

  it('loads a preset, saves a user preset and deletes the selected one', () => {
    const prompt = vi.spyOn(window, 'prompt').mockReturnValue('Bright Lead');
    render(<SynthWorkspace />);

    const preset = screen.getByTitle('Load preset') as HTMLSelectElement;
    fireEvent.change(preset, { target: { value: 'u:1' } });
    expect(actions.synthPresetAction).toHaveBeenCalledWith('chipstring', 'load', 'u:1');

    fireEvent.click(screen.getByRole('button', { name: /^Save$/ }));
    expect(actions.synthPresetAction).toHaveBeenCalledWith('chipstring', 'save', 'u:1', 'Bright Lead');

    fireEvent.click(screen.getByRole('button', { name: /^Del$/ }));
    expect(actions.synthPresetAction).toHaveBeenCalledWith('chipstring', 'delete', 'u:1');

    prompt.mockReturnValue(null);
    fireEvent.click(screen.getByRole('button', { name: /^Save$/ }));
    expect(actions.synthPresetAction).toHaveBeenCalledTimes(3);
  });

  it('resets, randomizes and panics the built-in synth', () => {
    render(<SynthWorkspace />);
    fireEvent.click(screen.getByRole('button', { name: /^Reset$/ }));
    expect(actions.synthPresetAction).toHaveBeenCalledWith('chipstring', 'reset');
    fireEvent.click(screen.getByRole('button', { name: /^Randomize$/ }));
    expect(actions.synthPresetAction).toHaveBeenCalledWith('chipstring', 'randomize');
    fireEvent.click(screen.getByTitle('All notes off (panic)'));
    expect(actions.synthPanic).toHaveBeenCalledTimes(1);
  });

  it('opens and closes the ChipString studio overlay', () => {
    render(<SynthWorkspace />);
    fireEvent.click(screen.getByText('Open ChipString UI'));
    expect(screen.getByText('chip overlay')).toBeTruthy();
    fireEvent.click(screen.getByText('close overlay'));
    expect(screen.queryByText('chip overlay')).toBeNull();
  });
});

describe('SynthWorkspace VST3 browser', () => {
  it('lists scan details and folder stats', () => {
    render(<SynthWorkspace />);
    fireEvent.click(screen.getByText('Scan details'));
    expect(screen.getByText('Hide scan details')).toBeTruthy();
    expect(screen.getByText('Common Files VST3')).toBeTruthy();
    expect(screen.getByText('3')).toBeTruthy();
    fireEvent.click(screen.getByText('Hide scan details'));
    expect(screen.queryByText('Common Files VST3')).toBeNull();
  });

  it('falls back to the raw synth folder count', () => {
    reset(synths(), host({ lastScanAt: null, folderStats: [], synthFolders: ['C:/A', 'D:/B'] }));
    render(<SynthWorkspace />);
    fireEvent.click(screen.getByText('Scan details'));
    expect(screen.getByText('2 folders')).toBeTruthy();
  });

  it('shows scan progress, errors and lets you cancel', () => {
    reset(synths(), host({ scanned: false, scanning: true, scanProgress: 0.42, scanError: 'Scan cancelled' }));
    render(<SynthWorkspace />);
    expect(screen.getByText('scanning folders')).toBeTruthy();
    expect(screen.getByText('42%')).toBeTruthy();
    expect(screen.getByText('scan: Scan cancelled')).toBeTruthy();
    fireEvent.click(screen.getByLabelText('Cancel VST3 scan'));
    expect(actions.cancelVst3Scan).toHaveBeenCalledTimes(1);

    act(() => {
      applyEvent({
        type: 'PLUGIN_HOST_STATE',
        state: host({ scanned: false, scanning: false, scanProgress: 0 }),
      });
    });
    fireEvent.click(screen.getByText('scan vst3 folders'));
    expect(actions.scanVst3).toHaveBeenCalledTimes(1);
  });

  it('filters the instrument list and loads an instrument', () => {
    render(<SynthWorkspace />);
    fireEvent.change(screen.getByLabelText('Filter VST3 instruments'), { target: { value: 'dex' } });
    expect(screen.getAllByText('Dexed').length).toBeGreaterThan(0);
    expect(screen.queryByText('SuperSynth')).toBeNull();

    fireEvent.change(screen.getByLabelText('Filter VST3 instruments'), { target: { value: 'zzz' } });
    expect(screen.getByText('no matching instruments')).toBeTruthy();

    fireEvent.change(screen.getByLabelText('Filter VST3 instruments'), { target: { value: '' } });
    const loaded = screen.getByText('loaded').closest('button') as HTMLButtonElement;
    expect(loaded.disabled).toBe(true);

    const supersynth = screen.getByText('SuperSynth').closest('button') as HTMLButtonElement;
    fireEvent.click(supersynth);
    expect(actions.loadVst3).toHaveBeenCalledTimes(1);
    expect(actions.loadVst3.mock.calls[0][1]).toBe('vst3:supersynth');
    expect(actions.loadVst3.mock.calls[0][2]).toBe('instrument');
    expect(actions.setMixerChannel).toHaveBeenCalled();
  });

  it('lists hosted instruments that failed to load', () => {
    render(<SynthWorkspace />);
    fireEvent.click(screen.getByText('1 hosted issue'));
    expect(screen.getByText('Ghost')).toBeTruthy();
    expect(screen.getByText('load failed')).toBeTruthy();
  });

  it('shows the empty scanned list message', () => {
    reset(synths(), host({ plugins: [] }));
    render(<SynthWorkspace />);
    expect(screen.getByText('no instrument VST3s in the scanned list')).toBeTruthy();
  });
});

describe('SynthWorkspace VST3 instrument page', () => {
  it('edits a hosted instrument through its controls', () => {
    render(<SynthWorkspace />);
    fireEvent.click(screen.getAllByText('Dexed')[0]);
    expect(screen.getByText('VST3 Instrument')).toBeTruthy();
    expect(screen.getByText('hosted controls synth-dexed')).toBeTruthy();

    fireEvent.click(screen.getByRole('button', { name: /^Open Editor$/ }));
    expect(actions.setVst3Editor).toHaveBeenCalledWith('synth-dexed', true);

    fireEvent.click(screen.getByText('hide controls'));
    expect(screen.queryByText('hosted controls synth-dexed')).toBeNull();
    fireEvent.click(screen.getByText('Show controls'));
    expect(screen.getByText('hosted controls synth-dexed')).toBeTruthy();
  });
});
