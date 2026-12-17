import { palette } from '../lib/palette';
import {
  defaultParameterValues,
  type ArrangementClip,
  type BankId,
  type ChopMode,
  type EngineEvent,
  type HostedPluginState,
  type MemoryState,
  type MidiMapping,
  type MidiState,
  type MixerChannelState,
  type MixerState,
  type NoteEvent,
  type PadState,
  type ParamSet,
  type Pattern,
  type PluginHostState,
  type ProgramMode,
  type ProjectState,
  type SampleInfo,
  type SequencerState,
  type Slice,
  type SynthState,
  type TransportState,
  type PerformanceState,
  type UiMessage,
  type Vst3PluginInfo,
} from '../types/protocol';
import { synthesisePeaks } from '../lib/peaks';

type Wrapped = UiMessage & { protocolVersion: string; seq: number };

const SAMPLE_RATE = 44100;
const SAMPLE_FRAMES = SAMPLE_RATE * 8; // 8 s break

const MOCK_VST3S: Vst3PluginInfo[] = [
  {
    id: 'vst3:fabfilter:pro-q-3',
    name: 'Pro-Q 3',
    vendor: 'FabFilter',
    version: '3.24',
    category: 'EQ',
    path: 'C:\\Program Files\\Common Files\\VST3\\FabFilter Pro-Q 3.vst3',
    isInstrument: false,
  },
  {
    id: 'vst3:valhalla:vintageverb',
    name: 'VintageVerb',
    vendor: 'Valhalla DSP',
    version: '2.0.5',
    category: 'Reverb',
    path: 'C:\\Program Files\\Common Files\\VST3\\ValhallaVintageVerb.vst3',
    isInstrument: false,
  },
  {
    id: 'vst3:soundtoys:decapitator',
    name: 'Decapitator',
    vendor: 'Soundtoys',
    version: '5.4.1',
    category: 'Saturation',
    path: 'C:\\Program Files\\Common Files\\VST3\\Decapitator.vst3',
    isInstrument: false,
  },
  {
    id: 'vst3:xfer:ott',
    name: 'OTT',
    vendor: 'Xfer Records',
    version: '1.3.0',
    category: 'Dynamics',
    path: 'C:\\Program Files\\Common Files\\VST3\\OTT.vst3',
    isInstrument: false,
  },
  {
    id: 'vst3:ua:la2a',
    name: 'LA-2A Tube Compressor',
    vendor: 'Universal Audio',
    version: '11.2',
    category: 'Compressor',
    path: 'C:\\Program Files\\Common Files\\VST3\\UA LA-2A.vst3',
    isInstrument: false,
  },
  {
    id: 'vst3:digital-suburban:dexed',
    name: 'Dexed',
    vendor: 'Digital Suburban',
    version: '0.9.6',
    category: 'FM Synth',
    path: 'C:\\Program Files\\Common Files\\VST3\\Dexed.vst3',
    isInstrument: true,
  },
  {
    id: 'vst3:fabfilter:twin-3',
    name: 'Twin 3',
    vendor: 'FabFilter',
    version: '3.0.0',
    category: 'Synth',
    path: 'C:\\Program Files\\Common Files\\VST3\\FabFilter Twin 3.vst3',
    isInstrument: true,
  },
  {
    id: 'vst3:overlay:custom-tape',
    name: 'Overlay Custom Tape',
    vendor: 'Overlay',
    version: '1.0.0',
    category: 'Tape',
    path: 'C:\\Users\\Asus\\Downloads\\ov\\Overlay Custom Tape',
    isInstrument: false,
  },
  {
    id: 'vst3:df808:drum-bus',
    name: 'DF808',
    vendor: 'Drum Driver',
    version: '1.0.0',
    category: 'Drum Bus',
    path: 'C:\\Users\\Asus\\Desktop\\Drum Driver\\df808',
    isInstrument: false,
  },
  {
    id: 'vst3:supersynth:synth',
    name: 'SuperSynth',
    vendor: 'SuperSynth',
    version: '1.0.0',
    category: 'Synth',
    path: 'C:\\Program Files\\Common Files\\VST3\\SuperSynth.vst3',
    isInstrument: true,
  },
  {
    id: 'vst3:chipstring:synth',
    name: 'ChipString',
    vendor: 'ChipString',
    version: '1.0.0',
    category: 'Synth',
    path: 'C:\\Program Files\\Common Files\\VST3\\ChipString.vst3',
    isInstrument: true,
  },
  {
    id: 'vst3:ve1:vinyl',
    name: 'VE-1',
    vendor: 'VE-1',
    version: '1.0.0',
    category: 'Vinyl',
    path: 'C:\\Program Files\\Common Files\\VST3\\Vinyl Engine.vst3',
    isInstrument: false,
  },
  {
    id: 'vst3:effecto:fx',
    name: 'Effecto',
    vendor: 'Effecto',
    version: '1.0.0',
    category: 'FX',
    path: 'C:\\Program Files\\Common Files\\VST3\\Effecto.vst3',
    isInstrument: false,
  },
];

const TRANSIENT_POSITIONS = [0.0, 0.11, 0.23, 0.34, 0.46, 0.58, 0.71, 0.86];
const CONFIDENCE = [1, 0.94, 0.71, 0.98, 0.62, 0.88, 0.97, 0.55];

function buildSlices(frames: number): Slice[] {
  const start = TRANSIENT_POSITIONS.map((p) => Math.round(p * frames));
  return start.map((startFrame, index) => ({
    index,
    startFrame,
    endFrame: index === start.length - 1 ? frames : start[index + 1],
    confidence: CONFIDENCE[index] ?? 0.5,
  }));
}

function emptyPads(): PadState[] {
  return Array.from({ length: 128 }, (_, pad) => ({ pad, active: false, voices: 0, sliceIndex: null }));
}

/**
 * A faithful in-browser stand-in for the plugin.
 *
 * It must implement every message in the UI_PLAN contract, because the whole
 * point is that the React app can be finished without the native side. Any
 * behaviour added to the real processor should be mirrored here.
 */
export class MockBackend {
  private readonly listeners = new Set<(event: EngineEvent) => void>();
  private seq = 1;

  private params = defaultParameterValues();
  private sample: SampleInfo = {
    id: 'break-92',
    name: 'dusty_break_92bpm.wav',
    frames: SAMPLE_FRAMES,
    channels: 2,
    sampleRate: SAMPLE_RATE,
  };
  private slices: Slice[] = buildSlices(SAMPLE_FRAMES);
  private pads: PadState[] = emptyPads();
  /** Last hosted-VSTi preview: SYNTH_NOTE whose channelId hit a loaded instrument. */
  synthPreview: { note: number; instanceId: string; on: boolean } | null = null;
  private transport: TransportState = {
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
  };
  private performance: PerformanceState = {
    noteRepeatEnabled: false,
    noteRepeatRate: '1/16',
    noteRepeatLatch: false,
    halfLevel: false,
    fullLevel: false,
    sixteenLevelsMode: 'off',
    sixteenLevelsPad: 0,
    padMuteMode: false,
    mutedPads: [],
  };
  private project: ProjectState = {
    name: 'Untitled',
    sampleId: 'break-92',
    bank: 'A',
    startPad: 0,
    chopMode: 'threshold',
    programMode: 'drum',
  };
  private memory: MemoryState = {
    liveBytes: SAMPLE_FRAMES * 2 * 2,
    liveCap: 32 * 1024 * 1024,
    slotsUsed: 8,
    slotsCap: 128,
  };
  private pluginHost: PluginHostState = {
    scanned: false,
    scanning: false,
    scanProgress: 0,
    plugins: [],
    hosted: [],
  };
  private sequencer: SequencerState = this.createDefaultSequencer();
  private mixer: MixerState = this.createDefaultMixer();
  private fx: { master: { type: string; bypass: boolean }[]; auxA: { type: string; bypass: boolean }[]; auxB: { type: string; bypass: boolean }[] } = { master: [], auxA: [], auxB: [] };
  private synths: SynthState = this.createDefaultSynths();
  private midi: MidiState = { learning: false, project: [], global: [] };
  private learnTimer: number | null = null;

