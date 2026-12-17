import { useEffect } from 'react';
import { bridge } from '../bridge/JuceBridge';
import {
  denormalise,
  normalise,
  PARAM_BY_ID,
  type ArrangementClip,
  type BankId,
  type ChopMode,
  type MidiLearnTarget,
  type MixerChannelState,
  type NoteEvent,
  type PadParamKey,
  type PadProgram,
  type Pattern,
  type PerformanceState,
  type PlayMode,
  type ProgramMode,
  type SavedArrangement,
  type SectionMarker,
  type Slice,
  type Track,
  type TransportState,
} from '../types/protocol';
import {
  applyEvent,
  clearError,
  getState,
  selectMixerChannel,
  selectPad,
  selectSlice,
  setBank,
  setBridgeMode,
  setLocalSlices,
  setMixerChannelLocal,
  setProgramMode,
  setWorkspace,
} from '../state/store';

let initialised = false;

/**
 * Boots the bridge once and routes engine events into the store.
 *
 * The guard matters: React StrictMode mounts effects twice in development, and
 * a second UI_READY would make the processor send a second snapshot.
 */
export function useEngine(): void {
  useEffect(() => {
    if (initialised) return;
    initialised = true;

    setBridgeMode(bridge.mode);
    bridge.subscribe(applyEvent);
    bridge.send({ type: 'UI_READY' });
  }, []);
}

// ---------------------------------------------------------------------------
// Actions — plain functions so any component can call them without prop drilling
// ---------------------------------------------------------------------------

