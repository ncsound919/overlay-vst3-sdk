// @vitest-environment jsdom
import { renderHook } from '@testing-library/react';
import { beforeEach, describe, expect, it, vi } from 'vitest';

const fakeBridge = vi.hoisted(() => {
  const sent: Record<string, unknown>[] = [];
  const listeners: ((event: unknown) => void)[] = [];
  return {
    sent,
    listeners,
    bridge: {
      mode: 'mock' as const,
      subscribe: (listener: (event: unknown) => void) => {
        listeners.push(listener);
        return () => {
          const index = listeners.indexOf(listener);
          if (index >= 0) listeners.splice(index, 1);
        };
      },
      send: (message: Record<string, unknown>) => {
        sent.push(message);
        return sent.length;
      },
    },
  };
});

vi.mock('../bridge/JuceBridge', () => ({ bridge: fakeBridge.bridge }));

import { engineActions, readPadParam, setPadParam, useEngine } from './useEngine';
import { applyEvent, getState } from '../state/store';

function lastSent(): Record<string, unknown> | undefined {
  return fakeBridge.sent[fakeBridge.sent.length - 1];
}

function loadSample(): void {
  applyEvent({
    type: 'SAMPLE_LOADED',
    sample: { id: 's1', name: 'break.wav', frames: 44100, channels: 2, sampleRate: 44100 },
  });
}

beforeEach(() => {
  fakeBridge.sent.length = 0;
});

describe('useEngine', () => {
  it('boots the bridge once and requests a snapshot', () => {
    const { rerender } = renderHook(() => useEngine());
    expect(getState().bridgeMode).toBe('mock');
    expect(fakeBridge.listeners).toHaveLength(1);
    expect(fakeBridge.sent).toEqual([{ type: 'UI_READY' }]);

    rerender();
    expect(fakeBridge.listeners).toHaveLength(1);
    expect(fakeBridge.sent).toHaveLength(1);
  });
});

describe('engineActions parameters', () => {
  it('normalises real values through the parameter catalogue', () => {
    engineActions.setParamReal('fx.delay.mix', 50);
    expect(lastSent()).toEqual({ type: 'PARAM_SET', id: 'fx.delay.mix', value: expect.closeTo(0.5, 5) });
  });

  it('ignores unknown parameter ids and passes normalised values through', () => {
    engineActions.setParamReal('nope.param', 1);
    expect(fakeBridge.sent).toHaveLength(0);
    engineActions.setParamNormalised('fx.comp.ratio', 0.25);
    expect(lastSent()).toEqual({ type: 'PARAM_SET', id: 'fx.comp.ratio', value: 0.25 });
  });

  it('reads real values back from the store', () => {
    applyEvent({ type: 'PARAM_CHANGED', id: 'fx.delay.mix', value: 0.5, origin: 'host' });
    expect(engineActions.paramReal('fx.delay.mix')).toBeCloseTo(50, 5);
    expect(engineActions.paramReal('unknown')).toBe(0);
  });

  it('wraps gestures', () => {
    engineActions.beginGesture('fx.delay.mix');
    expect(lastSent()).toEqual({ type: 'GESTURE_BEGIN', id: 'fx.delay.mix' });
    engineActions.endGesture('fx.delay.mix');
    expect(lastSent()).toEqual({ type: 'GESTURE_END', id: 'fx.delay.mix' });
  });

  it('writes and reads pad parameters in real units', () => {
    setPadParam(3, 'level', -6);
    expect(lastSent()).toMatchObject({ type: 'PARAM_SET', id: 'pad.3.level' });
    // The engine echoes the normalised value back; the UI denormalises it.
    applyEvent({
      type: 'PARAM_CHANGED',
      id: 'pad.3.level',
      value: (-6 + 60) / 66,
      origin: 'ui',
    });
    expect(readPadParam(3, 'level')).toBeCloseTo(-6, 3);
  });

  it('sets FX chains on the requested bus', () => {
    const slots = [{ type: 'comp', bypass: false }];
    engineActions.fxChainSet(slots);
    expect(lastSent()).toEqual({ type: 'FX_CHAIN_SET', bus: 'master', slots });
    engineActions.fxChainSet(slots, 'auxB');
    expect(lastSent()).toEqual({ type: 'FX_CHAIN_SET', bus: 'auxB', slots });
  });
});

