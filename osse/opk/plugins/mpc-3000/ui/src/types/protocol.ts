/**
 * Wire contract between the React UI and the JUCE plugin.
 *
 * Everything in this file is shared vocabulary. The parameter catalogue at the
 * bottom is the single source of truth for both sides: `plugin/tools/gen-parameter-table.mjs`
 * reads it and emits `plugin/src/ParameterTable.h`.
 *
 * Changing an `id` or a `type` string is a breaking protocol change. Bump
 * PROTOCOL_VERSION and update the C++ side in the same commit.
 */

export const PROTOCOL_VERSION = '1.1.0';

/** Native event identifier used by `emitEventIfBrowserIsVisible`. */
export const EVENT_ID = 'mpcEvent';

// ---------------------------------------------------------------------------
// Domain types
// ---------------------------------------------------------------------------

export type WorkspaceId = 'editor' | 'performance' | 'playlist' | 'piano-roll' | 'mixer' | 'fx' | 'synths' | 'browser' | 'midi' | 'mixology' | 'settings';

export type BankId = 'A' | 'B' | 'C' | 'D' | 'E' | 'F' | 'G' | 'H';

export type ChopMode = 'manual' | 'threshold' | 'grid' | 'regions' | 'bpm';

/**
 * Drum programs keep per-pad slice assignments. Sample programs map one sample
 * chromatically across the pads, so changing the sample updates the whole
 * program at once while per-pad tuning remains available.
 */
export type ProgramMode = 'drum' | 'sample';

/**
 * One slice of a source sample. Frame values are absolute within the sample.
 * Slices are non-destructive: they are metadata until SLICE_COMMIT.
 */
export interface Slice {
  index: number;
  startFrame: number;
  endFrame: number;
  /** Detector confidence 0..1. Manual slices report 1. */
  confidence: number;
  name?: string;
}

export interface SampleInfo {
  id: string;
  name: string;
  frames: number;
  channels: number;
  sampleRate: number;
  undoDepth?: number;
  redoDepth?: number;
}

export interface PadState {
  /** 0..127, matching the OS's 8 banks x 16 pads. */
  pad: number;
  active: boolean;
  voices: number;
  /** Slice currently mapped to this pad, or null when empty. */
  sliceIndex: number | null;
}

export type PlayMode = 'pattern' | 'song';

export interface TransportState {
  playing: boolean;
  recording: boolean;
  /** Position in quarter notes. */
  positionBeats: number;
  tempo: number;
  swing: number;
  /** Legacy MPC sequence display; kept for compat. */
  sequence: number;
  playMode: PlayMode;
  activePatternId: string;
  queuedPatternId?: string | null;
  loopEnabled: boolean;
  loopStartBeat: number;
  loopEndBeat: number;
}

export type NoteRepeatRate = '1/4' | '1/8' | '1/16' | '1/32' | '1/8T' | '1/16T' | '1/32T';
export type SixteenLevelsMode = 'off' | 'velocity' | 'tune' | 'filter' | 'decay';
export interface PerformanceState {
  noteRepeatEnabled: boolean;
  noteRepeatRate: NoteRepeatRate;
  noteRepeatLatch: boolean;
  halfLevel: boolean;
  fullLevel: boolean;
  sixteenLevelsMode: SixteenLevelsMode;
  sixteenLevelsPad: number; // source pad 0-63, used when sixteenLevelsMode != off
  padMuteMode: boolean;
  mutedPads: number[]; // pad indices 0-63
}

export interface MemoryState {
  liveBytes: number;
  liveCap: number;
  slotsUsed: number;
  slotsCap: number;
}

// ---------------------------------------------------------------------------
// VST3 hosting
// ---------------------------------------------------------------------------

export interface Vst3PluginInfo {
  /** Stable identifier from the scanner (typically PluginDescription::createIdentifierString). */
  id: string;
  name: string;
  vendor: string;
  version: string;
  category: string;
  path: string;
  isInstrument: boolean;
  /** Where the plugin was discovered (e.g. "Common Files VST3", "E:\\VST PLUGINS", "User folder"). */
  source?: string;
}

export type HostedPluginStatus = 'loading' | 'loaded' | 'failed' | 'missing';

export interface HostedPluginState {
  instanceId: string;
  pluginId: string;
  name: string;
  vendor: string;
  category: string;
  /** Effect inserts live in the FX chain; instruments live in the program slot. */
  role: 'effect' | 'instrument';
  status: HostedPluginStatus;
  /** True when this instrument is the one receiving MIDI and rendered. */
  active?: boolean;
  /** 0 = omni, 1-16 = only that MIDI channel reaches the instrument. */
  midiChannel?: number;
  /** True when this instrument renders alongside the active instrument. */
  receivesMidi?: boolean;
  /** Effect insert routing: mixer channel 0-7, or -1 for the master/global chain. */
  mixerChannel?: number;
  /** Effect insert slot 0-3 when mixerChannel >= 0. */
  insertSlot?: number;
  bypassed: boolean;
  latencySamples: number;
  latencyMs: number;
  editorOpen: boolean;
  error?: string;
}

export interface PluginFolderStat {
  path: string;
  label: string;
  pluginCount: number;
  instrumentCount: number;
  effectCount: number;
}

export interface PluginHostState {
  scanned: boolean;
  scanning: boolean;
  /** 0..1 scan progress. */
  scanProgress: number;
  scanError?: string;
  synthFolders?: string[];
  lastScanAt?: number | null;
  folderStats?: PluginFolderStat[];
  plugins: Vst3PluginInfo[];
  hosted: HostedPluginState[];
}

// ---------------------------------------------------------------------------
// MIDI learn
// ---------------------------------------------------------------------------

export type MidiMessageKind = 'cc' | 'note' | 'pressure' | 'pitchbend';
export type MidiTargetKind = 'param' | 'pad' | 'transport' | 'vst3' | 'mpc' | 'qlink';

export interface MidiMapping {
  id: string;
  message: MidiMessageKind;
  /** 0 = omni, 1-16 otherwise. */
  channel: number;
  number: number;
  targetKind: MidiTargetKind;
  targetId: string;
  targetIndex: number;
  min: number;
  max: number;
  relative: boolean;
  global: boolean;
  enabled: boolean;
  label: string;
  /** Provenance: auto mappings can be reverted without touching manual overrides. */
  origin?: 'manual' | 'auto' | 'imported';
}

export interface MidiLearnTarget {
  kind: MidiTargetKind;
  id: string;
  index?: number;
  relative?: boolean;
  min?: number;
  max?: number;
  global?: boolean;
}

export interface MidiTemplateEntry {
  paramId: string;
  cc: number;
  channel: number;
  relative: boolean;
  /** True for auto-map-generated entries; manual entries survive revert. */
  auto?: boolean;
}

export interface MidiTemplateInfo {
  pluginId: string;
  name: string;
  entries: MidiTemplateEntry[];
}

