// @vitest-environment jsdom
import { act, cleanup, fireEvent, render } from '@testing-library/react';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';

vi.mock('../../hooks/useEngine', () => ({ engineActions: { findZeroCrossing: vi.fn() } }));

import { engineActions } from '../../hooks/useEngine';
import { WaveformCanvas } from './WaveformCanvas';

const findZeroCrossing = vi.mocked(engineActions.findZeroCrossing);

const FRAMES = 44100;
const sample = { id: 's1', name: 'break.wav', frames: FRAMES, channels: 2, sampleRate: 44100 };

const rect = {
  left: 0,
  top: 0,
  width: 800,
  height: 120,
  right: 800,
  bottom: 120,
  x: 0,
  y: 0,
  toJSON: () => ({}),
} as DOMRect;

const resizeCallbacks: ResizeObserverCallback[] = [];
const rafQueue: FrameRequestCallback[] = [];
const calls: { method: string; args: unknown[] }[] = [];
const style: Record<string, unknown> = {};

function ctx(): CanvasRenderingContext2D {
  const target: Record<string, unknown> = { ...style };
  return new Proxy(target, {
    get(t, prop) {
      if (prop === 'canvas') return {};
      if (prop === 'createLinearGradient') return () => ({ addColorStop: () => {} });
      if (prop === 'measureText') return () => ({ width: 0 });
      if (prop in t) return t[prop as string];
      return (...args: unknown[]) => {
        calls.push({ method: String(prop), args });
      };
    },
    set(t, prop, value) {
      t[prop as string] = value;
      return true;
    },
  }) as unknown as CanvasRenderingContext2D;
}

function stubPointerCapture() {
  if (!HTMLElement.prototype.setPointerCapture) {
    Object.defineProperty(HTMLElement.prototype, 'setPointerCapture', {
      configurable: true,
      value: vi.fn(),
    });
  }
  if (!HTMLElement.prototype.releasePointerCapture) {
    Object.defineProperty(HTMLElement.prototype, 'releasePointerCapture', {
      configurable: true,
      value: vi.fn(),
    });
  }
}

beforeEach(() => {
  resizeCallbacks.length = 0;
  rafQueue.length = 0;
  calls.length = 0;
  vi.clearAllMocks();

  vi.stubGlobal(
    'ResizeObserver',
    class {
      private readonly cb: ResizeObserverCallback;
      constructor(cb: ResizeObserverCallback) {
        this.cb = cb;
        resizeCallbacks.push(cb);
      }
      observe() {}
      unobserve() {}
      disconnect() {}
    },
  );
  vi.stubGlobal('requestAnimationFrame', (cb: FrameRequestCallback) => {
    rafQueue.push(cb);
    return rafQueue.length;
  });
  vi.stubGlobal('cancelAnimationFrame', () => {});
  vi.spyOn(HTMLCanvasElement.prototype, 'getContext').mockImplementation(() => ctx());
  vi.spyOn(HTMLElement.prototype, 'getBoundingClientRect').mockReturnValue(rect);
  stubPointerCapture();
});

afterEach(() => {
  cleanup();
  vi.restoreAllMocks();
  vi.unstubAllGlobals();
});

function flushResize(width = 800, height = 120) {
  act(() => {
    for (const cb of resizeCallbacks) {
      cb([{ contentRect: { width, height } } as ResizeObserverEntry], {} as ResizeObserver);
    }
  });
}

function flushRaf() {
  const pending = rafQueue.splice(0, rafQueue.length);
  act(() => {
    for (const cb of pending) cb(0);
  });
}

function peaks(bucketCount = 8, crossingAt = -1): never {
  const channels = 1;
  const min = new Int16Array(bucketCount);
  const max = new Int16Array(bucketCount);
  const rms = new Int16Array(bucketCount);
  for (let b = 0; b < bucketCount; b++) {
    min[b] = -1000;
    max[b] = 1000;
    rms[b] = 400;
  }
  if (crossingAt >= 0) {
    // Bucket without a zero crossing: the waveform stays above the line.
    min[crossingAt] = 1;
    max[crossingAt] = 1000;
  }
  return { level: 0, bucketCount, channels, min, max, rms } as never;
}

