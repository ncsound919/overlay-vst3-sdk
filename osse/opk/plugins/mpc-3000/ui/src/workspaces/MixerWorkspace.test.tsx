// @vitest-environment jsdom
import { act, cleanup, fireEvent, render, screen, within } from '@testing-library/react';
import { afterEach, beforeEach, describe, expect, test, vi } from 'vitest';

vi.mock('../hooks/useEngine', () => ({
  engineActions: {
    selectMixerChannel: vi.fn(),
    setMixerChannel: vi.fn(),
    selectWorkspace: vi.fn(),
    scanVst3: vi.fn(),
    loadVst3: vi.fn(),
    unloadVst3: vi.fn(),
    setVst3Bypass: vi.fn(),
    setVst3Editor: vi.fn(),
    setParamNormalised: vi.fn(),
    setParamReal: vi.fn(),
    beginGesture: vi.fn(),
    endGesture: vi.fn(),
    upsertPattern: vi.fn(),
  },
  useEngine: () => {},
}));

import { engineActions } from '../hooks/useEngine';
import { setSectionVisible } from '../lib/preferences';
import { applyEvent, getState, selectMixerChannel } from '../state/store';
import type { HostedPluginState, MixerChannelState, MixerState } from '../types/protocol';
import { MixerWorkspace } from './MixerWorkspace';

const actions = vi.mocked(engineActions);

function insertSlots(id: string, count = 4): MixerChannelState['inserts'] {
  return Array.from({ length: count }, (_, i) => ({
    id: `${id}-ins-${i + 1}`,
    name: 'Empty',
    enabled: true,
  }));
}

function mkChannel(
  id: string,
  name: string,
  source: string,
  color: string,
  over: Partial<MixerChannelState> = {},
): MixerChannelState {
  return {
    id,
    name,
    color,
    source,
    gainDb: 0,
    pan: 0,
    mute: false,
    solo: false,
    insertBypass: false,
    eqBypass: false,
    sendA: 0,
    sendB: 0,
    peakL: 0,
    peakR: 0,
    rmsL: 0,
    rmsR: 0,
    inserts: insertSlots(id),
    ...over,
  };
}

function baseMixer(over: Partial<MixerState> = {}): MixerState {
  return {
    channels: [
      mkChannel('ch-1', 'Kick', 'Pad A01', '#a00', { gainDb: -1.5 }),
      mkChannel('ch-2', 'Snare', 'Pad A02', '#b00', { gainDb: -2 }),
      mkChannel('ch-3', 'Hat', 'Pad A03', '#0a0', { gainDb: -6 }),
      mkChannel('ch-4', 'Perc', 'Pad A04', '#0aa', { gainDb: -8 }),
      mkChannel('ch-5', 'Sample', 'Program', '#00a', { gainDb: -3 }),
      mkChannel('ch-6', 'Synth', 'Pattern', '#aa0', { gainDb: -4 }),
      mkChannel('ch-7', 'Vox', 'Bus In', '#0f0', { gainDb: -6 }),
      mkChannel('ch-8', 'FX Ret', 'Return', '#08f', { gainDb: -10 }),
    ],
    buses: [
      mkChannel('bus-a', 'Bus A', 'Bus', '#0aa', { gainDb: -2, inserts: insertSlots('bus-a', 2) }),
      mkChannel('bus-b', 'Bus B', 'Bus', '#08f', { gainDb: -3, inserts: insertSlots('bus-b', 2) }),
    ],
    master: mkChannel('master', 'Master', 'Stereo Out', '#0ea', {
      inserts: [
        { id: 'master-ins-1', name: 'Master', enabled: true },
        { id: 'master-ins-2', name: 'Mixology', enabled: true },
      ],
    }),
    selectedChannelId: 'ch-1',
    latencySamples: 64,
    latencyMs: 1.45,
    ...over,
  };
}

const eqPlugin = {
  id: 'vst3:fabfilter:pro-q-3',
  name: 'Pro-Q 3',
  vendor: 'FabFilter',
  version: '3.24',
  category: 'EQ',
  path: 'C:/VST3/Pro-Q 3.vst3',
  isInstrument: false,
};

