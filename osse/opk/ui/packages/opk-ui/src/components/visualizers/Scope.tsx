import { useScope } from '../../scope';

const WIDTH = 240;
const HEIGHT = 96;

function removeDc(samples: Float32Array): Float32Array {
  if (samples.length === 0) return samples;
  let mean = 0;
  for (const sample of samples) mean += sample;
  mean /= samples.length;
  const out = new Float32Array(samples.length);
  for (let i = 0; i < samples.length; i++) out[i] = samples[i] - mean;
  return out;
}

/** First upward zero crossing in the first half: a stable-looking waveform. */
function triggerIndex(samples: Float32Array): number {
  for (let i = 1; i < samples.length / 2; i++) {
    if (samples[i - 1] <= 0 && samples[i] > 0) return i;
  }
  return 0;
}

function pathFor(samples: Float32Array, start: number): string {
  const count = samples.length - start;
  if (count <= 0) return '';
  const parts: string[] = [];
  for (let i = 0; i < count; i++) {
    const x = (i / Math.max(1, count - 1)) * WIDTH;
    const y = HEIGHT / 2 - samples[start + i] * (HEIGHT / 2 - 3);
    parts.push(`${i === 0 ? 'M' : 'L'}${x.toFixed(1)},${y.toFixed(1)}`);
  }
  return parts.join(' ');
}

export function Scope({ detailed = false }: { detailed?: boolean }) {
  const { frames, data } = useScope();

  const left = new Float32Array(frames);
  const right = new Float32Array(frames);
  for (let i = 0; i < frames; i++) {
    left[i] = data[i * 2] ?? 0;
    right[i] = data[i * 2 + 1] ?? 0;
  }

  const cleanedLeft = removeDc(left);
  const start = triggerIndex(cleanedLeft);

  return (
    <svg
      className="viz"
      viewBox={`0 0 ${WIDTH} ${HEIGHT}`}
      preserveAspectRatio="none"
      role="img"
      aria-label="Waveform"
    >
      <line className="viz-axis viz-zero" x1="0" y1={HEIGHT / 2} x2={WIDTH} y2={HEIGHT / 2} />
      {[0.25, 0.5, 0.75].map((fraction) => (
        <line
          key={fraction}
          className="viz-axis"
          x1="0"
          y1={HEIGHT * fraction}
          x2={WIDTH}
          y2={HEIGHT * fraction}
        />
      ))}
      {[0.25, 0.5, 0.75].map((fraction) => (
        <line
          key={`v${fraction}`}
          className="viz-axis"
          x1={WIDTH * fraction}
          y1="0"
          x2={WIDTH * fraction}
          y2={HEIGHT}
        />
      ))}
      <path className="viz-line viz-line-ghost" d={pathFor(removeDc(right), start)} />
      <path className="viz-line" d={pathFor(cleanedLeft, start)} />
    </svg>
  );
}