export interface MidiState {
  learning: boolean;
  learnTarget?: {
    kind: MidiTargetKind;
    id: string;
    index: number;
    global: boolean;
  };
  project: MidiMapping[];
  global: MidiMapping[];
  /** Per-plugin auto-map templates stored outside the project. */
  templates?: MidiTemplateInfo[];
  templateStore?: { path: string; saveOk: boolean };
  autoMap?: { target: string; added: number; template: number; conflicts?: number; replaced?: boolean };
  autoMapRevert?: { target: string; removed: number };
}

export interface ProjectState {
  name: string;
  sampleId: string | null;
  bank: BankId;
  startPad: number;
  chopMode: ChopMode;
  programMode: ProgramMode;
}

// ---------------------------------------------------------------------------
// Sequencer / arrangement (FL-style pattern + playlist)
// ---------------------------------------------------------------------------

export type NoteLaneKind = 'drum' | 'melodic';

export interface NoteEvent {
  id: string;
  /** Drum: pad index 0-63. Melodic: MIDI note 0-127. */
  pitch: number;
  startBeat: number;
  lengthBeat: number;
  velocity: number; // 1-127
  pan?: number; // -1..1
  releaseBeat?: number; // additional release tail in beats
  cc74?: number; // 0..127, brightness/filter CC lane
  mute?: boolean;
}

export interface AutomationPoint {
  beat: number;
  value: number; // 0..1
  handleIn?: { beat: number; value: number };
  handleOut?: { beat: number; value: number };
}

export interface AutomationLane {
  id: string;
  target: string; // e.g. cc:74, param:filter.cutoff
  points: AutomationPoint[];
  enabled?: boolean;
  curve?: 'linear' | 'step' | 'smooth';
  tension?: number; // 0..1 for smooth curves
}

export interface Pattern {
  id: string;
  name: string;
  color: string;
  lengthBeats: number;
  /** Channel/instrument routing key; MVP uses pad program / default instrument. */
  channelId: string;
  laneKind: NoteLaneKind;
  notes: NoteEvent[];
  automationLanes?: AutomationLane[];
  scaleRoot?: number;
  scaleMode?: 'off' | 'major' | 'minor' | 'pentatonic';
  foldScale?: boolean;
  /** When true, drum note pitch is an absolute pad index 0-63 (imported MPC patterns). */
  absolutePads?: boolean;
}

export interface ArrangementClip {
  id: string;
  patternId: string;
  trackIndex: number;
  startBeat: number;
  lengthBeat: number;
  offsetBeat: number;
  mute?: boolean;
}

/**
 * Named song section (Lemon-style marker): a labelled beat range over the
 * clip timeline. Playback ignores sections; they locate and loop.
 */
export interface SectionMarker {
  id: string;
  name: string;
  startBeat: number;
  lengthBeats: number;
  color?: string;
}

/**
 * Named snapshot of the clip timeline (Lemon-style arrangement). Patterns
 * are shared — only the clip list is stored per arrangement.
 */
export interface SavedArrangement {
  id: string;
  name: string;
  clips: ArrangementClip[];
  createdAt: number;
}

export interface Track {
  id: string;
  name: string;
  color: string;
  mixerChannel: number;
  mute?: boolean;
  solo?: boolean;
}

export interface SequencerState {
  patterns: Pattern[];
  clips: ArrangementClip[];
  tracks?: Track[];
  trackCount: number;
  selectedPatternId: string | null;
  selectedClipId: string | null;
  snapBeat: number;
  /** Named song sections. Optional: old saves and older engines omit it. */
  sections?: SectionMarker[];
  /** Named clip-timeline snapshots. Optional, same tolerance. */
  arrangements?: SavedArrangement[];
}

// ---------------------------------------------------------------------------
// Mixer (Neve-inspired console)
// ---------------------------------------------------------------------------

export type MixerBusId = 'A' | 'B' | 'C' | 'D' | 'master';

export interface MixerInsertSlot {
  id: string;
  name: string;
  /** Built-in insert type: ''/'none', 'comp', 'sat', 'crush'. */
  type?: string;
  enabled: boolean;
}

export interface MixerChannelState {
  id: string;
  name: string;
  color: string;
  source: string;
  gainDb: number;
  pan: number;
  mute: boolean;
  solo: boolean;
  insertBypass: boolean;
  eqBypass: boolean;
  sendA: number;
  sendB: number;
  peakL: number;
  peakR: number;
  rmsL: number;
  rmsR: number;
  /** 24-band analyzer magnitudes (0..1), from audio engine/bridge when available. */
  spectrum?: number[];
  /** Stereo correlation -1..1, from audio engine/bridge when available. */
  correlation?: number;
  inserts: MixerInsertSlot[];
}

export interface MixerState {
  channels: MixerChannelState[];
  master: MixerChannelState;
  buses: MixerChannelState[];
  selectedChannelId: string;
  latencyMs?: number;
  latencySamples?: number;
}

// ---------------------------------------------------------------------------
// Synths / instruments (BeatHouse synth rack)
// ---------------------------------------------------------------------------

export interface Vst3ParamInfo {
  id: string;
  name: string;
  category?: string;
  rank?: number;
  label?: string;
  text?: string;
  numSteps?: number;
  isDiscrete?: boolean;
  defaultValue?: number;
  value?: number;
}

export interface SynthParamDef {
  id: string;
  name: string;
  min: number;
  max: number;
  defaultValue: number;
  value: number;
  step?: number;
  numSteps?: number;
  isDiscrete?: boolean;
  /** Formatted display value from the synth, e.g. "1.24 kHz" or "Triangle". */
  text?: string;
  choices?: string[];
  group?: string;
  category?: string;
  rank?: number;
}

export interface SynthPresetInfo {
  id: string;
  name: string;
  category?: string;
}

export interface SynthInfo {
  id: string;
  name: string;
  type: 'builtin' | 'vst3';
  vendor?: string;
  version?: string;
  active: boolean;
  features: string[];
  patchName?: string;
  params?: SynthParamDef[];
  presets?: SynthPresetInfo[];
}

export interface SynthState {
  synths: SynthInfo[];
  activeSynthId: string | null;
}

// ---------------------------------------------------------------------------
// UI -> C++
// ---------------------------------------------------------------------------

