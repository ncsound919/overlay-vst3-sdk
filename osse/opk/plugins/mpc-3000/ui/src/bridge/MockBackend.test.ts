// @vitest-environment jsdom
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { MockBackend } from './MockBackend';
import type { EngineEvent, Pattern } from '../types/protocol';

type EventOf<T extends EngineEvent['type']> = Extract<EngineEvent, { type: T }>;

let backend: MockBackend;
let events: EngineEvent[];

beforeEach(() => {
  vi.useFakeTimers();
  backend = new MockBackend();
  events = [];
  backend.subscribe((event) => events.push(event));
});

afterEach(() => {
  vi.useRealTimers();
  vi.restoreAllMocks();
});

/** Sends one UI message through the public handler (envelope fields are not used). */
function send(type: string, extra: Record<string, unknown> = {}): void {
  backend.handleMessage({ type, protocolVersion: '1.1.0', seq: 1, ...extra } as never);
}

function all<T extends EngineEvent['type']>(type: T): EventOf<T>[] {
  return events.filter((event): event is EventOf<T> => event.type === type);
}

function last<T extends EngineEvent['type']>(type: T): EventOf<T> | undefined {
  return all(type).at(-1);
}

function tick(ms = 33): void {
  vi.advanceTimersByTime(ms);
}

const SAMPLE_FRAMES = 44100 * 8;

/** Scans the mock VST3 library and lets all scan timers finish. */
function scanVst3(): void {
  send('VST3_SCAN');
  tick(1040);
}

/** Loads one scanned plugin and lets its loading timer finish. */
function loadVst3(
  instanceId: string,
  pluginId = 'vst3:valhalla:vintageverb',
  extra: Record<string, unknown> = {},
): void {
  send('VST3_LOAD', { instanceId, pluginId, role: 'effect', ...extra });
  tick(380);
}

function sequencerState() {
  const state = last('SEQUENCER_STATE');
  expect(state).toBeDefined();
  return state!.sequencer;
}

function snapshot() {
  const snap = last('SNAPSHOT');
  expect(snap).toBeDefined();
  return snap!;
}

function pattern(id: string, startBeats: number[]): Pattern {
  return {
    id,
    name: id,
    color: '#fff',
    lengthBeats: 16,
    channelId: 'drums',
    laneKind: 'drum',
    notes: startBeats.map((startBeat, i) => ({
      id: `${id}-${i}`,
      pitch: i * 4,
      startBeat,
      lengthBeat: 0.25,
      velocity: 100,
    })),
  };
}

describe('MockBackend snapshots and globals', () => {
  it('serves a full snapshot on UI_READY and SNAPSHOT_REQUEST', () => {
    send('UI_READY');
    const snap = snapshot();
    expect(snap.sample).toMatchObject({ id: 'break-92', frames: SAMPLE_FRAMES, channels: 2, sampleRate: 44100 });
    expect(snap.transport.tempo).toBe(92);
    expect(snap.transport.playing).toBe(false);
    expect(snap.pads).toHaveLength(128);
    expect(snap.pads.slice(0, 8).map((pad) => pad.sliceIndex)).toEqual([0, 1, 2, 3, 4, 5, 6, 7]);
    expect(snap.pads[8]?.sliceIndex).toBeNull();
    expect(snap.slices.length).toBeGreaterThan(0);
    expect(snap.mixer.channels).toHaveLength(8);
    expect(snap.mixer.buses).toHaveLength(2);
    expect(snap.mixer.master.id).toBe('master');
    expect(snap.synths!.synths[0]).toMatchObject({ id: 'chipstring', active: true });
    expect(snap.sequencer.patterns).toHaveLength(2);
    expect(snap.sequencer.trackCount).toBe(8);
    expect(snap.memory.liveBytes).toBe(SAMPLE_FRAMES * 2 * 2);
    expect(snap.project.sampleId).toBe('break-92');

    const count = all('SNAPSHOT').length;
    send('SNAPSHOT_REQUEST');
    expect(all('SNAPSHOT')).toHaveLength(count + 1);
  });

  it('exposes mock flags and deterministic peaks', () => {
    expect(window.__MPC_MOCK__).toBe(true);
    expect(window.__MPC_MOCK_LCD__).toBe(true);
    const provider = window.__MPC_PEAK_SOURCE__;
    expect(typeof provider).toBe('function');
    const peaks = provider?.('break-92', 1, 64) as { min: Int16Array; max: Int16Array; rms: Int16Array };
    // The hint is floored to 512 buckets; two channels per bucket.
    expect(peaks.min).toHaveLength(1024);
    expect(peaks.max).toHaveLength(1024);
    expect(peaks.rms).toHaveLength(1024);
  });

  it('unsubscribes listeners', () => {
    const seen: EngineEvent[] = [];
    const unsubscribe = backend.subscribe((event) => seen.push(event));
    send('UI_READY');
    expect(seen.length).toBeGreaterThan(0);
    unsubscribe();
    const before = seen.length;
    send('UI_READY');
    expect(seen).toHaveLength(before);
  });
});

describe('MockBackend parameters and gestures', () => {
  it('echoes single and batched parameter writes', () => {
    send('PARAM_SET', { id: 'fx.delay.mix', value: 0.31 });
    expect(last('PARAM_CHANGED')).toMatchObject({ id: 'fx.delay.mix', value: 0.31, origin: 'ui' });

    send('PARAM_BATCH_SET', { values: { 'fx.comp.ratio': 0.2, 'fx.delay.feedback': 0.4 } });
    const changes = all('PARAM_CHANGED').filter((event) => event.origin === 'preset');
    expect(changes.map((event) => event.id)).toEqual(['fx.comp.ratio', 'fx.delay.feedback']);

    send('SNAPSHOT_REQUEST');
    expect(snapshot().params['fx.delay.mix']).toBe(0.31);
    expect(snapshot().params['fx.comp.ratio']).toBe(0.2);
  });

  it('ignores gestures and unknown message types', () => {
    const before = events.length;
    send('GESTURE_BEGIN', { id: 'fx.delay.mix' });
    send('GESTURE_END', { id: 'fx.delay.mix' });
    send('A_MESSAGE_THE_MOCK_DOES_NOT_KNOW');
    expect(events).toHaveLength(before);
  });
});