describe('engineActions performance', () => {
  it('triggers and releases pads', () => {
    engineActions.triggerPad(7, 90);
    expect(lastSent()).toEqual({ type: 'PAD_TRIGGER', pad: 7, velocity: 90 });
    engineActions.releasePad(7);
    expect(lastSent()).toEqual({ type: 'PAD_RELEASE', pad: 7 });
  });

  it('sends transport commands and tap tempo', () => {
    engineActions.transport('play', 4);
    expect(lastSent()).toEqual({ type: 'TRANSPORT', command: 'play', value: 4 });
    engineActions.tapTempo();
    expect(lastSent()).toEqual({ type: 'TRANSPORT', command: 'tapTempo', value: 1 });
  });

  it('toggles transport from the live transport state', () => {
    engineActions.toggleTransport();
    expect(lastSent()).toMatchObject({ type: 'TRANSPORT', command: 'play' });
    applyEvent({ type: 'TRANSPORT_STATE', state: { ...getState().transport, playing: true } });
    engineActions.toggleTransport();
    expect(lastSent()).toMatchObject({ type: 'TRANSPORT', command: 'stop' });
    applyEvent({ type: 'TRANSPORT_STATE', state: { ...getState().transport, playing: false } });
  });

  it('patches performance state, queues patterns and erases ranges', () => {
    engineActions.setPerformance({ halfLevel: true });
    expect(lastSent()).toEqual({ type: 'PERFORMANCE_SET', patch: { halfLevel: true } });
    engineActions.queueSequence('pat-2');
    expect(lastSent()).toEqual({ type: 'SEQUENCE_QUEUE', patternId: 'pat-2' });

    const transport = getState().transport;
    engineActions.eraseEvents();
    expect(lastSent()).toEqual({
      type: 'ERASE_EVENTS',
      patternId: transport.activePatternId,
      pad: undefined,
      fromBeat: transport.loopStartBeat,
      toBeat: transport.loopEndBeat,
    });
    engineActions.eraseEvents(4);
    expect(lastSent()).toMatchObject({ type: 'ERASE_EVENTS', pad: 4 });
  });

  it('toggles pad mute, clears pads and sets pad programs', () => {
    engineActions.togglePadMute(3);
    expect(lastSent()).toEqual({ type: 'PAD_MUTE_TOGGLE', pad: 3, muted: undefined });
    engineActions.togglePadMute(3, true);
    expect(lastSent()).toEqual({ type: 'PAD_MUTE_TOGGLE', pad: 3, muted: true });
    engineActions.clearPad(2);
    expect(lastSent()).toEqual({ type: 'PAD_CLEAR', pad: 2 });
    engineActions.setPadProgram(1, { playMode: 'oneShot' });
    expect(lastSent()).toEqual({ type: 'PAD_PROGRAM_SET', pad: 1, program: { playMode: 'oneShot' } });
  });

  it('sends front-panel machine input', () => {
    engineActions.machineKey(65);
    expect(lastSent()).toEqual({ type: 'MACHINE_INPUT', kind: 'key', code: 65, value: 1 });
    engineActions.machineWheel(-2);
    expect(lastSent()).toEqual({ type: 'MACHINE_INPUT', kind: 'wheel', code: 0, value: -2 });
  });

  it('imports samples and opens paths', () => {
    engineActions.importSample();
    expect(lastSent()).toEqual({ type: 'SAMPLE_IMPORT' });
    engineActions.importSamplePath('/tmp/kick.wav');
    expect(lastSent()).toEqual({ type: 'SAMPLE_IMPORT_PATH', path: '/tmp/kick.wav' });
    engineActions.importSampleToPad('/tmp/snare.wav', 4);
    expect(lastSent()).toEqual({
      type: 'SAMPLE_IMPORT_TO_PAD',
      path: '/tmp/snare.wav',
      pad: 4,
      assign: true,
    });
    engineActions.requestBrowserManifest();
    expect(lastSent()).toEqual({ type: 'BROWSER_MANIFEST_REQUEST', path: undefined });
    engineActions.requestBrowserManifest('/samples');
    expect(lastSent()).toEqual({ type: 'BROWSER_MANIFEST_REQUEST', path: '/samples' });
    engineActions.openSystemPath('/tmp', true);
    expect(lastSent()).toEqual({ type: 'SYSTEM_OPEN_PATH', path: '/tmp', reveal: true });
  });

  it('opens, processes and closes sample FX', () => {
    engineActions.openSampleFx('ve1');
    expect(lastSent()).toEqual({ type: 'SAMPLE_FX_OPEN', fxId: 've1' });
    engineActions.processSampleFx('tape', true, false);
    expect(lastSent()).toEqual({ type: 'SAMPLE_FX_PROCESS', fxId: 'tape', apply: true, keepTail: false });
    engineActions.processSampleFx('tape', false);
    expect(lastSent()).toEqual({ type: 'SAMPLE_FX_PROCESS', fxId: 'tape', apply: false, keepTail: true });
    engineActions.closeSampleFx('ve1', true);
    expect(lastSent()).toEqual({ type: 'SAMPLE_FX_CLOSE', fxId: 've1', restore: true });
  });
});