export interface UiReady {
  type: 'UI_READY';
}
export interface ParamSet {
  type: 'PARAM_SET';
  id: string;
  /** Normalised 0..1. C++ denormalises through the parameter's range. */
  value: number;
}
export interface ParamBatchSet {
  type: 'PARAM_BATCH_SET';
  values: Record<string, number>;
}
export interface GestureBegin {
  type: 'GESTURE_BEGIN';
  id: string;
}
export interface GestureEnd {
  type: 'GESTURE_END';
  id: string;
}
export interface SnapshotRequest {
  type: 'SNAPSHOT_REQUEST';
}
export interface ProjectSaveRequest {
  type: 'PROJECT_SAVE';
}
export interface ProjectLoadRequest {
  type: 'PROJECT_LOAD';
  /** JSON string of a previously saved project snapshot. */
  payload: string;
}
export interface PadTrigger {
  type: 'PAD_TRIGGER';
  pad: number;
  velocity: number;
}
export interface PadRelease {
  type: 'PAD_RELEASE';
  pad: number;
}
export interface TransportCommand {
  type: 'TRANSPORT';
  command: 'play' | 'stop' | 'rewind' | 'record' | 'locate' | 'tapTempo';
  value?: number;
}
export interface PerformanceSet {
  type: 'PERFORMANCE_SET';
  patch: Partial<PerformanceState>;
}
export interface SequenceQueue {
  type: 'SEQUENCE_QUEUE';
  patternId: string | null;
}
export interface EraseEvents {
  type: 'ERASE_EVENTS';
  patternId?: string;
  pad?: number; // if omitted, erase all in pattern
  fromBeat?: number;
  toBeat?: number;
}
export interface PadMuteToggle {
  type: 'PAD_MUTE_TOGGLE';
  pad: number;
  muted?: boolean;
}
export interface PadClear {
  type: 'PAD_CLEAR';
  pad: number;
}
export interface BrowserManifestRequest {
  type: 'BROWSER_MANIFEST_REQUEST';
  path?: string;
}
export interface SystemOpenPath {
  type: 'SYSTEM_OPEN_PATH';
  path: string;
  reveal?: boolean;
}
export interface SampleFxOpen { type: 'SAMPLE_FX_OPEN'; fxId: 've1' | 'tape'; }
export interface SampleFxProcess { type: 'SAMPLE_FX_PROCESS'; fxId: 've1' | 'tape'; apply: boolean; keepTail?: boolean; }
export interface SampleFxClose { type: 'SAMPLE_FX_CLOSE'; fxId: 've1' | 'tape'; restore: boolean; }
export interface SampleImport {
  type: 'SAMPLE_IMPORT';
}
export interface SampleImportPath {
  type: 'SAMPLE_IMPORT_PATH';
  path: string;
}
export interface SampleImportToPad {
  type: 'SAMPLE_IMPORT_TO_PAD';
  path: string;
  pad: number;
  /** When true (default), create a whole-sample slice if needed and make pad immediately playable. */
  assign?: boolean;
}
export interface SliceDetect {
  type: 'SLICE_DETECT';
  sampleId: string;
  mode: ChopMode;
  threshold?: number;
  minTimeMs?: number;
  regions?: number;
  gridDivisions?: number;
  bars?: number;
  beats?: number;
  timeDiv?: number;
}
export interface SliceEdit {
  type: 'SLICE_EDIT';
  sampleId: string;
  slices: Slice[];
}
export interface SliceCommit {
  type: 'SLICE_COMMIT';
  sampleId: string;
  bank: BankId;
  startPad: number;
  /** Root slice for sample programs; ignored by drum programs. */
  rootSlice?: number;
  /** Clear unmapped pads in the target bank range to avoid stale chops sounding. */
  clearUnmapped?: boolean;
  /** Auto-route committed pads to mixer channels. Omitted/none preserves current behavior. */
  autoRoute?: 'none' | 'by-bank' | 'by-pad-group' | 'single';
}
export interface SliceTrigger {
  type: 'SLICE_TRIGGER';
  sampleId: string;
  index: number;
}
export interface ProgramModeSet {
  type: 'PROGRAM_MODE_SET';
  mode: ProgramMode;
}
export interface Vst3Scan {
  type: 'VST3_SCAN';
}
export interface Vst3ScanCancel {
  type: 'VST3_SCAN_CANCEL';
}
export interface Vst3AddFolder {
  type: 'VST3_ADD_FOLDER';
  path: string;
}
export interface Vst3RemoveFolder {
  type: 'VST3_REMOVE_FOLDER';
  path: string;
}
export interface Vst3Load {
  type: 'VST3_LOAD';
  instanceId: string;
  pluginId: string;
  role: 'effect' | 'instrument';
  /** Effect only: mixer channel 0-7. Omit for the master/global chain. */
  mixerChannel?: number;
  /** Effect only: insert slot 0-3. */
  insertSlot?: number;
}
export interface Vst3GetParams {
  type: 'VST3_GET_PARAMS';
  instanceId: string;
}
export interface Vst3SetParam {
  type: 'VST3_SET_PARAM';
  instanceId: string;
  paramId: string;
  /** Normalised 0..1 as reported by VST3_GET_PARAMS. */
  value: number;
}
export interface Vst3Unload {
  type: 'VST3_UNLOAD';
  instanceId: string;
}
export interface Vst3Bypass {
  type: 'VST3_BYPASS';
  instanceId: string;
  bypassed: boolean;
}
export interface Vst3Route {
  type: 'VST3_ROUTE';
  instanceId: string;
  /** 0 = omni, 1-16 = only that channel. */
  midiChannel: number;
  /** Opt in to multi-instrument rendering alongside the active instrument. */
  receivesMidi: boolean;
}
export interface Vst3EffectRoute {
  type: 'VST3_EFFECT_ROUTE';
  instanceId: string;
  /** Mixer channel 0-7, or -1 for master/global chain. */
  mixerChannel: number;
  /** Insert slot 0-3 when mixerChannel >= 0, else -1. */
  insertSlot: number;
}
export interface Vst3Editor {
  type: 'VST3_EDITOR';
  instanceId: string;
  open: boolean;
}
export interface MachineInput {
  type: 'MACHINE_INPUT';
  kind: 'key' | 'wheel' | 'slider' | 'pad';
  code: number;
  value: number;
}
export interface FxChain {
  type: string;
  bypass: boolean;
}
/** Which processing bus a chain belongs to. */
export type FxBusId = 'master' | 'auxA' | 'auxB';
export interface FxChains {
  master: FxChain[];
  auxA: FxChain[];
  auxB: FxChain[];
}
export interface FxChainSet {
  type: 'FX_CHAIN_SET';
  /** Omitted = master, so an older UI keeps its previous meaning. */
  bus?: FxBusId;
  slots: FxChain[];
}

