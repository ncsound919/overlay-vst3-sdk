// @vitest-environment jsdom
import { act, cleanup, render, screen } from '@testing-library/react';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { LcdCanvas } from './LcdCanvas';
import { applyEvent, getState } from '../../state/store';
import { padNoteName } from '../../lib/notes';
import { formatFramesAsClock } from '../../lib/format';
import {
  denormalise,
  PARAM_BY_ID,
  type MemoryState,
  type PadState,
  type ProjectState,
  type SampleInfo,
  type Slice,
  type TransportState,
} from '../../types/protocol';

afterEach(() => {
  cleanup();
  vi.unstubAllGlobals();
  roCallback = null;
});

let roCallback: ResizeObserverCallback | null = null;

function stubResizeObserver() {
  class RO {
    constructor(callback: ResizeObserverCallback) {
      roCallback = callback;
    }
    observe() {}
    unobserve() {}
    disconnect() {}
  }
  vi.stubGlobal('ResizeObserver', RO);
}

function resize(height: number): void {
  act(() => {
    roCallback?.(
      [{ contentRect: { height } } as ResizeObserverEntry],
      {} as ResizeObserver,
    );
  });
}

function basePads(): PadState[] {
  return Array.from({ length: 128 }, (_, pad) => ({ pad, active: false, voices: 0, sliceIndex: null }));
}

function padsWith(patches: Record<number, Partial<PadState>>): PadState[] {
  return basePads().map((pad) => ({ ...pad, ...(patches[pad.pad] ?? {}) }));
}

function snapshot(
  patch: {
    sample?: SampleInfo | null;
    slices?: Slice[];
    pads?: PadState[];
    project?: Partial<ProjectState>;
    transport?: Partial<TransportState>;
    memory?: Partial<MemoryState>;
    params?: Record<string, number>;
  } = {},
): void {
  const s = getState();
  act(() => {
    applyEvent({
      type: 'SNAPSHOT',
      params: patch.params ?? { ...s.params, 'program.transpose': 0.5 },
      transport: {
        ...s.transport,
        playing: false,
        recording: false,
        tempo: 92,
        swing: 54,
        sequence: 1,
        positionBeats: 0,
        ...patch.transport,
      },
      performance: { ...s.performance },
      project: {
        ...s.project,
        programMode: 'drum',
        bank: 'A',
        chopMode: 'threshold',
        ...patch.project,
      },
      sample: patch.sample ?? null,
      slices: patch.slices ?? [],
      pads: patch.pads ?? basePads(),
      memory: {
        liveBytes: 0,
        liveCap: 32 * 1024 * 1024,
        slotsUsed: 0,
        slotsCap: 128,
        ...patch.memory,
      },
      sequencer: s.sequencer,
      mixer: s.mixer,
    });
  });
}

function transposeFrom(norm: number): number {
  const spec = PARAM_BY_ID['program.transpose'];
  return spec ? Math.round(denormalise(spec, norm)) : 0;
}

const SAMPLE: SampleInfo = {
  id: 's1',
  name: 'dusty_break.wav',
  frames: 44100 * 8,
  channels: 2,
  sampleRate: 44100,
};