  private transportTimer: number | null = null;
  private lcdTimer: number | null = null;
  private lcdSeq = 0;
  private scanTimers: number[] = [];
  private loadTimers = new Map<string, number>();
  /** Drum-mode pad assignments preserved while a sample program is active. */
  private drumSlices: (number | null)[] | null = null;

  constructor() {
    for (let i = 0; i < 8; i++) {
      const pad = this.pads[i];
      if (pad) pad.sliceIndex = i;
    }

    window.__MPC_MOCK__ = true;
    window.__MPC_MOCK_LCD__ = true;
    window.__MPC_PEAK_SOURCE__ = (_sampleId, _level, bucketHint) =>
      synthesisePeaks(
        this.sample.frames,
        this.slices.map((s) => s.startFrame),
        Math.max(512, bucketHint),
      );

    this.transportTimer = window.setInterval(() => this.tickTransport(), 33);
    this.lcdTimer = window.setInterval(() => this.tickLcd(), 100);
  }

  public subscribe(listener: (event: EngineEvent) => void): () => void {
    this.listeners.add(listener);
    return () => {
      this.listeners.delete(listener);
    };
  }

  public handleMessage(message: Wrapped): void {
    switch (message.type) {
      case 'UI_READY':
      case 'SNAPSHOT_REQUEST':
        this.emitSnapshot();
        break;

      case 'PARAM_SET':
        this.applyParam(message);
        break;

      case 'PARAM_BATCH_SET':
        for (const [id, value] of Object.entries(message.values)) {
          this.params[id] = value;
          this.emit({ type: 'PARAM_CHANGED', id, value, origin: 'preset' });
        }
        break;

      case 'GESTURE_BEGIN':
      case 'GESTURE_END':
        break;

      case 'PAD_TRIGGER':
        this.triggerPad(message.pad);
        break;

      case 'PAD_RELEASE':
        this.updatePad(message.pad, false);
        break;

      case 'TRANSPORT':
        this.handleTransport(message.command, message.value);
        break;

      case 'BROWSER_MANIFEST_REQUEST':
        this.emit({ type: 'BROWSER_MANIFEST', path: message.path ?? '', manifest: { summary: { compartments: 0, drums: 0, rompler: 0, irs: 0, kits: 0 }, compartments: [] } });
        break;
      case 'SYSTEM_OPEN_PATH':
        break;
      case 'SAMPLE_FX_OPEN':
        this.emit({ type: 'SAMPLE_FX_STATE', fxId: message.fxId, previewActive: false, instanceId: `samplefx-${message.fxId}`, editorOpen: true, busy: false });
        break;
      case 'SAMPLE_FX_PROCESS':
        this.emit({ type: 'SAMPLE_FX_STATE', fxId: message.fxId, previewActive: false, instanceId: `samplefx-${message.fxId}`, editorOpen: true, busy: true, progress: 0 });
        setTimeout(() => this.emit({ type: 'SAMPLE_FX_STATE', fxId: message.fxId, previewActive: false, instanceId: `samplefx-${message.fxId}`, editorOpen: true, busy: true, progress: 55 }), 250);
        setTimeout(() => this.emit({ type: 'SAMPLE_FX_STATE', fxId: message.fxId, previewActive: !message.apply, instanceId: `samplefx-${message.fxId}`, editorOpen: true, busy: false, progress: 100 }), 600);
        break;
      case 'SAMPLE_FX_CLOSE':
        this.emit({ type: 'SAMPLE_FX_STATE', fxId: message.fxId, previewActive: false, instanceId: `samplefx-${message.fxId}`, editorOpen: false });
        break;

      case 'SAMPLE_IMPORT_PATH': {
        const p = String((message as any).path || '');
        if (p) this.emit({ type: 'SAMPLE_LOADED', sample: { id: 'mock-path', name: p.split(/[\\/]/).pop() || 'sample', frames: 44100, channels: 2, sampleRate: 44100 } });
        break;
      }
      case 'SAMPLE_IMPORT_TO_PAD': {
        const p = String((message as any).path || '');
        const pad = Math.max(0, Math.min(127, Number((message as any).pad) || 0));
        const frames = 44100;
        this.sample = {
          id: `mock-pad-${Date.now()}`,
          name: p.split(/[\\/]/).pop() || 'sample',
          frames,
          channels: 2,
          sampleRate: 44100,
        };
        this.project = { ...this.project, sampleId: this.sample.id };
        this.slices = [{ index: 0, startFrame: 0, endFrame: frames, confidence: 1 }];
        this.pads = this.pads.map((x) => x.pad === pad ? { ...x, sliceIndex: 0 } : x);
        this.emit({ type: 'SAMPLE_LOADED', sample: { ...this.sample } });
        this.emit({ type: 'SLICES_UPDATED', sampleId: this.sample.id, slices: this.slices });
        this.emitMemory();
        break;
      }
      case 'SAMPLE_IMPORT':
        this.importSyntheticSample();
        break;

      case 'SLICE_DETECT':
        this.emit({
          type: 'SLICE_CANDIDATES',
          sampleId: message.sampleId,
          mode: message.mode as ChopMode,
          slices: this.detectSlices(message.mode as ChopMode, message.regions, message.gridDivisions),
        });
        break;

      case 'SLICE_EDIT':
        this.slices = message.slices;
        this.emit({ type: 'SLICES_UPDATED', sampleId: message.sampleId, slices: this.slices });
        this.emitMemory();
        break;

      case 'SLICE_COMMIT':
        this.commitSlices(message.bank as BankId, message.startPad, message.rootSlice, message.clearUnmapped, message.autoRoute);
        break;

      case 'PROGRAM_MODE_SET':
        this.setProgramMode(message.mode);
        break;

      case 'SAMPLE_EDIT':
        // Real engine handles destructive edits; mock keeps state unchanged.
        break;

      case 'FIND_ZERO_CROSSING':
        this.emit({
          type: 'ZERO_CROSSING_RESULT',
          frame: Math.round(message.frame ?? 0),
          snappedFrame: Math.round(message.frame ?? 0),
          target: message.target ?? '',
        });
        break;

      case 'SAMPLE_EDIT_UNDO':
        this.emit({ type: 'ERROR', code: 'SAMPLE_EDIT_UNDO', message: 'Undo is not available in mock backend.' });
        break;

      case 'SAMPLE_EDIT_REDO':
        this.emit({ type: 'ERROR', code: 'SAMPLE_EDIT_REDO', message: 'Redo is not available in mock backend.' });
        break;

      case 'PREVIEW_RANGE':
        // Mock: no isolated preview voice; real engine handles this.
        break;

      case 'PREVIEW_STOP':
        break;

      case 'PAD_PROGRAM_SET':
        break;

      case 'PERFORMANCE_SET':
        this.performance = { ...this.performance, ...message.patch };
        this.emit({ type: 'PERFORMANCE_STATE', performance: { ...this.performance } });
        break;

      case 'SEQUENCE_QUEUE':
        this.transport = { ...this.transport, queuedPatternId: message.patternId ?? null };
        this.emit({ type: 'TRANSPORT_STATE', state: { ...this.transport } });
        break;

      case 'ERASE_EVENTS': {
        const pid = message.patternId ?? this.transport.activePatternId;
        const pad = message.pad;
        const fromBeat = message.fromBeat ?? 0;
        const toBeat = message.toBeat ?? 1e9;
        this.sequencer = {
          ...this.sequencer,
          patterns: this.sequencer.patterns.map((p) => p.id !== pid ? p : ({
            ...p,
            notes: p.notes.filter((n) => {
              const inRange = (n.startBeat + n.lengthBeat) > fromBeat && n.startBeat < toBeat;
              if (!inRange) return true;
              if (pad == null) return false;
              return !(n.pitch === pad + 36 || n.pitch === pad);
            }),
          })),
        };
        this.emit({ type: 'SNAPSHOT', params: { ...this.params }, transport: { ...this.transport }, performance: { ...this.performance }, project: { ...this.project }, sample: { ...this.sample }, slices: [...this.slices], pads: this.pads.map((p) => ({ ...p })), memory: { ...this.memory }, sequencer: structuredClone(this.sequencer), mixer: structuredClone(this.mixer), synths: structuredClone(this.synths) });
        break;
      }

      case 'PAD_MUTE_TOGGLE': {
        const pad = Math.max(0, Math.min(127, message.pad));
        const mutedPads = new Set(this.performance.mutedPads);
        const next = message.muted ?? !mutedPads.has(pad);
        if (next) mutedPads.add(pad); else mutedPads.delete(pad);
        this.performance = { ...this.performance, mutedPads: [...mutedPads].sort((a,b)=>a-b) };
        this.emit({ type: 'PERFORMANCE_STATE', performance: { ...this.performance } });
        break;
      }
      case 'PAD_CLEAR': {
        const pad = Math.max(0, Math.min(127, Number(message.pad)));
        this.pads = this.pads.map((p) => p.pad === pad ? { ...p, sliceIndex: null, voices: 0, active: false } : p);
        this.emit({ type: 'PAD_STATE', pad, active: false, voices: 0 });
        this.emitMemory();
        break;
      }

      case 'MACHINE_INPUT':
        break;

      case 'VST3_SCAN':
        this.scanVst3();
        break;

      case 'VST3_SCAN_CANCEL':
        this.cancelVst3Scan();
        break;

      case 'VST3_LOAD':
        this.loadVst3(message.instanceId, message.pluginId, message.role, message.mixerChannel, message.insertSlot);
        break;

      case 'VST3_UNLOAD':
        this.unloadVst3(message.instanceId);
        break;

      case 'VST3_BYPASS':
        this.updateHosted(message.instanceId, (entry) => ({ ...entry, bypassed: message.bypassed }));
        break;

      case 'VST3_ROUTE':
        this.updateHosted(message.instanceId, (entry) => ({
          ...entry,
          midiChannel: Math.max(0, Math.min(16, message.midiChannel)),
          receivesMidi: message.receivesMidi,
        }));
        break;

      case 'VST3_EDITOR':
        this.updateHosted(message.instanceId, (entry) => ({ ...entry, editorOpen: message.open }));
        break;

      case 'SYNTH_SCAN':
        this.emit({ type: 'SYNTH_STATE', synths: structuredClone(this.synths) });
        break;

      case 'FX_CHAIN_SET':
        this.fx = { ...this.fx, [message.bus ?? 'master']: message.slots.map((slot) => ({ type: slot.type, bypass: slot.bypass })) };
        this.emitSnapshot();
        break;

      case 'SEQUENCER_SET_PLAY_MODE':
        this.transport = { ...this.transport, playMode: message.playMode };
        this.emit({ type: 'TRANSPORT_STATE', state: { ...this.transport } });
        break;
      case 'SEQUENCER_QUANTIZE': {
        const id = message.patternId ?? this.sequencer.selectedPatternId;
        const grid = Math.max(1e-6, message.gridBeats);
        const strength = Math.min(1, Math.max(0, message.strength));
        const patterns = this.sequencer.patterns.map((p) => p.id !== id ? p : {
          ...p,
          notes: p.notes.map((n) => {
            const snapped = Math.round(n.startBeat / grid) * grid;
            return { ...n, startBeat: Math.max(0, n.startBeat + (snapped - n.startBeat) * strength) };
          }),
        });
        this.sequencer = { ...this.sequencer, patterns };
        this.emit({ type: 'SEQUENCER_STATE', sequencer: structuredClone(this.sequencer) });
        break;
      }
      case 'SEQUENCER_HUMANIZE': {
        const id = message.patternId ?? this.sequencer.selectedPatternId;
        const timing = Math.min(4, Math.max(0, message.timingBeats));
        const velocity = Math.min(1, Math.max(0, message.velocityAmount));
        let state = ((message.seed ?? 0x9e3779b9) >>> 0) || 0x9e3779b9;
        const rand = () => {
          state ^= state << 13; state >>>= 0;
          state ^= state >> 17;
          state ^= state << 5; state >>>= 0;
          return state / 0xffffffff;
        };
        const patterns = this.sequencer.patterns.map((p) => p.id !== id ? p : {
          ...p,
          notes: p.notes.map((n) => {
            const startBeat = Math.max(0, n.startBeat + (rand() * 2 - 1) * timing);
            const dv = Math.round((rand() * 2 - 1) * velocity * 127);
            const vel = Math.min(127, Math.max(1, n.velocity + dv));
            return { ...n, startBeat, velocity: vel };
          }),
        });
        this.sequencer = { ...this.sequencer, patterns };
        this.emit({ type: 'SEQUENCER_STATE', sequencer: structuredClone(this.sequencer) });
        break;
      }
      case 'SEQUENCER_SET_TRACKS':
        this.sequencer = {
          ...this.sequencer,
          tracks: message.tracks,
          trackCount: Math.max(8, message.tracks.length),
        };
        this.emit({ type: 'SEQUENCER_STATE', sequencer: structuredClone(this.sequencer) });
        break;
      case 'SEQUENCER_SELECT_PATTERN':
        this.sequencer = { ...this.sequencer, selectedPatternId: message.patternId };
        this.transport = { ...this.transport, activePatternId: message.patternId };
        this.emit({ type: 'SEQUENCER_STATE', sequencer: structuredClone(this.sequencer) });
        this.emit({ type: 'TRANSPORT_STATE', state: { ...this.transport } });
        break;
      case 'SEQUENCER_UPSERT_PATTERN': {
        const idx = this.sequencer.patterns.findIndex((p) => p.id === message.pattern.id);
        const patterns = [...this.sequencer.patterns];
        if (idx >= 0) patterns[idx] = message.pattern; else patterns.push(message.pattern);
        this.sequencer = { ...this.sequencer, patterns };
        this.emit({ type: 'SEQUENCER_STATE', sequencer: structuredClone(this.sequencer) });
        break;
      }
      case 'SEQUENCER_DELETE_PATTERN':
        this.sequencer = {
          ...this.sequencer,
          patterns: this.sequencer.patterns.filter((p) => p.id !== message.patternId),
          clips: this.sequencer.clips.filter((c) => c.patternId !== message.patternId),
          selectedPatternId: this.sequencer.selectedPatternId === message.patternId ? this.sequencer.patterns[0]?.id ?? null : this.sequencer.selectedPatternId,
        };
        this.emit({ type: 'SEQUENCER_STATE', sequencer: structuredClone(this.sequencer) });
        break;
      case 'SEQUENCER_UPSERT_CLIP': {
        const idx = this.sequencer.clips.findIndex((c) => c.id === message.clip.id);
        const clips = [...this.sequencer.clips];
        if (idx >= 0) clips[idx] = message.clip; else clips.push(message.clip);
        this.sequencer = { ...this.sequencer, clips, selectedClipId: message.clip.id };
        this.emit({ type: 'SEQUENCER_STATE', sequencer: structuredClone(this.sequencer) });
        break;
      }
      case 'SEQUENCER_DELETE_CLIP':
        this.sequencer = {
          ...this.sequencer,
          clips: this.sequencer.clips.filter((c) => c.id !== message.clipId),
          selectedClipId: this.sequencer.selectedClipId === message.clipId ? null : this.sequencer.selectedClipId,
        };
        this.emit({ type: 'SEQUENCER_STATE', sequencer: structuredClone(this.sequencer) });
        break;
      case 'SEQUENCER_UPSERT_SECTION': {
        if (!message.section?.id) break;
        const sections = [...(this.sequencer.sections ?? [])];
        const idx = sections.findIndex((s) => s.id === message.section.id);
        if (idx >= 0) sections[idx] = message.section; else sections.push(message.section);
        sections.sort((a, b) => a.startBeat - b.startBeat);
        this.sequencer = { ...this.sequencer, sections };
        this.emit({ type: 'SEQUENCER_STATE', sequencer: structuredClone(this.sequencer) });
        break;
      }
      case 'SEQUENCER_DELETE_SECTION':
        this.sequencer = {
          ...this.sequencer,
          sections: (this.sequencer.sections ?? []).filter((s) => s.id !== message.sectionId),
        };
        this.emit({ type: 'SEQUENCER_STATE', sequencer: structuredClone(this.sequencer) });
        break;
      case 'SEQUENCER_SAVE_ARRANGEMENT': {
        if (!message.arrangement?.id) break;
        const arrangements = [...(this.sequencer.arrangements ?? [])];
        const idx = arrangements.findIndex((a) => a.id === message.arrangement.id);
        if (idx >= 0) arrangements[idx] = message.arrangement; else arrangements.push(message.arrangement);
        this.sequencer = { ...this.sequencer, arrangements };
        this.emit({ type: 'SEQUENCER_STATE', sequencer: structuredClone(this.sequencer) });
        break;
      }
      case 'SEQUENCER_RECALL_ARRANGEMENT': {
        const found = (this.sequencer.arrangements ?? []).find((a) => a.id === message.arrangementId);
        if (!found) break;
        this.sequencer = {
          ...this.sequencer,
          clips: found.clips.map((c) => ({ ...c })),
          selectedClipId: null,
        };
        this.emit({ type: 'SEQUENCER_STATE', sequencer: structuredClone(this.sequencer) });
        break;
      }
      case 'SEQUENCER_DELETE_ARRANGEMENT':
        this.sequencer = {
          ...this.sequencer,
          arrangements: (this.sequencer.arrangements ?? []).filter((a) => a.id !== message.arrangementId),
        };
        this.emit({ type: 'SEQUENCER_STATE', sequencer: structuredClone(this.sequencer) });
        break;
      case 'SEQUENCER_SET_NOTES': {
        const patterns = this.sequencer.patterns.map((p) => p.id === message.patternId ? { ...p, notes: message.notes } : p);
        this.sequencer = { ...this.sequencer, patterns };
        this.emit({ type: 'SEQUENCER_STATE', sequencer: structuredClone(this.sequencer) });
        break;
      }
      case 'SEQUENCER_SET_LOOP':
        this.transport = { ...this.transport, loopEnabled: message.enabled, loopStartBeat: message.startBeat, loopEndBeat: message.endBeat };
        this.emit({ type: 'TRANSPORT_STATE', state: { ...this.transport } });
        break;
      case 'CHORD_PROGRESSION_APPLY': {
        const id = (message.generatedPatternId || message.patternId || 'chord-progression');
        const lengthBeats = Number(message.lengthBeats ?? message.progressionLengthBeats ?? 16);
        const root = Number(message.keyRootPc ?? message.scaleRoot ?? 0) + 60;
        const notes: NoteEvent[] = [];
        const steps = [0, 0, 3, 4];
        for (let b = 0; b < lengthBeats; b += 1) {
          const deg = steps[Math.floor(b / 4) % steps.length] ?? 0;
          const pitch = Math.max(0, Math.min(127, root + deg));
          notes.push({ id: `cp:${id}:${b}`, pitch, startBeat: b, lengthBeat: 1, velocity: Number(message.velocity ?? 96) });
        }
        const scaleModeRaw = String(message.mode ?? message.scaleMode ?? 'major');
        const scaleMode = (['major', 'minor', 'off', 'pentatonic'].includes(scaleModeRaw) ? scaleModeRaw : 'major') as Pattern['scaleMode'];
        const pat: Pattern = { id, name: 'Chord Progression', lengthBeats, channelId: 'generated.chord', laneKind: 'melodic', color: palette['lcd'], notes, automationLanes: [], scaleRoot: Number(message.keyRootPc ?? message.scaleRoot ?? 0), scaleMode };
        const idx = this.sequencer.patterns.findIndex((p) => p.id === id);
        const patterns = [...this.sequencer.patterns];
        if (idx >= 0) patterns[idx] = pat; else patterns.push(pat);
        this.sequencer = { ...this.sequencer, patterns, selectedPatternId: id };
        this.transport = { ...this.transport, activePatternId: id };
        this.emit({ type: 'SEQUENCER_STATE', sequencer: structuredClone(this.sequencer) });
        this.emit({ type: 'TRANSPORT_STATE', state: { ...this.transport } });
        break;
      }
      case 'SESSION_PLAYER_APPLY': {
        const id = (message.generatedPatternId || message.patternId || 'session-player');
        const sourceId = message.sourcePatternId || message.sourceId || this.sequencer.selectedPatternId || this.transport.activePatternId || '';
        const source = this.sequencer.patterns.find((p) => p.id === sourceId);
        const lengthBeats = Math.max(4, source?.lengthBeats ?? Number(message.progressionLengthBeats ?? message.lengthBeats ?? 16));
        const root = (source?.scaleRoot ?? 0) + 60;
        const notes: NoteEvent[] = [];
        for (let b = 0; b < lengthBeats; b += 0.5) {
          const pitch = Math.max(0, Math.min(127, root + [0, 2, 4, 7, 4, 2][Math.floor(b * 2) % 6]));
          notes.push({ id: `sp:${id}:${notes.length}`, pitch, startBeat: b, lengthBeat: 0.5, velocity: Number(message.velocity ?? 96) });
        }
        const scaleModeRaw = String(source?.scaleMode ?? 'major');
        const scaleMode = (['major', 'minor', 'off', 'pentatonic'].includes(scaleModeRaw) ? scaleModeRaw : 'major') as Pattern['scaleMode'];
        const pat: Pattern = { id, name: 'Session Player', lengthBeats, channelId: 'generated.session', laneKind: 'melodic', color: palette['cyan'], notes, automationLanes: [], scaleRoot: source?.scaleRoot ?? 0, scaleMode };
        const idx = this.sequencer.patterns.findIndex((p) => p.id === id);
        const patterns = [...this.sequencer.patterns];
        if (idx >= 0) patterns[idx] = pat; else patterns.push(pat);
        this.sequencer = { ...this.sequencer, patterns, selectedPatternId: id };
        this.transport = { ...this.transport, activePatternId: id };
        this.emit({ type: 'SEQUENCER_STATE', sequencer: structuredClone(this.sequencer) });
        this.emit({ type: 'TRANSPORT_STATE', state: { ...this.transport } });
        this.emit({
          type: 'SESSION_PLAYER_RESULT',
          patternId: id,
          seed: Number(message.seed ?? 0),
          styleArchetype: String(message.styleId ?? 'classic-melody'),
          motifId: 'mock-motif',
          pushPullBeats: 0,
          chosenTake: 0,
          agentScores: [
            { agent: 'composer', score: 85, rationale: 'Mock composition score' },
            { agent: 'theory-critic', score: 82, rationale: 'Mock theory score' },
            { agent: 'producer', score: 80, rationale: 'Mock producer score' },
            { agent: 'conductor', score: 83, rationale: 'Mock conductor score' },
          ],
          takes: [{ variation: 0, motifId: 'mock-motif', theoryScore: 82, producerScore: 80, totalScore: 81, rationale: 'Mock take' }],
        });
        break;
      }
      case 'NOTATION_ANALYZE': {
        const pid = message.patternId || this.sequencer.selectedPatternId || this.transport.activePatternId || '';
        const pat = this.sequencer.patterns.find((p) => p.id === pid);
        if (!pat) {
          this.emit({ type: 'NOTATION_ANALYSIS', patternId: pid, report: null });
          break;
        }
        const notes = pat.notes.filter((n) => !n.mute);
        const pitches = notes.map((n) => n.pitch);
        const registerMin = pitches.length ? Math.min(...pitches) : -1;
        const registerMax = pitches.length ? Math.max(...pitches) : -1;
        const pcNames = ['C','C#','D','D#','E','F','F#','G','G#','A','A#','B'];
        const root = Number(pat.scaleRoot ?? 0);
        const mode = String(pat.scaleMode ?? 'major');
        this.emit({
          type: 'NOTATION_ANALYSIS',
          patternId: pat.id,
          report: {
            valid: notes.length > 0,
            key: pcNames[((root % 12) + 12) % 12] + (mode === 'minor' ? 'm' : ''),
            scaleRoot: root,
            scaleMode: mode,
            detectedMode: mode === 'off' ? 'major' : mode,
            meterNumerator: 4,
            meterDenominator: 4,
            lengthBeats: pat.lengthBeats,
            noteCount: notes.length,
            registerMin, registerMax, registerCenter: pitches.length ? Math.round(pitches.reduce((a,b)=>a+b,0)/pitches.length) : -1,
            density: pat.lengthBeats > 0 ? notes.length / pat.lengthBeats : 0,
            generatedLane: pat.channelId === 'generated.session' || pat.channelId === 'generated.chord',
            scalePitchClasses: [], progression: [], romanProgression: [], chords: [],
          },
        });
        break;
      }
      case 'GENERATED_TAKE_PROMOTE': {
        const take = this.sequencer.patterns.find((p) => p.id === message.takePatternId);
        if (take) {
          const targetId = message.targetPatternId;
          const patterns = this.sequencer.patterns.map((p) => p.id === targetId ? { ...p, notes: take.notes.map((n) => ({ ...n })) } : p);
          this.sequencer = { ...this.sequencer, patterns, selectedPatternId: targetId, activePatternId: targetId } as any;
          this.transport = { ...this.transport, activePatternId: targetId };
          this.emit({ type: 'SEQUENCER_STATE', sequencer: structuredClone(this.sequencer) });
          this.emit({ type: 'TRANSPORT_STATE', state: { ...this.transport } });
        }
        break;
      }
      case 'MIXER_SET_CHANNEL': {
        const patch = (ch: MixerChannelState) => ch.id === message.channelId ? { ...ch, ...message.patch } : ch;
        this.mixer = {
          ...this.mixer,
          channels: this.mixer.channels.map(patch),
          buses: this.mixer.buses.map(patch),
          master: this.mixer.master.id === message.channelId ? { ...this.mixer.master, ...message.patch } : this.mixer.master,
        };
        this.emit({ type: 'MIXER_STATE', mixer: structuredClone(this.mixer) });
        break;
      }
      case 'MIXER_SELECT_CHANNEL':
        this.mixer = { ...this.mixer, selectedChannelId: message.channelId };
        this.emit({ type: 'MIXER_STATE', mixer: structuredClone(this.mixer) });
        break;

      case 'SYNTH_SELECT':
        this.synths = {
          ...this.synths,
          activeSynthId: message.synthId,
          synths: this.synths.synths.map((s) => ({ ...s, active: s.id === message.synthId })),
        };
        this.emit({ type: 'SYNTH_STATE', synths: structuredClone(this.synths) });
        break;
      case 'SYNTH_PARAM_SET':
        this.synths = {
          ...this.synths,
          synths: this.synths.synths.map((s) =>
            s.id !== message.synthId ? s : {
              ...s,
              params: (s.params ?? []).map((p) => p.id === message.paramId ? { ...p, value: message.value } : p),
            }),
        };
        this.emit({ type: 'SYNTH_STATE', synths: structuredClone(this.synths) });
        break;
      case 'SYNTH_PRESET_ACTION': {
        const patchNameFor = (id?: string) => this.synths.synths.flatMap((s) => s.presets ?? []).find((p) => p.id === id)?.name ?? (id ? `Preset ${id}` : 'Preset');
        this.synths = {
          ...this.synths,
          synths: this.synths.synths.map((s) => {
            if (s.id !== message.synthId) return s;
            if (message.action === 'reset') return { ...s, patchName: 'Init', params: (s.params ?? []).map((p) => ({ ...p, value: p.defaultValue })) };
            if (message.action === 'load') return { ...s, patchName: patchNameFor(message.presetId) };
            if (message.action === 'save') {
              const id = message.presetId?.startsWith('u:') ? message.presetId : `u:${Date.now()}`;
              const name = message.name?.trim() || s.patchName || 'User Preset';
              const presets = [...(s.presets ?? [])];
              const idx = presets.findIndex((p) => p.id === id);
              const entry = { id, name, category: 'User' };
              if (idx >= 0) presets[idx] = entry; else presets.push(entry);
              return { ...s, patchName: name, presets };
            }
            if (message.action === 'delete') return { ...s, presets: (s.presets ?? []).filter((p) => p.id !== message.presetId) };
            if (message.action === 'rename') return { ...s, presets: (s.presets ?? []).map((p) => p.id === message.presetId ? { ...p, name: message.name?.trim() || p.name } : p) };
            return s;
          }),
        };
        this.emit({ type: 'SYNTH_STATE', synths: structuredClone(this.synths) });
        break;
      }
      case 'SYNTH_NOTE': {
        // Mirrors the native direct path: exact instanceId match first,
        // bypassed instruments stay silent.
        const channelId = typeof message.channelId === 'string' ? message.channelId : '';
        const hosted = this.pluginHost.hosted.find(
          (h) => h.role === 'instrument' && !h.bypassed && h.instanceId === channelId,
        );
        this.synthPreview = hosted
          ? { note: Math.max(0, Math.min(127, message.note ?? 60)), instanceId: hosted.instanceId, on: message.on !== false }
          : null;
        break;
      }

      case 'SYNTH_PANIC': {
        const activePads = this.pads.filter((p) => p.active || p.voices > 0).map((p) => p.pad);
        this.pads = this.pads.map((p) => ({ ...p, active: false, voices: 0 }));
        for (const pad of activePads) this.emit({ type: 'PAD_STATE', pad, active: false, voices: 0 });
        break;
      }

      case 'PROJECT_SAVE':
        this.emit({ type: 'PROJECT_SNAPSHOT', payload: this.saveProjectSnapshot() });
        break;

      case 'PROJECT_LOAD':
        this.loadProjectSnapshot(message.payload);
        break;

      case 'MIDI_LEARN_BEGIN': {
        if (this.learnTimer !== null) window.clearTimeout(this.learnTimer);
        this.midi = {
          ...this.midi,
          learning: true,
          learnTarget: {
            kind: message.target.kind,
            id: message.target.id,
            index: message.target.index ?? -1,
            global: message.target.global ?? false,
          },
        };
        this.emitMidiState();
        const target = message.target;
        this.learnTimer = window.setTimeout(() => {
          const mapping: MidiMapping = {
            id: `cc.1.74`,
            message: 'cc',
            channel: 1,
            number: 74,
            targetKind: target.kind,
            targetId: target.id,
            targetIndex: target.index ?? -1,
            min: target.min ?? 0,
            max: target.max ?? 1,
            relative: false,
            global: target.global ?? false,
            enabled: true,
            label: target.id,
          };
          const sameMessage = (entry: MidiMapping) =>
            entry.message === mapping.message && entry.channel === mapping.channel && entry.number === mapping.number;
          this.midi = {
            ...this.midi,
            learning: false,
            project: mapping.global ? this.midi.project : [...this.midi.project.filter((entry) => !sameMessage(entry)), mapping],
            global: mapping.global ? [...this.midi.global.filter((entry) => !sameMessage(entry)), mapping] : this.midi.global,
          };
          this.learnTimer = null;
          this.emitMidiState();
        }, 700);
        break;
      }

      case 'MIDI_LEARN_CANCEL':
        if (this.learnTimer !== null) { window.clearTimeout(this.learnTimer); this.learnTimer = null; }
        this.midi = { ...this.midi, learning: false };
        this.emitMidiState();
        break;

      case 'MIDI_MAPPING_DELETE':
        this.midi = {
          ...this.midi,
          project: this.midi.project.filter((entry) => entry.id !== message.id),
          global: this.midi.global.filter((entry) => entry.id !== message.id),
        };
        this.emitMidiState();
        break;

      case 'MIDI_MAPPING_RETARGET': {
        const apply = (entry: MidiMapping) =>
          entry.id === message.id
            ? {
                ...entry,
                targetKind: message.target.kind,
                targetId: message.target.id,
                targetIndex: message.target.index ?? -1,
                min: message.target.min ?? 0,
                max: message.target.max ?? 1,
                relative: !!message.target.relative,
              }
            : entry;
        this.midi = { ...this.midi, project: this.midi.project.map(apply), global: this.midi.global.map(apply) };
        this.emitMidiState();
        break;
      }

      case 'MIDI_MAPPING_CLEAR':
        this.midi = message.global
          ? { ...this.midi, global: [] }
          : { ...this.midi, project: [] };
        this.emitMidiState();
        break;
      case 'MIDI_AUTO_MAP':
        this.emit({ type: 'ERROR', code: 'MIDI_AUTO_MAP_MOCK', message: `Auto-map requested for ${message.target} (mock backend).` });
        break;

      case 'MIDI_PROFILE_EXPORT':
        this.emit({ type: 'ERROR', code: 'MIDI_PROFILE_EXPORT_NATIVE_ONLY', message: 'Controller-map export is available in the native plugin.' });
        break;

      case 'MIDI_PROFILE_IMPORT': {
        const mapping: MidiMapping = {
          id: 'note.1.36',
          message: 'note',
          channel: 1,
          number: 36,
          targetKind: 'pad',
          targetId: 'pad',
          targetIndex: 0,
          min: 0,
          max: 1,
          relative: false,
          global: true,
          enabled: true,
          label: 'Pad 1',
        };
        this.midi = { ...this.midi, global: [...this.midi.global.filter((entry) => entry.id !== mapping.id), mapping] };
        this.emitMidiState();
        break;
      }

      case 'MPC_IMPORT':
        this.emit({
          type: 'MPC_IMPORT_RESULT',
          ok: true,
          message: 'mock import',
          programs: 2,
          samples: 16,
          pads: 16,
          patterns: 5,
          notes: 64,
          warnings: [],
        });
        break;

      case 'MPC_EXPORT_PROGRAM':
      case 'MPC_EXPORT_SEQUENCE':
      case 'MPC_EXPORT_MIDI':
      case 'MPC_EXPORT_PGM':
      case 'MPC_EXPORT_APS':
        this.emit({
          type: 'MPC_EXPORT_RESULT',
          ok: true,
          message: 'mock export',
          path: 'mock',
          samples: 16,
          pads: 16,
          patterns: 4,
        });
        break;
    }
  }