describe('MockBackend pads', () => {
  it('triggers and releases pads with a 140 ms release tail', () => {
    send('PAD_TRIGGER', { pad: 5, velocity: 90 });
    expect(last('PAD_STATE')).toMatchObject({ pad: 5, active: true, voices: 1 });
    tick(140);
    expect(last('PAD_STATE')).toMatchObject({ pad: 5, active: false, voices: 0 });

    send('PAD_TRIGGER', { pad: 6, velocity: 90 });
    tick(139);
    expect(last('PAD_STATE')).toMatchObject({ pad: 6, active: true });

    send('PAD_RELEASE', { pad: 6 });
    expect(last('PAD_STATE')).toMatchObject({ pad: 6, active: false, voices: 0 });
  });

  it('ignores out-of-range pads', () => {
    const before = all('PAD_STATE').length;
    send('PAD_TRIGGER', { pad: 200, velocity: 90 });
    send('PAD_RELEASE', { pad: 200 });
    expect(all('PAD_STATE')).toHaveLength(before);
  });

  it('clears a pad assignment and reports memory', () => {
    send('PAD_CLEAR', { pad: 2 });
    expect(last('PAD_STATE')).toMatchObject({ pad: 2, active: false, voices: 0 });
    expect(last('MEMORY')?.memory.slotsUsed).toBe(7);
    send('SNAPSHOT_REQUEST');
    expect(snapshot().pads[2]?.sliceIndex).toBeNull();
  });
});

describe('MockBackend transport', () => {
  it('plays, stops, records, locates and rewinds', () => {
    send('TRANSPORT', { command: 'play' });
    expect(last('TRANSPORT_STATE')?.state.playing).toBe(true);

    send('TRANSPORT', { command: 'record' });
    expect(last('TRANSPORT_STATE')?.state.recording).toBe(true);
    send('TRANSPORT', { command: 'record' });
    expect(last('TRANSPORT_STATE')?.state.recording).toBe(false);

    send('TRANSPORT', { command: 'locate', value: 8 });
    expect(last('TRANSPORT_STATE')?.state.positionBeats).toBe(8);
    send('TRANSPORT', { command: 'locate' });
    expect(last('TRANSPORT_STATE')?.state.positionBeats).toBe(8);
    send('TRANSPORT', { command: 'rewind' });
    expect(last('TRANSPORT_STATE')?.state.positionBeats).toBe(0);

    send('TRANSPORT', { command: 'stop' });
    expect(last('TRANSPORT_STATE')?.state.playing).toBe(false);
  });

  it('advances the playhead while playing and stays still when stopped', () => {
    send('TRANSPORT', { command: 'play' });
    const starting = last('TRANSPORT_STATE')!.state.positionBeats;
    tick(33);
    const advanced = last('TRANSPORT_STATE')!.state.positionBeats;
    expect(advanced).toBeGreaterThan(starting);

    send('TRANSPORT', { command: 'stop' });
    const count = all('TRANSPORT_STATE').length;
    tick(33);
    expect(all('TRANSPORT_STATE')).toHaveLength(count);
  });

  it('derives tempo from tap intervals between 200 and 2000 ms', () => {
    let now = 1000;
    vi.spyOn(performance, 'now').mockImplementation(() => now);

    send('TRANSPORT', { command: 'tapTempo' });
    expect(last('TRANSPORT_STATE')?.state.tempo).toBe(92);

    now = 1500;
    send('TRANSPORT', { command: 'tapTempo' });
    expect(last('TRANSPORT_STATE')?.state.tempo).toBe(120);

    now = 1600;
    send('TRANSPORT', { command: 'tapTempo' });
    expect(last('TRANSPORT_STATE')?.state.tempo).toBe(120);

    now = 4600;
    send('TRANSPORT', { command: 'tapTempo' });
    expect(last('TRANSPORT_STATE')?.state.tempo).toBe(120);

    now = 4850;
    send('TRANSPORT', { command: 'tapTempo' });
    expect(last('TRANSPORT_STATE')?.state.tempo).toBe(240);

    now = 6750;
    send('TRANSPORT', { command: 'tapTempo' });
    expect(last('TRANSPORT_STATE')?.state.tempo).toBe(40);
  });

  it('queues a pattern and sets play modes', () => {
    send('SEQUENCE_QUEUE', { patternId: 'pat-2' });
    expect(last('TRANSPORT_STATE')?.state.queuedPatternId).toBe('pat-2');
    send('SEQUENCE_QUEUE', { patternId: null });
    expect(last('TRANSPORT_STATE')?.state.queuedPatternId).toBeNull();

    send('SEQUENCER_SET_PLAY_MODE', { playMode: 'song' });
    expect(last('TRANSPORT_STATE')?.state.playMode).toBe('song');

    send('SEQUENCER_SET_LOOP', { enabled: false, startBeat: 4, endBeat: 12 });
    expect(last('TRANSPORT_STATE')?.state).toMatchObject({
      loopEnabled: false,
      loopStartBeat: 4,
      loopEndBeat: 12,
    });
  });
});

describe('MockBackend meters and LCD frames', () => {
  it('emits LCD frames and mixer meters on the 100 ms timer', () => {
    tick(100);
    const frames = all('MACHINE_FRAME');
    expect(frames).toHaveLength(1);
    expect(frames[0].seq).toBe(1);
    tick(200);
    expect(all('MACHINE_FRAME')).toHaveLength(3);

    const meters = last('MIXER_METERS');
    expect(meters).toBeDefined();
    const channel = meters!.meters['ch-1'];
    expect(channel).toBeDefined();
    expect(channel.peakL).toBeGreaterThanOrEqual(0);
    expect(channel.peakL).toBeLessThanOrEqual(1);
    expect(channel.spectrum).toHaveLength(24);
    expect(channel.correlation).toBeGreaterThanOrEqual(-1);
    expect(channel.correlation).toBeLessThanOrEqual(1);
    expect(meters!.meters['master']).toBeDefined();
    expect(meters!.meters['bus-a']).toBeDefined();
  });

  it('silences muted strips in the meter pass', () => {
    send('MIXER_SET_CHANNEL', { channelId: 'ch-1', patch: { mute: true } });
    tick(100);
    expect(last('MIXER_METERS')!.meters['ch-1']?.peakL).toBeLessThan(0.1);

    send('TRANSPORT', { command: 'play' });
    tick(100);
    expect(last('MIXER_METERS')!.meters['ch-1']?.peakL).toBeLessThan(0.1);
  });
});

