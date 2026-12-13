import { usePluginState } from '../../pluginState';

const WIDTH = 240;
const HEIGHT = 96;

/** Impulse-response amplitude envelope pushed by the plugin. */
export function IrView() {
  const ir = usePluginState().ir;
  const envelope = ir?.envelope ?? [];

  const points = envelope.map((value, index) => {
    const x = envelope.length > 1 ? (index / (envelope.length - 1)) * WIDTH : 0;
    const v = Math.min(1, Math.max(0, value));
    const y = 4 + (1 - v) * (HEIGHT - 8);
    return `${index === 0 ? 'M' : 'L'}${x.toFixed(1)},${y.toFixed(1)}`;
  });
  const line = points.join(' ');
  const area =
    points.length > 0
      ? `${line} L${WIDTH},${HEIGHT} L0,${HEIGHT} Z`
      : '';

  return (
    <div className="ir-view">
      <div className="ir-view-name">{ir?.name ?? 'No IR loaded'}</div>
      <svg
        className="viz"
        viewBox={`0 0 ${WIDTH} ${HEIGHT}`}
        preserveAspectRatio="none"
        role="img"
        aria-label="Impulse response envelope"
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
        {area ? <path className="ir-area" d={area} /> : null}
        {line ? <path className="viz-line" d={line} /> : null}
      </svg>
    </div>
  );
}
