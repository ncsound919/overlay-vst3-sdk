// @vitest-environment jsdom
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { PROTOCOL_VERSION, type EngineEvent, type TransportState } from '../types/protocol';

type StoreModule = typeof import('./store');

let store: StoreModule;

// Each test gets a fresh module instance because the store is module-level
// state. `vi.resetModules()` + dynamic import is the supported way to do that.
beforeEach(async () => {
  vi.resetModules();
  store = await import('./store');
});

const transport = (overrides: Partial<TransportState> = {}): TransportState => ({
  playing: false,
  recording: false,
  positionBeats: 0,
  tempo: 120,
  swing: 50,
  sequence: 1,
  playMode: 'pattern',
  activePatternId: 'pat-1',
  loopEnabled: false,
  loopStartBeat: 0,
  loopEndBeat: 16,
  ...overrides,
});

describe('protocol version', () => {
  const snapshot = (base: ReturnType<typeof store.getState>) => ({
    type: 'SNAPSHOT' as const,
    params: {},
    transport: transport(),
    project: base.project,
    sample: null,
    slices: [],
    pads: base.pads,
    memory: base.memory,
    sequencer: base.sequencer,
    mixer: base.mixer,
  });

  it('records a mismatch with both versions', () => {
    const base = store.getState();
    store.applyEvent({ ...snapshot(base), protocolVersion: '0.9.0' });
    expect(store.getState().protocolMismatch).toEqual({
      expected: PROTOCOL_VERSION,
      received: '0.9.0',
    });
  });

  it('keeps the first mismatch when a skewed host keeps sending', () => {
    const base = store.getState();
    store.applyEvent({ ...snapshot(base), protocolVersion: '0.9.0' });
    store.applyEvent({ ...snapshot(base), protocolVersion: '0.8.0' });
    expect(store.getState().protocolMismatch?.received).toBe('0.9.0');
  });

  it('ignores a matching version and events with no envelope', () => {
    const base = store.getState();
    store.applyEvent({ ...snapshot(base), protocolVersion: PROTOCOL_VERSION });
    store.applyEvent({ type: 'TRANSPORT_STATE', state: transport({ tempo: 100 }) });
    expect(store.getState().protocolMismatch).toBeNull();
  });
});

describe('initial state', () => {
  it('starts on the editor workspace with a full pad bank', () => {
    const state = store.getState();
    expect(state.workspace).toBe('editor');
    expect(state.ready).toBe(false);
    expect(state.pads).toHaveLength(128);
    expect(state.pads[0]).toMatchObject({ pad: 0, active: false, voices: 0 });
    expect(state.sequencer.patterns.length).toBeGreaterThan(0);
    expect(Object.keys(state.params).length).toBeGreaterThan(100);
  });
});

describe('subscriptions', () => {
  it('notifies listeners and stops after unsubscribe', () => {
    const listener = vi.fn();
    const unsubscribe = store.subscribe(listener);
    store.selectPad(7);
    expect(listener).toHaveBeenCalledTimes(1);
    unsubscribe();
    store.selectPad(8);
    expect(listener).toHaveBeenCalledTimes(1);
  });

  it('does not notify when a value is unchanged', () => {
    const listener = vi.fn();
    const unsubscribe = store.subscribe(listener);
    store.setWorkspace('editor'); // already selected
    store.setBank('A'); // already selected
    store.selectMixerChannel('ch-1'); // already selected
    store.clearError(); // no banner to clear
    expect(listener).not.toHaveBeenCalled();
    unsubscribe();
  });
});

describe('local navigation', () => {
  it('updates workspace, pad, slice, bank and program mode', () => {
    store.setWorkspace('mixer');
    store.selectPad(9);
    store.selectSlice(3);
    store.setBank('C');
    store.setProgramMode('sample');
    const state = store.getState();
    expect(state.workspace).toBe('mixer');
    expect(state.selectedPad).toBe(9);
    expect(state.selectedSlice).toBe(3);
    expect(state.project.bank).toBe('C');
    expect(state.project.programMode).toBe('sample');
  });

  it('patches a mixer channel without touching its siblings', () => {
    const before = store.getState().mixer;
    store.setMixerChannelLocal('ch-2', { name: 'Snare Top', gainDb: -4.5, mute: true });
    const after = store.getState().mixer;
    const patched = after.channels.find((c) => c.id === 'ch-2');
    expect(patched).toMatchObject({ name: 'Snare Top', gainDb: -4.5, mute: true });
    expect(after.channels.find((c) => c.id === 'ch-1')).toBe(before.channels[0]);
    expect(after.master).toBe(before.master);
  });

  it('patches the master strip by id', () => {
    store.setMixerChannelLocal('master', { gainDb: -2 });
    expect(store.getState().mixer.master.gainDb).toBe(-2);
    expect(store.getState().mixer.channels[0].gainDb).not.toBe(-2);
  });
});