describe('MockBackend browser and sample import', () => {
  it('replies to browser manifest requests', () => {
    send('BROWSER_MANIFEST_REQUEST');
    expect(last('BROWSER_MANIFEST')).toMatchObject({ path: '' });
    send('BROWSER_MANIFEST_REQUEST', { path: '/samples' });
    expect(last('BROWSER_MANIFEST')).toMatchObject({ path: '/samples' });
  });

  it('ignores SYSTEM_OPEN_PATH', () => {
    const before = events.length;
    send('SYSTEM_OPEN_PATH', { path: '/tmp', reveal: true });
    expect(events).toHaveLength(before);
  });

  it('loads a path sample and imports it onto a pad', () => {
    send('SAMPLE_IMPORT_PATH', { path: '' });
    expect(all('SAMPLE_LOADED')).toHaveLength(0);

    send('SAMPLE_IMPORT_PATH', { path: 'C:\\samples\\kick.wav' });
    expect(last('SAMPLE_LOADED')?.sample.name).toBe('kick.wav');

    send('SAMPLE_IMPORT_TO_PAD', { path: 'D:/samples/snare.wav', pad: 4 });
    expect(last('SAMPLE_LOADED')?.sample.name).toBe('snare.wav');
    expect(last('SLICES_UPDATED')?.slices).toHaveLength(1);
    // Pads A01–A08 were assigned slices 0–7 by the constructor; pad 4 now
    // repeats slice 0, so seven distinct slices are still referenced.
    expect(last('MEMORY')?.memory.slotsUsed).toBe(7);
    send('SNAPSHOT_REQUEST');
    expect(snapshot().pads[4]?.sliceIndex).toBe(0);
  });

  it('clamps import-to-pad indices', () => {
    send('SAMPLE_IMPORT_TO_PAD', { path: 'x.wav', pad: 900 });
    expect(last('SAMPLE_LOADED')?.sample.name).toBe('x.wav');
    send('SNAPSHOT_REQUEST');
    expect(snapshot().pads[127]?.sliceIndex).toBe(0);
  });

  it('generates a synthetic import', () => {
    send('SAMPLE_IMPORT');
    const loaded = last('SAMPLE_LOADED')!;
    expect(loaded.sample.name).toBe('imported_loop.wav');
    expect(loaded.sample.frames).toBe(44100 * 4);
    expect(loaded.sample.id.startsWith('import-')).toBe(true);
    expect(last('SLICES_UPDATED')?.slices.length).toBe(8);
    expect(last('MEMORY')?.memory.liveBytes).toBe(44100 * 4 * 2 * 2);
  });
});

describe('MockBackend slicing', () => {
  it('detects slices in every mode', () => {
    send('SLICE_DETECT', { sampleId: 'break-92', mode: 'grid', gridDivisions: 8 });
    expect(last('SLICE_CANDIDATES')?.slices).toHaveLength(8);
    expect(last('SLICE_CANDIDATES')?.mode).toBe('grid');

    send('SLICE_DETECT', { sampleId: 'break-92', mode: 'grid' });
    expect(last('SLICE_CANDIDATES')?.slices).toHaveLength(16);

    send('SLICE_DETECT', { sampleId: 'break-92', mode: 'regions', regions: 4 });
    expect(last('SLICE_CANDIDATES')?.slices).toHaveLength(4);

    send('SLICE_DETECT', { sampleId: 'break-92', mode: 'regions' });
    expect(last('SLICE_CANDIDATES')?.slices).toHaveLength(8);

    send('SLICE_DETECT', { sampleId: 'break-92', mode: 'bpm' });
    const bpm = last('SLICE_CANDIDATES')!.slices;
    expect(bpm).toHaveLength(16);
    expect(bpm[0].confidence).toBe(0.9);
    expect(bpm.at(-1)?.endFrame).toBe(SAMPLE_FRAMES);

    send('SLICE_DETECT', { sampleId: 'break-92', mode: 'threshold' });
    expect(last('SLICE_CANDIDATES')?.slices).toHaveLength(8);
  });

  it('commits edited slices and reports memory', () => {
    send('SLICE_EDIT', {
      sampleId: 'break-92',
      slices: [
        { index: 0, startFrame: 0, endFrame: 1000, confidence: 1 },
        { index: 1, startFrame: 1000, endFrame: 2000, confidence: 1 },
      ],
    });
    expect(last('SLICES_UPDATED')?.slices).toHaveLength(2);
    expect(last('MEMORY')).toBeDefined();
  });

  it('commits slices to a drum bank and clears unmapped pads', () => {
    send('SLICE_COMMIT', { sampleId: 'break-92', bank: 'A', startPad: 0 });
    let snap = snapshot();
    expect(snap.pads.slice(0, 8).map((pad) => pad.sliceIndex)).toEqual([0, 1, 2, 3, 4, 5, 6, 7]);
    expect(snap.project).toMatchObject({ bank: 'A', startPad: 0 });

    send('SLICE_COMMIT', {
      sampleId: 'break-92',
      bank: 'A',
      startPad: 4,
      clearUnmapped: true,
      autoRoute: 'by-bank',
    });
    snap = snapshot();
    expect(snap.pads.slice(0, 4).map((pad) => pad.sliceIndex)).toEqual([null, null, null, null]);
    expect(snap.pads.slice(4, 8).map((pad) => pad.sliceIndex)).toEqual([0, 1, 2, 3]);
    expect(snap.pads.slice(8, 12).map((pad) => pad.sliceIndex)).toEqual([4, 5, 6, 7]);
    expect(snap.project).toMatchObject({ startPad: 4 });
  });

  it('commits the whole program in sample mode', () => {
    send('PROGRAM_MODE_SET', { mode: 'sample' });
    send('SLICE_COMMIT', { sampleId: 'break-92', bank: 'B', startPad: 0, rootSlice: 3 });
    const snap = snapshot();
    expect(snap.pads.every((pad) => pad.sliceIndex === 3)).toBe(true);
  });
});

describe('MockBackend program mode', () => {
  it('switches to sample mode and back while preserving drum assignments', () => {
    send('PROGRAM_MODE_SET', { mode: 'sample' });
    expect(last('PROJECT_STATE')?.project.programMode).toBe('sample');
    expect(snapshot().pads.every((pad) => pad.sliceIndex === 0)).toBe(true);

    const projectEvents = all('PROJECT_STATE').length;
    send('PROGRAM_MODE_SET', { mode: 'sample' });
    expect(all('PROJECT_STATE')).toHaveLength(projectEvents);

    send('PROGRAM_MODE_SET', { mode: 'drum' });
    expect(last('PROJECT_STATE')?.project.programMode).toBe('drum');
    expect(snapshot().pads.slice(0, 8).map((pad) => pad.sliceIndex)).toEqual([0, 1, 2, 3, 4, 5, 6, 7]);
    expect(snapshot().pads[8]?.sliceIndex).toBeNull();
  });
});

