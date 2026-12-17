// @vitest-environment jsdom
import { afterEach, describe, expect, it, vi } from 'vitest';
import { clearPeakCache, fetchPeaks, parsePeaks, synthesisePeaks } from './peaks';

const MAGIC = 0x504b504d;
const HEADER_BYTES = 16;

function encodePeaks(level: number, bucketCount: number, channels: number): ArrayBuffer {
  const values = bucketCount * channels;
  const buffer = new ArrayBuffer(HEADER_BYTES + values * 3 * 2);
  const view = new DataView(buffer);
  view.setUint32(0, MAGIC, true);
  view.setUint16(4, 1, true); // version
  view.setUint16(6, level, true);
  view.setUint32(8, bucketCount, true);
  view.setUint8(12, channels);
  const raw = new Int16Array(buffer, HEADER_BYTES, values * 3);
  for (let i = 0; i < values; i++) {
    raw[i * 3] = -1000 - i;
    raw[i * 3 + 1] = 1000 + i;
    raw[i * 3 + 2] = 500 + i;
  }
  return buffer;
}

describe('parsePeaks', () => {
  it('parses header fields and de-interleaves min/max/rms', () => {
    const level = parsePeaks(encodePeaks(3, 4, 2));
    expect(level.level).toBe(3);
    expect(level.bucketCount).toBe(4);
    expect(level.channels).toBe(2);
    expect(Array.from(level.min)).toEqual([-1000, -1001, -1002, -1003, -1004, -1005, -1006, -1007]);
    expect(Array.from(level.max)).toEqual([1000, 1001, 1002, 1003, 1004, 1005, 1006, 1007]);
    expect(Array.from(level.rms)).toEqual([500, 501, 502, 503, 504, 505, 506, 507]);
  });

  it('rejects short payloads', () => {
    expect(() => parsePeaks(new ArrayBuffer(4))).toThrow(/shorter than header/);
  });

  it('rejects a bad magic', () => {
    const buffer = encodePeaks(0, 1, 1);
    new DataView(buffer).setUint32(0, 0, true);
    expect(() => parsePeaks(buffer)).toThrow(/bad magic/);
  });

  it('rejects unknown versions', () => {
    const buffer = encodePeaks(0, 1, 1);
    new DataView(buffer).setUint16(4, 99, true);
    expect(() => parsePeaks(buffer)).toThrow(/Unsupported peak version/);
  });

  it('rejects truncated bucket data', () => {
    const buffer = encodePeaks(0, 8, 2).slice(0, HEADER_BYTES + 4);
    expect(() => parsePeaks(buffer)).toThrow(/truncated/);
  });

  it('allows an empty level', () => {
    const level = parsePeaks(encodePeaks(0, 0, 2));
    expect(level.bucketCount).toBe(0);
    expect(level.min.length).toBe(0);
  });
});

describe('synthesisePeaks', () => {
  it('is deterministic for the same inputs', () => {
    const a = synthesisePeaks(44100, [0, 22050], 64);
    const b = synthesisePeaks(44100, [0, 22050], 64);
    expect(Array.from(a.max)).toEqual(Array.from(b.max));
    expect(Array.from(a.min)).toEqual(Array.from(b.min));
  });

  it('keeps transients louder than the tail and stays in range', () => {
    const level = synthesisePeaks(44100, [0], 32);
    for (let ch = 0; ch < level.channels; ch++) {
      const first = level.max[ch];
      const last = level.max[(level.bucketCount - 1) * level.channels + ch];
      expect(first).toBeGreaterThan(last);
      for (let b = 0; b < level.bucketCount; b++) {
        const i = b * level.channels + ch;
        expect(level.max[i]).toBeGreaterThanOrEqual(0);
        expect(level.min[i]).toBeLessThanOrEqual(0);
        expect(level.rms[i]).toBeLessThanOrEqual(level.max[i]);
      }
    }
  });

  it('varies with channel and bucket count', () => {
    const mono = synthesisePeaks(1000, [], 8, 1);
    const stereo = synthesisePeaks(1000, [], 8, 2);
    expect(mono.channels).toBe(1);
    expect(stereo.channels).toBe(2);
    expect(stereo.max.length).toBe(16);
  });

  it('returns an empty pyramid for zero buckets', () => {
    const level = synthesisePeaks(44100, [0], 0);
    expect(level.bucketCount).toBe(0);
    expect(level.min).toHaveLength(0);
    expect(level.max).toHaveLength(0);
    expect(level.rms).toHaveLength(0);
  });
});

