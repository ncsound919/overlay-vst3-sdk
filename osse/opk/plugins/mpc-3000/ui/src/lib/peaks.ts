/**
 * Waveform peak transport.
 *
 * C++ owns the peak pyramid (min / max / rms per bucket, Int16). The UI fetches
 * one level at a time as a binary file from the resource provider. Levels are
 * powers of two in bucket count, so the renderer can pick whichever level keeps
 * bucket-per-pixel close to 1.
 *
 * Binary layout — little endian:
 *   0   'M','P','K','P'
 *   4   u16 version
 *   6   u16 level
 *   8   u32 bucketCount
 *   12  u8  channels
 *   13  u8  flags (reserved, 0)
 *   14  u16 reserved
 *   16  Int16[bucketCount * channels * 3]  (min, max, rms interleaved)
 */

export interface PeakLevel {
  level: number;
  bucketCount: number;
  channels: number;
  min: Int16Array;
  max: Int16Array;
  rms: Int16Array;
}

const MAGIC = 0x504b504d; // 'MPKP' read as little-endian u32
const HEADER_BYTES = 16;
const VERSION = 1;

export function parsePeaks(buffer: ArrayBuffer): PeakLevel {
  if (buffer.byteLength < HEADER_BYTES) {
    throw new Error('Peak payload shorter than header');
  }

  const view = new DataView(buffer);
  if (view.getUint32(0, true) !== MAGIC) {
    throw new Error('Peak payload has bad magic');
  }

  const version = view.getUint16(4, true);
  if (version !== VERSION) {
    throw new Error(`Unsupported peak version ${version}`);
  }

  const level = view.getUint16(6, true);
  const bucketCount = view.getUint32(8, true);
  const channels = view.getUint8(12);
  const values = bucketCount * channels;

  if (values === 0 || channels === 0) {
    return { level, bucketCount, channels, min: new Int16Array(0), max: new Int16Array(0), rms: new Int16Array(0) };
  }

  const expected = HEADER_BYTES + values * 3 * 2;
  if (buffer.byteLength < expected) {
    throw new Error(`Peak payload truncated (${buffer.byteLength} < ${expected})`);
  }

  const raw = new Int16Array(buffer, HEADER_BYTES, values * 3);
  const min = new Int16Array(values);
  const max = new Int16Array(values);
  const rms = new Int16Array(values);

  for (let i = 0; i < values; i++) {
    min[i] = raw[i * 3];
    max[i] = raw[i * 3 + 1];
    rms[i] = raw[i * 3 + 2];
  }

  return { level, bucketCount, channels, min, max, rms };
}

/**
 * OPK WebView2 host: the page is served from memory with an opaque origin, so
 * `/peaks/...` fetches cannot reach a native resource provider. Ask the plugin
 * for the MPKP payload over the JSON protocol instead.
 */
interface NativePeakWebView {
  postMessage(message: string): void;
  addEventListener(type: 'message', handler: (event: { data: unknown }) => void): void;
}

interface PendingPeak {
  resolve: (level: PeakLevel) => void;
  reject: (error: Error) => void;
}

const nativePeakWebView =
  typeof window !== 'undefined'
    ? (window as unknown as { chrome?: { webview?: NativePeakWebView } }).chrome?.webview
    : undefined;