describe('MockBackend sample edits', () => {
  it('sets pads/channels on sample edits without changing state', () => {
    const before = events.length;
    send('SAMPLE_EDIT', { op: 'normalize' });
    send('PREVIEW_RANGE', { startFrame: 0, endFrame: 10, velocity: 100 });
    send('PREVIEW_STOP');
    send('PAD_PROGRAM_SET', { pad: 1, program: { playMode: 'oneShot' } });
    send('MACHINE_INPUT', { kind: 'key', code: 65, value: 1 });
    expect(events).toHaveLength(before);
  });

  it('reports zero-crossings', () => {
    send('FIND_ZERO_CROSSING', { frame: 1000.6, radius: 32, target: 'slice' });
    expect(last('ZERO_CROSSING_RESULT')).toEqual({
      type: 'ZERO_CROSSING_RESULT',
      frame: 1001,
      snappedFrame: 1001,
      target: 'slice',
    });
  });

  it('surfaces undo/redo as errors because the mock keeps one state', () => {
    send('SAMPLE_EDIT_UNDO');
    expect(last('ERROR')).toMatchObject({ code: 'SAMPLE_EDIT_UNDO' });
    send('SAMPLE_EDIT_REDO');
    expect(last('ERROR')).toMatchObject({ code: 'SAMPLE_EDIT_REDO' });
  });
});

describe('MockBackend performance state', () => {
  it('merges performance patches', () => {
    send('PERFORMANCE_SET', { patch: { noteRepeatEnabled: true, noteRepeatRate: '1/8' } });
    expect(last('PERFORMANCE_STATE')?.performance).toMatchObject({
      noteRepeatEnabled: true,
      noteRepeatRate: '1/8',
    });
    send('PERFORMANCE_SET', { patch: { halfLevel: true } });
    expect(last('PERFORMANCE_STATE')?.performance).toMatchObject({
      noteRepeatEnabled: true,
      halfLevel: true,
    });
  });

  it('toggles pad mutes explicitly and by switch', () => {
    send('PAD_MUTE_TOGGLE', { pad: 3, muted: true });
    expect(last('PERFORMANCE_STATE')?.performance.mutedPads).toEqual([3]);
    send('PAD_MUTE_TOGGLE', { pad: 3 });
    expect(last('PERFORMANCE_STATE')?.performance.mutedPads).toEqual([]);
    send('PAD_MUTE_TOGGLE', { pad: 1 });
    expect(last('PERFORMANCE_STATE')?.performance.mutedPads).toEqual([1]);
    send('PAD_MUTE_TOGGLE', { pad: 900, muted: true });
    expect(last('PERFORMANCE_STATE')?.performance.mutedPads).toEqual([1, 127]);
  });
});

describe('MockBackend erasing events', () => {
  it('erases one pad inside a beat range', () => {
    send('ERASE_EVENTS', { patternId: 'pat-1', pad: 0, fromBeat: 0, toBeat: 16 });
    const pattern = snapshot().sequencer.patterns.find((p) => p.id === 'pat-1');
    expect(pattern?.notes).toHaveLength(6);
    expect(pattern?.notes.every((note) => note.pitch !== 0)).toBe(true);
  });

  it('erases every pad in the range when no pad is given', () => {
    send('ERASE_EVENTS', { patternId: 'pat-1' });
    const pattern = snapshot().sequencer.patterns.find((p) => p.id === 'pat-1');
    expect(pattern?.notes).toHaveLength(0);
  });

  it('leaves notes outside the range alone', () => {
    send('ERASE_EVENTS', { patternId: 'pat-1', fromBeat: 0, toBeat: 1 });
    const pattern = snapshot().sequencer.patterns.find((p) => p.id === 'pat-1');
    // Only the note that starts on beat 0 sits inside [0, 1).
    expect(pattern?.notes.map((note) => note.startBeat)).toEqual([1, 2, 3, 4, 5, 6, 7]);
  });
});

describe('MockBackend VST3 scanning', () => {
  it('reports progress and completes with the mock library', () => {
    send('VST3_SCAN');
    expect(last('PLUGIN_HOST_STATE')?.state).toMatchObject({ scanning: true, scanProgress: 0 });
    tick(260);
    expect(last('PLUGIN_HOST_STATE')?.state).toMatchObject({ scanning: true, scanProgress: 0.28 });
    tick(780);
    const state = last('PLUGIN_HOST_STATE')!.state;
    expect(state.scanning).toBe(false);
    expect(state.scanned).toBe(true);
    expect(state.scanProgress).toBe(1);
    expect(state.plugins.length).toBe(13);
    expect(state.folderStats).toHaveLength(2);
    expect(state.lastScanAt).toBeTypeOf('number');
    expect(state.synthFolders?.length).toBeGreaterThan(0);
  });

  it('ignores a second scan while one is running', () => {
    send('VST3_SCAN');
    const count = all('PLUGIN_HOST_STATE').length;
    send('VST3_SCAN');
    expect(all('PLUGIN_HOST_STATE')).toHaveLength(count);
    tick(260);
    expect(all('PLUGIN_HOST_STATE')).toHaveLength(count + 1);
  });

  it('cancels a running scan and leaves no timers behind', () => {
    send('VST3_SCAN');
    tick(260);
    send('VST3_SCAN_CANCEL');
    expect(last('PLUGIN_HOST_STATE')?.state).toMatchObject({
      scanning: false,
      scanProgress: 1,
      scanError: 'Scan cancelled',
    });
    const count = all('PLUGIN_HOST_STATE').length;
    tick(2000);
    expect(all('PLUGIN_HOST_STATE')).toHaveLength(count);
  });

  it('does nothing when cancelling without a scan', () => {
    const before = events.length;
    send('VST3_SCAN_CANCEL');
    expect(events).toHaveLength(before);
  });
});