describe('LcdCanvas', () => {
  it('renders BeatHouse header and sample placeholder without crashing', () => {
    stubResizeObserver();
    snapshot();
    const { container } = render(<LcdCanvas />);
    expect(container.firstChild).toBeTruthy();
    expect(screen.getAllByText('BeatHouse 1').length).toBeGreaterThan(0);
    expect(screen.getAllByText('no sample loaded').length).toBeGreaterThan(0);
  });

  it('renders tempo readout and transport state', () => {
    stubResizeObserver();
    snapshot();
    render(<LcdCanvas chrome={false} />);
    expect(screen.getByText('tempo')).toBeTruthy();
    expect(screen.getByText('bpm')).toBeTruthy();
    // Default store: stopped
    expect(screen.getAllByText('STOP').length).toBeGreaterThan(0);
    expect(screen.getByText('DRUM')).toBeTruthy();
    expect(screen.getByText('SEQ 01')).toBeTruthy();
    expect(screen.getByText('92.0')).toBeTruthy();
    expect(screen.getByText('0.0M')).toBeTruthy();
    expect(screen.getByText('no slices')).toBeTruthy();
    expect(screen.getByText('READY')).toBeTruthy();
  });

  it('renders without chrome wrapper when chrome=false', () => {
    stubResizeObserver();
    const { container } = render(<LcdCanvas chrome={false} />);
    expect(container.querySelector('.lcd-screen')).toBeTruthy();
    expect(screen.queryByText('display')).toBeNull();
  });

  it('drops the dense readouts below 170px and restores them when tall', () => {
    stubResizeObserver();
    snapshot();
    render(<LcdCanvas chrome={false} />);
    expect(screen.getByText('bank')).toBeTruthy();
    expect(screen.getByText('ram')).toBeTruthy();

    resize(100);
    expect(screen.queryByText('bank')).toBeNull();
    expect(screen.queryByText('ram')).toBeNull();

    resize(260);
    expect(screen.getByText('bank')).toBeTruthy();
    expect(screen.getByText('ram')).toBeTruthy();
  });

  it('hides the slice map in the compact layout', () => {
    stubResizeObserver();
    snapshot();
    render(<LcdCanvas chrome={false} />);
    expect(screen.getByText('slice map')).toBeTruthy();
    resize(80);
    expect(screen.queryByText('slice map')).toBeNull();
    expect(screen.queryByText('note map')).toBeNull();
  });

  it('shows RUN and REC transport states', () => {
    stubResizeObserver();
    snapshot();
    render(<LcdCanvas chrome={false} />);

    act(() =>
      applyEvent({
        type: 'TRANSPORT_STATE',
        state: { ...getState().transport, playing: true, recording: false, sequence: 5, tempo: 120 },
      }),
    );
    expect(screen.getByText('RUN')).toBeTruthy();
    expect(screen.getByText('PLAYING')).toBeTruthy();
    expect(screen.getByText('SEQ 05')).toBeTruthy();
    expect(screen.getByText('120.0')).toBeTruthy();

    act(() =>
      applyEvent({
        type: 'TRANSPORT_STATE',
        state: { ...getState().transport, playing: false, recording: true },
      }),
    );
    expect(screen.getByText('REC')).toBeTruthy();
    expect(screen.getByText('RECORD')).toBeTruthy();
  });

  it('shows the sample clock, channels and rate when a sample is loaded', () => {
    stubResizeObserver();
    snapshot({ sample: SAMPLE });
    render(<LcdCanvas chrome={false} />);
    expect(screen.getByText('dusty_break.wav')).toBeTruthy();
    expect(screen.getByText('2ch · 44.1k')).toBeTruthy();
    const clock = formatFramesAsClock(SAMPLE.frames, SAMPLE.sampleRate);
    expect(screen.getAllByText(clock).length).toBeGreaterThan(0);
    expect(screen.getAllByText(clock).length).toBeGreaterThan(1);
    expect(screen.getByText('threshold')).toBeTruthy();
    // RAM ratio bar exists while a drum program is active.
    expect(screen.getByTitle('sample RAM')).toBeTruthy();
  });

  it('maps slices across the strip with their numbers', () => {
    stubResizeObserver();
    snapshot({
      sample: SAMPLE,
      slices: [
        { index: 0, startFrame: 0, endFrame: 44100, confidence: 1 },
        { index: 1, startFrame: 44100, endFrame: 88200, confidence: 0.8 },
      ],
    });
    render(<LcdCanvas chrome={false} />);
    expect(screen.getByText('2 slices')).toBeTruthy();
    expect(screen.getByText('1')).toBeTruthy();
    expect(screen.getByText('2')).toBeTruthy();
    expect(screen.getByText('001')).toBeTruthy();
    expect(screen.queryByText('no slices')).toBeNull();
  });

  it('renders the chromatic note map in sample program mode', () => {
    stubResizeObserver();
    snapshot({ project: { programMode: 'sample' } });
    const { container } = render(<LcdCanvas chrome={false} />);
    const transpose = transposeFrom(0.5);
    expect(screen.getByText('SAMPLE')).toBeTruthy();
    expect(screen.getByText('note map')).toBeTruthy();
    expect(screen.getByText('16 pads')).toBeTruthy();
    expect(container.querySelector(`[title="${padNoteName(0, transpose)}"]`)).toBeTruthy();
    expect(container.querySelector(`[title="${padNoteName(15, transpose)}"]`)).toBeTruthy();
    expect(screen.getByText(padNoteName(0, transpose))).toBeTruthy();
    expect(screen.queryByTitle('sample RAM')).toBeNull();
  });

  it('re-labels the note map when the program transpose changes', () => {
    stubResizeObserver();
    snapshot({ project: { programMode: 'sample' } });
    const { container } = render(<LcdCanvas chrome={false} />);
    act(() =>
      applyEvent({
        type: 'PARAM_CHANGED',
        id: 'program.transpose',
        value: 1,
        origin: 'host',
      }),
    );
    const transpose = transposeFrom(1);
    expect(container.querySelector(`[title="${padNoteName(0, transpose)}"]`)).toBeTruthy();
  });

  it('shows voices, bank, chop mode and memory live bytes', () => {
    stubResizeObserver();
    snapshot({
      pads: padsWith({ 0: { voices: 2 }, 5: { voices: 1 } }),
      memory: { liveBytes: 5 * 1024 * 1024, liveCap: 32 * 1024 * 1024 },
      project: { bank: 'C', chopMode: 'grid' },
    });
    render(<LcdCanvas chrome={false} />);
    expect(screen.getByText('03')).toBeTruthy();
    expect(screen.getByText('5.0M')).toBeTruthy();
    expect(screen.getByText('C')).toBeTruthy();
    expect(screen.getByText('grid')).toBeTruthy();
  });
});