export interface SequencerSetPlayMode {
  type: 'SEQUENCER_SET_PLAY_MODE';
  playMode: PlayMode;
}
export interface SequencerSelectPattern {
  type: 'SEQUENCER_SELECT_PATTERN';
  patternId: string;
}
export interface SequencerUpsertPattern {
  type: 'SEQUENCER_UPSERT_PATTERN';
  pattern: Pattern;
}
export interface SequencerDeletePattern {
  type: 'SEQUENCER_DELETE_PATTERN';
  patternId: string;
}
export interface SequencerUpsertClip {
  type: 'SEQUENCER_UPSERT_CLIP';
  clip: ArrangementClip;
}
export interface SequencerDeleteClip {
  type: 'SEQUENCER_DELETE_CLIP';
  clipId: string;
}
export interface SequencerUpsertSection {
  type: 'SEQUENCER_UPSERT_SECTION';
  section: SectionMarker;
}
export interface SequencerDeleteSection {
  type: 'SEQUENCER_DELETE_SECTION';
  sectionId: string;
}
export interface SequencerSaveArrangement {
  type: 'SEQUENCER_SAVE_ARRANGEMENT';
  arrangement: SavedArrangement;
}
export interface SequencerRecallArrangement {
  type: 'SEQUENCER_RECALL_ARRANGEMENT';
  arrangementId: string;
}
export interface SequencerDeleteArrangement {
  type: 'SEQUENCER_DELETE_ARRANGEMENT';
  arrangementId: string;
}
export interface SequencerSetNotes {
  type: 'SEQUENCER_SET_NOTES';
  patternId: string;
  notes: NoteEvent[];
}
export interface SequencerQuantize {
  type: 'SEQUENCER_QUANTIZE';
  patternId?: string;
  gridBeats: number;
  strength: number;
}
export interface SequencerHumanize {
  type: 'SEQUENCER_HUMANIZE';
  patternId?: string;
  timingBeats: number;
  velocityAmount: number;
  seed?: number;
}
export interface SequencerSetTracks {
  type: 'SEQUENCER_SET_TRACKS';
  tracks: Track[];
}
export interface SequencerSetLoop {
  type: 'SEQUENCER_SET_LOOP';
  enabled: boolean;
  startBeat: number;
  endBeat: number;
}
export interface ChordProgressionApply {
  type: 'CHORD_PROGRESSION_APPLY';
  generatedPatternId?: string;
  patternId?: string;
  keyRootPc?: number;
  scaleRoot?: number;
  mode?: string;
  scaleMode?: string;
  lengthBeats?: number;
  progressionLengthBeats?: number;
  styleArchetype?: string;
  styleId?: string;
  seed?: number;
  chordLengthBeats?: number;
  role?: string;
  registerMin?: number;
  registerMax?: number;
  velocity?: number;
  noteLengthBeats?: number;
}
export interface SessionPlayerApply {
  type: 'SESSION_PLAYER_APPLY';
  generatedPatternId?: string;
  patternId?: string;
  sourcePatternId?: string;
  sourceId?: string;
  channelId?: string;
  styleId?: string;
  styleArchetype?: string;
  seed?: number;
  role?: string;
  registerMin?: number;
  registerMax?: number;
  velocity?: number;
  progressionLengthBeats?: number;
  lengthBeats?: number;
}
export interface NotationAnalyze {
  type: 'NOTATION_ANALYZE';
  patternId?: string;
}
export interface GeneratedTakePromote {
  type: 'GENERATED_TAKE_PROMOTE';
  takePatternId: string;
  targetPatternId: string;
}
export interface MixerSetChannel {
  type: 'MIXER_SET_CHANNEL';
  channelId: string;
  patch: Partial<Pick<MixerChannelState, 'name' | 'source' | 'color' | 'gainDb' | 'pan' | 'mute' | 'solo' | 'insertBypass' | 'eqBypass' | 'sendA' | 'sendB' | 'inserts'>>;
}
export interface MixerSelectChannel {
  type: 'MIXER_SELECT_CHANNEL';
  channelId: string;
}
export interface SynthSelect {
  type: 'SYNTH_SELECT';
  synthId: string;
}
export interface SynthParamSet {
  type: 'SYNTH_PARAM_SET';
  synthId: string;
  paramId: string;
  value: number;
}
/** Batched parameter write; one state snapshot for a whole frame. */
export interface SynthParamSetMany {
  type: 'SYNTH_PARAM_SET_MANY';
  synthId: string;
  params: Record<string, number>;
}
export interface SynthPresetAction {
  type: 'SYNTH_PRESET_ACTION';
  synthId: string;
  action: 'reset' | 'randomize' | 'load' | 'save' | 'delete' | 'rename';
  presetId?: string;
  name?: string;
}
export interface SynthPanic {
  type: 'SYNTH_PANIC';
}
export interface SynthScan {
  type: 'SYNTH_SCAN';
}
/** Play the built-in ChipString engine from the React keybed. */
export interface SynthNote {
  type: 'SYNTH_NOTE';
  note: number;
  /** 1..127. Ignored for note-off. */
  velocity?: number;
  on: boolean;
  /** Pattern/instrument routing channel. Defaults to chipstring for compat. */
  channelId?: string;
}
/** Route the built-in melodic engine to a mixer channel (0-7). */
export interface SynthSetChannel {
  type: 'SYNTH_SET_CHANNEL';
  channel: number;
}

export type PadPlayMode = 'oneShot' | 'noteOn' | 'noteOff';
export type LayerPlayMode = 'velocity' | 'cycle' | 'random';
export interface PadLayer {
  sampleSlot?: number;
  sliceIndex?: number;
  velocityMin?: number;
  velocityMax?: number;
  levelDb?: number;
  pan?: number;
  tuneSemis?: number;
  fineCents?: number;
}
export type PadFilterType = 'lowpass' | 'highpass' | 'bandpass' | 'off';
export interface PadProgram {
  playMode?: PadPlayMode;
  padPoly?: boolean;
  /** Mixer channel 0-7. */
  channel?: number;
  muteGroup?: number;
  muteTargets?: number[];
  simultaneous?: number[];
  layerPlay?: LayerPlayMode;
  layers?: PadLayer[];
  ampAttackMs?: number;
  ampDecayMs?: number;
  ampSustain?: number;
  ampReleaseMs?: number;
  filterType?: PadFilterType;
  filterCutoffHz?: number;
  filterRes?: number;
  filterEnvDepth?: number;
}
export interface PadProgramSet {
  type: 'PAD_PROGRAM_SET';
  pad: number;
  program: PadProgram;
}
export interface SampleEdit {
  type: 'SAMPLE_EDIT';
  op: 'normalize' | 'reverse' | 'gain' | 'fadeIn' | 'fadeOut' | 'bitReduce' | 'stereoToMono' | 'trim' | 'extract' | 'silence' | 'delete' | 'copy' | 'detectBpm' | 'timeStretch' | 'pitchShift';
  a?: number;
  b?: number;
  c?: number;
}
export interface FindZeroCrossing {
  type: 'FIND_ZERO_CROSSING';
  frame: number;
  radius?: number;
  target?: string;
}
export interface SampleEditUndo {
  type: 'SAMPLE_EDIT_UNDO';
}
export interface SampleEditRedo {
  type: 'SAMPLE_EDIT_REDO';
}
export interface PreviewRange {
  type: 'PREVIEW_RANGE';
  startFrame: number;
  endFrame: number;
  velocity?: number;
}
export interface PreviewStop {
  type: 'PREVIEW_STOP';
}
export interface MidiLearnBegin {
  type: 'MIDI_LEARN_BEGIN';
  target: MidiLearnTarget;
}
export interface MidiLearnCancel {
  type: 'MIDI_LEARN_CANCEL';
}
export interface MidiMappingDelete {
  type: 'MIDI_MAPPING_DELETE';
  id: string;
}
export interface MidiMappingRetarget {
  type: 'MIDI_MAPPING_RETARGET';
  id: string;
  target: MidiLearnTarget;
}
export interface MidiMappingClear {
  type: 'MIDI_MAPPING_CLEAR';
  global: boolean;
}
export interface MidiTemplateRefresh {
  type: 'MIDI_TEMPLATE_REFRESH';
}
export interface MidiTemplateClear {
  type: 'MIDI_TEMPLATE_CLEAR';
  /** Omit to clear every stored template. */
  pluginId?: string;
}
export interface MidiTemplateEntryDelete {
  type: 'MIDI_TEMPLATE_ENTRY_DELETE';
  pluginId: string;
  paramId: string;
}
export interface MidiTemplateEntrySet {
  type: 'MIDI_TEMPLATE_ENTRY_SET';
  pluginId: string;
  paramId: string;
  cc: number;
  channel: number;
  relative: boolean;
}
export interface MidiProfileImport {
  type: 'MIDI_PROFILE_IMPORT';
}
export interface MidiProfileExport {
  type: 'MIDI_PROFILE_EXPORT';
}
export interface MidiAutoMap {
  type: 'MIDI_AUTO_MAP';
  target: string;
  global?: boolean;
  /** Replace colliding physical mappings instead of skipping them. */
  replace?: boolean;
}
export interface MidiAutoMapRevert {
  type: 'MIDI_AUTO_MAP_REVERT';
  target: string;
  global?: boolean;
}
export interface MpcImportRequest {
  type: 'MPC_IMPORT';
}
export interface MpcExportProgram {
  type: 'MPC_EXPORT_PROGRAM';
}
export interface MpcExportSequence {
  type: 'MPC_EXPORT_SEQUENCE';
}
export interface MpcExportMidi {
  type: 'MPC_EXPORT_MIDI';
}
export interface MpcExportPgm {
  type: 'MPC_EXPORT_PGM';
}
export interface MpcExportAps {
  type: 'MPC_EXPORT_APS';
}