describe('MockBackend VST3 loading', () => {
  it('fails loading an unknown plugin', () => {
    loadVst3('i1', 'vst3:not-installed');
    const hosted = last('PLUGIN_HOST_STATE')!.state.hosted;
    expect(hosted[0]).toMatchObject({ status: 'failed', instanceId: 'i1' });
    expect(hosted[0].error).toBeTruthy();
  });

  it('loads a scanned plugin with its reported latency', () => {
    scanVst3();
    send('VST3_LOAD', {
      instanceId: 'fx1',
      pluginId: 'vst3:valhalla:vintageverb',
      role: 'effect',
      mixerChannel: 2,
      insertSlot: 1,
    });
    expect(last('PLUGIN_HOST_STATE')!.state.hosted[0]).toMatchObject({ status: 'loading' });
    tick(380);
    const entry = last('PLUGIN_HOST_STATE')!.state.hosted[0];
    expect(entry).toMatchObject({
      status: 'loaded',
      name: 'VintageVerb',
      mixerChannel: 2,
      insertSlot: 1,
      latencySamples: 128,
    });
    expect(entry.latencyMs).toBeCloseTo(128 / 44.1, 3);
  });

  it('ignores a duplicate instance id', () => {
    scanVst3();
    loadVst3('fx1');
    const count = all('PLUGIN_HOST_STATE').length;
    send('VST3_LOAD', {
      instanceId: 'fx1',
      pluginId: 'vst3:valhalla:vintageverb',
      role: 'effect',
    });
    expect(all('PLUGIN_HOST_STATE')).toHaveLength(count);
    expect(last('PLUGIN_HOST_STATE')!.state.hosted).toHaveLength(1);
  });

  it('keeps only one hosted instrument at a time', () => {
    scanVst3();
    loadVst3('inst1', 'vst3:digital-suburban:dexed', { role: 'instrument' });
    loadVst3('inst2', 'vst3:fabfilter:twin-3', { role: 'instrument' });
    const instruments = last('PLUGIN_HOST_STATE')!.state.hosted.filter(
      (entry) => entry.role === 'instrument',
    );
    expect(instruments.map((entry) => entry.instanceId)).toEqual(['inst2']);
  });

  it('unloads an instance and drops its pending load timer', () => {
    scanVst3();
    send('VST3_LOAD', {
      instanceId: 'fx1',
      pluginId: 'vst3:valhalla:vintageverb',
      role: 'effect',
    });
    send('VST3_UNLOAD', { instanceId: 'fx1' });
    expect(last('PLUGIN_HOST_STATE')!.state.hosted).toHaveLength(0);
    const count = all('PLUGIN_HOST_STATE').length;
    tick(380);
    expect(all('PLUGIN_HOST_STATE')).toHaveLength(count);
  });

  it('bypasses, routes and opens the editor of a hosted plugin', () => {
    scanVst3();
    loadVst3('fx1');
    send('VST3_BYPASS', { instanceId: 'fx1', bypassed: true });
    expect(last('PLUGIN_HOST_STATE')!.state.hosted[0].bypassed).toBe(true);

    send('VST3_ROUTE', { instanceId: 'fx1', midiChannel: 99, receivesMidi: true });
    expect(last('PLUGIN_HOST_STATE')!.state.hosted[0]).toMatchObject({
      midiChannel: 16,
      receivesMidi: true,
    });

    send('VST3_EDITOR', { instanceId: 'fx1', open: true });
    expect(last('PLUGIN_HOST_STATE')!.state.hosted[0].editorOpen).toBe(true);
  });

  it('ignores host updates for an unknown instance', () => {
    scanVst3();
    const count = all('PLUGIN_HOST_STATE').length;
    send('VST3_BYPASS', { instanceId: 'nope', bypassed: true });
    // The event still fires, but the hosted list stays empty.
    expect(last('PLUGIN_HOST_STATE')!.state.hosted).toHaveLength(0);
    expect(all('PLUGIN_HOST_STATE').length).toBe(count + 1);
  });
});

describe('MockBackend synths', () => {
  it('answers SYNTH_SCAN with the synth rack', () => {
    send('SYNTH_SCAN');
    expect(last('SYNTH_STATE')?.synths.synths).toHaveLength(4);
    expect(last('SYNTH_STATE')?.synths.activeSynthId).toBe('chipstring');
  });

  it('selects a synth and writes its parameters', () => {
    send('SYNTH_SELECT', { synthId: 'synth-modi' });
    const synths = last('SYNTH_STATE')!.synths;
    expect(synths.activeSynthId).toBe('synth-modi');
    expect(synths.synths.find((synth) => synth.id === 'synth-modi')?.active).toBe(true);
    expect(synths.synths.find((synth) => synth.id === 'chipstring')?.active).toBe(false);

    send('SYNTH_PARAM_SET', { synthId: 'chipstring', paramId: 'vol', value: 0.5 });
    expect(last('SYNTH_STATE')).toBeDefined();
  });

  it('runs preset actions on the chipstring presets', () => {
    send('SYNTH_PRESET_ACTION', { synthId: 'chipstring', action: 'reset' });
    let chip = last('SYNTH_STATE')!.synths.synths[0];
    expect(chip.patchName).toBe('Init');

    send('SYNTH_PRESET_ACTION', { synthId: 'chipstring', action: 'load', presetId: '1' });
    chip = last('SYNTH_STATE')!.synths.synths[0];
    expect(chip.patchName).toBe('Pluck');

    send('SYNTH_PRESET_ACTION', {
      synthId: 'chipstring',
      action: 'save',
      presetId: 'u:99',
      name: 'Mine',
    });
    chip = last('SYNTH_STATE')!.synths.synths[0];
    expect(chip.patchName).toBe('Mine');
    expect(chip.presets?.find((preset) => preset.id === 'u:99')?.name).toBe('Mine');

    send('SYNTH_PRESET_ACTION', { synthId: 'chipstring', action: 'save' });
    chip = last('SYNTH_STATE')!.synths.synths[0];
    expect(chip.presets?.some((preset) => preset.id.startsWith('u:'))).toBe(true);
    expect(chip.presets?.length).toBe(5);

    send('SYNTH_PRESET_ACTION', {
      synthId: 'chipstring',
      action: 'rename',
      presetId: '2',
      name: 'Lead',
    });
    chip = last('SYNTH_STATE')!.synths.synths[0];
    expect(chip.presets?.find((preset) => preset.id === '2')?.name).toBe('Lead');

    send('SYNTH_PRESET_ACTION', { synthId: 'chipstring', action: 'delete', presetId: '2' });
    chip = last('SYNTH_STATE')!.synths.synths[0];
    expect(chip.presets?.some((preset) => preset.id === '2')).toBe(false);

    const state = last('SYNTH_STATE')!.synths.synths[0];
    send('SYNTH_PRESET_ACTION', { synthId: 'chipstring', action: 'explode' });
    expect(last('SYNTH_STATE')!.synths.synths[0]).toEqual(state);
  });

  it('routes keybed notes to a loaded hosted instrument', () => {
    scanVst3();
    loadVst3('inst1', 'vst3:digital-suburban:dexed', { role: 'instrument' });

    send('SYNTH_NOTE', { note: 200, velocity: 1, on: true, channelId: 'inst1' });
    expect(backend.synthPreview).toEqual({ note: 127, instanceId: 'inst1', on: true });

    send('SYNTH_NOTE', { note: 60, velocity: 0, on: false, channelId: 'inst1' });
    expect(backend.synthPreview).toEqual({ note: 60, instanceId: 'inst1', on: false });

    send('VST3_BYPASS', { instanceId: 'inst1', bypassed: true });
    send('SYNTH_NOTE', { note: 64, velocity: 90, on: true, channelId: 'inst1' });
    expect(backend.synthPreview).toBeNull();

    send('SYNTH_NOTE', { note: 64, velocity: 90, on: true, channelId: 'unknown' });
    expect(backend.synthPreview).toBeNull();

    send('SYNTH_NOTE', { note: 60, velocity: 90 });
    expect(backend.synthPreview).toBeNull();
  });

  it('panics every active pad', () => {
    send('PAD_TRIGGER', { pad: 1, velocity: 90 });
    send('PAD_TRIGGER', { pad: 2, velocity: 90 });
    tick(100);
    const before = all('PAD_STATE').length;
    send('SYNTH_PANIC');
    const off = all('PAD_STATE').slice(before);
    expect(off.map((event) => event.pad).sort()).toEqual([1, 2]);
    expect(off.every((event) => event.active === false)).toBe(true);
  });
});

