import { useRef } from 'react';
import { magnitudeSpectrum } from '../../lib/fft';
import { useScope } from '../../scope';

const WIDTH = 240;
const HEIGHT = 96;
const BARS = 48;
const FLOOR_DB = -80;

export function Spectrum({ detailed = false }: { detailed?: boolean }) {
  const { frames, data } = useScope();
  const smoothed = useRef<Float32Array>(new Float32Array(BARS));
  const peaks = useRef<Float32Array>(new Float32Array(BARS));

  const left = new Float32Array(frames);
  for (let i = 0; i < frames; i++) left[i] = data[i * 2] ?? 0;
  const bins = magnitudeSpectrum(left, 256);

  const barWidth = WIDTH / BARS;
  for (let bar = 0; bar < BARS; bar++) {
    // Log-spaced bands: low frequencies get as much room as high ones.
    const from = Math.floor(Math.pow(bins.length, bar / BARS));
    const to = Math.max(from + 1, Math.floor(Math.pow(bins.length, (bar + 1) / BARS)));
    let magnitude = 0;
    for (let i = from; i < to && i < bins.length; i++) magnitude = Math.max(magnitude, bins[i]);

    const db = 20 * Math.log10(Math.max(magnitude, 1e-6));
    const target = Math.max(0, Math.min(1, (db - FLOOR_DB) / -FLOOR_DB));
    smoothed.current[bar] = smoothed.current[bar] * 0.7 + target * 0.3;
    peaks.current[bar] = Math.max(peaks.current[bar] - 0.01, smoothed.current[bar]);
  }

  const rects = [];
  for (let bar = 0; bar < BARS; bar++) {
    const height = smoothed.current[bar] * (HEIGHT - 4);
    const peakY = HEIGHT - peaks.current[bar] * (HEIGHT - 4);
    rects.push(
      <rect
        key={`bar${bar}`}
        className="viz-bar"
        x={bar * barWidth + 1}
        y={HEIGHT - height}
        width={barWidth - 2}
        height={height}
      />,
      <line
        key={`peak${bar}`}
        className="viz-peak"
        x1={bar * barWidth + 1}
        y1={peakY}
        x2={bar * barWidth + barWidth - 1}
        y2={peakY}
      />,
    );
  }

  return (
    <svg
      className="viz"
      viewBox={`0 0 ${WIDTH} ${HEIGHT}`}
      preserveAspectRatio="none"
      role="img"
      aria-label="Spectrum"
    >
      {detailed &&
        [0.25, 0.5, 0.75].map((fraction) => (
          <line
            key={fraction}
            className="viz-axis"
            x1="0"
            y1={HEIGHT * fraction}
            x2={WIDTH}
            y2={HEIGHT * fraction}
          />
        ))}
      {detailed &&
        [0.25, 0.5, 0.75].map((fraction) => (
          <line
            key={`v${fraction}`}
            className="viz-axis"
            x1={WIDTH * fraction}
            y1="0"
            x2={WIDTH * fraction}
            y2={HEIGHT}
          />
        ))}
      {rects}
    </svg>
  );
}