describe('engineActions VST3', () => {
  it('scans, cancels and edits folders', () => {
    engineActions.scanVst3();
    expect(lastSent()).toEqual({ type: 'VST3_SCAN' });
    engineActions.cancelVst3Scan();
    expect(lastSent()).toEqual({ type: 'VST3_SCAN_CANCEL' });
    engineActions.addVst3Folder('/vst');
    expect(lastSent()).toEqual({ type: 'VST3_ADD_FOLDER', path: '/vst' });
    engineActions.removeVst3Folder('/vst');
    expect(lastSent()).toEqual({ type: 'VST3_REMOVE_FOLDER', path: '/vst' });
  });

  it('loads with role/routing defaults and explicit inserts', () => {
    engineActions.loadVst3('i1', 'p1');
    expect(lastSent()).toEqual({
      type: 'VST3_LOAD',
      instanceId: 'i1',
      pluginId: 'p1',
      role: 'effect',
      mixerChannel: undefined,
      insertSlot: undefined,
    });
    engineActions.loadVst3('i2', 'p2', 'instrument', 5, 2);
    expect(lastSent()).toEqual({
      type: 'VST3_LOAD',
      instanceId: 'i2',
      pluginId: 'p2',
      role: 'instrument',
      mixerChannel: 5,
      insertSlot: 2,
    });
  });

  it('unloads, bypasses, routes, edits params and the editor', () => {
    engineActions.unloadVst3('i1');
    expect(lastSent()).toEqual({ type: 'VST3_UNLOAD', instanceId: 'i1' });
    engineActions.setVst3Bypass('i1', true);
    expect(lastSent()).toEqual({ type: 'VST3_BYPASS', instanceId: 'i1', bypassed: true });
    engineActions.setVst3Routing('i1', 3, true);
    expect(lastSent()).toEqual({ type: 'VST3_ROUTE', instanceId: 'i1', midiChannel: 3, receivesMidi: true });
    engineActions.setVst3EffectRouting('i1', 2, 1);
    expect(lastSent()).toEqual({ type: 'VST3_EFFECT_ROUTE', instanceId: 'i1', mixerChannel: 2, insertSlot: 1 });
    engineActions.requestVst3Params('i1');
    expect(lastSent()).toEqual({ type: 'VST3_GET_PARAMS', instanceId: 'i1' });
    engineActions.setVst3Param('i1', 'p.cutoff', 0.75);
    expect(lastSent()).toEqual({ type: 'VST3_SET_PARAM', instanceId: 'i1', paramId: 'p.cutoff', value: 0.75 });
    engineActions.setVst3Editor('i1', true);
    expect(lastSent()).toEqual({ type: 'VST3_EDITOR', instanceId: 'i1', open: true });
  });
});