describe('fetchPeaks', () => {
  afterEach(() => {
    delete window.__MPC_PEAK_SOURCE__;
    clearPeakCache();
    vi.unstubAllGlobals();
  });

  function peakResponse(buffer: ArrayBuffer) {
    return { ok: true, status: 200, arrayBuffer: async () => buffer } as Response;
  }

  it('uses the synchronous mock provider when present', async () => {
    const mock = vi.fn(() => synthesisePeaks(1000, [0], 4, 1));
    window.__MPC_PEAK_SOURCE__ = mock;
    const level = await fetchPeaks('break', 2, 512);
    expect(mock).toHaveBeenCalledWith('break', 2, 512);
    expect(level.bucketCount).toBe(4);
    expect(level.channels).toBe(1);
  });

  it('awaits an async mock provider', async () => {
    window.__MPC_PEAK_SOURCE__ = async () => synthesisePeaks(1000, [], 2, 2);
    const level = await fetchPeaks('break', 0);
    expect(level.channels).toBe(2);
    expect(level.max).toHaveLength(4);
  });

  it('passes the bucket hint, including its 8192 default, to the provider', async () => {
    const mock = vi.fn(() => synthesisePeaks(1000, [], 2, 1));
    window.__MPC_PEAK_SOURCE__ = mock;
    await fetchPeaks('break', 1);
    expect(mock).toHaveBeenLastCalledWith('break', 1, 8192);
    await fetchPeaks('break', 1, 128);
    expect(mock).toHaveBeenLastCalledWith('break', 1, 128);
  });

  it('fetches, parses and then serves the level from the cache', async () => {
    const fetchMock = vi.fn(async () => peakResponse(encodePeaks(1, 3, 2)));
    vi.stubGlobal('fetch', fetchMock);

    const first = await fetchPeaks('kick', 1);
    expect(fetchMock).toHaveBeenCalledTimes(1);
    expect(fetchMock).toHaveBeenCalledWith('/peaks/kick/1.bin');
    expect(first.level).toBe(1);
    expect(first.bucketCount).toBe(3);
    expect(Array.from(first.max)).toEqual([1000, 1001, 1002, 1003, 1004, 1005]);

    const second = await fetchPeaks('kick', 1);
    expect(second).toBe(first);
    expect(fetchMock).toHaveBeenCalledTimes(1);

    // A different level is a different cache key.
    await fetchPeaks('kick', 2);
    expect(fetchMock).toHaveBeenCalledTimes(2);
  });

  it('url-encodes the sample id', async () => {
    const fetchMock = vi.fn(async () => peakResponse(encodePeaks(0, 1, 1)));
    vi.stubGlobal('fetch', fetchMock);
    await fetchPeaks('kick & snare/x', 0);
    expect(fetchMock).toHaveBeenCalledWith('/peaks/kick%20%26%20snare%2Fx/0.bin');
  });

  it('throws when the resource provider rejects the level', async () => {
    vi.stubGlobal('fetch', vi.fn(async () => ({ ok: false, status: 404 })));
    await expect(fetchPeaks('missing', 0)).rejects.toThrow('Peak fetch failed: 404');
  });

  it('propagates malformed payload errors', async () => {
    vi.stubGlobal('fetch', vi.fn(async () => peakResponse(new ArrayBuffer(4))));
    await expect(fetchPeaks('short', 0)).rejects.toThrow(/shorter than header/);
  });

  it('re-fetches after the cache is cleared', async () => {
    const fetchMock = vi.fn(async () => peakResponse(encodePeaks(0, 2, 1)));
    vi.stubGlobal('fetch', fetchMock);
    await fetchPeaks('snare', 0);
    clearPeakCache();
    await fetchPeaks('snare', 0);
    expect(fetchMock).toHaveBeenCalledTimes(2);
  });

  it('keeps the mock provider ahead of a stale cache entry', async () => {
    vi.stubGlobal('fetch', vi.fn(async () => peakResponse(encodePeaks(0, 2, 1))));
    await fetchPeaks('both', 0);
    window.__MPC_PEAK_SOURCE__ = () => synthesisePeaks(1000, [], 8, 1);
    const level = await fetchPeaks('both', 0);
    expect(level.bucketCount).toBe(8);
  });
});

describe('cache', () => {
  it('clears without throwing', () => {
    expect(() => clearPeakCache()).not.toThrow();
  });
});