describe('engine events', () => {
  it('merges PARAM_CHANGED without dropping other parameters', () => {
    const otherBefore = store.getState().params['program.transpose'];
    store.applyEvent({ type: 'PARAM_CHANGED', id: 'master.gain', value: 0.75, origin: 'ui' });
    const params = store.getState().params;
    expect(params['master.gain']).toBe(0.75);
    expect(params['program.transpose']).toBe(otherBefore);
  });

  it('replaces transport state', () => {
    store.applyEvent({ type: 'TRANSPORT_STATE', state: transport({ tempo: 133, playing: true }) });
    expect(store.getState().transport).toMatchObject({ tempo: 133, playing: true });
  });

  it('updates only the addressed pad', () => {
    const before = store.getState().pads;
    store.applyEvent({ type: 'PAD_STATE', pad: 4, active: true, voices: 3 });
    const pads = store.getState().pads;
    expect(pads[4]).toMatchObject({ pad: 4, active: true, voices: 3 });
    expect(pads[0]).toBe(before[0]);
    expect(pads[5]).toBe(before[5]);
  });

  it('selects the last slice when candidates arrive', () => {
    store.applyEvent({
      type: 'SLICE_CANDIDATES',
      sampleId: 'sample-1',
      mode: 'threshold',
      slices: [
        { index: 0, startFrame: 0, endFrame: 1000, confidence: 1 },
        { index: 1, startFrame: 1000, endFrame: 2000, confidence: 0.8 },
      ],
    });
    const state = store.getState();
    expect(state.candidates).toHaveLength(2);
    expect(state.slices).toHaveLength(2);
    expect(state.selectedSlice).toBe(1);
    expect(state.project.chopMode).toBe('threshold');
  });

  it('sets and clears the error banner', () => {
    store.applyEvent({ type: 'ERROR', code: 'MIDI_PROFILE_EXPORT_NATIVE_ONLY', message: 'native only' });
    expect(store.getState().error).toContain('native only');
    store.clearError();
    expect(store.getState().error).toBeNull();
  });

  it('records auto-map results and preserves them across snapshots', () => {
    store.applyEvent({
      type: 'MIDI_AUTO_MAP_RESULT',
      target: 'vst3:synth-1',
      added: 4,
      template: 1,
      conflicts: 2,
      replaced: false,
    });
    expect(store.getState().midi.autoMap).toMatchObject({ target: 'vst3:synth-1', added: 4 });

    const base = store.getState();
    store.applyEvent({
      type: 'SNAPSHOT',
      params: {},
      transport: transport(),
      project: base.project,
      sample: null,
      slices: [],
      pads: base.pads,
      memory: base.memory,
      sequencer: base.sequencer,
      mixer: base.mixer,
      midi: { learning: false, project: [], global: [] },
    });
    expect(store.getState().midi.autoMap).toMatchObject({ target: 'vst3:synth-1', added: 4 });
  });

  it('accepts a snapshot and marks the engine ready', () => {
    const base = store.getState();
    const event: EngineEvent = {
      type: 'SNAPSHOT',
      params: { 'master.gain': 0.5 },
      transport: transport({ tempo: 128 }),
      project: { ...base.project, name: 'Snapshot Project' },
      sample: null,
      slices: [],
      pads: base.pads,
      memory: base.memory,
      sequencer: base.sequencer,
      mixer: base.mixer,
    };
    store.applyEvent(event);
    const state = store.getState();
    expect(state.ready).toBe(true);
    expect(state.transport.tempo).toBe(128);
    expect(state.project.name).toBe('Snapshot Project');
    expect(state.params).toEqual({ 'master.gain': 0.5 });
    expect(state.error).toBeNull();
  });

  it('keeps the current mixer when a snapshot has no channels', () => {
    const before = store.getState().mixer;
    const base = store.getState();
    store.applyEvent({
      type: 'SNAPSHOT',
      params: {},
      transport: transport(),
      project: base.project,
      sample: null,
      slices: [],
      pads: base.pads,
      memory: base.memory,
      sequencer: base.sequencer,
      mixer: { ...base.mixer, channels: [] },
    });
    expect(store.getState().mixer).toBe(before);
  });

  it('adopts engine FX chains from a snapshot', () => {
    const base = store.getState();
    store.applyEvent({
      type: 'SNAPSHOT',
      params: {},
      transport: transport(),
      project: base.project,
      sample: null,
      slices: [],
      pads: base.pads,
      memory: base.memory,
      sequencer: base.sequencer,
      mixer: base.mixer,
      fx: {
        master: [{ type: 'comp', bypass: false }, { type: 'sat', bypass: true }],
        auxA: [{ type: 'reverb', bypass: false }],
        auxB: [],
      },
    });
    const state = store.getState();
    expect(state.fx.master.map((slot) => slot.type)).toEqual(['comp', 'sat']);
    expect(state.fx.master[1].bypass).toBe(true);
    expect(state.fx.auxA).toHaveLength(1);
  });

  it('keeps the current FX chains when a snapshot omits them', () => {
    const before = store.getState().fx;
    const base = store.getState();
    store.applyEvent({
      type: 'SNAPSHOT',
      params: {},
      transport: transport(),
      project: base.project,
      sample: null,
      slices: [],
      pads: base.pads,
      memory: base.memory,
      sequencer: base.sequencer,
      mixer: base.mixer,
    });
    expect(store.getState().fx).toBe(before);
  });
});