describe('engineActions chopping', () => {
  it('requires a loaded sample', () => {
    engineActions.detectSlices('threshold');
    engineActions.commitSlices([]);
    engineActions.auditionSlice(0);
    engineActions.commitToPads('A', 0);
    engineActions.previewRange(0, 10);
    expect(fakeBridge.sent).toHaveLength(0);
  });

  it('detects slices with the given options', () => {
    loadSample();
    engineActions.detectSlices('threshold', { threshold: 0.5, minTimeMs: 25 });
    expect(lastSent()).toEqual({
      type: 'SLICE_DETECT',
      sampleId: 's1',
      mode: 'threshold',
      threshold: 0.5,
      minTimeMs: 25,
    });
    engineActions.detectSlices('grid');
    expect(lastSent()).toEqual({ type: 'SLICE_DETECT', sampleId: 's1', mode: 'grid' });
  });

  it('echoes committed slices locally and sends the edit', () => {
    loadSample();
    const slices = [{ index: 0, startFrame: 0, endFrame: 100, confidence: 1 }];
    engineActions.commitSlices(slices);
    expect(getState().slices).toBe(slices);
    expect(lastSent()).toEqual({ type: 'SLICE_EDIT', sampleId: 's1', slices });
  });

  it('commits to pads with defaults and explicit options', () => {
    loadSample();
    engineActions.commitToPads('B', 16);
    expect(lastSent()).toEqual({
      type: 'SLICE_COMMIT',
      sampleId: 's1',
      bank: 'B',
      startPad: 16,
      rootSlice: 0,
    });

    engineActions.commitToPads('A', 0, { rootSlice: 2, clearUnmapped: true, autoRoute: 'by-pad-group' });
    expect(lastSent()).toEqual({
      type: 'SLICE_COMMIT',
      sampleId: 's1',
      bank: 'A',
      startPad: 0,
      rootSlice: 2,
      clearUnmapped: true,
      autoRoute: 'by-pad-group',
    });
  });

  it('auditions, previews and stops a slice range', () => {
    loadSample();
    engineActions.auditionSlice(3);
    expect(lastSent()).toEqual({ type: 'SLICE_TRIGGER', sampleId: 's1', index: 3 });
    engineActions.previewRange(10.4, 20.6, 70);
    expect(lastSent()).toEqual({ type: 'PREVIEW_RANGE', startFrame: 10, endFrame: 21, velocity: 70 });
    engineActions.stopPreview();
    expect(lastSent()).toEqual({ type: 'PREVIEW_STOP' });
  });

  it('sends sample edits, zero crossings and undo/redo', () => {
    engineActions.editSample('gain', 6, 0, 0);
    expect(lastSent()).toEqual({ type: 'SAMPLE_EDIT', op: 'gain', a: 6, b: 0, c: 0 });
    engineActions.editSample('normalize');
    expect(lastSent()).toEqual({ type: 'SAMPLE_EDIT', op: 'normalize', a: 0, b: 0, c: 0 });
    engineActions.findZeroCrossing(1000.6, 32, 'slice');
    expect(lastSent()).toEqual({ type: 'FIND_ZERO_CROSSING', frame: 1001, radius: 32, target: 'slice' });
    engineActions.undoSampleEdit();
    expect(lastSent()).toEqual({ type: 'SAMPLE_EDIT_UNDO' });
    engineActions.redoSampleEdit();
    expect(lastSent()).toEqual({ type: 'SAMPLE_EDIT_REDO' });
  });
});