export type UiMessage =
  | UiReady
  | ParamSet
  | ParamBatchSet
  | GestureBegin
  | GestureEnd
  | SnapshotRequest
  | ProjectSaveRequest
  | ProjectLoadRequest
  | PadTrigger
  | PadRelease
  | TransportCommand
  | PerformanceSet
  | SequenceQueue
  | EraseEvents
  | PadMuteToggle
  | PadClear
  | BrowserManifestRequest
  | SystemOpenPath
  | SampleFxOpen
  | SampleFxProcess
  | SampleFxClose
  | SampleImport
  | SampleImportPath
  | SampleImportToPad
  | SliceDetect
  | SliceEdit
  | SliceCommit
  | SliceTrigger
  | ProgramModeSet
  | Vst3Scan
  | Vst3ScanCancel
  | Vst3AddFolder
  | Vst3RemoveFolder
  | Vst3Load
  | Vst3GetParams
  | Vst3SetParam
  | Vst3Unload
  | Vst3Bypass
  | Vst3Route
  | Vst3EffectRoute
  | Vst3Editor
  | MachineInput
  | FxChainSet
  | SequencerSetPlayMode
  | SequencerSelectPattern
  | SequencerUpsertPattern
  | SequencerDeletePattern
  | SequencerUpsertClip
  | SequencerDeleteClip
  | SequencerUpsertSection
  | SequencerDeleteSection
  | SequencerSaveArrangement
  | SequencerRecallArrangement
  | SequencerDeleteArrangement
  | SequencerSetNotes
  | SequencerQuantize
  | SequencerHumanize
  | SequencerSetTracks
  | SequencerSetLoop
  | ChordProgressionApply
  | SessionPlayerApply
  | NotationAnalyze
  | GeneratedTakePromote
  | MixerSetChannel
  | MixerSelectChannel
  | SynthSelect
  | SynthParamSet
  | SynthParamSetMany
  | SynthPresetAction
  | SynthScan
  | SynthPanic
  | SynthNote
  | SynthSetChannel
  | PadProgramSet
  | SampleEdit
  | FindZeroCrossing
  | SampleEditUndo
  | SampleEditRedo
  | PreviewRange
  | PreviewStop
  | MidiLearnBegin
  | MidiLearnCancel
  | MidiMappingDelete
  | MidiMappingRetarget
  | MidiMappingClear
  | MidiTemplateRefresh
  | MidiTemplateClear
  | MidiTemplateEntryDelete
  | MidiTemplateEntrySet
  | MidiProfileImport
  | MidiProfileExport
  | MidiAutoMap
  | MidiAutoMapRevert
  | MpcImportRequest
  | MpcExportProgram
  | MpcExportSequence
  | MpcExportMidi
  | MpcExportPgm
  | MpcExportAps;

/** What the bridge actually serialises: the message plus envelope fields. */
export type OutgoingMessage = UiMessage & {
  protocolVersion: string;
  seq: number;
};

// ---------------------------------------------------------------------------
// C++ -> UI
// ---------------------------------------------------------------------------

export interface SnapshotEvent {
  type: 'SNAPSHOT';
  params: Record<string, number>;
  transport: TransportState;
  performance?: PerformanceState;
  project: ProjectState;
  sample: SampleInfo | null;
  slices: Slice[];
  pads: PadState[];
  memory: MemoryState;
  sequencer: SequencerState;
  mixer: MixerState;
  /** Engine-owned FX chains per bus; absent on older processors. */
  fx?: FxChains;
  synths?: SynthState;
  pluginHost?: PluginHostState;
  midi?: MidiState;
}
export interface ProjectSnapshotEvent {
  type: 'PROJECT_SNAPSHOT';
  /** Opaque JSON project payload suitable for PROJECT_LOAD. */
  payload: string;
}
export interface ProjectLoadedEvent {
  type: 'PROJECT_LOADED';
  ok: boolean;
  message?: string;
}
export interface BrowserManifestEvent {
  type: 'BROWSER_MANIFEST';
  path: string;
  manifest: unknown;
}
export interface SampleFxStateEvent {
  type: 'SAMPLE_FX_STATE';
  fxId: string;
  previewActive: boolean;
  instanceId?: string;
  editorOpen?: boolean;
  busy?: boolean;
  progress?: number;
}
export interface ParamChangedEvent {
  type: 'PARAM_CHANGED';
  id: string;
  value: number;
  origin: 'host' | 'ui' | 'preset';
}
export interface TransportStateEvent {
  type: 'TRANSPORT_STATE';
  state: TransportState;
}
export interface PerformanceStateEvent {
  type: 'PERFORMANCE_STATE';
  performance: PerformanceState;
}
export interface ProjectStateEvent {
  type: 'PROJECT_STATE';
  project: ProjectState;
}
export interface PluginHostStateEvent {
  type: 'PLUGIN_HOST_STATE';
  state: PluginHostState;
}
export interface PadStateEvent {
  type: 'PAD_STATE';
  pad: number;
  active: boolean;
  voices: number;
}
export interface ActiveNotesEvent {
  type: 'ACTIVE_NOTES';
  /** Currently sounding MIDI note numbers (0-127), deduped. */
  notes: number[];
}
export interface SequencerPlaybackEvent {
  type: 'SEQUENCER_PLAYBACK';
  on: boolean;
  pitch: number;
  velocity: number;
  isMelodic: boolean;
  pad: number;
  sampleOffset: number;
  absoluteSample: number;
  beat: number;
  patternId: string;
  noteId: string;
}
export interface SliceCandidatesEvent {
  type: 'SLICE_CANDIDATES';
  sampleId: string;
  mode: ChopMode;
  slices: Slice[];
}
export interface SlicesUpdatedEvent {
  type: 'SLICES_UPDATED';
  sampleId: string;
  slices: Slice[];
}
export interface NotationChordAnalysis {
  rootPc: number;
  bassPc: number;
  quality: string;
  symbol: string;
  roman: string;
  startBeat: number;
  lengthBeat: number;
  noteCount: number;
  pitchClasses: number[];
}
export interface NotationReport {
  valid: boolean;
  key: string;
  scaleRoot: number;
  scaleMode: string;
  detectedMode: string;
  meterNumerator: number;
  meterDenominator: number;
  lengthBeats: number;
  noteCount: number;
  registerMin: number;
  registerMax: number;
  registerCenter: number;
  density: number;
  generatedLane: boolean;
  scalePitchClasses: number[];
  progression: string[];
  romanProgression: string[];
  chords: NotationChordAnalysis[];
}
export interface NotationAnalysisEvent {
  type: 'NOTATION_ANALYSIS';
  patternId: string;
  report: NotationReport | null;
}

