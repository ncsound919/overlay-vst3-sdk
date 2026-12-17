// @vitest-environment jsdom
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { onIdle } from './idle';

describe('onIdle', () => {
  beforeEach(() => {
    vi.useFakeTimers();
  });

  afterEach(() => {
    vi.useRealTimers();
    delete (window as unknown as Record<string, unknown>).requestIdleCallback;
    delete (window as unknown as Record<string, unknown>).cancelIdleCallback;
  });

  it('uses requestIdleCallback when available', () => {
    const request = vi.fn((_cb: () => void, _opts?: unknown) => 7);
    const cancel = vi.fn();
    // onIdle reads window.requestIdleCallback directly.
    (window as unknown as Record<string, unknown>).requestIdleCallback = request;
    (window as unknown as Record<string, unknown>).cancelIdleCallback = cancel;

    const callback = vi.fn();
    onIdle(callback);
    expect(request).toHaveBeenCalledTimes(1);

    // Simulate the browser going idle.
    request.mock.calls[0][0]();
    expect(callback).toHaveBeenCalledTimes(1);
  });

  it('cancels a scheduled idle callback', () => {
    const request = vi.fn((_cb: () => void, _opts?: unknown) => 7);
    const cancel = vi.fn();
    (window as unknown as Record<string, unknown>).requestIdleCallback = request;
    (window as unknown as Record<string, unknown>).cancelIdleCallback = cancel;

    const stop = onIdle(vi.fn());
    stop();
    expect(cancel).toHaveBeenCalledWith(7);
  });

  it('falls back to a timer without requestIdleCallback', () => {
    delete (window as unknown as Record<string, unknown>).requestIdleCallback;

    const callback = vi.fn();
    onIdle(callback);
    expect(callback).not.toHaveBeenCalled();
    vi.runAllTimers();
    expect(callback).toHaveBeenCalledTimes(1);
  });

  it('cancels the fallback timer', () => {
    delete (window as unknown as Record<string, unknown>).requestIdleCallback;

    const callback = vi.fn();
    const stop = onIdle(callback);
    stop();
    vi.runAllTimers();
    expect(callback).not.toHaveBeenCalled();
  });
});
