// @vitest-environment jsdom
import { act, cleanup, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, describe, expect, it, vi } from 'vitest';

const engine = vi.hoisted(() => ({
  transport: vi.fn(),
  toggleTransport: vi.fn(),
  setProgramMode: vi.fn(),
  selectWorkspace: vi.fn(),
  clearError: vi.fn(),
  importSample: vi.fn(),
  quantizePattern: vi.fn(),
  upsertPattern: vi.fn(),
  selectPattern: vi.fn(),
  setPatternNotes: vi.fn(),
  setMixerChannel: vi.fn(),
  tapTempo: vi.fn(),
  saveProject: vi.fn(),
}));

vi.mock('../../hooks/useEngine', () => ({
  engineActions: engine,
}));

import { applyPreset, setRailCollapsed, setSectionVisible } from '../../lib/preferences';
import { applyEvent, getState } from '../../state/store';
import { LeftRail, StatusBar, TopBar } from './Shell';
import { engineActions } from '../../hooks/useEngine';

afterEach(() => {
  cleanup();
  vi.clearAllMocks();
  applyPreset('simple');
  setRailCollapsed(false);
  setSectionVisible('chrome.transport', true);
  setSectionVisible('chrome.program', true);
  setSectionVisible('chrome.readouts', true);
  setSectionVisible('chrome.memory', true);
  setSectionVisible('chrome.import', true);
  localStorage.clear();
});