describe('engineActions sequencer', () => {
  it('sets program and play modes', () => {
    engineActions.setProgramMode('sample');
    expect(getState().project.programMode).toBe('sample');
    expect(lastSent()).toEqual({ type: 'PROGRAM_MODE_SET', mode: 'sample' });
    engineActions.setPlayMode('song');
    expect(lastSent()).toEqual({ type: 'SEQUENCER_SET_PLAY_MODE', playMode: 'song' });
    engineActions.setProgramMode('drum');
  });

  it('selects and edits patterns', () => {
    engineActions.selectPattern('pat-2');
    expect(lastSent()).toEqual({ type: 'SEQUENCER_SELECT_PATTERN', patternId: 'pat-2' });
    const pattern = {
      id: 'pat-9',
      name: 'Pattern 9',
      color: '#fff',
      lengthBeats: 16,
      channelId: 'drums',
      laneKind: 'drum' as const,
      notes: [],
    };
    engineActions.upsertPattern(pattern);
    expect(lastSent()).toEqual({ type: 'SEQUENCER_UPSERT_PATTERN', pattern });
    engineActions.setPatternNotes('pat-1', []);
    expect(lastSent()).toEqual({ type: 'SEQUENCER_SET_NOTES', patternId: 'pat-1', notes: [] });
    engineActions.quantizePattern(undefined, 0.25, 1);
    expect(lastSent()).toEqual({ type: 'SEQUENCER_QUANTIZE', patternId: undefined, gridBeats: 0.25, strength: 1 });
    engineActions.humanizePattern('pat-1', 0.01, 0.1, 7);
    expect(lastSent()).toEqual({
      type: 'SEQUENCER_HUMANIZE',
      patternId: 'pat-1',
      timingBeats: 0.01,
      velocityAmount: 0.1,
      seed: 7,
    });
    engineActions.setSequencerTracks([]);
    expect(lastSent()).toEqual({ type: 'SEQUENCER_SET_TRACKS', tracks: [] });
  });

  it('edits the arrangement and its sections', () => {
    const clip = { id: 'c2', patternId: 'pat-1', trackIndex: 1, startBeat: 4, lengthBeat: 8, offsetBeat: 0 };
    engineActions.upsertClip(clip);
    expect(lastSent()).toEqual({ type: 'SEQUENCER_UPSERT_CLIP', clip });
    engineActions.deleteClip('c2');
    expect(lastSent()).toEqual({ type: 'SEQUENCER_DELETE_CLIP', clipId: 'c2' });

    const section = { id: 's1', name: 'Verse', startBeat: 0, lengthBeats: 16 };
    engineActions.upsertSection(section);
    expect(lastSent()).toEqual({ type: 'SEQUENCER_UPSERT_SECTION', section });
    engineActions.deleteSection('s1');
    expect(lastSent()).toEqual({ type: 'SEQUENCER_DELETE_SECTION', sectionId: 's1' });

    const arrangement = { id: 'a1', name: 'Take 1', clips: [clip], createdAt: 1 };
    engineActions.saveArrangement(arrangement);
    expect(lastSent()).toEqual({ type: 'SEQUENCER_SAVE_ARRANGEMENT', arrangement });
    engineActions.recallArrangement('a1');
    expect(lastSent()).toEqual({ type: 'SEQUENCER_RECALL_ARRANGEMENT', arrangementId: 'a1' });
    engineActions.deleteArrangement('a1');
    expect(lastSent()).toEqual({ type: 'SEQUENCER_DELETE_ARRANGEMENT', arrangementId: 'a1' });
  });

  it('sets the loop', () => {
    engineActions.setSequencerLoop(true, 4, 12);
    expect(lastSent()).toEqual({ type: 'SEQUENCER_SET_LOOP', enabled: true, startBeat: 4, endBeat: 12 });
  });

  it('applies generators and analysis', () => {
    engineActions.applyChordProgression({ keyRootPc: 2, mode: 'minor', lengthBeats: 4 });
    expect(lastSent()).toEqual({
      type: 'CHORD_PROGRESSION_APPLY',
      keyRootPc: 2,
      mode: 'minor',
      lengthBeats: 4,
    });
    engineActions.applySessionPlayer({ styleId: 'classic-bass', seed: 3 });
    expect(lastSent()).toEqual({ type: 'SESSION_PLAYER_APPLY', styleId: 'classic-bass', seed: 3 });
    engineActions.analyzeNotation('pat-1');
    expect(lastSent()).toEqual({ type: 'NOTATION_ANALYZE', patternId: 'pat-1' });
    engineActions.promoteGeneratedTake('take-1', 'pat-1');
    expect(lastSent()).toEqual({ type: 'GENERATED_TAKE_PROMOTE', takePatternId: 'take-1', targetPatternId: 'pat-1' });
  });

  it('saves and loads the project', () => {
    engineActions.saveProject();
    expect(lastSent()).toEqual({ type: 'PROJECT_SAVE' });
    engineActions.loadProject('{"name":"x"}');
    expect(lastSent()).toEqual({ type: 'PROJECT_LOAD', payload: '{"name":"x"}' });
  });
});

