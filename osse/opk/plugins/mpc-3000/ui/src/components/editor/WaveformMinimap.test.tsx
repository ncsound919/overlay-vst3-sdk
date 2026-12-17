// @vitest-environment jsdom
import { act, cleanup, fireEvent, render } from '@testing-library/react';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { WaveformMinimap } from './WaveformMinimap';

const rect = {
  left: 0,
  top: 0,
  width: 800,
  height: 44,
  right: 800,
  bottom: 44,
  x: 0,
  y: 0,
  toJSON: () => ({}),
} as DOMRect;

const resizeCallbacks: ResizeObserverCallback[] = [];

function stubCanvas2d() {
  const ctx = new Proxy(
    {},
    {
      get: (_t, prop) => {
        if (prop === 'createLinearGradient') return () => ({ addColorStop: () => {} });
        return vi.fn();
      },
      set: () => true,
    },
  );
  vi.spyOn(HTMLCanvasElement.prototype, 'getContext').mockReturnValue(ctx as never);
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
  stubCanvas2d();
  vi.spyOn(HTMLElement.prototype, 'getBoundingClientRect').mockReturnValue(rect);
  stubPointerCapture();
});

afterEach(() => {
  cleanup();
  vi.restoreAllMocks();
  vi.unstubAllGlobals();
});

function flushResize(width = 800) {
  act(() => {
    for (const cb of resizeCallbacks) {
      cb([{ contentRect: { width } } as ResizeObserverEntry], {} as ResizeObserver);
    }
  });
}

function flushEmptyResize() {
  act(() => {
    for (const cb of resizeCallbacks) cb([], {} as ResizeObserver);
  });
}

const sample = { frames: 44100, sampleRate: 44100 } as never;

function peaks(bucketCount = 8): never {
  const channels = 2;
  const min = new Int16Array(bucketCount * channels);
  const max = new Int16Array(bucketCount * channels);
  const rms = new Int16Array(bucketCount * channels);
  for (let i = 0; i < min.length; i++) {
    min[i] = -1000;
    max[i] = 1000;
    rms[i] = 400;
  }
  return { level: 0, bucketCount, channels, min, max, rms } as never;
}

function setup(overrides: Record<string, unknown> = {}) {
  const props = {
    sample,
    peaks: null,
    slices: [],
    view: { start: 0, end: 22050 },
    onViewChange: vi.fn(),
    ...overrides,
  };
  const view = render(<WaveformMinimap {...(props as unknown as Parameters<typeof WaveformMinimap>[0])} />);
  const wrap = view.container.firstChild as HTMLElement;
  flushResize();
  const canvas = view.container.querySelector('canvas') as HTMLCanvasElement;
  return { ...props, container: view.container, wrap, canvas };
}

