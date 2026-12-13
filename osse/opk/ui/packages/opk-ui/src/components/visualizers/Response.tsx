import { useResponse } from '../../response';

const WIDTH = 240;
const HEIGHT = 96;
const MIN_HZ = 20;
const MAX_HZ = 20000;
const MIN_DB = -60;
const MAX_DB = 24;
const LOG_SPAN = Math.log10(MAX_HZ / MIN_HZ);

function xFor(hz: number): number {
  const t = Math.log10(Math.max(MIN_HZ, hz) / MIN_HZ) / LOG_SPAN;
  return t * WIDTH;
}

function yFor(db: number): number {
  const t = (Math.max(MIN_DB, Math.min(MAX_DB, db)) - MIN_DB) / (MAX_DB - MIN_DB);
  return HEIGHT - t * HEIGHT;
}

export function Response() {
  const points = useResponse();

  const path = points
    .map(([hz, db], index) => `${index === 0 ? 'M' : 'L'}${xFor(hz).toFixed(1)},${yFor(db).toFixed(1)}`)
    .join(' ');
  const zeroY = yFor(0);

  return (
    <svg
      className="viz viz-response"
      viewBox={`0 0 ${WIDTH} ${HEIGHT}`}
      preserveAspectRatio="none"
      role="img"
      aria-label="Frequency response"
    >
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
      {[100, 1000, 10000].map((hz) => (
        <line key={hz} className="viz-axis" x1={xFor(hz)} y1="0" x2={xFor(hz)} y2={HEIGHT} />
      ))}
      <line className="viz-axis viz-zero" x1="0" y1={zeroY} x2={WIDTH} y2={zeroY} />
      <path className="viz-line" d={path || `M0,${zeroY} L${WIDTH},${zeroY}`} />
    </svg>
  );
}