export const engineActions = {
  setParamReal(id: string, real: number): void {
    const spec = PARAM_BY_ID[id];
    if (!spec) return;
    bridge.send({ type: 'PARAM_SET', id, value: normalise(spec, real) });
  },

  setParamNormalised(id: string, norm: number): void {
    bridge.send({ type: 'PARAM_SET', id, value: norm });
  },

  /** Replace a bus's FX chain (built-in slots). Defaults to the master bus. */
  fxChainSet(slots: { type: string; bypass: boolean }[], bus: 'master' | 'auxA' | 'auxB' = 'master'): void {
    bridge.send({ type: 'FX_CHAIN_SET', bus, slots });
  },

  paramReal(id: string): number {
    const spec = PARAM_BY_ID[id];
    const norm = getState().params[id] ?? 0;
    return spec ? denormalise(spec, norm) : norm;
  },

  beginGesture(id: string): void {
    bridge.send({ type: 'GESTURE_BEGIN', id });
  },

  endGesture(id: string): void {
    bridge.send({ type: 'GESTURE_END', id });
  },

  triggerPad(pad: number, velocity = 100): void {
    bridge.send({ type: 'PAD_TRIGGER', pad, velocity });
  },

  releasePad(pad: number): void {
    bridge.send({ type: 'PAD_RELEASE', pad });
  },

  transport(command: 'play' | 'stop' | 'rewind' | 'record' | 'locate' | 'tapTempo', value?: number): void {
    bridge.send({ type: 'TRANSPORT', command, value });
  },

  /** Tap-tempo: each call is one tap; the engine derives BPM from intervals. */
  tapTempo(): void {
    bridge.send({ type: 'TRANSPORT', command: 'tapTempo', value: 1 });
  },

  toggleTransport(): void {
    const playing = getState().transport.playing;
    engineActions.transport(playing ? 'stop' : 'play');
  },

  setPerformance(patch: Partial<PerformanceState>): void {
    bridge.send({ type: 'PERFORMANCE_SET', patch });
  },

  queueSequence(patternId: string | null): void {
    bridge.send({ type: 'SEQUENCE_QUEUE', patternId });
  },

  eraseEvents(pad?: number): void {
    const t = getState().transport;
    bridge.send({ type: 'ERASE_EVENTS', patternId: t.activePatternId, pad, fromBeat: t.loopStartBeat, toBeat: t.loopEndBeat });
  },

  togglePadMute(pad: number, muted?: boolean): void {
    bridge.send({ type: 'PAD_MUTE_TOGGLE', pad, muted });
  },

  clearPad(pad: number): void {
    bridge.send({ type: 'PAD_CLEAR', pad });
  },

  setPadProgram(pad: number, program: PadProgram): void {
    bridge.send({ type: 'PAD_PROGRAM_SET', pad, program });
  },

  /** Synthetic front-panel input for anything the modern UI hasn't re-skinned. */
  machineKey(code: number): void {
    bridge.send({ type: 'MACHINE_INPUT', kind: 'key', code, value: 1 });
  },

  machineWheel(delta: number): void {
    bridge.send({ type: 'MACHINE_INPUT', kind: 'wheel', code: 0, value: delta });
  },

  importSample(): void {
    bridge.send({ type: 'SAMPLE_IMPORT' });
  },

  importSamplePath(path: string): void {
    bridge.send({ type: 'SAMPLE_IMPORT_PATH', path });
  },

  importSampleToPad(path: string, pad: number): void {
    bridge.send({ type: 'SAMPLE_IMPORT_TO_PAD', path, pad, assign: true });
  },

  requestBrowserManifest(path?: string): void {
    bridge.send({ type: 'BROWSER_MANIFEST_REQUEST', path });
  },

  openSystemPath(path: string, reveal = false): void {
    bridge.send({ type: 'SYSTEM_OPEN_PATH', path, reveal });
  },

  openSampleFx(fxId: 've1' | 'tape'): void {
    bridge.send({ type: 'SAMPLE_FX_OPEN', fxId });
  },
  processSampleFx(fxId: 've1' | 'tape', apply: boolean, keepTail = true): void {
    bridge.send({ type: 'SAMPLE_FX_PROCESS', fxId, apply, keepTail });
  },
  closeSampleFx(fxId: 've1' | 'tape', restore: boolean): void {
    bridge.send({ type: 'SAMPLE_FX_CLOSE', fxId, restore });
  },

  scanVst3(): void {
    bridge.send({ type: 'VST3_SCAN' });
  },

  cancelVst3Scan(): void {
    bridge.send({ type: 'VST3_SCAN_CANCEL' });
  },

  addVst3Folder(path: string): void {
    bridge.send({ type: 'VST3_ADD_FOLDER', path });
  },

  removeVst3Folder(path: string): void {
    bridge.send({ type: 'VST3_REMOVE_FOLDER', path });
  },

  loadVst3(
    instanceId: string,
    pluginId: string,
    role: 'effect' | 'instrument' = 'effect',
    mixerChannel?: number,
    insertSlot?: number,
  ): void {
    bridge.send({ type: 'VST3_LOAD', instanceId, pluginId, role, mixerChannel, insertSlot });
  },

  unloadVst3(instanceId: string): void {
    bridge.send({ type: 'VST3_UNLOAD', instanceId });
  },

  setVst3Bypass(instanceId: string, bypassed: boolean): void {
    bridge.send({ type: 'VST3_BYPASS', instanceId, bypassed });
  },

  setVst3Routing(instanceId: string, midiChannel: number, receivesMidi: boolean): void {
    bridge.send({ type: 'VST3_ROUTE', instanceId, midiChannel, receivesMidi });
  },

  setVst3EffectRouting(instanceId: string, mixerChannel: number, insertSlot: number): void {
    bridge.send({ type: 'VST3_EFFECT_ROUTE', instanceId, mixerChannel, insertSlot });
  },

  requestVst3Params(instanceId: string): void {
    bridge.send({ type: 'VST3_GET_PARAMS', instanceId });
  },

  setVst3Param(instanceId: string, paramId: string, value: number): void {
    bridge.send({ type: 'VST3_SET_PARAM', instanceId, paramId, value });
  },

  setVst3Editor(instanceId: string, open: boolean): void {
    bridge.send({ type: 'VST3_EDITOR', instanceId, open });
  },

  detectSlices(mode: ChopMode, options: { regions?: number; threshold?: number; minTimeMs?: number } = {}): void {
    const sampleId = getState().project.sampleId;
    if (!sampleId) return;
    bridge.send({ type: 'SLICE_DETECT', sampleId, mode, ...options });
  },

  /** Commits an in-progress drag to the engine. */
  commitSlices(slices: Slice[]): void {
    const sampleId = getState().project.sampleId;
    if (!sampleId) return;
    setLocalSlices(slices);
    bridge.send({ type: 'SLICE_EDIT', sampleId, slices });
  },

  commitToPads(
    bank: BankId,
    startPad: number,
    opts?: { rootSlice?: number; clearUnmapped?: boolean; autoRoute?: 'none' | 'by-bank' | 'by-pad-group' | 'single' },
  ): void {
    const sampleId = getState().project.sampleId;
    if (!sampleId) return;
    const rootSlice = opts?.rootSlice ?? getState().selectedSlice ?? 0;
    bridge.send({
      type: 'SLICE_COMMIT',
      sampleId,
      bank,
      startPad,
      rootSlice,
      ...(opts?.clearUnmapped !== undefined ? { clearUnmapped: opts.clearUnmapped } : {}),
      ...(opts?.autoRoute && opts.autoRoute !== 'none' ? { autoRoute: opts.autoRoute } : {}),
    });
  },

  /** Plays one slice immediately, without changing its pad assignment. */
  auditionSlice(index: number): void {
    const sampleId = getState().project.sampleId;
    if (!sampleId) return;
    bridge.send({ type: 'SLICE_TRIGGER', sampleId, index });
  },

  /** Preview an arbitrary sample range through a dedicated engine voice (no transport loop). */
  previewRange(startFrame: number, endFrame: number, velocity = 100): void {
    const sampleId = getState().project.sampleId;
    if (!sampleId) return;
    bridge.send({ type: 'PREVIEW_RANGE', startFrame: Math.round(startFrame), endFrame: Math.round(endFrame), velocity });
  },

  /** Stop any active one-shot range preview voice. */
  stopPreview(): void {
    bridge.send({ type: 'PREVIEW_STOP' });
  },

  editSample(op: 'normalize' | 'reverse' | 'gain' | 'fadeIn' | 'fadeOut' | 'bitReduce' | 'stereoToMono' | 'trim' | 'extract' | 'silence' | 'delete' | 'copy' | 'detectBpm' | 'timeStretch' | 'pitchShift', a = 0, b = 0, c = 0): void {
    bridge.send({ type: 'SAMPLE_EDIT', op, a, b, c });
  },

  findZeroCrossing(frame: number, radius = 256, target = ''): void {
    bridge.send({ type: 'FIND_ZERO_CROSSING', frame: Math.round(frame), radius, target });
  },

  undoSampleEdit(): void {
    bridge.send({ type: 'SAMPLE_EDIT_UNDO' });
  },

  redoSampleEdit(): void {
    bridge.send({ type: 'SAMPLE_EDIT_REDO' });
  },

  setProgramMode(mode: ProgramMode): void {
    setProgramMode(mode);
    bridge.send({ type: 'PROGRAM_MODE_SET', mode });
  },

  setPlayMode(playMode: PlayMode): void {
    bridge.send({ type: 'SEQUENCER_SET_PLAY_MODE', playMode });
  },
  selectPattern(patternId: string): void {
    bridge.send({ type: 'SEQUENCER_SELECT_PATTERN', patternId });
  },
  upsertPattern(pattern: Pattern): void {
    bridge.send({ type: 'SEQUENCER_UPSERT_PATTERN', pattern });
  },
  setPatternNotes(patternId: string, notes: NoteEvent[]): void {
    bridge.send({ type: 'SEQUENCER_SET_NOTES', patternId, notes });
  },
  quantizePattern(patternId: string | undefined, gridBeats: number, strength: number): void {
    bridge.send({ type: 'SEQUENCER_QUANTIZE', patternId, gridBeats, strength });
  },
  humanizePattern(patternId: string | undefined, timingBeats: number, velocityAmount: number, seed?: number): void {
    bridge.send({ type: 'SEQUENCER_HUMANIZE', patternId, timingBeats, velocityAmount, seed });
  },
  setSequencerTracks(tracks: Track[]): void {
    bridge.send({ type: 'SEQUENCER_SET_TRACKS', tracks });
  },
  upsertClip(clip: ArrangementClip): void {
    bridge.send({ type: 'SEQUENCER_UPSERT_CLIP', clip });
  },
  deleteClip(clipId: string): void {
    bridge.send({ type: 'SEQUENCER_DELETE_CLIP', clipId });
  },
  upsertSection(section: SectionMarker): void {
    bridge.send({ type: 'SEQUENCER_UPSERT_SECTION', section });
  },
  deleteSection(sectionId: string): void {
    bridge.send({ type: 'SEQUENCER_DELETE_SECTION', sectionId });
  },
  saveArrangement(arrangement: SavedArrangement): void {
    bridge.send({ type: 'SEQUENCER_SAVE_ARRANGEMENT', arrangement });
  },
  recallArrangement(arrangementId: string): void {
    bridge.send({ type: 'SEQUENCER_RECALL_ARRANGEMENT', arrangementId });
  },
  deleteArrangement(arrangementId: string): void {
    bridge.send({ type: 'SEQUENCER_DELETE_ARRANGEMENT', arrangementId });
  },
  setSequencerLoop(enabled: boolean, startBeat: number, endBeat: number): void {
    bridge.send({ type: 'SEQUENCER_SET_LOOP', enabled, startBeat, endBeat });
  },
  applyChordProgression(opts: {
    generatedPatternId?: string; patternId?: string; sourcePatternId?: string;
    keyRootPc?: number; mode?: string; lengthBeats?: number; styleId?: string; seed?: number;
    role?: string; registerMin?: number; registerMax?: number; velocity?: number; noteLengthBeats?: number; chordLengthBeats?: number;
  }): void {
    bridge.send({ type: 'CHORD_PROGRESSION_APPLY', ...opts });
  },
  applySessionPlayer(opts: {
    generatedPatternId?: string; patternId?: string; sourcePatternId?: string;
    styleId?: string; seed?: number; role?: string; registerMin?: number; registerMax?: number; velocity?: number; progressionLengthBeats?: number;
  }): void {
    bridge.send({ type: 'SESSION_PLAYER_APPLY', ...opts });
  },
  analyzeNotation(patternId?: string): void {
    bridge.send({ type: 'NOTATION_ANALYZE', patternId });
  },
  promoteGeneratedTake(takePatternId: string, targetPatternId: string): void {
    bridge.send({ type: 'GENERATED_TAKE_PROMOTE', takePatternId, targetPatternId });
  },
  saveProject(): void {
    bridge.send({ type: 'PROJECT_SAVE' });
  },
  loadProject(payload: string): void {
    bridge.send({ type: 'PROJECT_LOAD', payload });
  },

  selectMixerChannel(channelId: string): void {
    selectMixerChannel(channelId);
    bridge.send({ type: 'MIXER_SELECT_CHANNEL', channelId });
  },

  setMixerChannel(
    channelId: string,
    patch: Partial<Pick<import('../types/protocol').MixerChannelState, 'name' | 'source' | 'color' | 'gainDb' | 'pan' | 'mute' | 'solo' | 'insertBypass' | 'eqBypass' | 'sendA' | 'sendB' | 'inserts'>>,
  ): void {
    setMixerChannelLocal(channelId, patch);
    bridge.send({ type: 'MIXER_SET_CHANNEL', channelId, patch });
  },

  selectSynth(synthId: string): void {
    bridge.send({ type: 'SYNTH_SELECT', synthId });
  },
  setSynthParam(synthId: string, paramId: string, value: number): void {
    bridge.send({ type: 'SYNTH_PARAM_SET', synthId, paramId, value });
  },
  setSynthParams(synthId: string, params: Record<string, number>): void {
    if (Object.keys(params).length === 0) return;
    bridge.send({ type: 'SYNTH_PARAM_SET_MANY', synthId, params });
  },
  synthPresetAction(synthId: string, action: 'reset' | 'randomize' | 'load' | 'save' | 'delete' | 'rename', presetId?: string, name?: string): void {
    bridge.send({ type: 'SYNTH_PRESET_ACTION', synthId, action, presetId, name });
  },
  synthPanic(): void {
    bridge.send({ type: 'SYNTH_PANIC' });
  },
  /** Keybed/MIDI preview for the built-in ChipString engine. */
  synthNote(note: number, velocity = 100, on = true, channelId?: string): void {
    bridge.send({ type: 'SYNTH_NOTE', note, velocity, on, channelId });
  },
  /** Keeps the built-in synth's voices on the same console strip as its sound. */
  synthChannel(channel: number): void {
    bridge.send({ type: 'SYNTH_SET_CHANNEL', channel });
  },
  scanSynths(): void {
    bridge.send({ type: 'SYNTH_SCAN' });
  },

  importMpc(): void {
    bridge.send({ type: 'MPC_IMPORT' });
  },
  exportMpcProgram(): void {
    bridge.send({ type: 'MPC_EXPORT_PROGRAM' });
  },
  exportMpcSequence(): void {
    bridge.send({ type: 'MPC_EXPORT_SEQUENCE' });
  },
  exportMidi(): void {
    bridge.send({ type: 'MPC_EXPORT_MIDI' });
  },
  exportMpcPgm(): void {
    bridge.send({ type: 'MPC_EXPORT_PGM' });
  },
  exportMpcAps(): void {
    bridge.send({ type: 'MPC_EXPORT_APS' });
  },
  importMidiProfile(): void {
    bridge.send({ type: 'MIDI_PROFILE_IMPORT' });
  },
  exportMidiProfile(): void {
    bridge.send({ type: 'MIDI_PROFILE_EXPORT' });
  },
  learnMidi(target: MidiLearnTarget): void {
    bridge.send({ type: 'MIDI_LEARN_BEGIN', target });
  },
  cancelMidiLearn(): void {
    bridge.send({ type: 'MIDI_LEARN_CANCEL' });
  },
  deleteMidiMapping(id: string): void {
    bridge.send({ type: 'MIDI_MAPPING_DELETE', id });
  },
  retargetMidiMapping(id: string, target: MidiLearnTarget): void {
    bridge.send({ type: 'MIDI_MAPPING_RETARGET', id, target });
  },
  clearMidiMappings(global: boolean): void {
    bridge.send({ type: 'MIDI_MAPPING_CLEAR', global });
  },
  refreshMidiTemplates(): void {
    bridge.send({ type: 'MIDI_TEMPLATE_REFRESH' });
  },
  clearMidiTemplate(pluginId?: string): void {
    bridge.send({ type: 'MIDI_TEMPLATE_CLEAR', pluginId });
  },
  deleteMidiTemplateEntry(pluginId: string, paramId: string): void {
    bridge.send({ type: 'MIDI_TEMPLATE_ENTRY_DELETE', pluginId, paramId });
  },
  setMidiTemplateEntry(pluginId: string, paramId: string, cc: number, channel: number, relative: boolean): void {
    bridge.send({ type: 'MIDI_TEMPLATE_ENTRY_SET', pluginId, paramId, cc, channel, relative });
  },
  autoMapMidi(target: string, global = false, replace = false): void {
    bridge.send({ type: 'MIDI_AUTO_MAP', target, global, replace });
  },
  revertAutoMapMidi(target: string, global = false): void {
    bridge.send({ type: 'MIDI_AUTO_MAP_REVERT', target, global });
  },

  selectWorkspace: setWorkspace,
  selectSlice,
  selectPad,
  selectBank: setBank,
  clearError,
};

export function setPadParam(pad: number, key: PadParamKey, real: number): void {
  engineActions.setParamReal(`pad.${pad}.${key}`, real);
}

export function readPadParam(pad: number, key: PadParamKey): number {
  return engineActions.paramReal(`pad.${pad}.${key}`);
}