describe('mixer and transport events', () => {
  it('replaces mixer state channels', () => {
    const base = store.getState();
    const mixer = { ...base.mixer, channels: [] };
    store.applyEvent({ type: 'MIXER_STATE', mixer });
    expect(store.getState().mixer.channels).toHaveLength(0);
    expect(store.getState().mixer.master.id).toBe('master');
  });

  it('clears playback note ids when transport stops', () => {
    store.applyEvent({
      type: 'SEQUENCER_PLAYBACK', on: true, pitch: 60, velocity: 100, isMelodic: true,
      pad: 0, sampleOffset: 0, absoluteSample: 0, beat: 0, patternId: 'pat-1', noteId: 'n-stop-1',
    });
    expect(store.getState().activePlaybackNoteIds).toContain('n-stop-1');
    store.applyEvent({ type: 'TRANSPORT_STATE', state: transport({ playing: false }) });
    expect(store.getState().activePlaybackNoteIds).toHaveLength(0);
  });

  it('clears playback note ids on pattern change while playing', () => {
    store.applyEvent({
      type: 'SEQUENCER_PLAYBACK', on: true, pitch: 60, velocity: 100, isMelodic: true,
      pad: 0, sampleOffset: 0, absoluteSample: 0, beat: 0, patternId: 'pat-1', noteId: 'n-pat-1',
    });
    store.applyEvent({ type: 'TRANSPORT_STATE', state: transport({ playing: true, activePatternId: 'pat-2' }) });
    expect(store.getState().activePlaybackNoteIds).toHaveLength(0);
  });

  it('keeps playback note ids when transport continues on the same pattern', () => {
    store.applyEvent({
      type: 'SEQUENCER_PLAYBACK', on: true, pitch: 60, velocity: 100, isMelodic: true,
      pad: 0, sampleOffset: 0, absoluteSample: 0, beat: 0, patternId: 'pat-1', noteId: 'n-keep-1',
    });
    store.applyEvent({ type: 'TRANSPORT_STATE', state: transport({ playing: true, activePatternId: 'pat-1' }) });
    expect(store.getState().activePlaybackNoteIds).toContain('n-keep-1');
  });

  it('patches only metered channels and keeps the rest identical', () => {
    const before = store.getState().mixer;
    const target = before.channels[0];
    store.applyEvent({
      type: 'MIXER_METERS',
      meters: { [target.id]: { peakL: 0.5, peakR: 0.25, rmsL: 0.1, rmsR: 0.2 } },
    });
    const after = store.getState().mixer;
    expect(after.channels[0]).toMatchObject({ peakL: 0.5, peakR: 0.25 });
    expect(after.channels[1]).toBe(before.channels[1]);
    expect(after.master).toBe(before.master);
  });
});

