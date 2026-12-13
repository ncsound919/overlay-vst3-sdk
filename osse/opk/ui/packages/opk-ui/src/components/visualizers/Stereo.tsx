import { useScope } from '../../scope';

const MAX_POINTS = 128;

export function Stereo() {
  const { frames, data } = useScope();

  let sumLR = 0;
  let sumLL = 0;
  let sumRR = 0;

  const parts: string[] = [];
  const count = Math.min(frames, MAX_POINTS);
  for (let i = 0; i < count; i++) {
    const left = data[i * 2] ?? 0;
    const right = data[i * 2 + 1] ?? 0;
    sumLR += left * right;
    sumLL += left * left;
    sumRR += right * right;

    // Goniometer: x = side (L-R), y = mid (L+R).
    const x = 50 + (left - right) * 45;
    const y = 50 - (left + right) * 45;
    parts.push(`${i === 0 ? 'M' : 'L'}${x.toFixed(1)},${y.toFixed(1)}`);
  }

  const denominator = Math.sqrt(sumLL * sumRR);
  const correlation = denominator > 1e-9 ? sumLR / denominator : 0;

  return (
    <div className="stereo">
      <svg className="viz viz-stereo" viewBox="0 0 100 100" role="img" aria-label="Stereo field">
        <circle className="viz-axis" cx="50" cy="50" r="45" fill="none" />
        <line className="viz-axis" x1="50" y1="0" x2="50" y2="100" />
        <line className="viz-axis" x1="0" y1="50" x2="100" y2="50" />
        <path className="viz-line" d={parts.join(' ') || 'M50,50'} />
      </svg>
      <span className="stereo-corr" aria-label="Stereo correlation">
        <span className="stereo-corr-bar">
          <span
            className="stereo-corr-dot"
            style={{ left: `${((correlation + 1) / 2) * 100}%` }}
          />
        </span>
        corr {correlation.toFixed(2)}
      </span>
    </div>
  );
}