describe('MockBackend FX chains', () => {
  it('replaces master, auxA and auxB chains and snapshots them', () => {
    send('FX_CHAIN_SET', { slots: [{ type: 'comp', bypass: false }] });
    expect(snapshot().fx?.master).toEqual([{ type: 'comp', bypass: false }]);

    send('FX_CHAIN_SET', { bus: 'auxA', slots: [{ type: 'delay', bypass: true }] });
    expect(snapshot().fx?.auxA).toEqual([{ type: 'delay', bypass: true }]);
    expect(snapshot().fx?.master).toEqual([{ type: 'comp', bypass: false }]);

    send('FX_CHAIN_SET', { bus: 'auxB', slots: [] });
    expect(snapshot().fx?.auxB).toEqual([]);
  });
});

describe('MockBackend sequencer patterns', () => {
  it('selects patterns and keeps transport in sync', () => {
    send('SEQUENCER_SELECT_PATTERN', { patternId: 'pat-2' });
    expect(sequencerState().selectedPatternId).toBe('pat-2');
    expect(last('TRANSPORT_STATE')?.state.activePatternId).toBe('pat-2');
  });

  it('upserts and deletes patterns and clips', () => {
    send('SEQUENCER_UPSERT_PATTERN', { pattern: pattern('pat-9', [0, 1]) });
    expect(sequencerState().patterns.some((p) => p.id === 'pat-9')).toBe(true);

    send('SEQUENCER_UPSERT_PATTERN', { pattern: pattern('pat-9', [2]) });
    expect(sequencerState().patterns.find((p) => p.id === 'pat-9')?.notes).toHaveLength(1);

    send('SEQUENCER_SELECT_PATTERN', { patternId: 'pat-2' });
    send('SEQUENCER_DELETE_PATTERN', { patternId: 'pat-2' });
    const state = sequencerState();
    expect(state.patterns.some((p) => p.id === 'pat-2')).toBe(false);
    expect(state.selectedPatternId).toBe(state.patterns[0]?.id);
    expect(state.clips.every((clip) => clip.patternId !== 'pat-2')).toBe(true);

    send('SEQUENCER_UPSERT_CLIP', {
      clip: { id: 'c9', patternId: 'pat-1', trackIndex: 2, startBeat: 4, lengthBeat: 8, offsetBeat: 0 },
    });
    expect(sequencerState().selectedClipId).toBe('c9');

    send('SEQUENCER_UPSERT_CLIP', {
      clip: { id: 'c9', patternId: 'pat-1', trackIndex: 3, startBeat: 8, lengthBeat: 8, offsetBeat: 0 },
    });
    expect(sequencerState().clips.find((clip) => clip.id === 'c9')?.trackIndex).toBe(3);

    send('SEQUENCER_DELETE_CLIP', { clipId: 'c9' });
    expect(sequencerState().clips.some((clip) => clip.id === 'c9')).toBe(false);
    expect(sequencerState().selectedClipId).toBeNull();
  });

  it('upserts sections with sorting and ignores sections without an id', () => {
    send('SEQUENCER_UPSERT_SECTION', {
      section: { id: 's2', name: 'Chorus', startBeat: 16, lengthBeats: 16 },
    });
    send('SEQUENCER_UPSERT_SECTION', {
      section: { id: 's1', name: 'Verse', startBeat: 0, lengthBeats: 16 },
    });
    expect(sequencerState().sections?.map((section) => section.id)).toEqual(['s1', 's2']);

    const count = all('SEQUENCER_STATE').length;
    send('SEQUENCER_UPSERT_SECTION', { section: { name: 'No id' } });
    expect(all('SEQUENCER_STATE')).toHaveLength(count);

    send('SEQUENCER_DELETE_SECTION', { sectionId: 's2' });
    expect(sequencerState().sections?.map((section) => section.id)).toEqual(['s1']);
  });

  it('saves, recalls and deletes arrangement snapshots', () => {
    const count = all('SEQUENCER_STATE').length;
    send('SEQUENCER_SAVE_ARRANGEMENT', { arrangement: { name: 'No id' } });
    expect(all('SEQUENCER_STATE')).toHaveLength(count);

    send('SEQUENCER_SAVE_ARRANGEMENT', {
      arrangement: {
        id: 'arr1',
        name: 'Take 1',
        clips: [{ id: 'c1', patternId: 'pat-2', trackIndex: 0, startBeat: 8, lengthBeat: 8, offsetBeat: 0 }],
        createdAt: 1,
      },
    });
    expect(sequencerState().arrangements).toHaveLength(1);

    send('SEQUENCER_SAVE_ARRANGEMENT', {
      arrangement: {
        id: 'arr1',
        name: 'Take 1 (v2)',
        clips: [],
        createdAt: 2,
      },
    });
    expect(sequencerState().arrangements).toHaveLength(1);
    expect(sequencerState().arrangements?.[0].name).toBe('Take 1 (v2)');

    const recalled = all('SEQUENCER_STATE').length;
    send('SEQUENCER_RECALL_ARRANGEMENT', { arrangementId: 'missing' });
    expect(all('SEQUENCER_STATE')).toHaveLength(recalled);

    send('SEQUENCER_RECALL_ARRANGEMENT', { arrangementId: 'arr1' });
    expect(sequencerState().clips).toHaveLength(0);
    expect(sequencerState().selectedClipId).toBeNull();

    send('SEQUENCER_DELETE_ARRANGEMENT', { arrangementId: 'arr1' });
    expect(sequencerState().arrangements).toHaveLength(0);
  });

  it('replaces the notes of one pattern and ignores unknown patterns', () => {
    send('SEQUENCER_SET_NOTES', {
      patternId: 'pat-1',
      notes: [{ id: 'x', pitch: 2, startBeat: 0.5, lengthBeat: 0.25, velocity: 64 }],
    });
    expect(sequencerState().patterns.find((p) => p.id === 'pat-1')?.notes).toHaveLength(1);

    send('SEQUENCER_SET_NOTES', { patternId: 'nope', notes: [] });
    expect(sequencerState().patterns).toHaveLength(2);
  });

  it('quantizes and humanizes notes within bounds', () => {
    send('SEQUENCER_SET_NOTES', {
      patternId: 'pat-1',
      notes: [{ id: 'q1', pitch: 0, startBeat: 0.31, lengthBeat: 0.25, velocity: 100 }],
    });
    send('SEQUENCER_QUANTIZE', { gridBeats: 0.25, strength: 1 });
    const quantized = sequencerState().patterns.find((p) => p.id === 'pat-1')!.notes[0];
    expect(quantized.startBeat).toBeCloseTo(0.25, 6);
    expect(quantized.startBeat).toBeGreaterThanOrEqual(0);

    send('SEQUENCER_HUMANIZE', { timingBeats: 0.05, velocityAmount: 0.2, seed: 5 });
    const humanized = sequencerState().patterns.find((p) => p.id === 'pat-1')!.notes[0];
    expect(humanized.startBeat).toBeGreaterThanOrEqual(0);
    expect(humanized.velocity).toBeGreaterThanOrEqual(1);
    expect(humanized.velocity).toBeLessThanOrEqual(127);

    send('SEQUENCER_HUMANIZE', { patternId: 'pat-2', timingBeats: 4, velocityAmount: 4 });
    const second = sequencerState().patterns.find((p) => p.id === 'pat-2')!.notes;
    expect(second.every((note) => note.velocity >= 1 && note.velocity <= 127)).toBe(true);
  });

  it('grows the track count to fit new tracks', () => {
    send('SEQUENCER_SET_TRACKS', { tracks: [] });
    expect(sequencerState().trackCount).toBe(8);

    const tracks = Array.from({ length: 10 }, (_, i) => ({
      id: `t${i}`,
      name: `Track ${i}`,
      color: '#fff',
      mixerChannel: i,
    }));
    send('SEQUENCER_SET_TRACKS', { tracks });
    expect(sequencerState().trackCount).toBe(10);
    expect(sequencerState().tracks).toHaveLength(10);
  });
});