describe('note and playback tracking', () => {
  it('replaces active notes only when they change', () => {
    const before = store.getState();
    expect(before.activeNotes).toHaveLength(0);
    store.applyEvent({ type: 'ACTIVE_NOTES', notes: [60, 64] });
    const first = store.getState().activeNotes;
    expect(first).toEqual([60, 64]);
    store.applyEvent({ type: 'ACTIVE_NOTES', notes: [60, 64] });
    expect(store.getState().activeNotes).toBe(first);
    store.applyEvent({ type: 'ACTIVE_NOTES', notes: [60] });
    expect(store.getState().activeNotes).toEqual([60]);
  });

  it('adds and removes playback note ids without duplicates', () => {
    const on = (noteId: string, isOn: boolean) => ({
      type: 'SEQUENCER_PLAYBACK' as const, on: isOn, pitch: 60, velocity: 100, isMelodic: true,
      pad: 0, sampleOffset: 0, absoluteSample: 0, beat: 0, patternId: 'pat-1', noteId,
    });
    store.applyEvent(on('n-dup', true));
    store.applyEvent(on('n-dup', true));
    expect(store.getState().activePlaybackNoteIds.filter((id) => id === 'n-dup')).toHaveLength(1);
    store.applyEvent(on('n-other', true));
    expect(store.getState().activePlaybackNoteIds).toHaveLength(2);
    store.applyEvent(on('n-dup', false));
    expect(store.getState().activePlaybackNoteIds).toEqual(['n-other']);
    store.applyEvent(on('n-missing', false));
    expect(store.getState().activePlaybackNoteIds).toEqual(['n-other']);
  });

  it('clears all playback ids on empty note-off', () => {
    store.applyEvent({
      type: 'SEQUENCER_PLAYBACK', on: true, pitch: 60, velocity: 100, isMelodic: true,
      pad: 0, sampleOffset: 0, absoluteSample: 0, beat: 0, patternId: 'pat-1', noteId: 'n-clear-1',
    });
    store.applyEvent({
      type: 'SEQUENCER_PLAYBACK', on: false, pitch: 0, velocity: 0, isMelodic: false,
      pad: 0, sampleOffset: 0, absoluteSample: 0, beat: 0, patternId: 'pat-1', noteId: '',
    });
    expect(store.getState().activePlaybackNoteIds).toHaveLength(0);
  });
});

