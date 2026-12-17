// @vitest-environment jsdom
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { ClickScheduler, isMetronomeOn, setMetronomeOn } from './metronome';

class FakeParam {
  value = 0;
  setValueAtTime = vi.fn();
  exponentialRampToValueAtTime = vi.fn();
}

class FakeOscillator {
  frequency = new FakeParam();
  startedAt: number[] = [];
  stoppedAt: number[] = [];
  connect(node: unknown) {
    return node;
  }
  start(when: number) {
    this.startedAt.push(when);
  }
  stop(when: number) {
    this.stoppedAt.push(when);
  }
}

class FakeGain {
  gain = new FakeParam();
  connect(node: unknown) {
    return node;
  }
}

class FakeAudioContext {
  currentTime = 0;
  destination = {};
  closed = false;
  oscillators: FakeOscillator[] = [];
  createOscillator() {
    const osc = new FakeOscillator();
    this.oscillators.push(osc);
    return osc;
  }
  createGain() {
    return new FakeGain();
  }
  close() {
    this.closed = true;
    return Promise.resolve();
  }
}

function stubAudioContext() {
  vi.stubGlobal('AudioContext', FakeAudioContext);
}

beforeEach(() => {
  localStorage.clear();
  vi.useFakeTimers();
});

afterEach(() => {
  vi.useRealTimers();
  vi.unstubAllGlobals();
  vi.restoreAllMocks();
});

describe('metronome preference', () => {
  it('defaults off and persists the switch', () => {
    expect(isMetronomeOn()).toBe(false);
    setMetronomeOn(true);
    expect(isMetronomeOn()).toBe(true);
    setMetronomeOn(false);
    expect(isMetronomeOn()).toBe(false);
  });

  it('survives storage failures', () => {
    vi.spyOn(Storage.prototype, 'getItem').mockImplementation(() => {
      throw new Error('blocked');
    });
    vi.spyOn(Storage.prototype, 'setItem').mockImplementation(() => {
      throw new Error('blocked');
    });
    expect(isMetronomeOn()).toBe(false);
    expect(() => setMetronomeOn(true)).not.toThrow();
  });
});

describe('ClickScheduler', () => {
  it('stays stopped until started, then schedules a click per beat', () => {
    stubAudioContext();
    const scheduler = new ClickScheduler();
    expect(scheduler.running).toBe(false);

    let playing = false;
    let tempo = 120;
    scheduler.start(() => tempo, () => playing);
    expect(scheduler.running).toBe(true);
    const ctx = (scheduler as unknown as { ctx: FakeAudioContext }).ctx;

    vi.advanceTimersByTime(40);
    expect(ctx.oscillators).toHaveLength(0);

    playing = true;
    vi.advanceTimersByTime(40);
    expect(ctx.oscillators).toHaveLength(1);
    const first = ctx.oscillators[0];
    expect(first.startedAt).toEqual([0.05]);
    expect(first.frequency.value).toBe(2000);

    // Clamped tempo: 1000 BPM becomes 240 -> 0.25 s per beat.
    tempo = 1000;
    ctx.currentTime = 0.55;
    vi.advanceTimersByTime(40);
    expect(ctx.oscillators).toHaveLength(2);
    expect(ctx.oscillators[1].frequency.value).toBe(1500);

    scheduler.stop();
    expect(scheduler.running).toBe(false);
    expect(ctx.closed).toBe(true);
    vi.advanceTimersByTime(1000);
    expect(ctx.oscillators).toHaveLength(2);
  });

  it('catches up across several beats and accents every fourth', () => {
    stubAudioContext();
    const scheduler = new ClickScheduler();
    scheduler.start(() => 40, () => true);
    const ctx = (scheduler as unknown as { ctx: FakeAudioContext }).ctx;
    ctx.currentTime = 3;

    vi.advanceTimersByTime(40);
    // 40 BPM = 1.5 s per beat: beats land at 0.05, 1.55 and 3.05.
    expect(ctx.oscillators).toHaveLength(3);
    expect(ctx.oscillators.map((o) => o.frequency.value)).toEqual([2000, 1500, 1500]);

    ctx.currentTime = 6.2;
    vi.advanceTimersByTime(40);
    // Two more beats: 4.55 (non-accent) and 6.05 (beat 4, accent) -> 5 total.
    expect(ctx.oscillators).toHaveLength(5);
    const frequencies = ctx.oscillators.map((o) => o.frequency.value);
    expect(frequencies.filter((f) => f === 2000)).toHaveLength(2);

    scheduler.stop();
  });

  it('resyncs while stopped so resuming does not burst missed beats', () => {
    stubAudioContext();
    const scheduler = new ClickScheduler();
    let playing = true;
    scheduler.start(() => 120, () => playing);
    const ctx = (scheduler as unknown as { ctx: FakeAudioContext }).ctx;

    vi.advanceTimersByTime(40);
    expect(ctx.oscillators).toHaveLength(1);

    // Pause for a minute of wall-clock time: no clicks and no backlog.
    playing = false;
    ctx.currentTime = 60;
    vi.advanceTimersByTime(40);
    expect(ctx.oscillators).toHaveLength(1);

    playing = true;
    vi.advanceTimersByTime(40);
    // Only the next beat (60.05), not the 120 beats missed while paused.
    expect(ctx.oscillators).toHaveLength(2);
    expect(ctx.oscillators[1].startedAt).toEqual([60.05]);

    scheduler.stop();
  });

  it('restarting stops the previous timer', () => {
    stubAudioContext();
    const scheduler = new ClickScheduler();
    scheduler.start(() => 120, () => true);
    const first = (scheduler as unknown as { ctx: FakeAudioContext }).ctx;
    scheduler.start(() => 120, () => true);
    expect(first.closed).toBe(true);
    expect(scheduler.running).toBe(true);
    scheduler.stop();
  });

  it('does nothing when no AudioContext exists', () => {
    vi.stubGlobal('AudioContext', undefined);
    vi.stubGlobal('webkitAudioContext', undefined);
    const scheduler = new ClickScheduler();
    scheduler.start(() => 120, () => true);
    expect(scheduler.running).toBe(false);
    expect(() => scheduler.stop()).not.toThrow();
  });

  it('swallows a throwing AudioContext constructor', () => {
    vi.stubGlobal(
      'AudioContext',
      class {
        constructor() {
          throw new Error('no audio device');
        }
      },
    );
    const scheduler = new ClickScheduler();
    scheduler.start(() => 120, () => true);
    expect(scheduler.running).toBe(false);
  });

  it('does not click when the timer fires without a context', () => {
    stubAudioContext();
    const scheduler = new ClickScheduler();
    scheduler.start(() => 120, () => true);
    const ctx = (scheduler as unknown as { ctx: FakeAudioContext | null }).ctx;
    // Drop the context underneath the running timer (defensive path).
    (scheduler as unknown as { ctx: FakeAudioContext | null }).ctx = null;
    vi.advanceTimersByTime(40);
    expect(ctx?.oscillators ?? []).toHaveLength(0);
    scheduler.stop();
  });
});