function slices(): never[] {
  return [
    { index: 0, startFrame: 0, endFrame: 22050, confidence: 0.8 },
    { index: 1, startFrame: 22050, endFrame: FRAMES, confidence: 0.6 },
  ] as never;
}

type Overrides = Record<string, unknown>;

function setup(overrides: Overrides = {}) {
  const props = {
    sample,
    peaks: null,
    slices: [],
    view: { start: 0, end: FRAMES },
    playheadFrame: 0,
    selectedSlice: null,
    selection: null,
    onViewChange: vi.fn(),
    onSelectSlice: vi.fn(),
    onSelectionChange: vi.fn(),
    onPreviewSlices: vi.fn(),
    onCommitSlices: vi.fn(),
    ...overrides,
  };
  const view = render(<WaveformCanvas {...(props as unknown as Parameters<typeof WaveformCanvas>[0])} />);
  const display = view.container.querySelector('.waveform-display') as HTMLElement;
  flushResize();
  return { ...props, view, container: view.container, display };
}

function texts(): string[] {
  return calls.filter((call) => call.method === 'fillText').map((call) => String(call.args[0]));
}

function strokeRectCount(): number {
  return calls.filter((call) => call.method === 'strokeRect').length;
}

function pointerDown(display: HTMLElement, clientX: number) {
  fireEvent.pointerDown(display, { clientX, pointerId: 1, buttons: 1 });
}

function pointerMove(display: HTMLElement, clientX: number) {
  fireEvent.pointerMove(display, { clientX, pointerId: 1 });
}

function pointerUp(display: HTMLElement, clientX = 0) {
  fireEvent.pointerUp(display, { clientX, pointerId: 1 });
}