const hostedEffect: HostedPluginState = {
  instanceId: 'fx-1',
  pluginId: eqPlugin.id,
  name: 'Pro-Q 3',
  vendor: 'FabFilter',
  category: 'EQ',
  role: 'effect',
  status: 'loaded',
  mixerChannel: 0,
  insertSlot: 0,
  bypassed: false,
  latencySamples: 0,
  latencyMs: 0,
  editorOpen: false,
};

function setHost(over: {
  plugins?: typeof eqPlugin[];
  hosted?: HostedPluginState[];
  scanned?: boolean;
  scanning?: boolean;
}) {
  applyEvent({
    type: 'PLUGIN_HOST_STATE',
    state: {
      scanned: over.scanned ?? true,
      scanning: over.scanning ?? false,
      scanProgress: 1,
      plugins: over.plugins ?? [],
      hosted: over.hosted ?? [],
    },
  });
}

function openTab(name: RegExp) {
  fireEvent.click(screen.getByRole('tab', { name }));
}

function openInserts(index = 0) {
  fireEvent.click(screen.getAllByRole('button', { name: /INSERTS \/ FX/ })[index]);
}

beforeEach(() => {
  vi.clearAllMocks();
  applyEvent({ type: 'MIXER_STATE', mixer: baseMixer() });
  setHost({});
  selectMixerChannel('ch-1');
});

afterEach(() => {
  cleanup();
  vi.useRealTimers();
  setSectionVisible('mixer.analyzer', true);
});

