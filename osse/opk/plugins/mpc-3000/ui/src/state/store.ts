import { palette } from '../lib/palette';
import { useCallback, useRef, useSyncExternalStore } from 'react';
import type {
  BankId,
  EngineEvent,
  FxChains,
  MemoryState,
  MidiState,
  MixerChannelState,
  MixerState,
  NotationReport,
  SessionPlayerResultEvent,
  PadState,
  Pattern,
  PerformanceState,
  PluginHostState,
  ProgramMode,
  ProjectState,
  SampleInfo,
  SequencerState,
  ReceivedEvent,
  Slice,
  SynthState,
  TransportState,
  Vst3ParamInfo,
  WorkspaceId,
} from '../types/protocol';
import { PROTOCOL_VERSION, defaultParameterValues } from '../types/protocol';

export interface EngineState {
  ready: boolean;
  bridgeMode: 'native' | 'mock';
  params: Record<string, number>;
  transport: TransportState;
  performance: PerformanceState;
  project: ProjectState;
  sample: SampleInfo | null;
  sampleUndoDepth: number;
  sampleRedoDepth: number;
  slices: Slice[];
  candidates: Slice[] | null;
  pads: PadState[];
  /** Currently sounding MIDI notes reported by engine (event-driven). */
  activeNotes: number[];
  /** Active sequencer note IDs from playback events (event-driven). */
  activePlaybackNoteIds: string[];
  memory: MemoryState;
  pluginHost: PluginHostState;
  midi: MidiState;
  sequencer: SequencerState;
  mixer: MixerState;
  fx: FxChains;
  synths: SynthState;
  vst3Params: Record<string, Vst3ParamInfo[]>;
  machineSeq: number;
  selectedSlice: number | null;
  selectedPad: number;
  workspace: WorkspaceId;
  notationReport: NotationReport | null;
  notationPatternId: string | null;
  sessionPlayerResult: SessionPlayerResultEvent | null;
  error: string | null;
  /**
   * Set once, on the first event whose envelope version differs from ours.
   * A skewed host keeps sending, so later mismatches must not overwrite the
   * first — it is the one that explains the state the user is looking at.
   */
  protocolMismatch: { expected: string; received: string } | null;
}

function createDefaultSequencer(): SequencerState {
  const pattern: Pattern = {
    id: 'pat-1',
    name: 'Pattern 1',
    color: palette['console-metal'],
    lengthBeats: 16,
    channelId: 'drums',
    laneKind: 'drum',
    notes: [
      { id: 'n1', pitch: 0, startBeat: 0, lengthBeat: 0.25, velocity: 110 },
      { id: 'n2', pitch: 4, startBeat: 1, lengthBeat: 0.25, velocity: 95 },
      { id: 'n3', pitch: 8, startBeat: 2, lengthBeat: 0.25, velocity: 105 },
      { id: 'n4', pitch: 4, startBeat: 3, lengthBeat: 0.25, velocity: 90 },
      { id: 'n5', pitch: 0, startBeat: 4, lengthBeat: 0.25, velocity: 108 },
      { id: 'n6', pitch: 4, startBeat: 5, lengthBeat: 0.25, velocity: 96 },
      { id: 'n7', pitch: 8, startBeat: 6, lengthBeat: 0.25, velocity: 104 },
      { id: 'n8', pitch: 12, startBeat: 7, lengthBeat: 0.25, velocity: 88 },
    ],
  };
  const trackColors = [
    palette['danger'], palette['accent'], palette['cyan'], palette['console-blue-hi'],
    palette['violet'], palette['ok'], palette['rose'], palette['console-paper-2'],
  ];
  return {
    patterns: [pattern],
    clips: [{ id: 'clip-1', patternId: pattern.id, trackIndex: 0, startBeat: 0, lengthBeat: 16, offsetBeat: 0 }],
    tracks: trackColors.map((color, i) => ({
      id: `track-${i + 1}`,
      name: `Track ${i + 1}`,
      color,
      mixerChannel: i,
    })),
    trackCount: 8,
    selectedPatternId: pattern.id,
    selectedClipId: 'clip-1',
    snapBeat: 0.25,
    sections: [],
    arrangements: [],
  };
}

