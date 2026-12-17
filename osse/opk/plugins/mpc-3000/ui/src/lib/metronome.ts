/**
 * Metronome helpers. Tap tempo lives in the engine (TRANSPORT tapTempo);
 * the click scheduler (WebAudio) is a tiny self-contained class with no
 * engine dependency — the engine has no metronome, so the header click is
 * UI-local by design.
 */

const MET_KEY = 'mpc-metronome-on';

/** Persisted metronome on/off (UI-local). */
export function isMetronomeOn(): boolean {
  try {
    return localStorage.getItem(MET_KEY) === '1';
  } catch {
    return false;
  }
}

export function setMetronomeOn(on: boolean): void {
  try {
    localStorage.setItem(MET_KEY, on ? '1' : '0');
  } catch {
    /* ignore */
  }
}

/**
 * Minimal click scheduler: schedules an oscillator blip per beat while
 * running. Caller drives it from transport state (playing + tempo).
 */
export class ClickScheduler {
  private ctx: AudioContext | null = null;
  private timer: ReturnType<typeof setInterval> | null = null;
  private nextBeatAt = 0;
  private beatCount = 0;

  get running(): boolean {
    return this.timer !== null;
  }

  start(getTempo: () => number, getPlaying: () => boolean): void {
    this.stop();
    try {
      const AC = window.AudioContext ?? (window as unknown as { webkitAudioContext?: typeof AudioContext }).webkitAudioContext;
      if (!AC) return;
      this.ctx = new AC();
    } catch {
      return;
    }
    this.nextBeatAt = this.ctx.currentTime + 0.05;
    this.beatCount = 0;
    this.timer = setInterval(() => {
      if (!this.ctx) return;
      if (!getPlaying()) {
        // Resync while stopped: otherwise resuming after a long pause would
        // schedule every missed beat at once and machine-gun the click.
        this.nextBeatAt = this.ctx.currentTime + 0.05;
        return;
      }
      const tempo = Math.min(240, Math.max(40, getTempo()));
      const spb = 60 / tempo;
      while (this.nextBeatAt < this.ctx.currentTime + 0.15) {
        this.click(this.nextBeatAt, this.beatCount % 4 === 0);
        this.nextBeatAt += spb;
        this.beatCount++;
      }
    }, 40);
  }

  stop(): void {
    if (this.timer !== null) clearInterval(this.timer);
    this.timer = null;
    if (this.ctx) {
      void this.ctx.close().catch(() => {});
      this.ctx = null;
    }
  }

  private click(when: number, accent: boolean): void {
    if (!this.ctx) return;
    const osc = this.ctx.createOscillator();
    const gain = this.ctx.createGain();
    osc.frequency.value = accent ? 2000 : 1500;
    gain.gain.setValueAtTime(0.0001, when);
    gain.gain.exponentialRampToValueAtTime(0.25, when + 0.002);
    gain.gain.exponentialRampToValueAtTime(0.0001, when + 0.05);
    osc.connect(gain).connect(this.ctx.destination);
    osc.start(when);
    osc.stop(when + 0.06);
  }
}