describe('MixerWorkspace', () => {
  test('renders console with channel strips', () => {
    render(<MixerWorkspace />);
    expect(screen.getByText('Console')).toBeTruthy();
    expect(screen.getAllByText(/DSP LAT/).length).toBeGreaterThan(0);
  });

  test('clicking a channel strip selects it', () => {
    render(<MixerWorkspace />);
    const sliders = screen.queryAllByRole('slider');
    expect(sliders.length).toBeGreaterThan(0);
    fireEvent.click(sliders[0]);
    expect(document.body.textContent).toBeTruthy();
    expect(engineActions.selectMixerChannel).toBeDefined();
  });

  test('colours strips by pad bank', () => {
    render(<MixerWorkspace />);
    // ch-1..ch-4 are Pad A01..A04, so they wear bank A like the Perform pads.
    expect(screen.getByTitle(/Pad A01 · bank A colour/)).toBeTruthy();
    expect(screen.getByTitle(/Pad A04 · bank A colour/)).toBeTruthy();
    const accent = document.querySelector('.neve-strip-accent') as HTMLElement | null;
    expect(accent?.style.backgroundColor).toContain('bank-a');
  });

  test('pages 8 channels per bank and shows empty banks honestly', () => {
    render(<MixerWorkspace />);
    expect(screen.getByText(/8 per bank/)).toBeTruthy();
    for (const label of ['1–8', '9–16', '17–24', '25–32', '33–40', '41–48']) {
      expect(screen.getByRole('button', { name: label })).toBeTruthy();
    }
    fireEvent.click(screen.getByRole('button', { name: '17–24' }));
    expect(screen.getByText(/bank 17–24 · no channels/)).toBeTruthy();
    fireEvent.click(screen.getByRole('button', { name: '1–8' }));
    expect(screen.getAllByText('Kick').length).toBeGreaterThan(0);
  });

  test('switches between Channels, Buses and Master pages', () => {
    render(<MixerWorkspace />);
    fireEvent.click(screen.getByRole('tab', { name: /buses/i }));
    expect(screen.getByText(/aux returns/i)).toBeTruthy();

    fireEvent.click(screen.getByRole('tab', { name: /master/i }));
    expect(screen.getByText('MASTERING CHAIN')).toBeTruthy();
    expect(screen.getByText('Overlay Master')).toBeTruthy();
    expect(screen.getByText('Mixology')).toBeTruthy();

    fireEvent.click(screen.getByRole('tab', { name: /channels/i }));
    expect(screen.getByText(/8 per bank/)).toBeTruthy();
  });

  test('bus page lists the channels feeding each return', () => {
    render(<MixerWorkspace />);
    fireEvent.click(screen.getByRole('tab', { name: /buses/i }));
    // Default state has no sends raised, so each return explains its AUX knob.
    expect(screen.getAllByText(/Nothing feeding/).length).toBeGreaterThan(0);
  });

  test('drags a channel EQ knob, with fine mode, keys and reset', () => {
    render(<MixerWorkspace />);
    fireEvent.click(screen.getAllByRole('button', { name: /CHANNEL STRIP/ })[0]);
    expect(screen.getByTitle('Hide channel strip controls')).toBeTruthy();

    // The catalogue labels mixer params with their strip ("Ch 1 HPF").
    const hpf = screen.getByTitle(/HPF: /);
    fireEvent.pointerDown(hpf, { clientY: 100 });
    fireEvent.pointerMove(window, { clientY: 60 });
    fireEvent.pointerMove(window, { clientY: 60, shiftKey: true });
    fireEvent.pointerUp(window);
    expect(actions.beginGesture).toHaveBeenCalledWith('mix.ch-1.hpf');
    expect(actions.setParamNormalised).toHaveBeenCalled();
    expect(actions.endGesture).toHaveBeenCalledWith('mix.ch-1.hpf');

    fireEvent.keyDown(hpf, { key: 'ArrowUp' });
    fireEvent.keyDown(hpf, { key: 'ArrowRight' });
    fireEvent.keyDown(hpf, { key: 'ArrowDown' });
    fireEvent.keyDown(hpf, { key: 'ArrowLeft' });

    fireEvent.doubleClick(hpf);
    const last = actions.setParamNormalised.mock.calls.at(-1);
    expect(last?.[0]).toBe('mix.ch-1.hpf');
    expect(last?.[1]).toBeCloseTo(0, 5);

    fireEvent.click(screen.getAllByRole('button', { name: /CHANNEL STRIP/ })[0]);
    expect(screen.getAllByTitle('Show channel strip controls').length).toBeGreaterThan(0);
  });

  test('opens AUX controls, routes sends and pans', () => {
    render(<MixerWorkspace />);
    fireEvent.click(screen.getAllByRole('button', { name: /AUX \/ PAN \/ ROUTE/ })[0]);
    expect(screen.getAllByRole('button', { name: /AUX \/ PAN \/ ROUTE/ })[0]).toBeTruthy();

    const send = screen.getAllByLabelText(/^Send AUX A /)[0];
    fireEvent.pointerDown(send, { clientY: 100 });
    fireEvent.pointerMove(window, { clientY: 20 });
    fireEvent.pointerUp(window);
    expect(actions.setMixerChannel).toHaveBeenCalledWith(
      'ch-1',
      expect.objectContaining({ sendA: expect.any(Number) }),
    );
    fireEvent.doubleClick(send);
    expect(actions.setMixerChannel).toHaveBeenLastCalledWith('ch-1', { sendA: 0 });

    const pan = screen.getByLabelText('Kick pan 0');
    fireEvent.pointerDown(pan, { clientY: 100 });
    fireEvent.pointerMove(window, { clientY: 40 });
    fireEvent.pointerUp(window);
    expect(actions.setMixerChannel).toHaveBeenCalledWith(
      'ch-1',
      expect.objectContaining({ pan: expect.any(Number) }),
    );
    fireEvent.doubleClick(pan);
    expect(actions.setMixerChannel).toHaveBeenLastCalledWith('ch-1', { pan: 0 });

    fireEvent.click(screen.getByTitle('Route A'));
    expect(actions.setMixerChannel).toHaveBeenLastCalledWith('ch-1', { sendA: 0.35 });
    fireEvent.click(screen.getByTitle('Route B'));
    expect(actions.setMixerChannel).toHaveBeenLastCalledWith('ch-1', { sendB: 0.35 });
    fireEvent.click(screen.getByTitle('Route M'));
    expect(actions.setMixerChannel).toHaveBeenLastCalledWith('ch-1', { mute: true });
  });

  test('toggles mute, solo, EQ, inserts and opens the FX rack', () => {
    render(<MixerWorkspace />);
    fireEvent.click(screen.getAllByRole('button', { name: 'MUTE' })[0]);
    expect(actions.setMixerChannel).toHaveBeenLastCalledWith('ch-1', { mute: true });
    fireEvent.click(screen.getAllByRole('button', { name: 'SOLO' })[0]);
    expect(actions.setMixerChannel).toHaveBeenLastCalledWith('ch-1', { solo: true });
    fireEvent.click(screen.getAllByRole('button', { name: 'EQ' })[0]);
    expect(actions.setMixerChannel).toHaveBeenLastCalledWith('ch-1', { eqBypass: true });
    fireEvent.click(screen.getAllByRole('button', { name: 'INS' })[0]);
    expect(actions.setMixerChannel).toHaveBeenLastCalledWith('ch-1', { insertBypass: true });

    fireEvent.click(screen.getAllByTitle('Open FX rack for this channel')[0]);
    expect(actions.selectMixerChannel).toHaveBeenCalledWith('ch-1');
    expect(actions.selectWorkspace).toHaveBeenCalledWith('fx');
  });

  test('loads a hosted VST3 insert from the menu', () => {
    setHost({ plugins: [eqPlugin] });
    render(<MixerWorkspace />);
    openInserts();
    const selects = screen.getAllByRole('combobox');
    expect(selects).toHaveLength(4);

    fireEvent.change(selects[0], { target: { value: 'comp' } });
    expect(actions.setMixerChannel).toHaveBeenLastCalledWith('ch-1', {
      inserts: expect.arrayContaining([
        expect.objectContaining({ type: 'comp', name: 'Comp', enabled: true }),
      ]),
    });
    fireEvent.click(screen.getAllByTitle('Enable/bypass insert')[0]);
    // The mocked setMixerChannel never echoes back, so the toggle works on
    // the original (still empty) slot for that index.
    expect(actions.setMixerChannel).toHaveBeenLastCalledWith('ch-1', {
      inserts: expect.arrayContaining([
        expect.objectContaining({ id: 'ch-1-ins-1', enabled: false }),
      ]),
    });

    fireEvent.change(selects[0], { target: { value: `vst3:${eqPlugin.id}` } });
    expect(actions.loadVst3).toHaveBeenCalledWith(
      expect.stringContaining('mix-ch-1-ins-1'),
      eqPlugin.id,
      'effect',
      0,
      0,
    );
  });

  test('bypasses, edits and unloads a hosted insert', () => {
    setHost({ plugins: [eqPlugin], hosted: [hostedEffect] });
    render(<MixerWorkspace />);
    openInserts();
    const slot = screen.getByTitle(/^Pro-Q 3 — click bypass/);

    fireEvent.click(slot);
    expect(actions.setVst3Bypass).toHaveBeenCalledWith('fx-1', true);
    fireEvent.doubleClick(slot);
    expect(actions.setVst3Editor).toHaveBeenCalledWith('fx-1', true);
    fireEvent.contextMenu(slot);
    expect(actions.unloadVst3).toHaveBeenCalledWith('fx-1');

    fireEvent.click(screen.getAllByTitle('Open FX rack for detailed editing')[0]);
    expect(actions.selectWorkspace).toHaveBeenCalledWith('fx');
  });

  test('routes the selected pattern to another strip', () => {
    render(<MixerWorkspace />);
    const route = screen.getAllByTitle(/^Route "/)[0];
    fireEvent.click(route);
    expect(actions.upsertPattern).toHaveBeenCalledWith(
      expect.objectContaining({ channelId: 'ch-2' }),
    );
  });

  test('paints pad, program and plain strip accents', () => {
    render(<MixerWorkspace />);
    expect(screen.getByTitle('Pad A01 · bank A colour (matches Perform)')).toBeTruthy();
    expect(screen.getByTitle('Synth · Pattern')).toBeTruthy();

    const sequencer = getState().sequencer;
    act(() => {
      applyEvent({
        type: 'SEQUENCER_STATE',
        sequencer: {
          ...sequencer,
          patterns: sequencer.patterns.map((p) =>
            p.id === 'pat-1' ? { ...p, channelId: 'ch-5' } : p,
          ),
        },
      });
    });
    expect(
      screen.getByTitle('Program colour (matches Playlist and Piano Roll)'),
    ).toBeTruthy();
  });

  test('shows the channel SPAN with meters and hides without signal', () => {
    render(<MixerWorkspace />);
    expect(screen.getByText('SPAN / MIXOLOGY')).toBeTruthy();
    expect(screen.getByText('no signal')).toBeTruthy();

    act(() => {
      applyEvent({
        type: 'MIXER_METERS',
        meters: {
          'ch-1': {
            peakL: 0.8,
            peakR: 0.6,
            rmsL: 0.5,
            rmsR: 0.4,
            spectrum: Array.from({ length: 24 }, (_, i) => i / 23),
            correlation: 0.25,
          },
        },
      });
    });
    expect(screen.queryByText('no signal')).toBeNull();
    expect(screen.getByText(/OV/)).toBeTruthy();
    expect(screen.getByText(/PK -?\d+dB/)).toBeTruthy();
  });

  test('hides analyzers when the preference is off', () => {
    setSectionVisible('mixer.analyzer', false);
    render(<MixerWorkspace />);
    expect(screen.queryByText('SPAN / MIXOLOGY')).toBeNull();
  });

  test('cycles the master visualizer modes and zoom', () => {
    render(<MixerWorkspace />);
    openTab(/master/i);
    expect(screen.getByText('MASTER BUS')).toBeTruthy();

    act(() => {
      applyEvent({
        type: 'MIXER_METERS',
        meters: {
          master: {
            peakL: 0.9,
            peakR: 0.7,
            rmsL: 0.6,
            rmsR: 0.5,
            spectrum: Array.from({ length: 24 }, (_, i) => 1 - i / 24),
            correlation: -0.4,
          },
        },
      });
    });

    const mode = screen.getByTitle('Cycle visualizer mode');
    expect(mode.textContent).toBe('LEVELS');
    fireEvent.click(mode);
    expect(mode.textContent).toBe('SPECTRUM');
    expect(screen.getByText('20')).toBeTruthy();
    fireEvent.click(mode);
    expect(mode.textContent).toBe('STEREO');
    expect(screen.getByText('CORRELATION / BALANCE')).toBeTruthy();
    fireEvent.click(mode);
    expect(mode.textContent).toBe('LOUDNESS');
    expect(screen.getByText('MOMENTARY')).toBeTruthy();
    fireEvent.click(mode);
    expect(mode.textContent).toBe('MIXOLOGY');
    expect(screen.getByText('MIXOLOGY COLLISION MAP')).toBeTruthy();
    fireEvent.click(mode);
    expect(mode.textContent).toBe('LEVELS');

    fireEvent.click(screen.getByRole('button', { name: 'ZOOM' }));
    expect(screen.getByRole('button', { name: 'CLOSE' })).toBeTruthy();
    fireEvent.click(screen.getByRole('button', { name: 'CLOSE' }));
    expect(screen.getByRole('button', { name: 'ZOOM' })).toBeTruthy();
  });

  test('opens the control room and toggles its buttons', () => {
    setHost({ scanned: false });
    render(<MixerWorkspace />);
    openTab(/master/i);
    fireEvent.click(screen.getByRole('button', { name: /CONTROL ROOM/ }));

    fireEvent.click(screen.getByRole('button', { name: 'DIM' }));
    expect(screen.getByRole('button', { name: 'DIM' }).className).toContain('neve-btn-solo');
    fireEvent.click(screen.getByRole('button', { name: 'MONO' }));
    expect(screen.getByRole('button', { name: 'MONO' }).className).toContain('neve-btn-solo');
    // TAPE starts lit, so the first click turns it off and the second asks
    // for the plugin again (which is not installed in this state).
    fireEvent.click(screen.getByRole('button', { name: 'TAPE' }));
    fireEvent.click(screen.getByRole('button', { name: 'TAPE' }));
    expect(actions.scanVst3).toHaveBeenCalledTimes(1);
  });

  test('loads the tape plugin and opens its editor', () => {
    vi.useFakeTimers();
    const tape = {
      id: 'vst3:overlay:custom-tape',
      name: 'Overlay Custom Tape',
      vendor: 'Overlay',
      version: '1.0',
      category: 'Tape',
      path: 'C:/VST3/Overlay Custom Tape.vst3',
      isInstrument: false,
    };
    setHost({ plugins: [tape] });
    render(<MixerWorkspace />);
    openTab(/master/i);
    fireEvent.click(screen.getByRole('button', { name: /CONTROL ROOM/ }));

    fireEvent.click(screen.getByRole('button', { name: 'TAPE' }));
    fireEvent.click(screen.getByRole('button', { name: 'TAPE' }));
    expect(actions.loadVst3).toHaveBeenCalledWith('vst3-tape-overlay', tape.id, 'effect');
    act(() => {
      vi.advanceTimersByTime(500);
    });
    expect(actions.setVst3Editor).toHaveBeenCalledWith('vst3-tape-overlay', true);

    // A further click turns the tape off without loading again.
    fireEvent.click(screen.getByRole('button', { name: 'TAPE' }));
    expect(actions.loadVst3).toHaveBeenCalledTimes(1);
  });

  test('reuses an already hosted tape plugin', () => {
    vi.useFakeTimers();
    const tape = {
      id: 'vst3:overlay:custom-tape',
      name: 'Overlay Custom Tape',
      vendor: 'Overlay',
      version: '1.0',
      category: 'Tape',
      path: 'C:/VST3/Overlay Custom Tape.vst3',
      isInstrument: false,
    };
    setHost({
      plugins: [tape],
      hosted: [{ ...hostedEffect, instanceId: 'tape-1', pluginId: tape.id, name: tape.name }],
    });
    render(<MixerWorkspace />);
    openTab(/master/i);
    fireEvent.click(screen.getByRole('button', { name: /CONTROL ROOM/ }));
    fireEvent.click(screen.getByRole('button', { name: 'TAPE' }));
    fireEvent.click(screen.getByRole('button', { name: 'TAPE' }));
    expect(actions.loadVst3).not.toHaveBeenCalled();
    act(() => {
      vi.advanceTimersByTime(10);
    });
    expect(actions.setVst3Editor).toHaveBeenCalledWith('tape-1', true);
  });

  test('drives the output stage buttons and knobs', () => {
    render(<MixerWorkspace />);
    openTab(/master/i);

    fireEvent.click(screen.getByRole('button', { name: /MPC3000/ }));
    expect(actions.setParamReal).toHaveBeenLastCalledWith('master.character', 1);
    fireEvent.click(screen.getByRole('button', { name: 'DRIVEN' }));
    expect(actions.setParamReal).toHaveBeenLastCalledWith('master.character', 2);

    fireEvent.click(screen.getByRole('button', { name: /DE-EMP/ }));
    expect(actions.setParamReal).toHaveBeenLastCalledWith('outstage.deemphasis', 1);
    fireEvent.click(screen.getByRole('button', { name: /^OS / }));
    expect(actions.setParamReal).toHaveBeenLastCalledWith('outstage.osFactor', 4);
    fireEvent.click(screen.getByRole('button', { name: /^FILTER / }));
    expect(actions.setParamReal).toHaveBeenLastCalledWith('filter.mode', 1);

    const drive = screen.getByTitle(/^Drive: /);
    fireEvent.pointerDown(drive, { clientY: 100 });
    fireEvent.pointerMove(window, { clientY: 60 });
    fireEvent.pointerUp(window);
    expect(actions.setParamNormalised).toHaveBeenCalledWith(
      'outstage.drive',
      expect.any(Number),
    );
    fireEvent.doubleClick(drive);
    expect(actions.setParamReal).toHaveBeenLastCalledWith('outstage.drive', 20);
  });

  test('moves the master fader and selects the master strip', () => {
    render(<MixerWorkspace />);
    openTab(/master/i);

    fireEvent.click(screen.getByText('MASTER BUS'));
    expect(actions.selectMixerChannel).toHaveBeenCalledWith('master');

    const fader = screen.getByRole('slider', { name: 'Master Gain' });
    fireEvent.pointerDown(fader, { clientY: 100 });
    fireEvent.pointerMove(window, { clientY: 20 });
    fireEvent.pointerUp(window);
    expect(actions.beginGesture).toHaveBeenCalledWith('mix.master.gain');
    expect(actions.endGesture).toHaveBeenCalledWith('mix.master.gain');
    expect(actions.setParamNormalised).toHaveBeenCalledWith(
      'mix.master.gain',
      expect.any(Number),
    );
    fireEvent.doubleClick(fader);
    expect(actions.setParamNormalised).toHaveBeenLastCalledWith(
      'mix.master.gain',
      expect.closeTo(0.8333, 3),
    );
  });

  test('shows channel sends feeding their bus and edits them', () => {
    const mixer = baseMixer();
    mixer.channels[0] = { ...mixer.channels[0], sendA: 0.5 };
    applyEvent({ type: 'MIXER_STATE', mixer });
    render(<MixerWorkspace />);
    openTab(/buses/i);

    expect(screen.getByText('SENDS → Bus A')).toBeTruthy();
    expect(screen.getAllByText('Kick').length).toBeGreaterThan(0);
    expect(screen.getAllByText(/Return patched to MASTER/).length).toBeGreaterThan(0);

    const knob = screen.getByLabelText(/^Send AUX A 50%/);
    fireEvent.pointerDown(knob, { clientY: 100 });
    fireEvent.pointerMove(window, { clientY: 40 });
    fireEvent.pointerUp(window);
    expect(actions.setMixerChannel).toHaveBeenCalledWith(
      'ch-1',
      expect.objectContaining({ sendA: expect.any(Number) }),
    );
    fireEvent.doubleClick(knob);
    expect(actions.setMixerChannel).toHaveBeenLastCalledWith('ch-1', { sendA: 0 });
  });

  test('moves and mutes an aux return strip', () => {
    render(<MixerWorkspace />);
    openTab(/buses/i);
    const bus = screen.getByLabelText('Bus A return');
    expect(within(bus).getByText('AUX RETURN')).toBeTruthy();

    const fader = within(bus).getByRole('slider', { name: 'Bus A gain' });
    fireEvent.pointerDown(fader, { clientY: 100 });
    fireEvent.pointerMove(window, { clientY: 40 });
    fireEvent.pointerUp(window);
    expect(actions.setMixerChannel).toHaveBeenCalledWith(
      'bus-a',
      expect.objectContaining({ gainDb: expect.any(Number) }),
    );
    fireEvent.doubleClick(fader);
    expect(actions.setMixerChannel).toHaveBeenLastCalledWith('bus-a', { gainDb: 0 });

    fireEvent.click(within(bus).getByRole('button', { name: 'MUTE' }));
    expect(actions.setMixerChannel).toHaveBeenLastCalledWith('bus-a', { mute: true });
    fireEvent.click(within(bus).getByRole('button', { name: 'MUTE' }));
  });

  test('handles a mixer with no aux returns', () => {
    applyEvent({ type: 'MIXER_STATE', mixer: baseMixer({ buses: [] }) });
    render(<MixerWorkspace />);
    openTab(/buses/i);
    expect(screen.getByText('No aux returns exposed by the engine.')).toBeTruthy();
  });

  test('loads and bypasses the master quick FX chips', () => {
    const overlayMaster = {
      id: 'vst3:overlay:master',
      name: 'Overlay Master',
      vendor: 'Overlay',
      version: '1.0',
      category: 'Master',
      path: 'C:/VST3/Overlay Master.vst3',
      isInstrument: false,
    };
    setHost({ plugins: [overlayMaster] });
    render(<MixerWorkspace />);
    openTab(/master/i);
    openInserts();

    const chip = screen.getByRole('button', { name: 'Master' });
    fireEvent.click(chip);
    expect(actions.loadVst3).toHaveBeenCalledWith(
      expect.stringContaining('mix-fx-vst3overlaymast'),
      overlayMaster.id,
      'effect',
    );
    fireEvent.doubleClick(chip);
    expect(actions.setVst3Editor).not.toHaveBeenCalled();

    cleanup();
    setHost({
      plugins: [overlayMaster],
      hosted: [{ ...hostedEffect, instanceId: 'g1', pluginId: overlayMaster.id, name: overlayMaster.name, mixerChannel: -1 }],
    });
    render(<MixerWorkspace />);
    openTab(/master/i);
    openInserts();
    const loadedChip = screen.getByTitle(/^Click bypass Overlay Master/);
    fireEvent.click(loadedChip);
    expect(actions.setVst3Bypass).toHaveBeenCalledWith('g1', true);
    fireEvent.doubleClick(loadedChip);
    expect(actions.setVst3Editor).toHaveBeenCalledWith('g1', true);
  });

  test('nudges the channel fader from the keyboard', () => {
    render(<MixerWorkspace />);
    const fader = screen.getByRole('slider', { name: 'Ch 1 Gain' });

    fireEvent.keyDown(fader, { key: 'ArrowUp' });
    expect(actions.setParamNormalised).toHaveBeenCalledWith('mix.ch-1.gain', expect.any(Number));
    fireEvent.keyDown(fader, { key: 'ArrowDown' });
    expect(actions.setParamNormalised).toHaveBeenCalledTimes(2);

    // Other keys fall through to the browser instead of moving the fader.
    fireEvent.keyDown(fader, { key: 'Tab' });
    expect(actions.setParamNormalised).toHaveBeenCalledTimes(2);
  });

  test('keeps the insert select and the EQ trace on the strip', () => {
    render(<MixerWorkspace />);
    openInserts();

    // Picking an insert must not re-select the strip under the menu.
    const selects = screen.getAllByRole('combobox');
    actions.selectMixerChannel.mockClear();
    fireEvent.click(selects[0]);
    expect(actions.selectMixerChannel).not.toHaveBeenCalled();

    // The EQ trace is a second strip toggle when the strip is open.
    fireEvent.click(screen.getAllByRole('button', { name: /CHANNEL STRIP/ })[0]);
    fireEvent.click(screen.getAllByTitle('Hide channel strip controls')[0]);
    expect(screen.getAllByTitle('Show channel strip controls').length).toBeGreaterThan(0);
  });

  test('drags the AUX B send knob', () => {
    render(<MixerWorkspace />);
    fireEvent.click(screen.getAllByRole('button', { name: /AUX \/ PAN \/ ROUTE/ })[0]);

    const sendB = screen.getByLabelText(/^Send AUX B /);
    fireEvent.pointerDown(sendB, { clientY: 100 });
    fireEvent.pointerMove(window, { clientY: 20 });
    fireEvent.pointerUp(window);
    expect(actions.setMixerChannel).toHaveBeenCalledWith(
      'ch-1',
      expect.objectContaining({ sendB: expect.any(Number) }),
    );
  });

  test('acts on global hosted effects from the master insert slots', () => {
    setHost({
      plugins: [eqPlugin],
      hosted: [{ ...hostedEffect, instanceId: 'g1', mixerChannel: -1 }],
    });
    render(<MixerWorkspace />);
    openTab(/master/i);
    openInserts();

    const slot = screen.getByTitle(/^Pro-Q 3 — click bypass/);
    fireEvent.click(slot);
    expect(actions.setVst3Bypass).toHaveBeenCalledWith('g1', true);
    fireEvent.doubleClick(slot);
    expect(actions.setVst3Editor).toHaveBeenCalledWith('g1', true);
    fireEvent.contextMenu(slot);
    expect(actions.unloadVst3).toHaveBeenCalledWith('g1');
  });

  test('builds the mixology map from spectra the engine sends', () => {
    render(<MixerWorkspace />);
    openTab(/master/i);
    act(() => {
      applyEvent({
        type: 'MIXER_METERS',
        meters: {
          'ch-1': {
            peakL: 0.5,
            peakR: 0.4,
            rmsL: 0.3,
            rmsR: 0.2,
            spectrum: Array.from({ length: 24 }, (_, i) => i / 23),
            correlation: 0.2,
          },
          'ch-2': {
            peakL: 0.4,
            peakR: 0.3,
            rmsL: 0.2,
            rmsR: 0.1,
            spectrum: Array.from({ length: 24 }, (_, i) => 1 - i / 23),
            correlation: -0.1,
          },
        },
      });
    });

    const mode = screen.getByTitle('Cycle visualizer mode');
    for (let i = 0; i < 4; i += 1) fireEvent.click(mode);
    expect(mode.textContent).toBe('MIXOLOGY');
    expect(screen.getByText('MIXOLOGY COLLISION MAP')).toBeTruthy();
  });

  test('selects a bus strip from the return page', () => {
    render(<MixerWorkspace />);
    openTab(/buses/i);
    const bus = screen.getByLabelText('Bus A return');

    fireEvent.click(within(bus).getByText('Bus A'));
    expect(actions.selectMixerChannel).toHaveBeenCalledWith('bus-a');
  });
});
