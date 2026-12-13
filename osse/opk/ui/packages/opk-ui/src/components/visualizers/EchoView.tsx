import { usePluginState } from '../../pluginState';

interface EchoTap {
  ms: number;
  level: number;
}

interface EchoInfo {
  left?: EchoTap[];
  right?: EchoTap[];
}

const WIDTH = 240;
const ROW = 44;

function row(taps: EchoTap[], maxMs: number, top: number, label: string) {
  const items = taps.map((tap, index) => {
    const x = maxMs > 0 ? Math.min(1, Math.max(0, tap.ms / maxMs)) * WIDTH : 0;
    const level = Math.min(1, Math.max(0, tap.level));
    const y = top + ROW - 4 - level * (ROW - 10);
    return (
      <g key={`${label}-${index}`}>
        <line className="viz-axis" x1={x} y1={top + ROW} x2={x} y2={y} />
        <circle cx={x} cy={y} r={2.2} fill="currentColor" />
      </g>
    );
  });
  return (
    <g aria-label={`${label} echoes`}>
      <text x={2} y={top + 10} className="echo-label" fill="currentColor">
        {label}
      </text>
      {items}
    </g>
  );
}

/** Echo train (time and level per repeat) pushed by the plugin. */
export function EchoView() {
  const echo = usePluginState().echo as EchoInfo | undefined;
  const left = echo?.left ?? [];
  const right = echo?.right ?? [];
  const maxMs = Math.max(1, ...left.map((t) => t.ms), ...right.map((t) => t.ms));

  return (
    <div className="echo-view">
      {left.length === 0 && right.length === 0 ? (
        <div className="ir-view-name">No echoes</div>
      ) : null}
      <svg
        className="viz"
        viewBox={`0 0 ${WIDTH} ${ROW * 2}`}
        preserveAspectRatio="none"
        role="img"
        aria-label="Echo pattern preview"
      >
        {row(left, maxMs, 0, 'L')}
        {row(right, maxMs, ROW, 'R')}
      </svg>
    </div>
  );
}