describe('TopBar', () => {
  it('renders brand and transport controls', () => {
    render(<TopBar />);
    expect(screen.getByText('BeatHouse')).toBeTruthy();
    expect(screen.getByLabelText('Play / Stop')).toBeTruthy();
    expect(screen.getByLabelText('Rewind')).toBeTruthy();
    expect(screen.getByLabelText('Record')).toBeTruthy();
  });

  it('toggles transport on play click', () => {
    render(<TopBar />);
    fireEvent.click(screen.getByLabelText('Play / Stop'));
    expect(vi.mocked(engineActions.toggleTransport)).toHaveBeenCalled();
  });

  it('sends rewind and record transport commands', () => {
    render(<TopBar />);
    fireEvent.click(screen.getByLabelText('Rewind'));
    expect(vi.mocked(engineActions.transport)).toHaveBeenCalledWith('rewind');
    fireEvent.click(screen.getByLabelText('Record'));
    expect(vi.mocked(engineActions.transport)).toHaveBeenCalledWith('record');
  });

  it('switches program mode from the drum badge', () => {
    render(<TopBar />);
    const button = screen.getByLabelText('Program mode drum. Click to switch.');
    expect(button.textContent).toContain('drum');
    fireEvent.click(button);
    expect(vi.mocked(engineActions.setProgramMode)).toHaveBeenCalledWith('sample');
  });

  it('shows the loaded sample name and chop mode in the title', () => {
    act(() => {
      applyEvent({
        type: 'SAMPLE_LOADED',
        sample: { id: 's1', name: 'break.wav', frames: 44100, channels: 2, sampleRate: 44100 },
      });
    });
    render(<TopBar />);
    expect(screen.getByText('break.wav')).toBeTruthy();
    expect(screen.getByText('break.wav').getAttribute('title')).toContain('chop');
  });

  it('covers the quick production buttons', () => {
    render(<TopBar />);
    fireEvent.click(screen.getByLabelText('Tap tempo'));
    expect(vi.mocked(engineActions.tapTempo)).toHaveBeenCalledTimes(1);
    fireEvent.click(screen.getByLabelText('Save project'));
    expect(vi.mocked(engineActions.saveProject)).toHaveBeenCalledTimes(1);
    fireEvent.click(screen.getByLabelText('Open FX'));
    expect(vi.mocked(engineActions.selectWorkspace)).toHaveBeenCalledWith('fx');
    fireEvent.click(screen.getByLabelText('Import sample'));
    expect(vi.mocked(engineActions.importSample)).toHaveBeenCalledTimes(1);
  });

  it('toggles the UI-local metronome and persists it', () => {
    render(<TopBar />);
    const met = screen.getByLabelText('Metronome click');
    expect(met.getAttribute('aria-pressed')).toBe('false');
    fireEvent.click(met);
    expect(met.getAttribute('aria-pressed')).toBe('true');
    expect(localStorage.getItem('mpc-metronome-on')).toBe('1');
    fireEvent.click(met);
    expect(localStorage.getItem('mpc-metronome-on')).toBe('0');
  });

  it('quantizes the active pattern from the quick action', () => {
    render(<TopBar />);
    fireEvent.click(screen.getByLabelText('Quick quantize pattern to 16ths'));
    expect(vi.mocked(engineActions.quantizePattern)).toHaveBeenCalledWith('pat-1', 0.25, 1);
  });

  it('creates a new pattern on the selected mixer channel', () => {
    render(<TopBar />);
    fireEvent.click(screen.getByLabelText('New pattern'));
    expect(vi.mocked(engineActions.upsertPattern)).toHaveBeenCalledTimes(1);
    const created = vi.mocked(engineActions.upsertPattern).mock.calls[0]?.[0];
    expect(created).toMatchObject({
      name: 'Pattern 2',
      lengthBeats: 16,
      channelId: 'ch-1',
      laneKind: 'drum',
      notes: [],
    });
    expect(vi.mocked(engineActions.selectPattern)).toHaveBeenCalledWith(created?.id);
    expect(vi.mocked(engineActions.setMixerChannel)).toHaveBeenCalledWith('ch-1', {
      source: 'Pattern 2',
    });
  });

  it('duplicates the active pattern with fresh note ids', () => {
    render(<TopBar />);
    fireEvent.click(screen.getByLabelText('Duplicate pattern'));
    expect(vi.mocked(engineActions.upsertPattern)).toHaveBeenCalledTimes(1);
    const copy = vi.mocked(engineActions.upsertPattern).mock.calls[0]?.[0];
    expect(copy?.name).toBe('Pattern 1 Copy');
    expect(copy?.id).not.toBe('pat-1');
    expect(copy?.notes).toHaveLength(8);
    expect(copy?.notes[0]?.id).not.toBe('n1');
    expect(vi.mocked(engineActions.selectPattern)).toHaveBeenCalledWith(copy?.id);
  });

  it('enables undo only after the active pattern notes change', () => {
    render(<TopBar />);
    const undo = screen.getByLabelText('Undo pattern edit') as HTMLButtonElement;
    expect(undo.disabled).toBe(true);

    act(() => {
      const state = getState().sequencer;
      const patterns = state.patterns.map((p) =>
        p.id !== 'pat-1'
          ? p
          : { ...p, notes: p.notes.map((n, i) => (i === 0 ? { ...n, velocity: 40 } : n)) },
      );
      applyEvent({ type: 'SEQUENCER_STATE', sequencer: { ...state, patterns } });
    });

    const undoAfter = screen.getByLabelText('Undo pattern edit') as HTMLButtonElement;
    expect(undoAfter.disabled).toBe(false);
    fireEvent.click(undoAfter);
    expect(vi.mocked(engineActions.selectPattern)).toHaveBeenCalledWith('pat-1');
    expect(vi.mocked(engineActions.setPatternNotes)).toHaveBeenCalledWith('pat-1', expect.any(Array));

    const redo = screen.getByLabelText('Redo pattern edit') as HTMLButtonElement;
    expect(redo.disabled).toBe(false);
    fireEvent.click(redo);
    expect(vi.mocked(engineActions.setPatternNotes)).toHaveBeenCalledTimes(2);
  });

  it('keeps quick actions disabled when there is no pattern', () => {
    act(() => {
      const state = getState().sequencer;
      applyEvent({
        type: 'SEQUENCER_STATE',
        sequencer: {
          ...state,
          patterns: [],
          selectedPatternId: null,
          clips: [],
        },
      });
      applyEvent({
        type: 'TRANSPORT_STATE',
        state: { ...getState().transport, activePatternId: '' },
      });
    });
    render(<TopBar />);
    expect((screen.getByLabelText('Quick quantize pattern to 16ths') as HTMLButtonElement).disabled).toBe(true);
    expect((screen.getByLabelText('Duplicate pattern') as HTMLButtonElement).disabled).toBe(true);
    fireEvent.click(screen.getByLabelText('New pattern'));
    // No mixer channel lookup is skipped: channel 1 still exists and gets the source.
    expect(vi.mocked(engineActions.upsertPattern)).toHaveBeenCalledTimes(1);
  });

  it('renders memory danger state near the cap', () => {
    act(() => {
      applyEvent({
        type: 'MEMORY',
        memory: { liveBytes: 31 * 1024 * 1024, liveCap: 32 * 1024 * 1024, slotsUsed: 4, slotsCap: 128 },
      });
    });
    const { container } = render(<TopBar />);
    const meter = container.querySelector('.seg-meter');
    expect(meter).toBeTruthy();
    expect(meter?.querySelectorAll('span')).toHaveLength(24);
  });

  it('hides every optional chrome section from preferences', () => {
    setSectionVisible('chrome.transport', false);
    setSectionVisible('chrome.program', false);
    setSectionVisible('chrome.readouts', false);
    setSectionVisible('chrome.memory', false);
    setSectionVisible('chrome.import', false);
    render(<TopBar />);
    expect(screen.queryByLabelText('Play / Stop')).toBeNull();
    expect(screen.queryByLabelText('Program mode drum. Click to switch.')).toBeNull();
    expect(screen.queryByText('BPM')).toBeNull();
    expect(screen.queryByLabelText('Import sample')).toBeNull();
  });

  it('hides the transport cluster but keeps program mode', () => {
    setSectionVisible('chrome.transport', false);
    render(<TopBar />);
    expect(screen.queryByLabelText('Play / Stop')).toBeNull();
    expect(screen.getByLabelText('Program mode drum. Click to switch.')).toBeTruthy();
  });
});