  private emitMidiState(): void {
    this.emit({ type: 'MIDI_MAPPING_STATE', state: structuredClone(this.midi) });
  }

  // -- internals ------------------------------------------------------------

  private emit(event: EngineEvent): void {
    for (const listener of this.listeners) listener(event);
  }

  private createDefaultSequencer(): SequencerState {
    const pattern: Pattern = {
      id: 'pat-1',
      name: 'Pattern 1',
      color: palette['console-metal'],
      lengthBeats: 16,
      channelId: 'drums',
      laneKind: 'drum',
      notes: [
        { id: 'n1', pitch: 0, startBeat: 0, lengthBeat: 0.25, velocity: 110 },
        { id: 'n2', pitch: 4, startBeat: 1, lengthBeat: 0.25, velocity: 100 },
        { id: 'n3', pitch: 8, startBeat: 2, lengthBeat: 0.25, velocity: 106 },
        { id: 'n4', pitch: 4, startBeat: 3, lengthBeat: 0.25, velocity: 96 },
        { id: 'n5', pitch: 0, startBeat: 4, lengthBeat: 0.25, velocity: 112 },
        { id: 'n6', pitch: 4, startBeat: 5, lengthBeat: 0.25, velocity: 98 },
        { id: 'n7', pitch: 8, startBeat: 6, lengthBeat: 0.25, velocity: 108 },
        { id: 'n8', pitch: 12, startBeat: 7, lengthBeat: 0.25, velocity: 92 },
      ],
    };
    return {
      patterns: [pattern, { ...pattern, id: 'pat-2', name: 'Pattern 2', color: palette['lcd'], notes: [{ id: 'n2a', pitch: 1, startBeat: 0, lengthBeat: 0.5, velocity: 100 }, { id: 'n2b', pitch: 5, startBeat: 2, lengthBeat: 0.5, velocity: 96 }] }],
      clips: [{ id: 'clip-1', patternId: 'pat-1', trackIndex: 0, startBeat: 0, lengthBeat: 16, offsetBeat: 0 }],
      trackCount: 8,
      selectedPatternId: 'pat-1',
      selectedClipId: 'clip-1',
      snapBeat: 0.25,
      sections: [],
      arrangements: [],
    };
  }