describe('engineActions mixer and synths', () => {
  it('selects and patches mixer channels locally and remotely', () => {
    engineActions.selectMixerChannel('ch-2');
    expect(getState().mixer.selectedChannelId).toBe('ch-2');
    expect(lastSent()).toEqual({ type: 'MIXER_SELECT_CHANNEL', channelId: 'ch-2' });
    engineActions.setMixerChannel('ch-1', { gainDb: -3 });
    expect(lastSent()).toEqual({ type: 'MIXER_SET_CHANNEL', channelId: 'ch-1', patch: { gainDb: -3 } });
    expect(getState().mixer.channels[0]?.gainDb).toBe(-3);
  });

  it('selects synths and sends params', () => {
    engineActions.selectSynth('synth-modi');
    expect(lastSent()).toEqual({ type: 'SYNTH_SELECT', synthId: 'synth-modi' });
    engineActions.setSynthParam('chipstring', 'vol', 0.5);
    expect(lastSent()).toEqual({ type: 'SYNTH_PARAM_SET', synthId: 'chipstring', paramId: 'vol', value: 0.5 });
    engineActions.setSynthParams('chipstring', {});
    expect(fakeBridge.sent.filter((m) => m.type === 'SYNTH_PARAM_SET_MANY')).toHaveLength(0);
    engineActions.setSynthParams('chipstring', { vol: 0.6 });
    expect(lastSent()).toEqual({ type: 'SYNTH_PARAM_SET_MANY', synthId: 'chipstring', params: { vol: 0.6 } });
  });

  it('handles presets, panic and keybed notes', () => {
    engineActions.synthPresetAction('chipstring', 'save', undefined, 'Bright');
    expect(lastSent()).toEqual({
      type: 'SYNTH_PRESET_ACTION',
      synthId: 'chipstring',
      action: 'save',
      presetId: undefined,
      name: 'Bright',
    });
    engineActions.synthPanic();
    expect(lastSent()).toEqual({ type: 'SYNTH_PANIC' });
    engineActions.synthNote(60, 90);
    expect(lastSent()).toEqual({ type: 'SYNTH_NOTE', note: 60, velocity: 90, on: true, channelId: undefined });
    engineActions.synthNote(60, 0, false, 'ch-2');
    expect(lastSent()).toEqual({ type: 'SYNTH_NOTE', note: 60, velocity: 0, on: false, channelId: 'ch-2' });
    engineActions.synthChannel(3);
    expect(lastSent()).toEqual({ type: 'SYNTH_SET_CHANNEL', channel: 3 });
    engineActions.scanSynths();
    expect(lastSent()).toEqual({ type: 'SYNTH_SCAN' });
  });
});