function createDefaultMixer(): MixerState {
  const mk = (id: string, name: string, color: string, source: string, gainDb = 0, insertCount = 4): MixerChannelState => ({
    id, name, color, source, gainDb, pan: 0, mute: false, solo: false,
    insertBypass: false, eqBypass: false, sendA: 0, sendB: 0, peakL: 0, peakR: 0, rmsL: 0, rmsR: 0,
    inserts: Array.from({ length: insertCount }, (_, i) => ({ id: `${id}-ins-${i + 1}`, name: 'Empty', enabled: true })),
  });
  return {
    channels: [
      mk('ch-1', 'Kick', palette['border'], 'Pad A01', -1.5),
      mk('ch-2', 'Snare', palette['console-metal'], 'Pad A02', -2),
      mk('ch-3', 'Hat', palette['cyan'], 'Pad A03', -6),
      mk('ch-4', 'Perc', palette['cyan'], 'Pad A04', -8),
      mk('ch-5', 'Sample', palette['lcd'], 'Program', -3),
      mk('ch-6', 'Synth', palette['cyan'], 'Pattern', -4),
      mk('ch-7', 'Vox', palette['console-green-hi'], 'Bus In', -6),
      mk('ch-8', 'FX Ret', palette['console-blue-lo'], 'Return', -10),
    ],
    buses: [mk('bus-a', 'Bus A', palette['console-metal'], 'Bus', -2, 2), mk('bus-b', 'Bus B', palette['lcd'], 'Bus', -3, 2)],
    master: {
      ...mk('master', 'Master', palette['cyan'], 'Stereo Out', 0, 2),
      inserts: [
        { id: 'master-ins-1', name: 'Master', enabled: true },
        { id: 'master-ins-2', name: 'Mixology', enabled: true },
      ],
    },
    selectedChannelId: 'ch-1',
  };
}

function createDefaultSynths(): SynthState {
  return {
    activeSynthId: 'chipstring',
    synths: [
      { id: 'chipstring', name: 'ChipString', type: 'builtin', vendor: 'BeatHouse', active: true, features: ['chiptune-osc', 'waveguide-string', 'fx', 'modulation', 'presets'], patchName: 'Init', params: [] },
    ],
  };
}

const initialState: EngineState = {
  ready: false,
  bridgeMode: 'mock',
  protocolMismatch: null,
  params: defaultParameterValues(),
  transport: {
    playing: false,
    recording: false,
    positionBeats: 0,
    tempo: 92,
    swing: 54,
    sequence: 1,
    playMode: 'pattern',
    activePatternId: 'pat-1',
    queuedPatternId: null,
    loopEnabled: true,
    loopStartBeat: 0,
    loopEndBeat: 16,
  },
  performance: {
    noteRepeatEnabled: false,
    noteRepeatRate: '1/16',
    noteRepeatLatch: false,
    halfLevel: false,
    fullLevel: false,
    sixteenLevelsMode: 'off',
    sixteenLevelsPad: 0,
    padMuteMode: false,
    mutedPads: [],
  },
  project: {
    name: 'Untitled',
    sampleId: null,
    bank: 'A',
    startPad: 0,
    chopMode: 'threshold',
    programMode: 'drum',
  },
  sample: null,
  sampleUndoDepth: 0,
  sampleRedoDepth: 0,
  slices: [],
  candidates: null,
  pads: Array.from({ length: 128 }, (_, pad) => ({ pad, active: false, voices: 0, sliceIndex: null })),
  activeNotes: [],
  activePlaybackNoteIds: [],
  memory: { liveBytes: 0, liveCap: 32 * 1024 * 1024, slotsUsed: 0, slotsCap: 128 },
  pluginHost: { scanned: false, scanning: false, scanProgress: 0, plugins: [], hosted: [] },
  midi: { learning: false, project: [], global: [] },
  sequencer: createDefaultSequencer(),
  mixer: createDefaultMixer(),
  fx: { master: [], auxA: [], auxB: [] },
  synths: createDefaultSynths(),
  vst3Params: {},
  machineSeq: 0,
  selectedSlice: null,
  selectedPad: 0,
  workspace: 'editor',
  notationReport: null,
  notationPatternId: null,
  sessionPlayerResult: null,
  error: null,
};