describe('MockBackend generators', () => {
  it('writes chord progressions and tolerates unknown modes', () => {
    send('CHORD_PROGRESSION_APPLY', { keyRootPc: 2, mode: 'dorian', lengthBeats: 6 });
    let state = sequencerState();
    let generated = state.patterns.find((p) => p.id === 'chord-progression');
    expect(generated?.notes).toHaveLength(6);
    expect(generated?.scaleMode).toBe('major');
    expect(state.selectedPatternId).toBe('chord-progression');
    expect(last('TRANSPORT_STATE')?.state.activePatternId).toBe('chord-progression');

    send('CHORD_PROGRESSION_APPLY', {
      generatedPatternId: 'cp-2',
      keyRootPc: 0,
      mode: 'minor',
      lengthBeats: 4,
      velocity: 80,
    });
    state = sequencerState();
    generated = state.patterns.find((p) => p.id === 'cp-2');
    expect(generated?.scaleMode).toBe('minor');
    expect(generated?.notes.every((note) => note.velocity === 80)).toBe(true);
  });

  it('applies a session player take from the selected source pattern', () => {
    send('SESSION_PLAYER_APPLY', { styleId: 'classic-bass', seed: 3, sourcePatternId: 'pat-1' });
    const result = last('SESSION_PLAYER_RESULT')!;
    expect(result.patternId).toBe('session-player');
    expect(result.seed).toBe(3);
    expect(result.styleArchetype).toBe('classic-bass');
    expect(result.agentScores).toHaveLength(4);
    expect(result.takes).toHaveLength(1);

    const state = sequencerState();
    const generated = state.patterns.find((p) => p.id === 'session-player');
    expect(generated?.notes).toHaveLength(32);
    expect(generated?.channelId).toBe('generated.session');
    expect(state.selectedPatternId).toBe('session-player');
  });

  it('falls back to the active pattern when the session source is unknown', () => {
    send('SESSION_PLAYER_APPLY', { sourceId: 'missing', progressionLengthBeats: 8 });
    const result = last('SESSION_PLAYER_RESULT')!;
    expect(result.styleArchetype).toBe('classic-melody');
    const generated = sequencerState().patterns.find((p) => p.id === 'session-player');
    expect(generated?.notes.length).toBe(16);
  });

  it('analyzes known patterns and reports unknown ones as null', () => {
    send('NOTATION_ANALYZE', { patternId: 'pat-1' });
    const report = last('NOTATION_ANALYSIS')!.report;
    expect(report?.valid).toBe(true);
    expect(report?.noteCount).toBe(8);
    expect(report?.meterNumerator).toBe(4);
    expect(report?.density).toBeCloseTo(0.5, 5);

    send('NOTATION_ANALYZE', { patternId: 'missing' });
    expect(last('NOTATION_ANALYSIS')?.report).toBeNull();
  });

  it('promotes a generated take into its target pattern', () => {
    send('SEQUENCER_UPSERT_PATTERN', { pattern: pattern('take-1', [0, 2, 4]) });
    send('GENERATED_TAKE_PROMOTE', { takePatternId: 'take-1', targetPatternId: 'pat-1' });
    expect(sequencerState().patterns.find((p) => p.id === 'pat-1')?.notes).toHaveLength(3);
    expect(last('TRANSPORT_STATE')?.state.activePatternId).toBe('pat-1');

    const count = all('SEQUENCER_STATE').length;
    send('GENERATED_TAKE_PROMOTE', { takePatternId: 'missing', targetPatternId: 'pat-1' });
    expect(all('SEQUENCER_STATE')).toHaveLength(count);
  });
});