describe('LeftRail', () => {
  it('renders workspace nav with Editor and Settings', () => {
    render(<LeftRail />);
    expect(screen.getByLabelText('Editor')).toBeTruthy();
    expect(screen.getByLabelText('Settings')).toBeTruthy();
  });

  it('selects workspace on click', () => {
    render(<LeftRail />);
    fireEvent.click(screen.getByLabelText('Mixer'));
    expect(vi.mocked(engineActions.selectWorkspace)).toHaveBeenCalledWith('mixer');
  });

  it('shows Alt+number hints matching App shortcut order', () => {
    render(<LeftRail />);
    // Beat-path order: Find first, sound design last.
    expect(screen.getByLabelText('Browser').getAttribute('title')).toBe('Browser (Alt+1)');
    expect(screen.getByLabelText('Editor').getAttribute('title')).toBe('Editor (Alt+2)');
    expect(screen.getByLabelText('Mixer').getAttribute('title')).toBe('Mixer (Alt+6)');
  });

  it('collapses and expands the rail', () => {
    render(<LeftRail />);
    const toggle = screen.getByLabelText('Collapse workspace rail');
    expect(screen.getByText('5')).toBeTruthy();
    fireEvent.click(toggle);
    expect(screen.getByLabelText('Expand workspace rail')).toBeTruthy();
    expect(screen.queryByText('5')).toBeNull();
    fireEvent.click(screen.getByLabelText('Expand workspace rail'));
    expect(screen.getByLabelText('Collapse workspace rail')).toBeTruthy();
  });

  it('marks the active workspace and settings', () => {
    render(<LeftRail />);
    expect(screen.getByLabelText('Editor').getAttribute('aria-current')).toBe('page');
    expect(screen.getByLabelText('Settings').getAttribute('aria-current')).toBeNull();
    fireEvent.click(screen.getByLabelText('Settings'));
    expect(vi.mocked(engineActions.selectWorkspace)).toHaveBeenCalledWith('settings');
  });
});

describe('StatusBar', () => {
  it('renders engine status footer', () => {
    const { container } = render(<StatusBar />);
    expect(container.querySelector('footer')).toBeTruthy();
    expect(container.textContent).toMatch(/engine|mock/);
  });

  it('shows the error banner and dismisses it', () => {
    act(() => {
      applyEvent({ type: 'ERROR', code: 'BOOM', message: 'engine exploded' });
    });
    render(<StatusBar />);
    expect(screen.getByRole('status').textContent).toContain('BOOM: engine exploded');
    fireEvent.click(screen.getByText('dismiss'));
    expect(vi.mocked(engineActions.clearError)).toHaveBeenCalledTimes(1);
  });
});