let state: EngineState = initialState;
const listeners = new Set<() => void>();

function commit(next: EngineState): void {
  state = next;
  for (const listener of listeners) listener();
}

export function getState(): EngineState {
  return state;
}

export function subscribe(listener: () => void): () => void {
  listeners.add(listener);
  return () => {
    listeners.delete(listener);
  };
}

/**
 * Selector hook.
 *
 * IMPORTANT: the selector must return a primitive or an existing reference from
 * state (e.g. `s => s.slices`), never a freshly-built array — the store compares
 * by identity to decide whether to re-render.
 */
export function useEngineState<T>(selector: (s: EngineState) => T): T {
  const cache = useRef<{ value: T } | null>(null);

  const getSnapshot = useCallback(() => {
    const next = selector(state);
    if (cache.current !== null && Object.is(cache.current.value, next)) {
      return cache.current.value;
    }
    cache.current = { value: next };
    return next;
  }, [selector]);

  return useSyncExternalStore(subscribe, getSnapshot, getSnapshot);
}

// ---------------------------------------------------------------------------
// State transitions
// ---------------------------------------------------------------------------

export function applyEvent(event: ReceivedEvent): void {
  // The host stamps every event with the protocol it was built for. When that
  // disagrees with ours, the fields below may mean something else entirely, so
  // record it for the banner instead of letting the UI quietly misread them.
  if (
    event.protocolVersion !== undefined &&
    event.protocolVersion !== PROTOCOL_VERSION &&
    state.protocolMismatch === null
  ) {
    commit({
      ...state,
      protocolMismatch: { expected: PROTOCOL_VERSION, received: event.protocolVersion },
    });
  }

  switch (event.type) {
    case 'SNAPSHOT':
      commit({
        ...state,
        ready: true,
        params: event.params,
        transport: event.transport,
        performance: event.performance ?? state.performance,
        project: event.project,
        sample: event.sample,
        sampleUndoDepth: event.sample?.undoDepth ?? 0,
        sampleRedoDepth: event.sample?.redoDepth ?? 0,
        slices: event.slices,
        pads: event.pads,
        memory: event.memory,
        sequencer: event.sequencer,
        mixer: (event.mixer.channels.length === 0 && state.mixer.channels.length > 0) ? state.mixer : event.mixer,
        fx: event.fx ?? state.fx,
        synths: event.synths ?? state.synths,
        pluginHost: event.pluginHost ?? state.pluginHost,
        midi: event.midi
          ? { ...event.midi, autoMap: state.midi.autoMap, autoMapRevert: state.midi.autoMapRevert }
          : state.midi,
        selectedSlice: state.selectedSlice ?? event.slices[0]?.index ?? null,
        activeNotes: [],
        activePlaybackNoteIds: [],
        error: null,
      });
      break;

    case 'PARAM_CHANGED':
      commit({ ...state, params: { ...state.params, [event.id]: event.value } });
      break;

    case 'TRANSPORT_STATE': {
      const playing = event.state.playing;
      const patternChanged = event.state.activePatternId !== state.transport.activePatternId;
      const activePlaybackNoteIds = ((!playing || patternChanged) && state.activePlaybackNoteIds.length > 0) ? [] : state.activePlaybackNoteIds;
      commit({ ...state, transport: event.state, activePlaybackNoteIds });
      break;
    }

    case 'PERFORMANCE_STATE':
      commit({ ...state, performance: event.performance });
      break;

    case 'PROJECT_STATE':
      commit({ ...state, project: event.project });
      break;

    case 'PLUGIN_HOST_STATE':
      commit({ ...state, pluginHost: event.state });
      break;

    case 'PAD_STATE':
      commit({
        ...state,
        pads: state.pads.map((pad) =>
          pad.pad === event.pad ? { ...pad, active: event.active, voices: event.voices } : pad,
        ),
      });
      break;

    case 'ACTIVE_NOTES': {
      const prev = state.activeNotes;
      const next = event.notes;
      const same = prev.length === next.length && prev.every((n, i) => n === next[i]);
      if (!same) commit({ ...state, activeNotes: next });
      break;
    }

    case 'SEQUENCER_PLAYBACK': {
      const noteId = event.noteId;
      const prev = state.activePlaybackNoteIds;
      if (!noteId) {
        if (!event.on && prev.length > 0) commit({ ...state, activePlaybackNoteIds: [] });
        break;
      }
      if (event.on) {
        if (prev.includes(noteId)) break;
        commit({ ...state, activePlaybackNoteIds: [...prev, noteId] });
      } else {
        const idx = prev.indexOf(noteId);
        if (idx < 0) break;
        const next = prev.slice();
        next.splice(idx, 1);
        commit({ ...state, activePlaybackNoteIds: next });
      }
      break;
    }

    case 'SLICE_CANDIDATES':
      commit({
        ...state,
        candidates: event.slices,
        slices: event.slices,
        selectedSlice: event.slices[event.slices.length - 1]?.index ?? null,
        project: { ...state.project, chopMode: event.mode },
      });
      break;

    case 'SLICES_UPDATED':
      commit({ ...state, slices: event.slices, candidates: null });
      break;

    case 'ZERO_CROSSING_RESULT':
      if (typeof window !== 'undefined') {
        window.dispatchEvent(new CustomEvent('mpc:zero-crossing', { detail: { frame: event.frame, snappedFrame: event.snappedFrame, target: event.target } }));
      }
      break;

    case 'NOTATION_ANALYSIS':
      commit({ ...state, notationReport: event.report ?? null, notationPatternId: event.patternId || null });
      break;

    case 'SESSION_PLAYER_RESULT':
      commit({ ...state, sessionPlayerResult: event });
      break;

    case 'SAMPLE_LOADED':
      commit({
        ...state,
        sample: event.sample,
        sampleUndoDepth: event.sample.undoDepth ?? 0,
        sampleRedoDepth: event.sample.redoDepth ?? 0,
        project: { ...state.project, sampleId: event.sample.id },
      });
      break;

    case 'MEMORY':
      commit({ ...state, memory: event.memory });
      break;

    case 'MACHINE_FRAME':
      commit({ ...state, machineSeq: event.seq });
      break;

    case 'SEQUENCER_STATE':
      commit({ ...state, sequencer: event.sequencer });
      break;

    case 'MIXER_STATE':
      commit({ ...state, mixer: event.mixer });
      break;

    case 'SYNTH_STATE':
      commit({ ...state, synths: event.synths });
      break;

    case 'VST3_PARAMS':
      commit({
        ...state,
        vst3Params: { ...state.vst3Params, [event.instanceId]: event.params },
      });
      break;

    case 'MIDI_MAPPING_STATE':
      commit({ ...state, midi: { ...event.state, autoMap: state.midi.autoMap, autoMapRevert: state.midi.autoMapRevert } });
      break;

    case 'MIDI_AUTO_MAP_RESULT':
      commit({
        ...state,
        midi: {
          ...state.midi,
          autoMap: {
            target: event.target,
            added: event.added,
            template: event.template,
            conflicts: event.conflicts,
            replaced: event.replaced,
          },
          autoMapRevert: undefined,
        },
      });
      break;

    case 'MIDI_AUTO_MAP_REVERTED':
      commit({
        ...state,
        midi: {
          ...state.midi,
          autoMapRevert: { target: event.target, removed: event.removed },
        },
      });
      break;

    case 'MPC_IMPORT_RESULT':
      commit({
        ...state,
        error: event.ok
          ? (event.warnings.length > 0 ? `MPC import: ${event.warnings.slice(0, 3).join(' · ')}` : null)
          : `MPC import: ${event.message}`,
      });
      break;

    case 'MPC_EXPORT_RESULT':
      commit({ ...state, error: event.ok ? null : `MPC export: ${event.message}` });
      break;

    case 'MIXER_METERS': {
      const update = (ch: MixerChannelState): MixerChannelState => {
        const m = event.meters[ch.id];
        return m ? { ...ch, peakL: m.peakL, peakR: m.peakR, rmsL: m.rmsL ?? ch.rmsL, rmsR: m.rmsR ?? ch.rmsR, spectrum: m.spectrum ?? ch.spectrum, correlation: m.correlation ?? ch.correlation } : ch;
      };
      commit({
        ...state,
        mixer: {
          ...state.mixer,
          channels: state.mixer.channels.map(update),
          buses: state.mixer.buses.map(update),
          master: update(state.mixer.master),
        },
      });
      break;
    }

    case 'PROJECT_SNAPSHOT':
      if (typeof window !== 'undefined') {
        (window as any).__MPC_LAST_PROJECT_SNAPSHOT__ = event.payload;
        window.dispatchEvent(new CustomEvent('mpc:project-snapshot', { detail: event.payload }));
      }
      break;

    case 'PROJECT_LOADED':
      commit({ ...state, error: event.ok ? null : `PROJECT_LOAD: ${event.message ?? 'failed'}` });
      break;

    case 'BROWSER_MANIFEST':
      window.dispatchEvent(new CustomEvent('mpc:browser-manifest', { detail: event }));
      break;

    case 'SAMPLE_FX_STATE':
      window.dispatchEvent(new CustomEvent('mpc:sample-fx-state', { detail: event }));
      break;

    case 'ERROR':
      commit({ ...state, error: `${event.code}: ${event.message}` });
      break;

    case 'ACK':
      break;
  }
}