  private createDefaultMixer(): MixerState {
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

  private createDefaultSynths(): SynthState {
    return {
      activeSynthId: 'chipstring',
      synths: [
        { id: 'chipstring', name: 'ChipString', type: 'builtin', vendor: 'BeatHouse', active: true, features: ['chiptune-osc', 'waveguide-string', 'fx', 'modulation', 'presets'], patchName: 'Init', params: [], presets: [{ id: '0', name: 'Init', category: 'Base' }, { id: '1', name: 'Pluck', category: 'String' }, { id: '2', name: 'Chip Lead', category: 'Chip' }] },
        { id: 'synth-modi', name: 'Modi', type: 'vst3', vendor: 'bbtech', active: false, features: ['vst3-instrument', 'midi-in', 'external-editor', 'params'], patchName: 'Init' },
        { id: 'synth-vectorchip', name: 'VectorChip', type: 'vst3', vendor: 'VectorChip', active: false, features: ['vst3-instrument', 'midi-in', 'external-editor', 'params'], patchName: 'Init' },
        { id: 'synth-ambios', name: 'Ambios', type: 'vst3', vendor: 'Ambios', active: false, features: ['vst3-instrument', 'midi-in', 'external-editor', 'params'], patchName: 'Init' },
      ],
    };
  }

  private emitSnapshot(): void {
    this.emit({
      type: 'SNAPSHOT',
      params: { ...this.params },
      transport: { ...this.transport },
      performance: { ...this.performance },
      project: { ...this.project },
      sample: { ...this.sample },
      slices: [...this.slices],
      pads: this.pads.map((p) => ({ ...p })),
      memory: { ...this.memory },
      sequencer: structuredClone(this.sequencer),
      mixer: structuredClone(this.mixer),
      fx: structuredClone(this.fx),
      synths: structuredClone(this.synths),
      midi: structuredClone(this.midi),
    });
  }

  private emitMemory(): void {
    const usedSlots = new Set(
      this.pads.filter((pad) => pad.sliceIndex !== null).map((pad) => pad.sliceIndex),
    );
    this.memory = {
      ...this.memory,
      liveBytes: this.sample.frames * this.sample.channels * 2,
      slotsUsed: usedSlots.size,
    };
    this.emit({ type: 'MEMORY', memory: { ...this.memory } });
  }

  private emitPluginHost(): void {
    this.emit({
      type: 'PLUGIN_HOST_STATE',
      state: {
        ...this.pluginHost,
        plugins: this.pluginHost.plugins.map((plugin) => ({ ...plugin })),
        hosted: this.pluginHost.hosted.map((entry) => ({ ...entry })),
      },
    });
  }

  private scanVst3(): void {
    if (this.pluginHost.scanning) return;

    for (const timer of this.scanTimers) window.clearTimeout(timer);
    this.scanTimers = [];
    this.pluginHost = { ...this.pluginHost, scanning: true, scanned: false, scanProgress: 0, scanError: undefined };
    this.emitPluginHost();

    const steps = [0.28, 0.58, 0.82, 1];
    this.scanTimers = steps.map((progress, index) =>
      window.setTimeout(() => {
        const done = progress >= 1;
        const plugins = done ? MOCK_VST3S.map((plugin) => ({ ...plugin })) : this.pluginHost.plugins;
        const folderStats = done
          ? [
              { path: 'C:/Program Files/Common Files/VST3', label: 'Common Files VST3', pluginCount: plugins.length, instrumentCount: plugins.filter((p) => p.isInstrument).length, effectCount: plugins.filter((p) => !p.isInstrument).length },
              { path: 'E:/VST PLUGINS', label: 'E:\\VST PLUGINS', pluginCount: 0, instrumentCount: 0, effectCount: 0 },
            ]
          : this.pluginHost.folderStats;
        this.pluginHost = {
          ...this.pluginHost,
          scanning: !done,
          scanned: done || this.pluginHost.scanned,
          scanProgress: progress,
          plugins,
          folderStats,
          lastScanAt: done ? Date.now() : this.pluginHost.lastScanAt,
          synthFolders: this.pluginHost.synthFolders?.length ? this.pluginHost.synthFolders : ['C:/Program Files/Common Files/VST3', 'E:/VST PLUGINS'],
        };
        this.emitPluginHost();
      }, 260 * (index + 1)),
    );
  }

  private cancelVst3Scan(): void {
    if (!this.pluginHost.scanning) return;
    for (const timer of this.scanTimers) window.clearTimeout(timer);
    this.scanTimers = [];
    this.pluginHost = {
      ...this.pluginHost,
      scanning: false,
      scanProgress: 1,
      scanError: 'Scan cancelled',
      scanned: this.pluginHost.scanned || this.pluginHost.plugins.length > 0,
    };
    this.emitPluginHost();
  }

  private loadVst3(
    instanceId: string,
    pluginId: string,
    role: 'effect' | 'instrument',
    mixerChannel?: number,
    insertSlot?: number,
  ): void {
    if (this.pluginHost.hosted.some((entry) => entry.instanceId === instanceId)) return;

    const info = this.pluginHost.plugins.find((plugin) => plugin.id === pluginId);
    const entry: HostedPluginState = {
      instanceId,
      pluginId,
      name: info?.name ?? 'Unknown VST3',
      vendor: info?.vendor ?? 'Unavailable',
      category: info?.category ?? '-',
      role,
      status: info ? 'loading' : 'failed',
      bypassed: false,
      midiChannel: 0,
      receivesMidi: false,
      mixerChannel: role === 'effect' && typeof mixerChannel === 'number' ? mixerChannel : -1,
      insertSlot: role === 'effect' && typeof insertSlot === 'number' ? insertSlot : -1,
      latencySamples: 0,
      latencyMs: 0,
      editorOpen: false,
      error: info ? undefined : 'Plugin not found in the scanned list.',
    };

    const hosted =
      role === 'instrument'
        ? [...this.pluginHost.hosted.filter((current) => current.role !== 'instrument'), entry]
        : [...this.pluginHost.hosted, entry];

    this.pluginHost = { ...this.pluginHost, hosted };
    this.emitPluginHost();
    if (!info) return;

    const latencySamples = info.category === 'Reverb' ? 128 : info.category === 'Compressor' ? 64 : 0;
    const timer = window.setTimeout(() => {
      this.loadTimers.delete(instanceId);
      this.updateHosted(instanceId, (current) => ({
        ...current,
        status: 'loaded',
        latencySamples,
        latencyMs: latencySamples / (SAMPLE_RATE / 1000),
      }));
    }, 380);
    this.loadTimers.set(instanceId, timer);
  }

  private unloadVst3(instanceId: string): void {
    const timer = this.loadTimers.get(instanceId);
    if (timer !== undefined) {
      window.clearTimeout(timer);
      this.loadTimers.delete(instanceId);
    }
    this.pluginHost = {
      ...this.pluginHost,
      hosted: this.pluginHost.hosted.filter((entry) => entry.instanceId !== instanceId),
    };
    this.emitPluginHost();
  }

  private updateHosted(
    instanceId: string,
    update: (entry: HostedPluginState) => HostedPluginState,
  ): void {
    this.pluginHost = {
      ...this.pluginHost,
      hosted: this.pluginHost.hosted.map((entry) =>
        entry.instanceId === instanceId ? update(entry) : entry,
      ),
    };
    this.emitPluginHost();
  }

  private applyParam(message: ParamSet): void {
    this.params[message.id] = message.value;
    this.emit({ type: 'PARAM_CHANGED', id: message.id, value: message.value, origin: 'ui' });
  }

  private triggerPad(pad: number): void {
    this.updatePad(pad, true);
    window.setTimeout(() => this.updatePad(pad, false), 140);
  }

  private updatePad(pad: number, active: boolean): void {
    const state = this.pads[pad];
    if (!state) return;
    state.active = active;
    state.voices = active ? 1 : 0;
    this.emit({ type: 'PAD_STATE', pad, active, voices: state.voices });
  }

  private lastTapMs = 0;

  private handleTransport(command: string, value?: number): void {
    if (command === 'play') this.transport.playing = true;
    if (command === 'stop') this.transport.playing = false;
    if (command === 'record') this.transport.recording = !this.transport.recording;
    if (command === 'rewind') this.transport.positionBeats = 0;
    if (command === 'locate' && typeof value === 'number') this.transport.positionBeats = value;
    if (command === 'tapTempo') {
      const now = performance.now();
      const prev = this.lastTapMs;
      this.lastTapMs = now;
      const interval = now - prev;
      if (prev > 0 && interval > 200 && interval < 2000) {
        this.transport.tempo = Math.min(240, Math.max(40, 60000 / interval));
      }
    }

    this.emit({ type: 'TRANSPORT_STATE', state: { ...this.transport } });
  }

  private tickTransport(): void {
    if (!this.transport.playing) return;
    const beatsPerSecond = this.transport.tempo / 60;
    this.transport.positionBeats = (this.transport.positionBeats + beatsPerSecond * 0.033) % 256;
    this.emit({ type: 'TRANSPORT_STATE', state: { ...this.transport } });
  }

  private tickLcd(): void {
    this.lcdSeq += 1;
    this.emit({ type: 'MACHINE_FRAME', seq: this.lcdSeq });
    this.tickMeters();
  }

  private tickMeters(): void {
    const playing = this.transport.playing;
    const meters: Record<string, { peakL: number; peakR: number; rmsL: number; rmsR: number; spectrum: number[]; correlation: number }> = {};
    const all = [...this.mixer.channels, ...this.mixer.buses, this.mixer.master];
    const t = performance.now() / 1000;
    for (const ch of all) {
      const base = ch.mute ? 0 : playing ? 0.15 + Math.random() * 0.55 : 0;
      const gainFactor = Math.max(0, Math.min(1.2, 1 + ch.gainDb / 24));
      const l = Math.max(0, Math.min(1, base * gainFactor + Math.random() * 0.08));
      const r = Math.max(0, Math.min(1, base * gainFactor + Math.random() * 0.08));
      const rmsL = Math.max(0, Math.min(1, l * (0.65 + Math.random() * 0.2)));
      const rmsR = Math.max(0, Math.min(1, r * (0.65 + Math.random() * 0.2)));
      const seed = ch.id.split('').reduce((a, c) => a + c.charCodeAt(0), 0);
      const spectrum = Array.from({ length: 24 }, (_, i) => {
        const f = i / 23;
        const tilt = /kick|bass/i.test(ch.name) ? Math.exp(-f * 3.2) : /hat|air|fx|ret/i.test(ch.name) ? Math.exp(-(1 - f) * 2.4) : Math.exp(-Math.abs(f - 0.38) * 2.2);
        const wobble = 0.7 + 0.3 * Math.sin(t * (1.5 + (seed % 5) * 0.2) + i * 0.7 + seed);
        const energy = Math.max(l, r, rmsL, rmsR);
        return Math.max(0, Math.min(1, tilt * wobble * (0.12 + energy * 1.4)));
      });
      const correlation = Math.max(-1, Math.min(1, 1 - Math.abs(l - r) / Math.max(0.001, l + r + 0.05) - Math.random() * 0.05));
      meters[ch.id] = { peakL: l, peakR: r, rmsL, rmsR, spectrum, correlation };
    }
    this.emit({ type: 'MIXER_METERS', meters });
  }

  private detectSlices(mode: ChopMode, regions?: number, gridDivisions?: number): Slice[] {
    if (mode === 'grid') {
      const count = Math.max(2, Math.min(128, gridDivisions ?? 16));
      const step = Math.floor(this.sample.frames / count);
      return Array.from({ length: count }, (_, index) => ({
        index,
        startFrame: index * step,
        endFrame: index === count - 1 ? this.sample.frames : (index + 1) * step,
        confidence: 1,
      }));
    }

    if (mode === 'regions') {
      const count = Math.max(2, Math.min(64, regions ?? 8));
      const step = Math.floor(this.sample.frames / count);
      return Array.from({ length: count }, (_, index) => ({
        index,
        startFrame: index * step,
        endFrame: index === count - 1 ? this.sample.frames : (index + 1) * step,
        confidence: 1,
      }));
    }

    if (mode === 'bpm') {
      const bars = 2;
      const slicesPerBar = 8;
      const count = bars * slicesPerBar;
      const step = Math.floor(this.sample.frames / count);
      return Array.from({ length: count }, (_, index) => ({
        index,
        startFrame: index * step,
        endFrame: index === count - 1 ? this.sample.frames : (index + 1) * step,
        confidence: 0.9,
      }));
    }

    return buildSlices(this.sample.frames);
  }

  private commitSlices(
    bank: BankId,
    startPad: number,
    rootSlice = 0,
    clearUnmapped = false,
    _autoRoute?: 'none' | 'by-bank' | 'by-pad-group' | 'single',
  ): void {
    if (this.project.programMode === 'sample') {
      // Sample program: every pad references the same root sample/slice and
      // plays it chromatically. A sample change therefore updates all pads.
      for (const pad of this.pads) pad.sliceIndex = rootSlice;
    } else {
      const bankOffset: Record<BankId, number> = { A: 0, B: 16, C: 32, D: 48, E: 64, F: 80, G: 96, H: 112 };
      const base = (bankOffset[bank] ?? 0) + startPad;
      const padCount = Math.max(0, 16 - startPad);
      if (clearUnmapped) {
        const bankBase = bankOffset[bank] ?? 0;
        for (let i = 0; i < 16; i++) {
          const pad = this.pads[bankBase + i];
          if (pad && (bankBase + i < base || bankBase + i >= base + padCount)) pad.sliceIndex = null;
        }
      }
      this.slices.forEach((slice, index) => {
        const pad = this.pads[base + index];
        if (pad) pad.sliceIndex = index;
      });
      this.drumSlices = this.pads.map((pad) => pad.sliceIndex);
    }
    this.project = { ...this.project, bank, startPad };
    this.emitMemory();
    this.emitSnapshot();
  }

  private setProgramMode(mode: ProgramMode): void {
    if (this.project.programMode === mode) return;

    if (mode === 'sample') {
      this.drumSlices = this.pads.map((pad) => pad.sliceIndex);
      const root = this.pads.find((pad) => pad.sliceIndex !== null)?.sliceIndex ?? 0;
      for (const pad of this.pads) pad.sliceIndex = root;
    } else if (this.drumSlices) {
      this.pads.forEach((pad, index) => {
        pad.sliceIndex = this.drumSlices?.[index] ?? null;
      });
    }

    this.project = { ...this.project, programMode: mode };
    this.emitMemory();
    this.emit({ type: 'PROJECT_STATE', project: { ...this.project } });
    this.emitSnapshot();
  }

  private importSyntheticSample(): void {
    const frames = SAMPLE_RATE * 4;
    this.sample = {
      id: `import-${Date.now()}`,
      name: 'imported_loop.wav',
      frames,
      channels: 2,
      sampleRate: SAMPLE_RATE,
    };
    this.slices = buildSlices(frames);
    this.project = { ...this.project, sampleId: this.sample.id };
    this.emit({ type: 'SAMPLE_LOADED', sample: { ...this.sample } });
    this.emit({ type: 'SLICES_UPDATED', sampleId: this.sample.id, slices: this.slices });
    this.emitMemory();
  }

  private saveProjectSnapshot(): string {
    return JSON.stringify({
      version: 1,
      params: this.params,
      transport: this.transport,
      project: this.project,
      sample: this.sample,
      slices: this.slices,
      pads: this.pads,
      memory: this.memory,
      sequencer: this.sequencer,
      mixer: this.mixer,
    });
  }

  private loadProjectSnapshot(payload: string): void {
    try {
      const data = JSON.parse(payload);
      if (data.params) this.params = data.params;
      if (data.transport) this.transport = data.transport;
      if (data.project) this.project = data.project;
      if (data.sample) this.sample = data.sample;
      if (data.slices) this.slices = data.slices;
      if (data.pads) this.pads = data.pads;
      if (data.memory) this.memory = data.memory;
      if (data.sequencer) this.sequencer = data.sequencer;
      if (data.mixer) this.mixer = data.mixer;
      this.emit({ type: 'PROJECT_LOADED', ok: true, message: 'ok' });
      this.emitSnapshot();
    } catch (e) {
      this.emit({ type: 'PROJECT_LOADED', ok: false, message: e instanceof Error ? e.message : 'invalid payload' });
    }
  }
}