export interface SessionPlayerAgentScore {
  agent: string;
  score: number;
  rationale: string;
}

export interface SessionPlayerTake {
  variation: number;
  motifId: string;
  theoryScore: number;
  producerScore: number;
  totalScore: number;
  rationale: string;
}

export interface SessionPlayerResultEvent {
  type: 'SESSION_PLAYER_RESULT';
  patternId: string;
  seed: number;
  styleArchetype: string;
  motifId: string;
  pushPullBeats: number;
  chosenTake: number;
  agentScores: SessionPlayerAgentScore[];
  takes: SessionPlayerTake[];
}
export interface SampleLoadedEvent {
  type: 'SAMPLE_LOADED';
  sample: SampleInfo;
}
export interface MemoryEvent {
  type: 'MEMORY';
  memory: MemoryState;
}
export interface MachineFrameEvent {
  type: 'MACHINE_FRAME';
  seq: number;
}
export interface AckEvent {
  type: 'ACK';
  refSeq: number;
}
export interface SequencerStateEvent {
  type: 'SEQUENCER_STATE';
  sequencer: SequencerState;
}
export interface MixerStateEvent {
  type: 'MIXER_STATE';
  mixer: MixerState;
}
export interface MixerMetersEvent {
  type: 'MIXER_METERS';
  meters: Record<string, { peakL: number; peakR: number; rmsL?: number; rmsR?: number; spectrum?: number[]; correlation?: number }>;
}
export interface Vst3ParamsEvent {
  type: 'VST3_PARAMS';
  instanceId: string;
  params: Vst3ParamInfo[];
}
export interface SynthStateEvent {
  type: 'SYNTH_STATE';
  synths: SynthState;
}

export interface MidiMappingStateEvent {
  type: 'MIDI_MAPPING_STATE';
  state: MidiState;
}
export interface MidiAutoMapResultEvent {
  type: 'MIDI_AUTO_MAP_RESULT';
  target: string;
  added: number;
  template: number;
  conflicts: number;
  replaced: boolean;
}
export interface MidiAutoMapRevertedEvent {
  type: 'MIDI_AUTO_MAP_REVERTED';
  target: string;
  removed: number;
}

export interface MpcImportResultEvent {
  type: 'MPC_IMPORT_RESULT';
  ok: boolean;
  message: string;
  programs: number;
  samples: number;
  pads: number;
  patterns: number;
  notes: number;
  warnings: string[];
}

export interface MpcExportResultEvent {
  type: 'MPC_EXPORT_RESULT';
  ok: boolean;
  message: string;
  path: string;
  samples: number;
  pads: number;
  patterns: number;
}

export interface ZeroCrossingResultEvent {
  type: 'ZERO_CROSSING_RESULT';
  frame: number;
  snappedFrame: number;
  target: string;
}

export interface ErrorEvent {
  type: 'ERROR';
  code: string;
  message: string;
}

export type EngineEvent =
  | SnapshotEvent
  | ParamChangedEvent
  | TransportStateEvent
  | PerformanceStateEvent
  | ProjectStateEvent
  | PluginHostStateEvent
  | PadStateEvent
  | ActiveNotesEvent
  | SequencerPlaybackEvent
  | SliceCandidatesEvent
  | SlicesUpdatedEvent
  | NotationAnalysisEvent
  | SessionPlayerResultEvent
  | SampleLoadedEvent
  | MemoryEvent
  | MachineFrameEvent
  | SequencerStateEvent
  | MixerStateEvent
  | MixerMetersEvent
  | Vst3ParamsEvent
  | SynthStateEvent
  | MidiMappingStateEvent
  | MidiAutoMapResultEvent
  | MidiAutoMapRevertedEvent
  | MpcImportResultEvent
  | MpcExportResultEvent
  | ProjectSnapshotEvent
  | ProjectLoadedEvent
  | BrowserManifestEvent
  | SampleFxStateEvent
  | ZeroCrossingResultEvent
  | AckEvent
  | ErrorEvent;

export type IncomingEvent = EngineEvent & { protocolVersion: string; seq: number };

/**
 * What the bridge forwards to the store: the event payload plus the envelope the
 * host sent with it. The version is optional because mock events and test
 * fixtures are built without an envelope.
 */
export type ReceivedEvent = EngineEvent & { protocolVersion?: string };

// ---------------------------------------------------------------------------
// Parameter catalogue (source of truth)
// ---------------------------------------------------------------------------

export interface ParamSpec {
  id: string;
  label: string;
  group: string;
  unit: string;
  min: number;
  max: number;
  def: number;
  step: number;
  decimals: number;
  /** Displayed as a centre-detented control. */
  bipolar?: boolean;
  /** Frequency-style controls need a logarithmic response. */
  log?: boolean;
}

const padParamDefs = [
  { key: 'level', label: 'Level', unit: 'dB', min: -60, max: 6, def: 0, step: 0.1, decimals: 1, bipolar: false, log: false },
  { key: 'pan', label: 'Pan', unit: '', min: -50, max: 50, def: 0, step: 1, decimals: 0, bipolar: true, log: false },
  { key: 'tune', label: 'Tune', unit: 'st', min: -24, max: 24, def: 0, step: 0.01, decimals: 2, bipolar: true, log: false },
  { key: 'decay', label: 'Decay', unit: 'ms', min: 0, max: 2000, def: 2000, step: 1, decimals: 0, bipolar: false, log: true },
  { key: 'cutoff', label: 'Cutoff', unit: 'Hz', min: 20, max: 18000, def: 18000, step: 1, decimals: 0, bipolar: false, log: true },
  { key: 'reso', label: 'Reso', unit: '%', min: 0, max: 100, def: 0, step: 0.5, decimals: 0, bipolar: false, log: false },
  { key: 'send', label: 'Delay', unit: '%', min: 0, max: 100, def: 0, step: 0.5, decimals: 0, bipolar: false, log: false },
] as const;

export type PadParamKey = (typeof padParamDefs)[number]['key'];
export const PAD_PARAM_DEFS = padParamDefs;
export const PAD_COUNT = 128;
export const PAD_PARAM_COUNT = padParamDefs.length;