describe('local actions and remaining events', () => {
  it('selects the mixer channel and echoes local slices', () => {
    store.selectMixerChannel('ch-3');
    expect(store.getState().mixer.selectedChannelId).toBe('ch-3');
    const slices = [{ index: 0, startFrame: 0, endFrame: 10, confidence: 1 }];
    store.setLocalSlices(slices);
    expect(store.getState().slices).toEqual(slices);
  });

  it('sets bridge mode and slice selection', () => {
    store.setBridgeMode('native');
    expect(store.getState().bridgeMode).toBe('native');
    store.selectSlice(2);
    expect(store.getState().selectedSlice).toBe(2);
    store.selectSlice(null);
    expect(store.getState().selectedSlice).toBeNull();
  });

  it('stores notation and session player results', () => {
    store.applyEvent({ type: 'NOTATION_ANALYSIS', patternId: 'pat-1', report: null });
    expect(store.getState().notationReport).toBeNull();
    expect(store.getState().notationPatternId).toBe('pat-1');

    // A host that names no pattern clears the link instead of keeping the old one.
    store.applyEvent({ type: 'NOTATION_ANALYSIS', patternId: '', report: null });
    expect(store.getState().notationPatternId).toBeNull();
    const result = {
      type: 'SESSION_PLAYER_RESULT' as const, patternId: 'pat-1', seed: 7,
      styleArchetype: 'classic', motifId: 'm1', pushPullBeats: 0, chosenTake: 0,
      agentScores: [], takes: [],
    };
    store.applyEvent(result);
    expect(store.getState().sessionPlayerResult).toMatchObject({ seed: 7, motifId: 'm1' });
  });

  it('loads a sample and records machine frames', () => {
    store.applyEvent({
      type: 'SAMPLE_LOADED',
      sample: { id: 's-1', name: 'break.wav', frames: 100, channels: 2, sampleRate: 44100, undoDepth: 2, redoDepth: 1 },
    });
    const state = store.getState();
    expect(state.sample?.id).toBe('s-1');
    expect(state.project.sampleId).toBe('s-1');
    expect(state.sampleUndoDepth).toBe(2);
    expect(state.sampleRedoDepth).toBe(1);
    store.applyEvent({ type: 'MACHINE_FRAME', seq: 42 });
    expect(store.getState().machineSeq).toBe(42);
  });

  it('merges vst3 params and reports import/export outcomes', () => {
    store.applyEvent({ type: 'VST3_PARAMS', instanceId: 'i-1', params: [] });
    expect(store.getState().vst3Params['i-1']).toEqual([]);
    store.applyEvent({
      type: 'MPC_IMPORT_RESULT', ok: true, message: '', programs: 1, samples: 1,
      pads: 1, patterns: 1, notes: 1, warnings: ['w1', 'w2', 'w3', 'w4'],
    });
    expect(store.getState().error).toContain('w1');
    store.applyEvent({ type: 'MPC_EXPORT_RESULT', ok: false, message: 'boom', path: '', samples: 0, pads: 0, patterns: 0 });
    expect(store.getState().error).toBe('MPC export: boom');
    store.applyEvent({ type: 'PROJECT_LOADED', ok: false, message: 'bad' });
    expect(store.getState().error).toBe('PROJECT_LOAD: bad');
  });

  it('replaces slices and clears candidates on update', () => {
    store.applyEvent({
      type: 'SLICE_CANDIDATES', sampleId: 's-1', mode: 'threshold',
      slices: [{ index: 0, startFrame: 0, endFrame: 5, confidence: 1 }],
    });
    expect(store.getState().candidates).toHaveLength(1);
    const next = [{ index: 0, startFrame: 1, endFrame: 6, confidence: 0.5 }];
    store.applyEvent({ type: 'SLICES_UPDATED', sampleId: 's-1', slices: next });
    expect(store.getState().slices).toEqual(next);
    expect(store.getState().candidates).toBeNull();
  });
});

describe('events relayed to the window', () => {
  // These listeners sit on the shared jsdom window, so they have to come off
  // even when an assertion throws mid-test.
  const relays: Array<() => void> = [];
  const relayed = (name: string) => {
    const handler = vi.fn();
    window.addEventListener(name, handler);
    relays.push(() => window.removeEventListener(name, handler));
    return handler;
  };

  afterEach(() => {
    while (relays.length > 0) relays.pop()?.();
  });

  it('relays a zero-crossing result without rebuilding state', () => {
    const before = store.getState();
    const handler = relayed('mpc:zero-crossing');
    store.applyEvent({ type: 'ZERO_CROSSING_RESULT', frame: 100, snappedFrame: 104, target: 'slice-0' });
    expect(handler).toHaveBeenCalledTimes(1);
    expect((handler.mock.calls[0][0] as CustomEvent).detail).toEqual({
      frame: 100,
      snappedFrame: 104,
      target: 'slice-0',
    });
    // The waveform moves its marker from the event; the store itself stays put.
    expect(store.getState()).toBe(before);
  });

  it('keeps the last project snapshot reachable and relays it', () => {
    const handler = relayed('mpc:project-snapshot');
    store.applyEvent({ type: 'PROJECT_SNAPSHOT', payload: '{"name":"live"}' });
    expect(handler).toHaveBeenCalledTimes(1);
    expect((handler.mock.calls[0][0] as CustomEvent).detail).toBe('{"name":"live"}');
    // The browser reads the payload off the window, not out of React state.
    expect((window as any).__MPC_LAST_PROJECT_SNAPSHOT__).toBe('{"name":"live"}');
  });

  it('relays the browser manifest and sample FX state to their panels', () => {
    const manifest = relayed('mpc:browser-manifest');
    const fx = relayed('mpc:sample-fx-state');
    store.applyEvent({ type: 'BROWSER_MANIFEST', path: '/samples', manifest: { files: [] } });
    store.applyEvent({
      type: 'SAMPLE_FX_STATE', fxId: 've1', previewActive: false, editorOpen: true,
    });
    expect((manifest.mock.calls[0][0] as CustomEvent).detail).toMatchObject({ path: '/samples' });
    expect((fx.mock.calls[0][0] as CustomEvent).detail).toMatchObject({ fxId: 've1', editorOpen: true });
  });

  it('stays quiet on a host ack', () => {
    const listener = vi.fn();
    store.subscribe(listener);
    store.applyEvent({ type: 'ACK', refSeq: 12 });
    expect(listener).not.toHaveBeenCalled();
  });
});