describe('WaveformCanvas', () => {
  it('renders two canvases without crashing', () => {
    const { container } = setup();
    const canvases = container.querySelectorAll('canvas');
    expect(canvases.length).toBe(2);
    expect(container.querySelector('.waveform-display')).toBeTruthy();
  });

  it('sizes the static canvas and draws ruler, slices and zero-crossing badge', () => {
    const { container } = setup({
      peaks: peaks(),
      slices: slices(),
      selectedSlice: 1,
      selection: { start: 1000, end: 5000 },
      snapToZero: true,
    });

    const canvases = container.querySelectorAll('canvas');
    expect(canvases[0].width).toBe(800);
    expect(canvases[0].height).toBe(120);

    const labels = texts();
    expect(labels).toContain('ZC');
    expect(labels).toContain('02');
    expect(labels.some((label) => label.endsWith('s'))).toBe(true);
    // Selected slice tint plus the selection box.
    expect(calls.some((call) => call.method === 'strokeRect')).toBe(true);
  });

  it('draws the building-peaks placeholder and end cap without peaks', () => {
    const { container } = setup({ slices: [] });
    expect(container.querySelectorAll('canvas').length).toBe(2);
    expect(texts()).toContain('building peak cache…');
    // End cap marker uses the sample length.
    expect(calls.some((call) => call.method === 'setLineDash')).toBe(true);
  });

  it('draws a selection without slices or peaks', () => {
    setup({ selection: { start: 500, end: 9000 } });
    expect(strokeRectCount()).toBeGreaterThan(0);
  });

  it('draws long ruler labels in minutes', () => {
    const longSample = { ...sample, frames: 44100 * 200, sampleRate: 44100 };
    setup({ sample: longSample, view: { start: 0, end: 44100 * 200 } });
    const labels = texts();
    expect(labels.some((label) => label.includes(':'))).toBe(true);
  });

  it('draws the playhead overlay at the current frame', () => {
    setup({ playheadFrame: 10000 });
    flushRaf();
    const fillRects = calls.filter((call) => call.method === 'fillRect');
    expect(fillRects.some((call) => call.args[0] === 181)).toBe(true);
  });

  it('zooms around the pointer and clamps at the sample edges', () => {
    const onViewChange = vi.fn();
    const { display } = setup({ onViewChange });

    fireEvent.wheel(display, { deltaY: -300, clientX: 200 });
    expect(onViewChange).toHaveBeenCalledTimes(1);
    const zoom = onViewChange.mock.calls[0][0] as { start: number; end: number };
    expect(zoom.end - zoom.start).toBeLessThan(FRAMES);
    expect(zoom.start).toBeGreaterThan(0);
    expect(zoom.end).toBeLessThanOrEqual(FRAMES);

    fireEvent.wheel(display, { deltaY: 5000, clientX: 200 });
    const out = onViewChange.mock.calls[1][0] as { start: number; end: number };
    expect(out.start).toBe(0);
    expect(out.end).toBe(FRAMES);
  });

  it('pans with shift+wheel and clamps both ends', () => {
    const onViewChange = vi.fn();
    const { display } = setup({
      onViewChange,
      view: { start: 10000, end: 20000 },
    });

    fireEvent.wheel(display, { deltaY: 200, shiftKey: true, clientX: 100 });
    // Panning only clamps the start; the end may pass the window edge until
    // it reaches the sample end.
    expect(onViewChange).toHaveBeenLastCalledWith({ start: 15000, end: 25000 });

    fireEvent.wheel(display, { deltaY: -1000, shiftKey: true, clientX: 100 });
    const left = onViewChange.mock.calls.at(-1)?.[0] as { start: number; end: number };
    expect(left.start).toBe(0);
    expect(left.end).toBe(10000);
  });

  it('drags a slice boundary, previewing and committing the slices', () => {
    const onSelectSlice = vi.fn();
    const onPreviewSlices = vi.fn();
    const onCommitSlices = vi.fn();
    const { display } = setup({ slices: slices(), onSelectSlice, onPreviewSlices, onCommitSlices });

    pointerDown(display, 400);
    expect(onSelectSlice).toHaveBeenCalledWith(1);

    pointerMove(display, 420);
    expect(onPreviewSlices).toHaveBeenCalled();
    const preview = onPreviewSlices.mock.calls.at(-1)?.[0] as { startFrame: number; endFrame: number }[];
    expect(preview[0].endFrame).toBeGreaterThan(22050);
    expect(preview[1].startFrame).toBe(preview[0].endFrame);

    pointerUp(display);
    expect(onCommitSlices).toHaveBeenCalled();
    expect(findZeroCrossing).not.toHaveBeenCalled();
  });

  it('snaps a dragged boundary to a zero crossing', () => {
    const onPreviewSlices = vi.fn();
    const onCommitSlices = vi.fn();
    const { display } = setup({
      slices: slices(),
      snapToZero: true,
      peaks: peaks(),
      onPreviewSlices,
      onCommitSlices,
    });

    pointerDown(display, 400);
    pointerMove(display, 420);
    expect(findZeroCrossing).toHaveBeenCalled();
    const [, , target] = findZeroCrossing.mock.calls.at(-1) as [number, number, string];
    expect(target).toBe('slice.boundary.1');

    pointerUp(display);
    expect(onCommitSlices).toHaveBeenCalled();
  });

  it('drags the selection end edge and notifies on pointer up', () => {
    const onSelectionChange = vi.fn();
    const { display } = setup({
      selection: { start: 5500, end: 11000 },
      onSelectionChange,
    });

    pointerDown(display, 200);
    expect(onSelectionChange).not.toHaveBeenCalled();

    pointerMove(display, 300);
    expect(onSelectionChange).toHaveBeenCalled();
    const moved = onSelectionChange.mock.calls.at(-1)?.[0] as { start: number; end: number };
    expect(moved.start).toBe(5500);
    expect(moved.end).toBeGreaterThan(11000);

    pointerUp(display);
    expect(findZeroCrossing).not.toHaveBeenCalled();
  });

  it('drags the selection start edge', () => {
    const onSelectionChange = vi.fn();
    const { display } = setup({
      selection: { start: 5500, end: 11000 },
      onSelectionChange,
    });

    pointerDown(display, 100);
    pointerMove(display, 50);
    const moved = onSelectionChange.mock.calls.at(-1)?.[0] as { start: number; end: number };
    expect(moved.end).toBe(11000);
    expect(moved.start).toBeLessThan(5500);
  });

  it('snaps selection edges on pointer up when zero snapping is on', () => {
    const onSelectionChange = vi.fn();
    const { display } = setup({
      selection: { start: 5500, end: 11000 },
      snapToZero: true,
      onSelectionChange,
    });

    pointerDown(display, 200);
    pointerMove(display, 300);
    pointerUp(display);

    const endCall = findZeroCrossing.mock.calls.filter((call) => call[2] === 'selection.end').at(-1);
    expect(endCall).toBeDefined();
    expect(endCall?.[0]).toBe(11000);

    pointerDown(display, 100);
    pointerUp(display);
    const startCall = findZeroCrossing.mock.calls.filter((call) => call[2] === 'selection.start').at(-1);
    expect(startCall).toBeDefined();
    expect(startCall?.[0]).toBe(5500);
  });

  it('selects and auditions a slice on a simple click', () => {
    const onSelectSlice = vi.fn();
    const onSelectionChange = vi.fn();
    const onAuditionSlice = vi.fn();
    const { display } = setup({ slices: slices(), onSelectSlice, onSelectionChange, onAuditionSlice });

    pointerDown(display, 300);
    expect(onSelectSlice).toHaveBeenCalledWith(0);
    pointerUp(display);
    expect(onSelectionChange).toHaveBeenCalledWith(null);
    expect(onAuditionSlice).toHaveBeenCalledWith(0);

    pointerDown(display, 700);
    pointerUp(display);
    expect(onSelectSlice).toHaveBeenLastCalledWith(1);
    expect(onAuditionSlice).toHaveBeenLastCalledWith(1);
  });

  it('clears the selection when clicking outside every slice', () => {
    const onSelectSlice = vi.fn();
    const onSelectionChange = vi.fn();
    const onAuditionSlice = vi.fn();
    const { display } = setup({
      slices: [
        { index: 0, startFrame: 0, endFrame: 1000, confidence: 1 },
        { index: 1, startFrame: 2000, endFrame: 3000, confidence: 1 },
      ] as never,
      onSelectSlice,
      onSelectionChange,
      onAuditionSlice,
    });

    pointerDown(display, 400);
    expect(onSelectSlice).toHaveBeenCalledWith(null);
    pointerUp(display);
    expect(onSelectionChange).toHaveBeenCalledWith(null);
    expect(onAuditionSlice).not.toHaveBeenCalled();
  });

  it('makes a selection by dragging over the waveform', () => {
    const onSelectionChange = vi.fn();
    const onAuditionSlice = vi.fn();
    const { display } = setup({ slices: slices(), onSelectionChange, onAuditionSlice });

    pointerDown(display, 300);
    pointerMove(display, 500);
    expect(onSelectionChange).toHaveBeenCalled();
    const sel = onSelectionChange.mock.calls.at(-1)?.[0] as { start: number; end: number };
    expect(sel.start).toBeGreaterThan(0);
    expect(sel.end).toBeGreaterThan(sel.start);

    pointerUp(display);
    expect(onAuditionSlice).not.toHaveBeenCalled();
  });

  it('updates the hover tooltip and cursor over edges and boundaries', () => {
    const onSelectionChange = vi.fn();
    const { display, container } = setup({
      slices: slices(),
      selection: { start: 5500, end: 11000 },
      onSelectionChange,
    });

    pointerMove(display, 300);
    expect(container.textContent).toContain('0:00.375');
    expect(display.style.cursor).toBe('crosshair');

    pointerMove(display, 100);
    expect(display.style.cursor).toBe('ew-resize');

    pointerMove(display, 400);
    expect(display.style.cursor).toBe('ew-resize');

    // Start a selection drag away from edges, then hover: column cursor.
    pointerDown(display, 350);
    pointerMove(display, 350);
    expect(display.style.cursor).toBe('col-resize');

    fireEvent.pointerLeave(display);
    expect(display.style.cursor).toBe('crosshair');
    expect(container.textContent).not.toContain('0:00.375');
  });

  it('splits the whole sample on double-click when there are no slices', () => {
    const onCommitSlices = vi.fn();
    const onSelectSlice = vi.fn();
    const { display } = setup({ onCommitSlices, onSelectSlice, snapToZero: true });

    fireEvent.doubleClick(display, { clientX: 600 });
    expect(onCommitSlices).toHaveBeenCalledTimes(1);
    const next = onCommitSlices.mock.calls[0][0] as { index: number; startFrame: number; endFrame: number }[];
    expect(next).toHaveLength(2);
    expect(next[0].startFrame).toBe(0);
    expect(next[1].endFrame).toBe(FRAMES);
    expect(next[0].endFrame).toBe(next[1].startFrame);
    expect(next[0].endFrame % 512).toBe(0);
    expect(onSelectSlice).toHaveBeenCalledWith(1);
    expect(findZeroCrossing).toHaveBeenCalled();
  });

  it('ignores the first split too close to either sample edge', () => {
    const onCommitSlices = vi.fn();
    const { display } = setup({ onCommitSlices });
    fireEvent.doubleClick(display, { clientX: 5 });
    expect(onCommitSlices).not.toHaveBeenCalled();
  });

  it('splits the host slice of a double-click', () => {
    const onCommitSlices = vi.fn();
    const onSelectSlice = vi.fn();
    const { display } = setup({ slices: slices(), snapToZero: true, onCommitSlices, onSelectSlice });

    fireEvent.doubleClick(display, { clientX: 300 });
    expect(onCommitSlices).toHaveBeenCalledTimes(1);
    const next = onCommitSlices.mock.calls[0][0] as {
      index: number;
      startFrame: number;
      endFrame: number;
    }[];
    expect(next).toHaveLength(3);
    expect(next[1].startFrame).toBe(next[0].endFrame);
    expect(next[1].endFrame).toBe(22050);
    expect(onSelectSlice).toHaveBeenCalledWith(1);
    expect(findZeroCrossing).toHaveBeenCalled();
  });

  it('removes a slice boundary on double-click', () => {
    const onCommitSlices = vi.fn();
    const onSelectSlice = vi.fn();
    const { display } = setup({ slices: slices(), onCommitSlices, onSelectSlice });

    fireEvent.doubleClick(display, { clientX: 400 });
    const next = onCommitSlices.mock.calls[0][0] as { index: number }[];
    expect(next).toHaveLength(1);
    expect(next[0].index).toBe(0);
    expect(onSelectSlice).toHaveBeenCalledWith(null);
  });

  it('ignores a double-click outside every slice when slices exist', () => {
    const onCommitSlices = vi.fn();
    const { display } = setup({
      slices: [
        { index: 0, startFrame: 0, endFrame: 1000, confidence: 1 },
        { index: 1, startFrame: 2000, endFrame: 3000, confidence: 1 },
      ] as never,
      onCommitSlices,
    });

    fireEvent.doubleClick(display, { clientX: 400 });
    expect(onCommitSlices).not.toHaveBeenCalled();
  });

  it('snaps a split to a zero crossing found in the peaks', () => {
    const onCommitSlices = vi.fn();
    const { display } = setup({
      snapToZero: true,
      peaks: peaks(8, 2),
      onCommitSlices,
    });

    // x=217 maps to ~11965 frames: bucket 2 has no crossing, so the nearest
    // crossing bucket is chosen instead of the raw rounded frame.
    fireEvent.doubleClick(display, { clientX: 217 });
    const next = onCommitSlices.mock.calls[0][0] as { startFrame: number; endFrame: number }[];
    // The nearest crossing bucket (bucket 3) wins over the raw frame.
    expect(next[0].endFrame).toBe(16538);
    expect(next[0].endFrame).not.toBe(Math.round((217 / 800) * FRAMES));
  });

  it('applies selection zero crossings from the engine', () => {
    const onSelectionChange = vi.fn();
    const { display } = setup({
      selection: { start: 5500, end: 11000 },
      snapToZero: true,
      onSelectionChange,
    });

    pointerDown(display, 200);
    pointerMove(display, 300);
    pointerUp(display);
    onSelectionChange.mockClear();

    // A stale reply (wrong frame) is ignored while the request is pending.
    act(() => {
      window.dispatchEvent(
        new CustomEvent('mpc:zero-crossing', {
          detail: { frame: 9999, snappedFrame: 9000, target: 'selection.end' },
        }),
      );
    });
    expect(onSelectionChange).not.toHaveBeenCalled();

    act(() => {
      window.dispatchEvent(
        new CustomEvent('mpc:zero-crossing', {
          detail: { frame: 11000, snappedFrame: 10800, target: 'selection.end' },
        }),
      );
    });
    expect(onSelectionChange).toHaveBeenLastCalledWith({ start: 5500, end: 10800 });

    act(() => {
      window.dispatchEvent(
        new CustomEvent('mpc:zero-crossing', {
          detail: { frame: 5500, snappedFrame: 5000, target: 'selection.start' },
        }),
      );
    });
    expect(onSelectionChange).toHaveBeenLastCalledWith({ start: 5000, end: 11000 });
  });

  it('applies slice boundary zero crossings', () => {
    const onCommitSlices = vi.fn();
    const { display } = setup({ slices: slices(), snapToZero: true, onCommitSlices });

    pointerDown(display, 400);
    pointerUp(display);
    const [, , target] = findZeroCrossing.mock.calls.at(-1) as [number, number, string];
    expect(target).toBe('slice.boundary.1');
    const pendingFrame = findZeroCrossing.mock.calls.at(-1)?.[0] as number;

    act(() => {
      window.dispatchEvent(
        new CustomEvent('mpc:zero-crossing', {
          detail: { frame: pendingFrame, snappedFrame: 23000, target },
        }),
      );
    });
    expect(onCommitSlices).toHaveBeenCalled();
    const next = onCommitSlices.mock.calls.at(-1)?.[0] as { startFrame: number; endFrame: number }[];
    expect(next[0].endFrame).toBe(23000);
    expect(next[1].startFrame).toBe(23000);
  });

  it('ignores malformed or out-of-range zero crossing results', () => {
    const onSelectionChange = vi.fn();
    const onCommitSlices = vi.fn();
    const { display } = setup({ slices: slices(), snapToZero: true, onSelectionChange, onCommitSlices });

    act(() => {
      window.dispatchEvent(new CustomEvent('mpc:zero-crossing'));
    });
    act(() => {
      window.dispatchEvent(new CustomEvent('mpc:zero-crossing', { detail: { target: 'selection.end' } }));
    });
    act(() => {
      window.dispatchEvent(
        new CustomEvent('mpc:zero-crossing', {
          detail: { frame: 1, snappedFrame: 2, target: 'slice.boundary.0' },
        }),
      );
    });
    act(() => {
      window.dispatchEvent(
        new CustomEvent('mpc:zero-crossing', {
          detail: { frame: 1, snappedFrame: 2, target: 'slice.boundary.9' },
        }),
      );
    });
    expect(onSelectionChange).not.toHaveBeenCalled();
    expect(onCommitSlices).not.toHaveBeenCalled();

    pointerDown(display, 400);
    pointerMove(display, 420);
    pointerUp(display);
  });

  it('commits a slice drag on pointer cancel', () => {
    const onCommitSlices = vi.fn();
    const { display } = setup({ slices: slices(), onCommitSlices });
    pointerDown(display, 400);
    fireEvent.pointerCancel(display, { pointerId: 1 });
    expect(onCommitSlices).toHaveBeenCalled();
  });
});
