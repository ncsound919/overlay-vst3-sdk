// @vitest-environment jsdom
import { act, cleanup, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, beforeEach, describe, expect, test, vi } from 'vitest';

const engine = vi.hoisted(() => ({
  fxChainSet: vi.fn(),
  loadVst3: vi.fn(),
  unloadVst3: vi.fn(),
  setVst3Bypass: vi.fn(),
  setVst3Editor: vi.fn(),
  setVst3Routing: vi.fn(),
  scanVst3: vi.fn(),
  cancelVst3Scan: vi.fn(),
  addVst3Folder: vi.fn(),
  removeVst3Folder: vi.fn(),
}));

vi.mock('../hooks/useEngine', () => ({
  engineActions: engine,
  useEngine: () => {},
}));

import { FxWorkspace } from './FxWorkspace';
import { applyPreset, resetPreferences, setSectionVisible } from '../lib/preferences';
import { applyEvent, getState } from '../state/store';
import type {
  FxChains,
  HostedPluginState,
  PadState,
  PluginHostState,
  Vst3PluginInfo,
} from '../types/protocol';

if (typeof (globalThis as Record<string, unknown>).ResizeObserver === 'undefined') {
  (globalThis as Record<string, unknown>).ResizeObserver = class {
    observe() {}
    unobserve() {}
    disconnect() {}
  };
}

const effectPlugin: Vst3PluginInfo = {
  id: 'vst3:fabfilter:pro-q-3',
  name: 'Pro-Q 3',
  vendor: 'FabFilter',
  version: '3.24',
  category: 'EQ',
  path: 'C:/Program Files/Common Files/VST3/Pro-Q 3.vst3',
  isInstrument: false,
};

const instrumentPlugin: Vst3PluginInfo = {
  id: 'vst3:digital-suburban:dexed',
  name: 'Dexed',
  vendor: 'Digital Suburban',
  version: '0.9.6',
  category: 'FM Synth',
  path: 'C:/Program Files/Common Files/VST3/Dexed.vst3',
  isInstrument: true,
};

function emptyHost(): PluginHostState {
  return { scanned: false, scanning: false, scanProgress: 0, plugins: [], hosted: [] };
}

const EMPTY_FX: FxChains = { master: [], auxA: [], auxB: [] };

function hosted(over: Partial<HostedPluginState>): HostedPluginState {
  return {
    instanceId: 'vst3-1',
    pluginId: effectPlugin.id,
    name: 'Pro-Q 3',
    vendor: 'FabFilter',
    category: 'EQ',
    role: 'effect',
    status: 'loaded',
    bypassed: false,
    midiChannel: 0,
    receivesMidi: false,
    mixerChannel: -1,
    insertSlot: -1,
    latencySamples: 0,
    latencyMs: 1.5,
    editorOpen: false,
    ...over,
  };
}

function setHost(over: Partial<PluginHostState> = {}): void {
  applyEvent({ type: 'PLUGIN_HOST_STATE', state: { ...emptyHost(), ...over } });
}

/** Re-seed the store so each test starts from an empty rack and empty chain. */
function resetStore(patch: { fx?: FxChains; pluginHost?: PluginHostState } = {}): void {
  const state = getState();
  const pads: PadState[] = state.pads.map((pad) => ({ ...pad, active: false, voices: 0 }));
  applyEvent({
    type: 'SNAPSHOT',
    params: state.params,
    transport: state.transport,
    performance: state.performance,
    project: state.project,
    sample: state.sample,
    slices: state.slices,
    pads,
    memory: state.memory,
    sequencer: state.sequencer,
    mixer: state.mixer,
    fx: patch.fx ?? EMPTY_FX,
    synths: state.synths,
    pluginHost: patch.pluginHost ?? emptyHost(),
    midi: state.midi,
  });
}

function renderFx() {
  return render(<FxWorkspace />);
}

function addModule(name: string): void {
  // Library names concatenate the module name and kind without a space.
  fireEvent.click(screen.getByRole('button', { name: new RegExp(`^${name}`) }));
}

beforeEach(() => {
  localStorage.clear();
  applyPreset('advanced');
  resetStore();
  vi.clearAllMocks();
});

