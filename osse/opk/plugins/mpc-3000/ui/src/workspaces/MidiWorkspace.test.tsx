// @vitest-environment jsdom
import { act, cleanup, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';

vi.mock('../hooks/useEngine', () => ({
  engineActions: {
    importMpc: vi.fn(),
    importMidiProfile: vi.fn(),
    exportMidiProfile: vi.fn(),
    exportMpcProgram: vi.fn(),
    exportMpcSequence: vi.fn(),
    exportMidi: vi.fn(),
    exportMpcPgm: vi.fn(),
    exportMpcAps: vi.fn(),
    learnMidi: vi.fn(),
    retargetMidiMapping: vi.fn(),
    cancelMidiLearn: vi.fn(),
    deleteMidiMapping: vi.fn(),
    clearMidiMappings: vi.fn(),
    refreshMidiTemplates: vi.fn(),
    clearMidiTemplate: vi.fn(),
    setMidiTemplateEntry: vi.fn(),
    deleteMidiTemplateEntry: vi.fn(),
    autoMapMidi: vi.fn(),
    revertAutoMapMidi: vi.fn(),
    requestVst3Params: vi.fn(),
  },
  useEngine: () => {},
}));

import { engineActions } from '../hooks/useEngine';
import { setSectionVisible } from '../lib/preferences';
import { applyEvent, selectMixerChannel, selectPad } from '../state/store';
import type { HostedPluginState, MidiMapping, MidiState } from '../types/protocol';
import { MidiWorkspace } from './MidiWorkspace';

const actions = vi.mocked(engineActions);

function mapping(over: Partial<MidiMapping> = {}): MidiMapping {
  return {
    id: 'cc.1.74',
    message: 'cc',
    channel: 1,
    number: 74,
    targetKind: 'param',
    targetId: 'fx.delay.mix',
    targetIndex: -1,
    min: 0,
    max: 1,
    relative: false,
    global: false,
    enabled: true,
    label: 'Delay Mix',
    origin: 'manual',
    ...over,
  };
}

function setMidi(over: Partial<MidiState>) {
  applyEvent({
    type: 'MIDI_MAPPING_STATE',
    state: { learning: false, project: [], global: [], ...over },
  });
}

const hostedEffect: HostedPluginState = {
  instanceId: 'fx-1',
  pluginId: 'vst3:fabfilter:pro-q-3',
  name: 'Pro-Q 3',
  vendor: 'FabFilter',
  category: 'EQ',
  role: 'effect',
  status: 'loaded',
  mixerChannel: 1,
  insertSlot: 0,
  bypassed: false,
  latencySamples: 0,
  latencyMs: 0,
  editorOpen: false,
};

beforeEach(() => {
  vi.clearAllMocks();
  setMidi({});
  applyEvent({
    type: 'PLUGIN_HOST_STATE',
    state: { scanned: true, scanning: false, scanProgress: 1, plugins: [], hosted: [] },
  });
  selectPad(0);
  selectMixerChannel('ch-1');
});

afterEach(() => {
  cleanup();
  setSectionVisible('midi.autoMap', false);
  setSectionVisible('midi.notes', false);
});

describe('MidiWorkspace', () => {
  it('renders MIDI Learn and Mappings panels', () => {
    const { container } = render(<MidiWorkspace />);
    expect(container.firstChild).toBeTruthy();
    expect(screen.getAllByText('MIDI Learn').length).toBeGreaterThan(0);
    expect(screen.getAllByText('Mappings').length).toBeGreaterThan(0);
    expect(screen.getByText('no mappings yet')).toBeTruthy();
  });

  it('renders Targets panel with search', () => {
    render(<MidiWorkspace />);
    expect(screen.getAllByText('Targets').length).toBeGreaterThan(0);
    expect(
      screen.getAllByPlaceholderText('search pads, mixer, FX, synth, transport…').length,
    ).toBeGreaterThan(0);
  });

  it('sends every import / export action', () => {
    render(<MidiWorkspace />);
    const buttons: [string, () => void][] = [
      ['Import MPC project', actions.importMpc],
      ['Import .mcn map', actions.importMidiProfile],
      ['Export .mcn map', actions.exportMidiProfile],
      ['Export .xpm', actions.exportMpcProgram],
      ['Export .sxq', actions.exportMpcSequence],
      ['Export .mid', actions.exportMidi],
      ['Export .pgm', actions.exportMpcPgm],
      ['Export .aps', actions.exportMpcAps],
    ];
    for (const [name, fn] of buttons) {
      fireEvent.click(screen.getByRole('button', { name }));
      expect(fn).toHaveBeenCalledTimes(1);
    }
  });

  it('learns a target, optionally into the global profile', () => {
    render(<MidiWorkspace />);
    fireEvent.change(screen.getByPlaceholderText('search pads, mixer, FX, synth, transport…'), {
      target: { value: 'transport:play' },
    });
    expect(screen.getByText('Play')).toBeTruthy();
    expect(screen.getByText('transport')).toBeTruthy();

    fireEvent.click(screen.getByRole('button', { name: 'Learn' }));
    expect(actions.learnMidi).toHaveBeenLastCalledWith({
      kind: 'transport',
      id: 'transport:play',
      global: false,
    });

    fireEvent.click(screen.getByRole('checkbox', { name: 'learn into global profile' }));
    fireEvent.click(screen.getByRole('button', { name: 'Learn' }));
    expect(actions.learnMidi).toHaveBeenLastCalledWith({
      kind: 'transport',
      id: 'transport:play',
      global: true,
    });
  });

  it('filters targets, reports no matches and lists the selected pad', () => {
    selectPad(5);
    render(<MidiWorkspace />);
    const search = screen.getByPlaceholderText('search pads, mixer, FX, synth, transport…');

    fireEvent.change(search, { target: { value: 'A06 trigger' } });
    expect(screen.getByText('A06 trigger')).toBeTruthy();
    fireEvent.click(screen.getByRole('button', { name: 'Learn' }));
    expect(actions.learnMidi).toHaveBeenLastCalledWith({
      kind: 'pad',
      id: 'pad.5',
      index: 5,
      global: false,
    });

    fireEvent.change(search, { target: { value: 'zzz-nothing' } });
    expect(screen.getByText(/no targets match/)).toBeTruthy();

    fireEvent.change(search, { target: { value: '' } });
    expect(screen.queryByText(/no targets match/)).toBeNull();
  });

  it('shows the learning banner and cancels the learn', () => {
    setMidi({
      learning: true,
      learnTarget: { kind: 'pad', id: 'pad.2', index: 2, global: false },
    });
    render(<MidiWorkspace />);
    expect(screen.getByText(/waiting for MIDI/)).toBeTruthy();
    expect(screen.getByText('pad.2')).toBeTruthy();
    fireEvent.click(screen.getByRole('button', { name: 'cancel' }));
    expect(actions.cancelMidiLearn).toHaveBeenCalledTimes(1);
  });

  it('retargets a mapping by picking an Assign target', () => {
    setMidi({ project: [mapping()] });
    render(<MidiWorkspace />);
    expect(screen.getByText('Delay Mix')).toBeTruthy();

    fireEvent.click(screen.getByLabelText('Retarget mapping'));
    expect(screen.getByText(/retargeting mapping/)).toBeTruthy();
    expect(screen.getByText('cc.1.74')).toBeTruthy();

    fireEvent.change(screen.getByPlaceholderText('search pads, mixer, FX, synth, transport…'), {
      target: { value: 'transport:stop' },
    });
    fireEvent.click(screen.getByRole('button', { name: 'Assign' }));
    expect(actions.retargetMidiMapping).toHaveBeenCalledWith('cc.1.74', {
      kind: 'transport',
      id: 'transport:stop',
    });
    expect(screen.queryByText(/retargeting mapping/)).toBeNull();
  });

  it('cancels a retarget without calling the engine', () => {
    setMidi({ project: [mapping()] });
    render(<MidiWorkspace />);
    fireEvent.click(screen.getByLabelText('Retarget mapping'));
    fireEvent.click(screen.getByRole('button', { name: 'cancel' }));
    expect(screen.queryByText(/retargeting mapping/)).toBeNull();
    expect(actions.retargetMidiMapping).not.toHaveBeenCalled();
  });

  it('labels mapping messages, channels, origins and collisions', () => {
    setMidi({
      global: [
        mapping({ id: 'note.1.36', message: 'note', number: 36, channel: 0, targetKind: 'pad' }),
        mapping({ id: 'cc.1.74', message: 'cc', number: 74, channel: 1, origin: 'auto' }),
      ],
      project: [
        mapping({ id: 'pressure.0.0', message: 'pressure', number: 0, channel: 0 }),
        mapping({ id: 'bend.1.0', message: 'pitchbend', number: 0, channel: 1 }),
        // Same CC/channel/number as the global CC row -> collision.
        mapping({ id: 'cc.1.74.b', message: 'cc', number: 74, channel: 1, targetId: 'other' }),
      ],
    });
    render(<MidiWorkspace />);

    expect(screen.getByText('NOTE 36')).toBeTruthy();
    expect(screen.getByText('AFTERTOUCH')).toBeTruthy();
    expect(screen.getByText('PITCH BEND')).toBeTruthy();
    expect(screen.getAllByText('CC 74')).toHaveLength(2);
    expect(screen.getAllByText('OMNI').length).toBeGreaterThan(0);
    expect(screen.getAllByText('CH 1').length).toBeGreaterThan(0);
    expect(screen.getAllByText('global')).toHaveLength(2);
    expect(screen.getAllByText('project')).toHaveLength(3);
    expect(screen.getAllByText('AUTO')).toHaveLength(1);
    expect(screen.getAllByText('COLLISION')).toHaveLength(2);

    fireEvent.click(screen.getAllByLabelText('Delete mapping')[0]);
    expect(actions.deleteMidiMapping).toHaveBeenCalledWith('note.1.36');

    fireEvent.click(screen.getByRole('button', { name: 'clear project' }));
    expect(actions.clearMidiMappings).toHaveBeenLastCalledWith(false);
    fireEvent.click(screen.getByRole('button', { name: 'clear global' }));
    expect(actions.clearMidiMappings).toHaveBeenLastCalledWith(true);
  });

  it('auto-maps, reverts and reports the result', () => {
    setSectionVisible('midi.autoMap', true);
    applyEvent({
      type: 'PLUGIN_HOST_STATE',
      state: { scanned: true, scanning: false, scanProgress: 1, plugins: [], hosted: [hostedEffect] },
    });
    render(<MidiWorkspace />);

    const autoMap = screen.getByRole('button', { name: 'Auto-map CCs' });
    const revert = screen.getByRole('button', { name: 'Revert auto' });
    expect((autoMap as HTMLButtonElement).disabled).toBe(true);
    expect((revert as HTMLButtonElement).disabled).toBe(true);

    const select = screen.getByTitle('VST3 instance to auto-map');
    fireEvent.change(select, { target: { value: 'fx-1' } });
    expect((screen.getByRole('button', { name: 'Auto-map CCs' }) as HTMLButtonElement).disabled).toBe(
      false,
    );

    fireEvent.click(screen.getByRole('checkbox', { name: /replace collisions/ }));
    fireEvent.click(autoMap);
    expect(actions.autoMapMidi).toHaveBeenCalledWith('fx-1', false, true);
    fireEvent.click(revert);
    expect(actions.revertAutoMapMidi).toHaveBeenCalledWith('fx-1', false);

    act(() => {
      applyEvent({
        type: 'MIDI_AUTO_MAP_RESULT',
        target: 'fx-1',
        added: 5,
        template: 3,
        conflicts: 2,
        replaced: true,
      });
    });
    expect(screen.getAllByText(/auto-map: 5 added, 3 template/).length).toBeGreaterThan(0);
    expect(screen.getAllByText(/2 collisions replaced/).length).toBeGreaterThan(0);

    act(() => {
      applyEvent({
        type: 'MIDI_AUTO_MAP_RESULT',
        target: 'fx-1',
        added: 1,
        template: 0,
        conflicts: 1,
        replaced: false,
      });
    });
    expect(screen.getAllByText(/1 collisions skipped/).length).toBeGreaterThan(0);

    act(() => {
      applyEvent({ type: 'MIDI_AUTO_MAP_REVERTED', target: 'fx-1', removed: 2 });
    });
    expect(screen.getByText(/reverted auto-map for fx-1: 2 mappings removed/)).toBeTruthy();
  });

  it('edits and clears per-plugin templates', () => {
    setMidi({
      templateStore: { path: 'E:/MPC/vst3-params.json', saveOk: true },
      templates: [
        {
          pluginId: 'vst3:dexed',
          name: 'Dexed',
          entries: [
            { paramId: 'cutoff', cc: 74, channel: 1, relative: false },
            { paramId: 'reso', cc: 71, channel: 2, relative: true, auto: true },
          ],
        },
      ],
    });
    render(<MidiWorkspace />);

    expect(screen.getByText('Dexed')).toBeTruthy();
    expect(screen.getByText('cutoff')).toBeTruthy();
    expect(screen.getByText('AUTO')).toBeTruthy();
    expect(screen.getAllByText('ABS')).toHaveLength(1);
    expect(screen.getAllByText('REL')).toHaveLength(1);
    expect(screen.getByText(/E:\/MPC\/vst3-params\.json/)).toBeTruthy();
    expect(screen.getByText(/· saved/)).toBeTruthy();

    fireEvent.click(screen.getByRole('button', { name: 'refresh' }));
    expect(actions.refreshMidiTemplates).toHaveBeenCalledTimes(1);
    fireEvent.click(screen.getByRole('button', { name: 'clear all' }));
    expect(actions.clearMidiTemplate).toHaveBeenCalledWith();

    // CC / CH spinboxes: entry 1 (cutoff) then entry 2 (reso).
    const spin = screen.getAllByRole('spinbutton');
    fireEvent.blur(spin[0], { target: { value: '200' } });
    expect(actions.setMidiTemplateEntry).toHaveBeenLastCalledWith(
      'vst3:dexed',
      'cutoff',
      127,
      1,
      false,
    );
    fireEvent.blur(spin[3], { target: { value: '9' } });
    expect(actions.setMidiTemplateEntry).toHaveBeenLastCalledWith('vst3:dexed', 'reso', 71, 9, true);
    fireEvent.keyDown(spin[2], { key: 'Enter' });

    fireEvent.click(screen.getByRole('button', { name: 'REL' }));
    expect(actions.setMidiTemplateEntry).toHaveBeenLastCalledWith(
      'vst3:dexed',
      'reso',
      71,
      2,
      false,
    );

    fireEvent.click(screen.getAllByRole('button', { name: '×' })[0]);
    expect(actions.deleteMidiTemplateEntry).toHaveBeenCalledWith('vst3:dexed', 'cutoff');

    fireEvent.click(screen.getAllByRole('button', { name: 'clear' })[0]);
    expect(actions.clearMidiTemplate).toHaveBeenLastCalledWith('vst3:dexed');
  });

  it('reports empty templates and a failed template save', () => {
    render(<MidiWorkspace />);
    expect(screen.getByText('no stored templates')).toBeTruthy();
    expect(screen.getByText(/· saved/)).toBeTruthy();
    cleanup();

    setMidi({ templateStore: { path: 'E:/MPC/templates.json', saveOk: false } });
    render(<MidiWorkspace />);
    expect(screen.getByText(/· save failed/)).toBeTruthy();
  });

  it('requests params for hosted effects and lists what they expose', () => {
    applyEvent({
      type: 'PLUGIN_HOST_STATE',
      state: { scanned: true, scanning: false, scanProgress: 1, plugins: [], hosted: [hostedEffect] },
    });
    render(<MidiWorkspace />);
    expect(actions.requestVst3Params).toHaveBeenCalledWith('fx-1');

    act(() => {
      applyEvent({
        type: 'VST3_PARAMS',
        instanceId: 'fx-1',
        params: [
          { id: 'p1', name: 'Cutoff', category: 'Filter', rank: 1 },
          { id: 'p2', name: 'Mix', rank: 2 },
        ],
      });
    });

    fireEvent.change(screen.getByPlaceholderText('search pads, mixer, FX, synth, transport…'), {
      target: { value: 'pro-q' },
    });
    expect(screen.getByText('Pro-Q 3 · Cutoff [Filter]')).toBeTruthy();
    expect(screen.getByText('Pro-Q 3 · Mix')).toBeTruthy();

    // Ranked descending: Mix (rank 2) is the first row.
    fireEvent.click(screen.getAllByRole('button', { name: 'Learn' })[0]);
    expect(actions.learnMidi).toHaveBeenLastCalledWith({
      kind: 'vst3',
      id: 'vst3:fx-1:p2',
      min: 0,
      max: 1,
      global: false,
    });
  });

  it('lists synth params as learnable targets', () => {
    applyEvent({
      type: 'SYNTH_STATE',
      synths: {
        activeSynthId: 'synth-modi',
        synths: [
          {
            id: 'synth-modi',
            name: 'Modi',
            type: 'vst3',
            active: true,
            features: ['params'],
            params: [
              { id: 'cutoff', name: 'Cutoff', min: 0, max: 1, defaultValue: 0.5, value: 0.5 },
            ],
          },
        ],
      },
    });
    render(<MidiWorkspace />);
    fireEvent.change(screen.getByPlaceholderText('search pads, mixer, FX, synth, transport…'), {
      target: { value: 'Modi' },
    });
    expect(screen.getByText('Modi · Cutoff')).toBeTruthy();
    fireEvent.click(screen.getByRole('button', { name: 'Learn' }));
    expect(actions.learnMidi).toHaveBeenLastCalledWith({
      kind: 'vst3',
      id: 'vst3:synth-modi:cutoff',
      min: 0,
      max: 1,
      global: false,
    });
  });

  it('honours the section visibility preferences', () => {
    setSectionVisible('midi.targets', false);
    setSectionVisible('midi.notes', false);
    render(<MidiWorkspace />);
    expect(screen.queryByText('Targets')).toBeNull();
    expect(screen.queryByText('Quick notes')).toBeNull();
    cleanup();

    setSectionVisible('midi.targets', true);
    setSectionVisible('midi.notes', true);
    render(<MidiWorkspace />);
    // The notes panel is collapsed by default; open it to read the copy.
    fireEvent.click(screen.getByText('Quick notes'));
    expect(screen.getByText(/Pad mappings trigger the pad directly/)).toBeTruthy();
  });
});
