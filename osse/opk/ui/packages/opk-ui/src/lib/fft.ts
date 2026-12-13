// Minimal radix-2 FFT for visualisers. No dependency, no allocation per frame
// beyond the output arrays.

/** Magnitude spectrum of the first `size` samples (size must be a power of 2). */
export function magnitudeSpectrum(input: ArrayLike<number>, size: number): Float32Array {
  const n = Math.max(2, 1 << Math.floor(Math.log2(size)));
  const re = new Float32Array(n);
  const im = new Float32Array(n);
  const count = Math.min(input.length, n);

  for (let i = 0; i < count; i++) {
    // Hann window: less leakage on short buffers.
    const window = 0.5 - 0.5 * Math.cos((2 * Math.PI * i) / Math.max(1, count - 1));
    re[i] = input[i] * window;
  }

  // Bit reversal.
  for (let i = 1, j = 0; i < n; i++) {
    let bit = n >> 1;
    for (; j & bit; bit >>= 1) j ^= bit;
    j ^= bit;
    if (i < j) {
      [re[i], re[j]] = [re[j], re[i]];
      [im[i], im[j]] = [im[j], im[i]];
    }
  }

  for (let len = 2; len <= n; len <<= 1) {
    const angle = (-2 * Math.PI) / len;
    const stepRe = Math.cos(angle);
    const stepIm = Math.sin(angle);
    for (let start = 0; start < n; start += len) {
      let curRe = 1;
      let curIm = 0;
      for (let k = 0; k < len / 2; k++) {
        const aRe = re[start + k];
        const aIm = im[start + k];
        const bRe = re[start + k + len / 2] * curRe - im[start + k + len / 2] * curIm;
        const bIm = re[start + k + len / 2] * curIm + im[start + k + len / 2] * curRe;
        re[start + k] = aRe + bRe;
        im[start + k] = aIm + bIm;
        re[start + k + len / 2] = aRe - bRe;
        im[start + k + len / 2] = aIm - bIm;
        const nextRe = curRe * stepRe - curIm * stepIm;
        curIm = curRe * stepIm + curIm * stepRe;
        curRe = nextRe;
      }
    }
  }

  const out = new Float32Array(n / 2);
  for (let i = 0; i < n / 2; i++) out[i] = Math.hypot(re[i], im[i]);
  return out;
}