export function setBridgeMode(mode: 'native' | 'mock'): void {
  if (state.bridgeMode !== mode) commit({ ...state, bridgeMode: mode });
}

export function setWorkspace(workspace: WorkspaceId): void {
  if (state.workspace !== workspace) commit({ ...state, workspace });
}

export function selectSlice(index: number | null): void {
  if (state.selectedSlice !== index) commit({ ...state, selectedSlice: index });
}

export function selectPad(pad: number): void {
  if (state.selectedPad !== pad) commit({ ...state, selectedPad: pad });
}

export function setBank(bank: BankId): void {
  if (state.project.bank !== bank) commit({ ...state, project: { ...state.project, bank } });
}

export function setProgramMode(programMode: ProgramMode): void {
  if (state.project.programMode !== programMode) {
    commit({ ...state, project: { ...state.project, programMode } });
  }
}

/** Local echo for drags: keeps the waveform responsive before C++ replies. */
export function setLocalSlices(slices: Slice[]): void {
  commit({ ...state, slices });
}

export function clearError(): void {
  if (state.error !== null) commit({ ...state, error: null });
}

export function selectMixerChannel(channelId: string): void {
  if (state.mixer.selectedChannelId !== channelId) {
    commit({ ...state, mixer: { ...state.mixer, selectedChannelId: channelId } });
  }
}

export function setMixerChannelLocal(
  channelId: string,
  patch: Partial<Pick<MixerChannelState, 'name' | 'source' | 'color' | 'gainDb' | 'pan' | 'mute' | 'solo' | 'insertBypass' | 'eqBypass' | 'sendA' | 'sendB' | 'inserts'>>,
): void {
  const apply = (ch: MixerChannelState) => (ch.id === channelId ? { ...ch, ...patch } : ch);
  commit({
    ...state,
    mixer: {
      ...state.mixer,
      channels: state.mixer.channels.map(apply),
      buses: state.mixer.buses.map(apply),
      master: state.mixer.master.id === channelId ? { ...state.mixer.master, ...patch } : state.mixer.master,
    },
  });
}