if (nativePeakWebView) {
  const pending = new Map<string, PendingPeak>();
  let seq = 0;
  const decodeBase64 = (text: string): ArrayBuffer => {
    const binary = atob(text);
    const bytes = new Uint8Array(binary.length);
    for (let i = 0; i < binary.length; i++) bytes[i] = binary.charCodeAt(i);
    return bytes.buffer;
  };
  nativePeakWebView.addEventListener('message', (event) => {
    let message: unknown = event.data;
    if (typeof message === 'string') {
      try {
        message = JSON.parse(message);
      } catch {
        return;
      }
    }
    if (!message || typeof message !== 'object') return;
    const data = message as { type?: string; sampleId?: string; level?: number; data?: string };
    if (data.type !== 'PEAKS_DATA' || typeof data.sampleId !== 'string') return;
    const key = `${data.sampleId}:${data.level ?? 0}`;
    const entry = pending.get(key);
    if (!entry) return;
    pending.delete(key);
    if (typeof data.data !== 'string' || data.data.length === 0) {
      entry.reject(new Error('Peaks unavailable'));
      return;
    }
    try {
      entry.resolve(parsePeaks(decodeBase64(data.data)));
    } catch (error) {
      entry.reject(error instanceof Error ? error : new Error('Invalid peak payload'));
    }
  });
  window.__MPC_PEAK_SOURCE__ = (sampleId, level, bucketHint) =>
    new Promise<PeakLevel>((resolve, reject) => {
      const key = `${sampleId}:${level}`;
      pending.set(key, { resolve, reject });
      nativePeakWebView.postMessage(
        JSON.stringify({
          type: 'PEAKS_REQUEST',
          protocolVersion: '1.1.0',
          seq: ++seq,
          sampleId,
          level,
          buckets: bucketHint,
        }),
      );
      window.setTimeout(() => {
        if (pending.delete(key)) reject(new Error('Peaks request timed out'));
      }, 5000);
    });
}

/** Cached so a zoom pan doesn't re-download the same level. */
const cache = new Map<string, PeakLevel>();

export async function fetchPeaks(
  sampleId: string,
  level: number,
  bucketHint = 8192,
): Promise<PeakLevel> {
  const mock = window.__MPC_PEAK_SOURCE__;
  if (mock) {
    const synthesised = await mock(sampleId, level, bucketHint);
    return synthesised;
  }

  const key = `${sampleId}:${level}`;
  const hit = cache.get(key);
  if (hit) return hit;

  const response = await fetch(`/peaks/${encodeURIComponent(sampleId)}/${level}.bin`);
  if (!response.ok) {
    throw new Error(`Peak fetch failed: ${response.status}`);
  }

  const parsed = parsePeaks(await response.arrayBuffer());
  cache.set(key, parsed);
  return parsed;
}

export function clearPeakCache(): void {
  cache.clear();
}

/**
 * Synthetic pyramid used only when running in a browser without the plugin.
 * Deterministic: same sample id and level always produce the same shape.
 */
export function synthesisePeaks(
  frames: number,
  transientFrames: number[],
  bucketCount: number,
  channels = 2,
): PeakLevel {
  const values = bucketCount * channels;
  const min = new Int16Array(values);
  const max = new Int16Array(values);
  const rms = new Int16Array(values);
  const framesPerBucket = frames / bucketCount;

  // Small deterministic PRNG so the mock looks like audio, not neon noise.
  let seed = 0x9e3779b9;
  const rand = (): number => {
    seed ^= seed << 13;
    seed ^= seed >>> 17;
    seed ^= seed << 5;
    return ((seed >>> 0) / 0xffffffff) * 2 - 1;
  };

  for (let ch = 0; ch < channels; ch++) {
    for (let b = 0; b < bucketCount; b++) {
      const frame = b * framesPerBucket;

      // Envelope: sum of decaying hits since the most recent transient.
      let envelope = 0.02;
      for (const t of transientFrames) {
        if (t <= frame) {
          const age = (frame - t) / 44100; // seconds
          envelope += Math.exp(-age * 9) * 0.85;
        }
      }
      envelope = Math.min(1, envelope);

      const noise = rand() * 0.18;
      const body = envelope * (0.72 + 0.28 * Math.sin(frame * 0.0007 + ch));
      const peak = Math.max(0, Math.min(1, body + noise));
      const soft = Math.max(0, peak * 0.45);

      const index = b * channels + ch;
      max[index] = Math.round(peak * 32767);
      min[index] = Math.round(-peak * 32767);
      rms[index] = Math.round(soft * 32767);
    }
  }

  return { level: 0, bucketCount, channels, min, max, rms };
}