describe('engineActions import/export and MIDI', () => {
  it('sends the MPC import and export requests', () => {
    engineActions.importMpc();
    expect(lastSent()).toEqual({ type: 'MPC_IMPORT' });
    engineActions.exportMpcProgram();
    expect(lastSent()).toEqual({ type: 'MPC_EXPORT_PROGRAM' });
    engineActions.exportMpcSequence();
    expect(lastSent()).toEqual({ type: 'MPC_EXPORT_SEQUENCE' });
    engineActions.exportMidi();
    expect(lastSent()).toEqual({ type: 'MPC_EXPORT_MIDI' });
    engineActions.exportMpcPgm();
    expect(lastSent()).toEqual({ type: 'MPC_EXPORT_PGM' });
    engineActions.exportMpcAps();
    expect(lastSent()).toEqual({ type: 'MPC_EXPORT_APS' });
    engineActions.importMidiProfile();
    expect(lastSent()).toEqual({ type: 'MIDI_PROFILE_IMPORT' });
    engineActions.exportMidiProfile();
    expect(lastSent()).toEqual({ type: 'MIDI_PROFILE_EXPORT' });
  });

  it('handles learn, mappings and templates', () => {
    engineActions.learnMidi({ kind: 'param', id: 'fx.delay.mix' });
    expect(lastSent()).toEqual({
      type: 'MIDI_LEARN_BEGIN',
      target: { kind: 'param', id: 'fx.delay.mix' },
    });
    engineActions.cancelMidiLearn();
    expect(lastSent()).toEqual({ type: 'MIDI_LEARN_CANCEL' });
    engineActions.deleteMidiMapping('m1');
    expect(lastSent()).toEqual({ type: 'MIDI_MAPPING_DELETE', id: 'm1' });
    engineActions.retargetMidiMapping('m1', { kind: 'pad', id: 'pad', index: 2 });
    expect(lastSent()).toEqual({
      type: 'MIDI_MAPPING_RETARGET',
      id: 'm1',
      target: { kind: 'pad', id: 'pad', index: 2 },
    });
    engineActions.clearMidiMappings(true);
    expect(lastSent()).toEqual({ type: 'MIDI_MAPPING_CLEAR', global: true });
    engineActions.refreshMidiTemplates();
    expect(lastSent()).toEqual({ type: 'MIDI_TEMPLATE_REFRESH' });
    engineActions.clearMidiTemplate();
    expect(lastSent()).toEqual({ type: 'MIDI_TEMPLATE_CLEAR', pluginId: undefined });
    engineActions.deleteMidiTemplateEntry('vst3:dexed', 'cutoff');
    expect(lastSent()).toEqual({
      type: 'MIDI_TEMPLATE_ENTRY_DELETE',
      pluginId: 'vst3:dexed',
      paramId: 'cutoff',
    });
    engineActions.setMidiTemplateEntry('vst3:dexed', 'cutoff', 74, 1, true);
    expect(lastSent()).toEqual({
      type: 'MIDI_TEMPLATE_ENTRY_SET',
      pluginId: 'vst3:dexed',
      paramId: 'cutoff',
      cc: 74,
      channel: 1,
      relative: true,
    });
    engineActions.autoMapMidi('vst3:dexed', true, true);
    expect(lastSent()).toEqual({ type: 'MIDI_AUTO_MAP', target: 'vst3:dexed', global: true, replace: true });
    engineActions.revertAutoMapMidi('vst3:dexed');
    expect(lastSent()).toEqual({ type: 'MIDI_AUTO_MAP_REVERT', target: 'vst3:dexed', global: false });
  });
});

describe('engineActions navigation and errors', () => {
  it('switches workspace, bank and selections', () => {
    engineActions.selectWorkspace('mixer');
    expect(getState().workspace).toBe('mixer');
    engineActions.selectBank('C');
    expect(getState().project.bank).toBe('C');
    engineActions.selectPad(11);
    expect(getState().selectedPad).toBe(11);
    engineActions.selectSlice(2);
    expect(getState().selectedSlice).toBe(2);
    engineActions.selectSlice(null);
    expect(getState().selectedSlice).toBeNull();
  });

  it('clears engine errors', () => {
    applyEvent({ type: 'ERROR', code: 'BOOM', message: 'something broke' });
    expect(getState().error).toBe('BOOM: something broke');
    engineActions.clearError();
    expect(getState().error).toBeNull();
  });
});