describe('banner outcomes', () => {
  it('clears a previous import warning on a clean import', () => {
    store.applyEvent({
      type: 'MPC_IMPORT_RESULT', ok: true, message: '', programs: 1, samples: 1,
      pads: 1, patterns: 1, notes: 1, warnings: ['Pad A05 skipped'],
    });
    expect(store.getState().error).toContain('Pad A05 skipped');
    store.applyEvent({
      type: 'MPC_IMPORT_RESULT', ok: true, message: '', programs: 2, samples: 2,
      pads: 2, patterns: 2, notes: 2, warnings: [],
    });
    expect(store.getState().error).toBeNull();
  });

  it('reports a failed import with the host message', () => {
    store.applyEvent({
      type: 'MPC_IMPORT_RESULT', ok: false, message: 'unsupported version',
      programs: 0, samples: 0, pads: 0, patterns: 0, notes: 0, warnings: [],
    });
    expect(store.getState().error).toBe('MPC import: unsupported version');
  });

  it('clears the banner after a successful export and project load', () => {
    store.applyEvent({ type: 'ERROR', code: 'MIDI_PROFILE_EXPORT', message: 'native only' });
    store.applyEvent({
      type: 'MPC_EXPORT_RESULT', ok: true, message: '', path: 'C:/kit.mpc',
      samples: 1, pads: 1, patterns: 1,
    });
    expect(store.getState().error).toBeNull();

    store.applyEvent({ type: 'ERROR', code: 'MIDI_PROFILE_EXPORT', message: 'native only' });
    store.applyEvent({ type: 'PROJECT_LOADED', ok: true });
    expect(store.getState().error).toBeNull();

    // A failed load with no detail still has to say something.
    store.applyEvent({ type: 'PROJECT_LOADED', ok: false });
    expect(store.getState().error).toBe('PROJECT_LOAD: failed');
  });
});

describe('sparse host events', () => {
  it('keeps the last reading on fields a meter batch omits', () => {
    const before = store.getState().mixer;
    const [first, second] = before.channels;
    store.applyEvent({
      type: 'MIXER_METERS',
      meters: {
        [first.id]: { peakL: 0.5, peakR: 0.25 },
        [second.id]: { peakL: 0.1, peakR: 0.2, rmsL: 0.3 },
      },
    });
    const after = store.getState().mixer;
    // Levels the host leaves out hold their last reading instead of dropping to zero.
    expect(after.channels[0]).toMatchObject({
      peakL: 0.5, rmsL: before.channels[0].rmsL, rmsR: before.channels[0].rmsR,
    });
    expect(after.channels[1]).toMatchObject({ peakL: 0.1, rmsL: 0.3, rmsR: before.channels[1].rmsR });
    expect(after.buses[0]).toBe(before.buses[0]);
  });

  it('ignores a blank note-off when nothing is sounding', () => {
    const before = store.getState().activePlaybackNoteIds;
    expect(before).toHaveLength(0);
    store.applyEvent({
      type: 'SEQUENCER_PLAYBACK', on: false, pitch: 0, velocity: 0, isMelodic: false,
      pad: 0, sampleOffset: 0, absoluteSample: 0, beat: 0, patternId: 'pat-1', noteId: '',
    });
    expect(store.getState().activePlaybackNoteIds).toBe(before);
  });

  it('leaves no slice selected when detection finds none', () => {
    store.applyEvent({ type: 'SLICE_CANDIDATES', sampleId: 's-1', mode: 'grid', slices: [] });
    const state = store.getState();
    expect(state.candidates).toEqual([]);
    expect(state.slices).toEqual([]);
    expect(state.selectedSlice).toBeNull();
    expect(state.project.chopMode).toBe('grid');
  });
});
