export function formatBytes(bytes: number): string {
  if (!Number.isFinite(bytes) || bytes < 0) return '—';
  const mb = bytes / (1024 * 1024);
  return mb >= 100 ? `${mb.toFixed(0)} MB` : `${mb.toFixed(1)} MB`;
}

export function formatFramesAsClock(frames: number, sampleRate: number): string {
  if (!Number.isFinite(frames) || sampleRate <= 0) return '0:00.000';
  const totalMs = (frames / sampleRate) * 1000;
  const minutes = Math.floor(totalMs / 60000);
  const seconds = Math.floor((totalMs % 60000) / 1000);
  const millis = Math.floor(totalMs % 1000);
  return `${minutes}:${String(seconds).padStart(2, '0')}.${String(millis).padStart(3, '0')}`;
}

export function formatBarBeat(beats: number): string {
  const safe = Number.isFinite(beats) ? Math.max(0, beats) : 0;
  const bar = Math.floor(safe / 4) + 1;
  const beat = Math.floor(safe % 4) + 1;
  const tick = Math.floor((safe % 1) * 96);
  return `${String(bar).padStart(3, '0')}.${beat}.${String(tick).padStart(2, '0')}`;
}

export function clamp(value: number, min: number, max: number): number {
  return value < min ? min : value > max ? max : value;
}