const mixerStripParamDefs = [
  { key: 'gain', label: 'Gain', unit: 'dB', min: -60, max: 12, def: 0, step: 0.1, decimals: 1, bipolar: false, log: false },
  { key: 'pan', label: 'Pan', unit: '', min: -100, max: 100, def: 0, step: 1, decimals: 0, bipolar: true, log: false },
  { key: 'hpf', label: 'HPF', unit: 'Hz', min: 20, max: 400, def: 20, step: 1, decimals: 0, bipolar: false, log: true },
  { key: 'loGain', label: 'Lo Gain', unit: 'dB', min: -16, max: 16, def: 0, step: 0.1, decimals: 1, bipolar: true, log: false },
  { key: 'loFreq', label: 'Lo Freq', unit: 'Hz', min: 35, max: 220, def: 60, step: 1, decimals: 0, bipolar: false, log: true },
  { key: 'lmGain', label: 'LM Gain', unit: 'dB', min: -16, max: 16, def: 0, step: 0.1, decimals: 1, bipolar: true, log: false },
  { key: 'lmFreq', label: 'LM Freq', unit: 'Hz', min: 120, max: 2000, def: 360, step: 1, decimals: 0, bipolar: false, log: true },
  { key: 'hmGain', label: 'HM Gain', unit: 'dB', min: -16, max: 16, def: 0, step: 0.1, decimals: 1, bipolar: true, log: false },
  { key: 'hmFreq', label: 'HM Freq', unit: 'Hz', min: 800, max: 8000, def: 3600, step: 1, decimals: 0, bipolar: false, log: true },
  { key: 'hiGain', label: 'Hi Gain', unit: 'dB', min: -16, max: 16, def: 0, step: 0.1, decimals: 1, bipolar: true, log: false },
  { key: 'hiFreq', label: 'Hi Freq', unit: 'Hz', min: 3500, max: 16000, def: 10000, step: 1, decimals: 0, bipolar: false, log: true },
  { key: 'drive', label: 'Drive', unit: '%', min: 0, max: 100, def: 0, step: 0.5, decimals: 0, bipolar: false, log: false },
  { key: 'compThr', label: 'Comp Thr', unit: 'dB', min: -40, max: 0, def: -18, step: 0.1, decimals: 1, bipolar: false, log: false },
  { key: 'compRatio', label: 'Ratio', unit: ':1', min: 1, max: 10, def: 2, step: 0.1, decimals: 1, bipolar: false, log: false },
] as const;

export type MixerStripParamKey = (typeof mixerStripParamDefs)[number]['key'];
export const MIXER_STRIP_PARAM_DEFS = mixerStripParamDefs;
export const MIXER_CHANNEL_COUNT = 8;
export const MIXER_STRIP_IDS = [...Array.from({ length: MIXER_CHANNEL_COUNT }, (_, i) => `ch-${i + 1}`), 'master'] as const;
export type MixerStripId = (typeof MIXER_STRIP_IDS)[number];

const globalParams: ParamSpec[] = [
  { id: 'program.transpose', label: 'Transpose', group: 'program', unit: 'st', min: -24, max: 24, def: 0, step: 1, decimals: 0, bipolar: true },
  { id: 'program.tune', label: 'Tune', group: 'program', unit: 'ct', min: -100, max: 100, def: 0, step: 1, decimals: 0, bipolar: true },
  { id: 'master.gain', label: 'Output', group: 'master', unit: 'dB', min: -24, max: 12, def: 0, step: 0.1, decimals: 1 },
  { id: 'master.mix', label: 'Dry / Wet', group: 'master', unit: '%', min: 0, max: 100, def: 100, step: 0.5, decimals: 0 },
  { id: 'master.character', label: 'Character', group: 'master', unit: '', min: 0, max: 2, def: 0, step: 1, decimals: 0 },
  { id: 'filter.mode', label: 'Filter Mode', group: 'filter', unit: '', min: 0, max: 1, def: 0, step: 1, decimals: 0 },
  { id: 'seq.swing', label: 'Swing', group: 'seq', unit: '%', min: 50, max: 75, def: 50, step: 0.5, decimals: 1 },
  { id: 'seq.strength', label: 'Strength', group: 'seq', unit: '%', min: 0, max: 100, def: 100, step: 0.5, decimals: 0 },
  { id: 'fx.comp.threshold', label: 'Comp Thr', group: 'fx.comp', unit: 'dB', min: -40, max: 0, def: -12, step: 0.1, decimals: 1 },
  { id: 'fx.comp.ratio', label: 'Ratio', group: 'fx.comp', unit: ':1', min: 1, max: 20, def: 4, step: 0.1, decimals: 1 },
  { id: 'fx.comp.attack', label: 'Attack', group: 'fx.comp', unit: 'ms', min: 0.1, max: 100, def: 10, step: 0.1, decimals: 1, log: true },
  { id: 'fx.comp.release', label: 'Release', group: 'fx.comp', unit: 'ms', min: 10, max: 1000, def: 150, step: 1, decimals: 0, log: true },
  { id: 'fx.sat.drive', label: 'Drive', group: 'fx.sat', unit: '%', min: 0, max: 100, def: 20, step: 0.5, decimals: 0 },
  { id: 'fx.sat.tone', label: 'Tone', group: 'fx.sat', unit: '%', min: 0, max: 100, def: 50, step: 0.5, decimals: 0 },
  { id: 'fx.sat.mix', label: 'Mix', group: 'fx.sat', unit: '%', min: 0, max: 100, def: 100, step: 0.5, decimals: 0 },
  { id: 'fx.eq.low', label: 'Low', group: 'fx.eq', unit: 'dB', min: -12, max: 12, def: 0, step: 0.1, decimals: 1, bipolar: true },
  { id: 'fx.eq.mid', label: 'Mid', group: 'fx.eq', unit: 'dB', min: -12, max: 12, def: 0, step: 0.1, decimals: 1, bipolar: true },
  { id: 'fx.eq.high', label: 'High', group: 'fx.eq', unit: 'dB', min: -12, max: 12, def: 0, step: 0.1, decimals: 1, bipolar: true },
  { id: 'fx.delay.time', label: 'Time', group: 'fx.delay', unit: 'ms', min: 0, max: 1000, def: 250, step: 1, decimals: 0 },
  { id: 'fx.delay.feedback', label: 'Feedback', group: 'fx.delay', unit: '%', min: 0, max: 95, def: 30, step: 0.5, decimals: 0 },
  { id: 'fx.delay.mix', label: 'Mix', group: 'fx.delay', unit: '%', min: 0, max: 100, def: 15, step: 0.5, decimals: 0 },
  { id: 'fx.delay.width', label: 'Width', group: 'fx.delay', unit: '%', min: 0, max: 100, def: 100, step: 0.5, decimals: 0 },
  { id: 'fx.limiter.ceiling', label: 'Ceiling', group: 'fx.limiter', unit: 'dB', min: -12, max: 0, def: -0.3, step: 0.1, decimals: 1 },
  { id: 'fx.limiter.release', label: 'Release', group: 'fx.limiter', unit: 'ms', min: 10, max: 500, def: 100, step: 1, decimals: 0, log: true },
  { id: 'fx.chorus.rate', label: 'Rate', group: 'fx.chorus', unit: 'Hz', min: 0.05, max: 5, def: 0.8, step: 0.01, decimals: 2, log: true },
  { id: 'fx.chorus.depth', label: 'Depth', group: 'fx.chorus', unit: '%', min: 0, max: 100, def: 45, step: 0.5, decimals: 0 },
  { id: 'fx.chorus.mix', label: 'Mix', group: 'fx.chorus', unit: '%', min: 0, max: 100, def: 35, step: 0.5, decimals: 0 },
  { id: 'fx.phaser.rate', label: 'Rate', group: 'fx.phaser', unit: 'Hz', min: 0.05, max: 5, def: 0.5, step: 0.01, decimals: 2, log: true },
  { id: 'fx.phaser.depth', label: 'Depth', group: 'fx.phaser', unit: '%', min: 0, max: 100, def: 60, step: 0.5, decimals: 0 },
  { id: 'fx.phaser.feedback', label: 'Feedback', group: 'fx.phaser', unit: '%', min: 0, max: 95, def: 40, step: 0.5, decimals: 0 },
  { id: 'fx.reverb.size', label: 'Size', group: 'fx.reverb', unit: '%', min: 0, max: 100, def: 55, step: 0.5, decimals: 0 },
  { id: 'fx.reverb.decay', label: 'Decay', group: 'fx.reverb', unit: 's', min: 0.2, max: 10, def: 2.5, step: 0.01, decimals: 2, log: true },
  { id: 'fx.reverb.mix', label: 'Mix', group: 'fx.reverb', unit: '%', min: 0, max: 100, def: 25, step: 0.5, decimals: 0 },
  { id: 'fx.filter.cutoff', label: 'Cutoff', group: 'fx.filter', unit: 'Hz', min: 20, max: 18000, def: 2000, step: 1, decimals: 0, log: true },
  { id: 'fx.filter.reso', label: 'Reso', group: 'fx.filter', unit: '%', min: 0, max: 100, def: 20, step: 0.5, decimals: 0 },
  { id: 'fx.crush.bits', label: 'Bits', group: 'fx.crush', unit: 'bit', min: 4, max: 16, def: 16, step: 0.1, decimals: 1 },
  { id: 'fx.crush.rate', label: 'Downsample', group: 'fx.crush', unit: '×', min: 1, max: 32, def: 1, step: 1, decimals: 0 },
  { id: 'fx.crush.mix', label: 'Mix', group: 'fx.crush', unit: '%', min: 0, max: 100, def: 100, step: 0.5, decimals: 0 },
  { id: 'outstage.drive', label: 'Drive', group: 'outstage', unit: '%', min: 0, max: 100, def: 20, step: 0.5, decimals: 0 },
  { id: 'outstage.reconFc', label: 'Recon FC', group: 'outstage', unit: 'Hz', min: 10000, max: 40000, def: 26000, step: 100, decimals: 0 },
  { id: 'outstage.deemphasis', label: 'De-emphasis', group: 'outstage', unit: '', min: 0, max: 1, def: 0, step: 1, decimals: 0 },
  { id: 'outstage.noise', label: 'Noise', group: 'outstage', unit: '%', min: 0, max: 100, def: 0, step: 0.5, decimals: 0 },
  { id: 'outstage.crosstalk', label: 'Crosstalk', group: 'outstage', unit: '%', min: 0, max: 100, def: 0, step: 0.5, decimals: 0 },
  { id: 'outstage.osFactor', label: 'OS Factor', group: 'outstage', unit: 'x', min: 0, max: 8, def: 0, step: 4, decimals: 0 },
];

