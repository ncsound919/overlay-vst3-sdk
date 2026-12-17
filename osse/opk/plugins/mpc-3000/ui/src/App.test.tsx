// @vitest-environment jsdom
import { cleanup, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';

const layout = vi.hoisted(() => ({
  engineActions: {
    transport: vi.fn(),
    toggleTransport: vi.fn(),
    selectWorkspace: vi.fn(),
    clearError: vi.fn(),
    importSample: vi.fn(),
    detectSlices: vi.fn(),
    commitToPads: vi.fn(),
    triggerPad: vi.fn(),
    releasePad: vi.fn(),
    selectSlice: vi.fn(),
    auditionSlice: vi.fn(),
    setProgramMode: vi.fn(),
    saveProject: vi.fn(),
    upsertPattern: vi.fn(),
    selectPattern: vi.fn(),
    setPatternNotes: vi.fn(),
    quantizePattern: vi.fn(),
    setMixerChannel: vi.fn(),
    selectMixerChannel: vi.fn(),
    setParamNormalised: vi.fn(),
    tapTempo: vi.fn(),
    synthChannel: vi.fn(),
  },
  prefs: {
    preset: 'simple' as const,
    uiScale: 1,
    density: 'comfortable' as const,
    workspaces: { editor: true, performance: true },
  },
  setUiScale: vi.fn(),
}));

vi.mock('./hooks/useEngine', () => ({
  engineActions: layout.engineActions,
  useEngine: () => {},
  setPadParam: vi.fn(),
  readPadParam: vi.fn(),
}));

vi.mock('./lib/preferences', async (importOriginal) => {
  const mod = await importOriginal<typeof import('./lib/preferences')>();
  return {
    ...mod,
    usePreferences: () => layout.prefs,
    getPreferences: () => layout.prefs,
    visibleWorkspaceIds: () => ['editor', 'performance'],
    setUiScale: layout.setUiScale,
    clampUiScale: (scale: number) => Math.min(1.5, Math.max(0.75, scale)),
  };
});

vi.mock('./workspaces/EditorWorkspace', () => ({ EditorWorkspace: () => <div>editor workspace</div> }));
vi.mock('./workspaces/PerformanceWorkspace', () => ({ PerformanceWorkspace: () => <div>performance workspace</div> }));
vi.mock('./workspaces/PianoRollWorkspace', () => ({ PianoRollWorkspace: () => <div>piano roll workspace</div> }));
vi.mock('./workspaces/PlaylistWorkspace', () => ({ PlaylistWorkspace: () => <div>playlist workspace</div> }));
vi.mock('./workspaces/MixerWorkspace', () => ({ MixerWorkspace: () => <div>mixer workspace</div> }));
vi.mock('./workspaces/SynthWorkspace', () => ({ SynthWorkspace: () => <div>synth workspace</div> }));
vi.mock('./workspaces/FxWorkspace', () => ({ FxWorkspace: () => <div>fx workspace</div> }));
vi.mock('./workspaces/MixologyWorkspace', () => ({ MixologyWorkspace: () => <div>mixology workspace</div> }));
vi.mock('./workspaces/MidiWorkspace', () => ({ MidiWorkspace: () => <div>midi workspace</div> }));
vi.mock('./workspaces/BrowserWorkspace', () => ({ BrowserWorkspace: () => <div>browser workspace</div> }));
vi.mock('./workspaces/SettingsWorkspace', () => ({ SettingsWorkspace: () => <div>settings workspace</div> }));

import App from './App';
import { engineActions } from './hooks/useEngine';
import { setModalOpen } from './lib/keymap';
import { setUiScale } from './lib/preferences';
import { applyEvent, getState, setMixerChannelLocal, setWorkspace } from './state/store';

const actions = vi.mocked(engineActions);

beforeEach(() => {
  vi.clearAllMocks();
  setModalOpen(false);
  setWorkspace('editor');
});

afterEach(() => cleanup());

async function renderApp() {
  const view = render(<App />);
  await screen.findByText('editor workspace');
  return view;
}

describe('App keyboard shortcuts', () => {
  it('opens and closes the shortcuts help', async () => {
    await renderApp();
    fireEvent.keyDown(window, { key: '?' });
    expect(await screen.findByText('Shortcuts / Help')).toBeTruthy();
    fireEvent.keyDown(window, { key: 'Escape' });
    expect(screen.queryByText('Shortcuts / Help')).toBeNull();
  });

  it('toggles transport with Space, except while typing or in a modal', async () => {
    await renderApp();
    fireEvent.keyDown(window, { key: ' ', code: 'Space' });
    expect(actions.toggleTransport).toHaveBeenCalledTimes(1);

    setModalOpen(true);
    fireEvent.keyDown(window, { key: ' ', code: 'Space' });
    expect(actions.toggleTransport).toHaveBeenCalledTimes(1);
    setModalOpen(false);

    const input = document.createElement('input');
    document.body.appendChild(input);
    fireEvent.keyDown(input, { key: ' ', code: 'Space' });
    expect(actions.toggleTransport).toHaveBeenCalledTimes(1);

    const editable = document.createElement('div');
    editable.setAttribute('contenteditable', 'true');
    document.body.appendChild(editable);
    fireEvent.keyDown(editable, { key: ' ', code: 'Space' });
    expect(actions.toggleTransport).toHaveBeenCalledTimes(1);

    // A focused control that Space/Enter activates must not also toggle
    // transport underneath it.
    const button = document.createElement('button');
    const anchor = document.createElement('a');
    const select = document.createElement('select');
    document.body.append(button, anchor, select);
    fireEvent.keyDown(button, { key: ' ', code: 'Space' });
    fireEvent.keyDown(button, { key: 'Enter', code: 'Enter' });
    fireEvent.keyDown(anchor, { key: 'Enter', code: 'Enter' });
    fireEvent.keyDown(select, { key: ' ', code: 'Space' });
    expect(actions.toggleTransport).toHaveBeenCalledTimes(1);

    input.remove();
    editable.remove();
    button.remove();
    anchor.remove();
    select.remove();
  });

  it('jumps to visible workspaces with Alt+number', async () => {
    await renderApp();
    fireEvent.keyDown(window, { key: '2', altKey: true });
    expect(actions.selectWorkspace).toHaveBeenCalledWith('performance');
    fireEvent.keyDown(window, { key: '3', altKey: true });
    expect(actions.selectWorkspace).toHaveBeenCalledTimes(1);
    fireEvent.keyDown(window, { key: '2', altKey: true, ctrlKey: true });
    expect(actions.selectWorkspace).toHaveBeenCalledTimes(1);
  });

  it('cycles workspaces with Tab from the page body only', async () => {
    await renderApp();
    fireEvent.keyDown(window, { key: 'Tab', code: 'Tab' });
    expect(actions.selectWorkspace).toHaveBeenCalledWith('performance');
  });

  it('triggers and releases bank pads, but not editor chop keys', async () => {
    await renderApp();
    fireEvent.keyDown(window, { key: 'q' });
    expect(actions.triggerPad).toHaveBeenCalledWith(4, 100);
    fireEvent.keyUp(window, { key: 'q' });
    expect(actions.releasePad).toHaveBeenCalledWith(4);

    fireEvent.keyDown(window, { key: 's' });
    expect(actions.triggerPad).toHaveBeenCalledTimes(1);

    setWorkspace('performance');
    fireEvent.keyDown(window, { key: 's' });
    expect(actions.triggerPad).toHaveBeenLastCalledWith(9, 100);
  });

  it('zooms the interface with Ctrl +/-/0', async () => {
    await renderApp();
    fireEvent.keyDown(window, { key: '=', ctrlKey: true });
    expect(setUiScale).toHaveBeenLastCalledWith(1.05);
    fireEvent.keyDown(window, { key: '-', ctrlKey: true });
    expect(setUiScale).toHaveBeenLastCalledWith(0.95);
    fireEvent.keyDown(window, { key: '0', ctrlKey: true });
    expect(setUiScale).toHaveBeenLastCalledWith(1);
  });

  it('runs the guided next step with N and ignores key repeat', async () => {
    await renderApp();
    fireEvent.keyDown(window, { key: 'n' });
    expect(actions.importSample).toHaveBeenCalledTimes(1);
    fireEvent.keyDown(window, { key: 'n', repeat: true });
    expect(actions.importSample).toHaveBeenCalledTimes(1);
  });

  it('steps through committed slices with [ and ]', async () => {
    applyEvent({
      type: 'SLICES_UPDATED',
      sampleId: 's1',
      slices: [
        { index: 0, startFrame: 0, endFrame: 100, confidence: 1 },
        { index: 1, startFrame: 100, endFrame: 200, confidence: 1 },
        { index: 2, startFrame: 200, endFrame: 300, confidence: 1 },
      ],
    });
    await renderApp();

    fireEvent.keyDown(window, { key: ']' });
    expect(actions.selectSlice).toHaveBeenLastCalledWith(1);
    expect(actions.auditionSlice).toHaveBeenLastCalledWith(1);

    // The mocked selectSlice never updates the store, so the current index
    // stays null (0) and stepping back wraps to the last slice.
    fireEvent.keyDown(window, { key: '[' });
    expect(actions.selectSlice).toHaveBeenLastCalledWith(2);
    expect(actions.auditionSlice).toHaveBeenLastCalledWith(2);
  });

  it('labels the program strip when a sample loads', async () => {
    setMixerChannelLocal('ch-1', { name: 'Ch 1', source: 'Program' });
    applyEvent({
      type: 'SAMPLE_LOADED',
      sample: { id: 's9', name: 'dusty_break.wav', frames: 44100, channels: 2, sampleRate: 44100 },
    });
    await renderApp();
    expect(getState().sample?.name).toBe('dusty_break.wav');
    expect(actions.setMixerChannel).toHaveBeenCalledWith('ch-1', {
      name: 'dusty_break',
      source: 'Sample · Program',
    });
  });
});