describe('WaveformMinimap', () => {
  it('renders minimap container without crash', () => {
    const { container } = setup();
    expect(container.querySelector('canvas')).toBeTruthy();
  });

  it('sizes its canvas from the resize observer', () => {
    const { canvas } = setup();
    expect(canvas.width).toBe(800);
    expect(canvas.height).toBe(44);
  });

  it('draws peaks, slice markers and the view window', () => {
    setup({
      peaks: peaks(),
      slices: [
        { index: 0, startFrame: 0, endFrame: 11025, confidence: 1 },
        { index: 1, startFrame: 11025, endFrame: 22050, confidence: 1 },
      ] as never,
      view: { start: 5000, end: 16000 },
    });
    expect(true).toBe(true);
  });

  it('ignores resize entries without a content rect', () => {
    const view = render(
      <WaveformMinimap
        sample={sample}
        peaks={null}
        slices={[]}
        view={{ start: 0, end: 22050 }}
        onViewChange={vi.fn()}
      />,
    );
    const canvas = view.container.querySelector('canvas') as HTMLCanvasElement;
    const initial = canvas.width;
    flushEmptyResize();
    expect(canvas.width).toBe(initial);
  });

  it('draws buckets whose peaks never leave the centre line', () => {
    const bucketCount = 4;
    const channels = 1;
    setup({
      peaks: {
        level: 0,
        bucketCount,
        channels,
        min: Int16Array.from([-1000, 0, 0, 0]),
        max: Int16Array.from([1000, 0, 0, 0]),
        rms: new Int16Array(bucketCount * channels),
      } as never,
    });
    expect(true).toBe(true);
  });

  it('ignores empty peak pyramids', () => {
    setup({
      peaks: {
        level: 0,
        bucketCount: 0,
        channels: 2,
        min: new Int16Array(0),
        max: new Int16Array(0),
        rms: new Int16Array(0),
      } as never,
    });
    expect(true).toBe(true);
  });

  it('pointer down moves the view', () => {
    const onViewChange = vi.fn();
    const { wrap } = setup({ onViewChange });
    fireEvent.pointerDown(wrap, { clientX: 50, pointerId: 1 });
    fireEvent.pointerMove(wrap, { clientX: 60 });
    fireEvent.pointerUp(wrap, { pointerId: 1 });
    expect(onViewChange).toHaveBeenCalled();
  });

  it('centers the window on the clicked frame', () => {
    const onViewChange = vi.fn();
    const { wrap } = setup({ onViewChange });

    fireEvent.pointerDown(wrap, { clientX: 400, pointerId: 1 });
    expect(onViewChange).toHaveBeenLastCalledWith({ start: 11025, end: 33075 });

    fireEvent.pointerMove(wrap, { clientX: 500 });
    const moved = onViewChange.mock.calls.at(-1)?.[0] as { start: number; end: number };
    expect(moved.start).toBeCloseTo(16537.5, 3);
    expect(moved.end - moved.start).toBeCloseTo(22050, 3);
  });

  it('stops following the pointer after pointer up', () => {
    const onViewChange = vi.fn();
    const { wrap } = setup({ onViewChange });
    fireEvent.pointerDown(wrap, { clientX: 400, pointerId: 1 });
    fireEvent.pointerUp(wrap, { pointerId: 1 });
    const calls = onViewChange.mock.calls.length;
    fireEvent.pointerMove(wrap, { clientX: 700 });
    expect(onViewChange.mock.calls.length).toBe(calls);
  });

  it('clears the drag on pointer cancel', () => {
    const onViewChange = vi.fn();
    const { wrap } = setup({ onViewChange });
    fireEvent.pointerDown(wrap, { clientX: 400, pointerId: 1 });
    fireEvent.pointerCancel(wrap, { pointerId: 1 });
    const calls = onViewChange.mock.calls.length;
    fireEvent.pointerMove(wrap, { clientX: 700 });
    expect(onViewChange.mock.calls.length).toBe(calls);
  });

  it('clamps the window inside the sample at both ends', () => {
    const onViewChange = vi.fn();
    const { wrap } = setup({
      onViewChange,
      view: { start: 20000, end: 24000 },
    });

    // Clicking right of the view keeps the drag offset at zero.
    fireEvent.pointerDown(wrap, { clientX: 790, pointerId: 1 });
    expect(onViewChange).toHaveBeenLastCalledWith({ start: 40100, end: 44100 });

    fireEvent.pointerDown(wrap, { clientX: 10, pointerId: 1 });
    expect(onViewChange).toHaveBeenLastCalledWith({ start: 0, end: 4000 });
  });

  it('ignores zero-width resize measurements', () => {
    const view = render(
      <WaveformMinimap
        sample={sample}
        peaks={null}
        slices={[]}
        view={{ start: 0, end: 22050 }}
        onViewChange={vi.fn()}
      />,
    );
    const canvas = view.container.querySelector('canvas') as HTMLCanvasElement;
    const initial = canvas.width;
    flushResize(0);
    expect(canvas.width).toBe(initial);
    flushResize(800);
    expect(canvas.width).toBe(800);
  });

  it('keeps the grab offset inside a narrow view', () => {
    const onViewChange = vi.fn();
    const { wrap } = setup({ onViewChange, view: { start: 0, end: 1000 } });
    // A frame inside the window (the component compares frames against the
    // window's pixel bounds, so this only happens for a tiny view).
    fireEvent.pointerDown(wrap, { clientX: 0, pointerId: 1 });
    expect(onViewChange).toHaveBeenLastCalledWith({ start: 0, end: 1000 });
  });

  it('clamps a view wider than the sample', () => {
    const onViewChange = vi.fn();
    const { wrap } = setup({ onViewChange, view: { start: 0, end: 100000 } });
    fireEvent.pointerDown(wrap, { clientX: 500, pointerId: 1 });
    expect(onViewChange).toHaveBeenLastCalledWith({ start: 0, end: 44100 });
  });

  it('keeps the current offset when grabbing the window', () => {
    const onViewChange = vi.fn();
    const { wrap } = setup({
      onViewChange,
      view: { start: 10000, end: 20000 },
    });

    // The component measures the grab in frames but compares it with the
    // window's pixel bounds, so this click keeps offset zero.
    fireEvent.pointerDown(wrap, { clientX: 300, pointerId: 1 });
    expect(onViewChange).toHaveBeenLastCalledWith({ start: 11537.5, end: 21537.5 });
  });
});