function buildPadParams(): ParamSpec[] {
  const out: ParamSpec[] = [];
  for (let pad = 0; pad < PAD_COUNT; pad++) {
    const bank = 'ABCDEFGH'[Math.floor(pad / 16)];
    const label = `${bank}${String((pad % 16) + 1).padStart(2, '0')}`;
    for (const def of padParamDefs) {
      out.push({
        id: `pad.${pad}.${def.key}`,
        label: `${label} ${def.label}`,
        group: 'pad',
        unit: def.unit,
        min: def.min,
        max: def.max,
        def: def.def,
        step: def.step,
        decimals: def.decimals,
        bipolar: def.bipolar,
        log: def.log,
      });
    }
  }
  return out;
}

function buildMixerParams(): ParamSpec[] {
  const out: ParamSpec[] = [];
  for (const stripId of MIXER_STRIP_IDS) {
    const labelPrefix = stripId === 'master' ? 'Master' : `Ch ${stripId.slice(3)}`;
    for (const def of mixerStripParamDefs) {
      out.push({
        id: `mix.${stripId}.${def.key}`,
        label: `${labelPrefix} ${def.label}`,
        group: stripId === 'master' ? 'mix.master' : 'mix.ch',
        unit: def.unit,
        min: def.min,
        max: def.max,
        def: def.def,
        step: def.step,
        decimals: def.decimals,
        bipolar: def.bipolar,
        log: def.log,
      });
    }
  }
  return out;
}

export const PARAMETER_CATALOG: ParamSpec[] = [...globalParams, ...buildPadParams(), ...buildMixerParams()];

export const PARAM_BY_ID: Record<string, ParamSpec> = Object.fromEntries(
  PARAMETER_CATALOG.map((p) => [p.id, p]),
);

export const padParamId = (pad: number, key: PadParamKey): string => {
  const id = `pad.${pad}.${key}`;
  return id;
};
export const mixerParamId = (stripId: MixerStripId, key: MixerStripParamKey): string => {
  const id = `mix.${stripId}.${key}`;
  return id;
};

export function defaultParameterValues(): Record<string, number> {
  // The wire protocol and every UI control consume normalised 0..1 values.
  // Returning real-world defaults here used to leave knobs/faders at impossible
  // positions until the backend pushed its first update.
  const values: Record<string, number> = {};
  for (const spec of PARAMETER_CATALOG) values[spec.id] = normalise(spec, spec.def);
  return values;
}

/** Normalise a real value into the 0..1 range the wire protocol uses. */
export function normalise(spec: ParamSpec, value: number): number {
  if (spec.log) {
    const min = Math.max(spec.min, 1e-6);
    const v = Math.max(min, value);
    return clamp01(Math.log(v / min) / Math.log(spec.max / min));
  }
  const span = spec.max - spec.min;
  return span === 0 ? 0 : clamp01((value - spec.min) / span);
}

/** Inverse of `normalise`; respects a logarithmic law when the spec asks for it. */
export function denormalise(spec: ParamSpec, norm: number): number {
  const n = clamp01(norm);
  if (spec.log) {
    const min = Math.max(spec.min, 1e-6);
    return min * Math.pow(spec.max / min, n);
  }
  return spec.min + n * (spec.max - spec.min);
}

export function formatParam(spec: ParamSpec, value: number): string {
  const fixed = value.toFixed(spec.decimals);
  return spec.unit ? `${fixed} ${spec.unit}` : fixed;
}

function clamp01(v: number): number {
  if (v < 0) return 0;
  if (v > 1) return 1;
  return v;
}