describe('MockBackend mixer', () => {
  it('patches channel, bus and master strips', () => {
    send('MIXER_SET_CHANNEL', { channelId: 'ch-2', patch: { gainDb: -6, mute: true } });
    expect(last('MIXER_STATE')!.mixer.channels[1]).toMatchObject({ gainDb: -6, mute: true });

    send('MIXER_SET_CHANNEL', { channelId: 'bus-a', patch: { pan: 12 } });
    expect(last('MIXER_STATE')!.mixer.buses[0].pan).toBe(12);

    send('MIXER_SET_CHANNEL', { channelId: 'master', patch: { gainDb: -2 } });
    expect(last('MIXER_STATE')!.mixer.master.gainDb).toBe(-2);
  });

  it('selects a mixer channel', () => {
    send('MIXER_SELECT_CHANNEL', { channelId: 'ch-4' });
    expect(last('MIXER_STATE')!.mixer.selectedChannelId).toBe('ch-4');
  });
});

describe('MockBackend project persistence', () => {
  it('round-trips a saved project snapshot', () => {
    send('PARAM_SET', { id: 'fx.delay.mix', value: 0.42 });
    send('PROJECT_SAVE');
    const echo = last('PROJECT_SNAPSHOT');
    expect(echo).toBeDefined();
    const payload = echo!.payload;
    const parsed = JSON.parse(payload) as Record<string, unknown>;
    expect(parsed.version).toBe(1);
    expect(parsed.params).toMatchObject({ 'fx.delay.mix': 0.42 });
    expect(parsed.transport).toBeDefined();

    send('PROJECT_LOAD', { payload });
    expect(last('PROJECT_LOADED')).toMatchObject({ ok: true });
    expect(snapshot().params['fx.delay.mix']).toBe(0.42);
  });

  it('reports an invalid project payload without crashing', () => {
    send('PROJECT_LOAD', { payload: '{not json' });
    const loaded = last('PROJECT_LOADED');
    expect(loaded?.ok).toBe(false);
    expect(loaded?.message).toBeTruthy();
  });

  it('accepts a payload with missing optional fields', () => {
    send('PROJECT_LOAD', { payload: '{"params":{"x":1}}' });
    expect(last('PROJECT_LOADED')?.ok).toBe(true);
    expect(snapshot().params.x).toBe(1);
  });
});

describe('MockBackend MIDI learn and templates', () => {
  it('learns a project mapping after the 700 ms capture window', () => {
    send('MIDI_LEARN_BEGIN', {
      target: { kind: 'param', id: 'fx.delay.mix', index: 2, global: false },
    });
    expect(last('MIDI_MAPPING_STATE')!.state.learning).toBe(true);
    tick(700);
    const state = last('MIDI_MAPPING_STATE')!.state;
    expect(state.learning).toBe(false);
    expect(state.project).toHaveLength(1);
    expect(state.project[0]).toMatchObject({
      message: 'cc',
      channel: 1,
      number: 74,
      targetKind: 'param',
      targetId: 'fx.delay.mix',
      targetIndex: 2,
      global: false,
    });
    expect(state.global).toHaveLength(0);
  });

  it('learns a global mapping and dedupes the same controller number', () => {
    for (let i = 0; i < 2; i++) {
      send('MIDI_LEARN_BEGIN', { target: { kind: 'pad', id: 'pad', global: true } });
      tick(700);
    }
    const state = last('MIDI_MAPPING_STATE')!.state;
    expect(state.global).toHaveLength(1);
    expect(state.project).toHaveLength(0);
  });

  it('cancels a learn and drops the pending timer', () => {
    send('MIDI_LEARN_BEGIN', { target: { kind: 'param', id: 'fx.delay.mix' } });
    send('MIDI_LEARN_CANCEL');
    expect(last('MIDI_MAPPING_STATE')!.state.learning).toBe(false);
    const count = all('MIDI_MAPPING_STATE').length;
    tick(700);
    expect(all('MIDI_MAPPING_STATE')).toHaveLength(count);
    expect(last('MIDI_MAPPING_STATE')!.state.project).toHaveLength(0);
  });

  it('retargets and deletes learned mappings', () => {
    send('MIDI_LEARN_BEGIN', { target: { kind: 'param', id: 'fx.delay.mix' } });
    tick(700);

    send('MIDI_MAPPING_RETARGET', {
      id: 'cc.1.74',
      target: { kind: 'pad', id: 'pad', index: 1, relative: true, min: 0, max: 64 },
    });
    let entry = last('MIDI_MAPPING_STATE')!.state.project[0];
    expect(entry).toMatchObject({
      targetKind: 'pad',
      targetId: 'pad',
      targetIndex: 1,
      relative: true,
      min: 0,
      max: 64,
    });

    send('MIDI_MAPPING_DELETE', { id: 'cc.1.74' });
    expect(last('MIDI_MAPPING_STATE')!.state.project).toHaveLength(0);
  });

  it('clears project or global mappings', () => {
    send('MIDI_LEARN_BEGIN', { target: { kind: 'param', id: 'fx.delay.mix', global: true } });
    tick(700);
    send('MIDI_MAPPING_CLEAR', { global: false });
    expect(last('MIDI_MAPPING_STATE')!.state.global).toHaveLength(1);
    send('MIDI_MAPPING_CLEAR', { global: true });
    expect(last('MIDI_MAPPING_STATE')!.state.global).toHaveLength(0);
  });

  it('reports native-only MIDI features as errors', () => {
    send('MIDI_AUTO_MAP', { target: 'vst3:dexed' });
    expect(last('ERROR')).toMatchObject({ code: 'MIDI_AUTO_MAP_MOCK' });
    send('MIDI_PROFILE_EXPORT');
    expect(last('ERROR')).toMatchObject({ code: 'MIDI_PROFILE_EXPORT_NATIVE_ONLY' });
  });

  it('imports a controller profile into the global mappings', () => {
    send('MIDI_PROFILE_IMPORT');
    const state = last('MIDI_MAPPING_STATE')!.state;
    expect(state.global).toHaveLength(1);
    expect(state.global[0]).toMatchObject({
      id: 'note.1.36',
      message: 'note',
      number: 36,
      targetKind: 'pad',
      label: 'Pad 1',
    });
  });
});

describe('MockBackend MPC import/export', () => {
  it('reports a mock import', () => {
    send('MPC_IMPORT');
    expect(last('MPC_IMPORT_RESULT')).toMatchObject({
      ok: true,
      programs: 2,
      samples: 16,
      patterns: 5,
    });
  });

  it('answers every export request', () => {
    for (const type of [
      'MPC_EXPORT_PROGRAM',
      'MPC_EXPORT_SEQUENCE',
      'MPC_EXPORT_MIDI',
      'MPC_EXPORT_PGM',
      'MPC_EXPORT_APS',
    ]) {
      send(type);
    }
    const exports = all('MPC_EXPORT_RESULT');
    expect(exports).toHaveLength(5);
    expect(exports.every((result) => result.ok)).toBe(true);
    expect(exports[0].path).toBe('mock');
  });
});