afterEach(() => {
  cleanup();
  resetPreferences();
});

describe('FxWorkspace', () => {
  test('renders fx rack and module library', () => {
    renderFx();
    expect(screen.getByText('fx rack')).toBeTruthy();
    expect(screen.getByText('module library')).toBeTruthy();
  });

  test('renders program instrument section', () => {
    renderFx();
    expect(screen.getByText('program instrument')).toBeTruthy();
  });

  test('switches buses without crashing', () => {
    renderFx();
    const buttons = screen.getAllByRole('button');
    expect(buttons.length).toBeGreaterThan(0);
    fireEvent.click(buttons[0]);
    expect(screen.getByText('fx rack')).toBeTruthy();
  });

  test('adds modules in order and pushes the built-in chain', () => {
    renderFx();
    expect(screen.getByText('Empty chain')).toBeTruthy();
    expect(screen.getByText('00 modules')).toBeTruthy();

    addModule('Compressor');
    expect(engine.fxChainSet).toHaveBeenLastCalledWith([{ type: 'comp', bypass: false }], 'master');
    expect(screen.getByText('01 modules')).toBeTruthy();
    expect(screen.queryByText('Empty chain')).toBeNull();

    addModule('Saturation');
    expect(engine.fxChainSet).toHaveBeenLastCalledWith(
      [
        { type: 'comp', bypass: false },
        { type: 'sat', bypass: false },
      ],
      'master',
    );
    expect(screen.getByText('02 modules')).toBeTruthy();

    // Adding the same module again is a no-op; its library entry is disabled.
    const compressor = screen.getByRole('button', { name: /^Compressor/ }) as HTMLButtonElement;
    expect(compressor.disabled).toBe(true);
    fireEvent.click(compressor);
    expect(engine.fxChainSet).toHaveBeenCalledTimes(2);
  });

  test('filters the library by module kind', () => {
    renderFx();
    fireEvent.click(screen.getByRole('button', { name: 'mpc' }));
    expect(screen.getByRole('button', { name: /^Compressor/ })).toBeTruthy();
    expect(screen.getByRole('button', { name: /^Stereo Delay/ })).toBeTruthy();
    expect(screen.queryByRole('button', { name: /^Chorus/ })).toBeNull();

    fireEvent.click(screen.getByRole('button', { name: 'insert' }));
    expect(screen.getByRole('button', { name: /^Chorus/ })).toBeTruthy();
    expect(screen.queryByRole('button', { name: /^Compressor/ })).toBeNull();

    fireEvent.click(screen.getByRole('button', { name: 'all' }));
    expect(screen.getByRole('button', { name: /^Compressor/ })).toBeTruthy();
    expect(screen.getByRole('button', { name: /^Chorus/ })).toBeTruthy();
  });

  test('toggles bypass and moves built-ins', () => {
    renderFx();
    addModule('Compressor');
    addModule('Saturation');

    fireEvent.click(screen.getByLabelText('Bypass Compressor'));
    expect(engine.fxChainSet).toHaveBeenLastCalledWith(
      [
        { type: 'comp', bypass: true },
        { type: 'sat', bypass: false },
      ],
      'master',
    );
    expect(screen.getByText('1 bypassed')).toBeTruthy();
    expect(screen.getByText('1/2 active')).toBeTruthy();

    fireEvent.click(screen.getByLabelText('Enable Compressor'));
    expect(screen.getByText('all active')).toBeTruthy();
    expect(engine.fxChainSet).toHaveBeenLastCalledWith(
      [
        { type: 'comp', bypass: false },
        { type: 'sat', bypass: false },
      ],
      'master',
    );

    // First module cannot move up; last cannot move down.
    expect((screen.getByLabelText('Move Compressor up') as HTMLButtonElement).disabled).toBe(true);
    expect((screen.getByLabelText('Move Saturation down') as HTMLButtonElement).disabled).toBe(true);

    fireEvent.click(screen.getByLabelText('Move Saturation up'));
    expect(engine.fxChainSet).toHaveBeenLastCalledWith(
      [
        { type: 'sat', bypass: false },
        { type: 'comp', bypass: false },
      ],
      'master',
    );
    const articles = screen.getAllByTitle(/master bus insert$/);
    expect(articles[0].textContent).toContain('Saturation');
  });

  test('removes modules and empties the chain', () => {
    renderFx();
    addModule('Compressor');
    addModule('Saturation');

    fireEvent.click(screen.getByLabelText('Remove Saturation'));
    expect(engine.fxChainSet).toHaveBeenLastCalledWith([{ type: 'comp', bypass: false }], 'master');
    fireEvent.click(screen.getByLabelText('Remove Compressor'));
    expect(engine.fxChainSet).toHaveBeenLastCalledWith([], 'master');
    expect(screen.getByText('Empty chain')).toBeTruthy();
    expect(screen.getByText('00 modules')).toBeTruthy();
  });

  test('switches buses and keeps each chain separate', () => {
    renderFx();
    addModule('Compressor');
    expect(screen.getByText('Master bus')).toBeTruthy();

    fireEvent.click(screen.getByRole('button', { name: 'aux a' }));
    expect(screen.getByText('Aux A return')).toBeTruthy();
    expect(screen.getByText('Empty chain')).toBeTruthy();
    expect(screen.getByText('00 modules')).toBeTruthy();

    addModule('Saturation');
    expect(engine.fxChainSet).toHaveBeenLastCalledWith([{ type: 'sat', bypass: false }], 'auxA');

    fireEvent.click(screen.getByRole('button', { name: 'aux b' }));
    expect(screen.getByText('Aux B return')).toBeTruthy();
    expect(screen.getByText('00 modules')).toBeTruthy();
    expect(screen.getByText('Empty chain')).toBeTruthy();

    fireEvent.click(screen.getByRole('button', { name: 'master' }));
    expect(screen.getByLabelText('Bypass Compressor')).toBeTruthy();
    expect(screen.getByText('01 modules')).toBeTruthy();
  });

  test('hydrates the chain the engine reports without pushing it back', () => {
    resetStore({
      fx: {
        master: [
          { type: 'comp', bypass: true },
          { type: 'delay', bypass: false },
        ],
        auxA: [],
        auxB: [],
      },
    });
    renderFx();
    expect(engine.fxChainSet).not.toHaveBeenCalled();
    expect(screen.getByLabelText('Enable Compressor')).toBeTruthy();
    expect(screen.getByLabelText('Bypass Stereo Delay')).toBeTruthy();
    expect(screen.getByText('1 bypassed')).toBeTruthy();

    addModule('Saturation');
    expect(engine.fxChainSet).toHaveBeenLastCalledWith(
      [
        { type: 'comp', bypass: true },
        { type: 'delay', bypass: false },
        { type: 'sat', bypass: false },
      ],
      'master',
    );
  });

  test('keeps hosted effects after the built-ins when hydrating', () => {
    resetStore({
      fx: { master: [{ type: 'comp', bypass: false }], auxA: [], auxB: [] },
    });
    renderFx();
    expect(screen.getByLabelText('Bypass Compressor')).toBeTruthy();

    // Host an effect on top of the hydrated chain, then insert another module.
    addModule('Saturation');
    act(() => setHost({ scanned: true, plugins: [effectPlugin] }));
    fireEvent.click(screen.getByRole('button', { name: 'vst3 host' }));
    fireEvent.click(screen.getByRole('button', { name: /^Pro-Q 3/ }));
    act(() => setHost({ scanned: true, plugins: [effectPlugin], hosted: [hosted({ editorOpen: false })] }));
    expect(screen.getAllByRole('heading', { level: 2 }).map((h) => h.textContent)).toEqual([
      'Compressor',
      'Saturation',
      'Pro-Q 3',
    ]);
    expect(engine.fxChainSet).toHaveBeenLastCalledWith(
      [
        { type: 'comp', bypass: false },
        { type: 'sat', bypass: false },
      ],
      'master',
    );
  });

  test('scans VST3 folders and cancels a running scan', () => {
    setHost({ plugins: [effectPlugin, instrumentPlugin] });
    renderFx();

    fireEvent.click(screen.getByRole('button', { name: 'vst3 host' }));
    expect(screen.getByText('not scanned')).toBeTruthy();
    expect(screen.getByText('no plugins scanned')).toBeTruthy();

    fireEvent.click(screen.getByRole('button', { name: 'scan vst3 folders' }));
    expect(engine.scanVst3).toHaveBeenCalledTimes(1);

    act(() => setHost({ scanning: true, scanProgress: 0.42, plugins: [] }));
    expect(screen.getByText('42%')).toBeTruthy();
    fireEvent.click(screen.getByRole('button', { name: 'cancel' }));
    expect(engine.cancelVst3Scan).toHaveBeenCalledTimes(1);
  });

  test('lists scanned plugins and loads effects and instruments', () => {
    setHost({ scanned: true, scanProgress: 1, plugins: [effectPlugin, instrumentPlugin] });
    renderFx();
    fireEvent.click(screen.getByRole('button', { name: 'vst3 host' }));
    expect(screen.getByText('2 scanned')).toBeTruthy();
    expect(screen.getByRole('button', { name: 'rescan' })).toBeTruthy();

    fireEvent.click(screen.getByRole('button', { name: /Pro-Q 3/ }));
    expect(engine.loadVst3).toHaveBeenLastCalledWith(
      expect.stringMatching(/^vst3-/),
      effectPlugin.id,
      'effect',
    );

    fireEvent.click(screen.getByRole('button', { name: /Dexed/ }));
    expect(engine.loadVst3).toHaveBeenLastCalledWith(
      expect.stringMatching(/^vst3-/),
      instrumentPlugin.id,
      'instrument',
    );

    fireEvent.click(screen.getByRole('button', { name: 'rescan' }));
    expect(engine.scanVst3).toHaveBeenCalledTimes(1);
  });

  test('shows scan details and removes user folders', () => {
    setHost({
      scanned: true,
      scanProgress: 1,
      plugins: [effectPlugin],
      lastScanAt: Date.UTC(2026, 0, 2, 3, 4),
      folderStats: [
        { path: 'C:/Program Files/Common Files/VST3', label: 'Common Files VST3', pluginCount: 1, instrumentCount: 0, effectCount: 1 },
        { path: 'D:/vst', label: 'User-added', pluginCount: 4, instrumentCount: 2, effectCount: 2 },
      ],
    });
    renderFx();
    fireEvent.click(screen.getByRole('button', { name: 'vst3 host' }));

    fireEvent.click(screen.getByRole('button', { name: 'Scan details' }));
    expect(screen.getByText('Common Files VST3')).toBeTruthy();
    expect(screen.getByText('User-added')).toBeTruthy();
    expect(screen.getByTitle('D:/vst')).toBeTruthy();
    expect(screen.getByText(String(new Date(Date.UTC(2026, 0, 2, 3, 4)).toLocaleString()))).toBeTruthy();

    fireEvent.click(screen.getByTitle('Remove folder'));
    expect(engine.removeVst3Folder).toHaveBeenCalledWith('D:/vst');

    fireEvent.click(screen.getByRole('button', { name: 'Hide scan details' }));
    expect(screen.queryByText('User-added')).toBeNull();
  });

  test('shows scan errors and adds a VST3 folder from the input', () => {
    setHost({ scanned: true, scanError: 'Permission denied' });
    renderFx();
    fireEvent.click(screen.getByRole('button', { name: 'vst3 host' }));
    expect(screen.getByText('Permission denied')).toBeTruthy();

    const input = screen.getByPlaceholderText('Add VST3 folder path') as HTMLInputElement;
    fireEvent.change(input, { target: { value: '   ' } });
    fireEvent.click(screen.getByRole('button', { name: 'Add' }));
    expect(engine.addVst3Folder).not.toHaveBeenCalled();

    fireEvent.change(input, { target: { value: '  D:/vst  ' } });
    expect(input.value).toBe('  D:/vst  ');
    fireEvent.click(screen.getByRole('button', { name: 'Add' }));
    expect(engine.addVst3Folder).toHaveBeenCalledWith('D:/vst');
    expect(input.value).toBe('');
  });

  test('opens the VST3 editor window and closes every editor', () => {
    setHost({
      scanned: true,
      plugins: [effectPlugin],
      hosted: [
        hosted({ instanceId: 'vst3-1', editorOpen: true }),
        hosted({ instanceId: 'vst3-2', editorOpen: true, name: 'VintageVerb' }),
      ],
    });
    renderFx();
    addModule('Compressor');
    fireEvent.click(screen.getByRole('button', { name: 'vst3 host' }));
    fireEvent.click(screen.getByRole('button', { name: /^Pro-Q 3/ }));

    const dialog = screen.getByRole('dialog', { name: 'Pro-Q 3 editor' });
    expect(dialog).toBeTruthy();
    fireEvent.keyDown(window, { key: 'Escape' });
    expect(engine.setVst3Editor).toHaveBeenCalledWith('vst3-1', false);

    fireEvent.click(screen.getByRole('button', { name: /close editors \(2\)/ }));
    expect(engine.setVst3Editor).toHaveBeenCalledWith('vst3-1', false);
    expect(engine.setVst3Editor).toHaveBeenCalledWith('vst3-2', false);

    fireEvent.click(screen.getByLabelText('Close plugin editor'));
    expect(engine.setVst3Editor).toHaveBeenCalledWith('vst3-1', false);
  });

  test('hosts instruments and routes their MIDI', () => {
    setHost({
      scanned: true,
      plugins: [instrumentPlugin],
      hosted: [
        hosted({
          instanceId: 'vst3-inst-1',
          pluginId: instrumentPlugin.id,
          name: 'Dexed',
          vendor: 'Digital Suburban',
          category: 'FM Synth',
          role: 'instrument',
          active: true,
          midiChannel: 2,
        }),
      ],
    });
    renderFx();

    expect(screen.getByText('Dexed · midi ch 2')).toBeTruthy();
    expect(screen.getByText('VST3 ACTIVE')).toBeTruthy();
    expect(screen.getByText('active instrument · pads send MIDI 36–99')).toBeTruthy();

    const channel = screen.getByLabelText('MIDI channel') as HTMLSelectElement;
    expect(channel.value).toBe('2');
    fireEvent.change(channel, { target: { value: '3' } });
    expect(engine.setVst3Routing).toHaveBeenCalledWith('vst3-inst-1', 3, false);

    const multi = screen.getByRole('checkbox');
    expect((multi as HTMLInputElement).checked).toBe(false);
    fireEvent.click(multi);
    expect(engine.setVst3Routing).toHaveBeenCalledWith('vst3-inst-1', 2, true);

    fireEvent.click(screen.getByLabelText('Bypass Dexed'));
    expect(engine.setVst3Bypass).toHaveBeenCalledWith('vst3-inst-1', true);
    fireEvent.click(screen.getByLabelText('Open Dexed editor'));
    expect(engine.setVst3Editor).toHaveBeenCalledWith('vst3-inst-1', true);
    fireEvent.click(screen.getByLabelText('Remove Dexed'));
    expect(engine.unloadVst3).toHaveBeenCalledWith('vst3-inst-1');
  });

  test('loads an instrument from the library only once', () => {
    setHost({
      scanned: true,
      plugins: [instrumentPlugin],
      hosted: [
        hosted({
          instanceId: 'vst3-inst-1',
          pluginId: instrumentPlugin.id,
          name: 'Dexed',
          role: 'instrument',
        }),
      ],
    });
    renderFx();
    fireEvent.click(screen.getByRole('button', { name: 'vst3 host' }));
    // Already hosted: clicking the library entry must not load a duplicate.
    fireEvent.click(screen.getByRole('button', { name: /^Dexed/ }));
    expect(engine.loadVst3).not.toHaveBeenCalled();

    expect(screen.getByText('VST3 INSTR')).toBeTruthy();
    expect(screen.getByText('instrument loaded · set active in the synth rack')).toBeTruthy();
    expect(screen.getByText('Dexed · midi omni')).toBeTruthy();
  });

  test('switches to the VST3 tab from the empty instrument bay', () => {
    renderFx();
    fireEvent.click(screen.getByRole('button', { name: /No instrument loaded/ }));
    expect(screen.getByText('not scanned')).toBeTruthy();
    expect(screen.getByRole('button', { name: 'scan vst3 folders' })).toBeTruthy();
  });

  test('shows hosted effect counts and removes hosted effects', () => {
    setHost({
      scanned: true,
      plugins: [effectPlugin],
      hosted: [hosted({ instanceId: 'vst3-1' })],
    });
    renderFx();
    fireEvent.click(screen.getByRole('button', { name: 'vst3 host' }));
    // A hosted effect is already instantiated for this plugin.
    expect(screen.getByText('×1')).toBeTruthy();
    fireEvent.click(screen.getByRole('button', { name: /^Pro-Q 3/ }));
    expect(engine.loadVst3).toHaveBeenCalled();

    fireEvent.click(screen.getByRole('button', { name: 'modules' }));
    addModule('Compressor');
    fireEvent.click(screen.getByRole('button', { name: 'vst3 host' }));
    fireEvent.click(screen.getByLabelText('Remove Pro-Q 3'));
    expect(engine.unloadVst3).toHaveBeenCalledWith('vst3-1');
  });

  test('hides the library, mod matrix and instrument bay from prefs', () => {
    setSectionVisible('fx.library', false);
    setSectionVisible('fx.modMatrix', false);
    setSectionVisible('fx.instrumentBay', false);
    renderFx();
    expect(screen.queryByText('module library')).toBeNull();
    expect(screen.queryByText('program instrument')).toBeNull();
    expect(screen.getByText('fx rack')).toBeTruthy();
  });

  test('hides the rack grid side when every side panel is off', () => {
    setSectionVisible('fx.library', false);
    setSectionVisible('fx.modMatrix', false);
    renderFx();
    expect(screen.queryByText('module library')).toBeNull();
    expect(screen.getByText('fx rack')).toBeTruthy();
  });

  test('resets the hosted state without leaking into the next render', () => {
    setHost({ scanned: true, plugins: [effectPlugin] });
    renderFx();
    fireEvent.click(screen.getByRole('button', { name: 'vst3 host' }));
    expect(screen.getByText('1 scanned')).toBeTruthy();
    act(() => setHost());
    expect(screen.getByText('not scanned')).toBeTruthy();
  });

  test('toggles a hosted effect bypass and opens its editor from the rack', () => {
    setHost({ scanned: true, plugins: [effectPlugin], hosted: [hosted({ instanceId: 'vst3-1' })] });
    renderFx();
    fireEvent.click(screen.getByRole('button', { name: 'vst3 host' }));
    fireEvent.click(screen.getByRole('button', { name: /^Pro-Q 3/ }));

    // The rack unit reads the hosted state, so both controls leave the disabled
    // state and act on the instance the library entry just created.
    fireEvent.click(screen.getByLabelText('Bypass Pro-Q 3'));
    expect(engine.setVst3Bypass).toHaveBeenCalledWith('vst3-1', true);
    fireEvent.click(screen.getByLabelText('Open Pro-Q 3 editor'));
    expect(engine.setVst3Editor).toHaveBeenCalledWith('vst3-1', true);
  });

  test('adopts an engine chain that matches the local rack without pushing', () => {
    renderFx();
    addModule('Compressor');
    expect(engine.fxChainSet).toHaveBeenCalledTimes(1);

    // The engine echoes the chain the rack already holds: same slot types and
    // bypass flags, so the hydrate comparison leaves both local maps untouched.
    act(() => {
      resetStore({ fx: { master: [{ type: 'comp', bypass: false }], auxA: [], auxB: [] } });
    });
    expect(engine.fxChainSet).toHaveBeenCalledTimes(1);
    expect(screen.getByLabelText('Bypass Compressor')).toBeTruthy();
  });

  test('moves a built-in down within the chain', () => {
    renderFx();
    addModule('Compressor');
    addModule('Saturation');
    fireEvent.click(screen.getByLabelText('Move Compressor down'));
    expect(engine.fxChainSet).toHaveBeenLastCalledWith(
      [
        { type: 'sat', bypass: false },
        { type: 'comp', bypass: false },
      ],
      'master',
    );
  });
});
