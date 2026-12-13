// Curve editor for the Modulator shapers. Draws the plugin's CV1 curve and
// edits it by direct manipulation; every edit is sent back through the bridge
// as a `setCurve` action with the serialized curve as payload.
import {
  useCallback,
  useEffect,
  useRef,
  useState,
  type MouseEvent as ReactMouseEvent,
  type PointerEvent as ReactPointerEvent,
} from 'react';
import { send } from '../bridge';
import { usePluginState } from '../pluginState';

const WIDTH = 240;
const HEIGHT = 96;
const PAD = 4;
const TITLES = ['Volume', 'Filter', 'Pan', 'Width', 'Crush', 'Drive'];
const WEIGHT_NAMES = ['hard', 'medium', 'soft'];

interface CurvePoint {
  x: number;
  y: number;
  w: number;
}

const clamp01 = (value: number) => (value < 0 ? 0 : value > 1 ? 1 : value);

function parseCurve(text: string): CurvePoint[] {
  const fallback: CurvePoint[] = [
    { x: 0, y: 0.5, w: 0 },
    { x: 1, y: 0.5, w: 0 },
  ];
  const parts = (text ?? '').split('|');
  if (parts.length < 2 || parts[0] !== 'CV1') return fallback;
  const count = Number.parseInt(parts[1], 10);
  if (!Number.isFinite(count) || count < 2 || parts.length < 2 + count) return fallback;

  const points: CurvePoint[] = [];
  for (let i = 0; i < count; i++) {
    const [x, y, w] = parts[2 + i].split(',');
    const px = Number.parseFloat(x);
    const py = Number.parseFloat(y);
    const pw = Number.parseInt(w, 10);
    if (!Number.isFinite(px) || !Number.isFinite(py)) return fallback;
    points.push({
      x: clamp01(px),
      y: clamp01(py),
      w: Number.isFinite(pw) ? Math.max(0, Math.min(2, pw)) : 0,
    });
  }
  return points.sort((a, b) => a.x - b.x);
}

const fmt = (value: number) =>
  value
    .toFixed(6)
    .replace(/0+$/, '')
    .replace(/\.$/, '') || '0';

function serializeCurve(points: CurvePoint[]): string {
  const sorted = [...points].sort((a, b) => a.x - b.x);
  return `CV1|${sorted.length}|${sorted.map((p) => `${fmt(p.x)},${fmt(p.y)},${p.w}`).join('|')}`;
}

function interp(y0: number, y1: number, t: number, weight: number): number {
  if (weight === 1) t = t * t * (3 - 2 * t);
  else if (weight === 2) t = 0.5 * (1 - Math.cos(Math.PI * t));
  return y0 + t * (y1 - y0);
}

/** Same segment rules as dsp::Curve::evaluate. */
function evaluate(points: CurvePoint[], phase: number): number {
  const n = points.length;
  if (n < 2) return 0.5;

  const wrapped = phase - Math.floor(phase);
  if (wrapped < points[0].x || wrapped >= points[n - 1].x) {
    const xa = points[n - 1].x;
    const xb = points[0].x + 1;
    const ph = wrapped < xa ? wrapped + 1 : wrapped;
    const t = xb > xa ? (ph - xa) / (xb - xa) : 0;
    return interp(points[n - 1].y, points[0].y, t, points[n - 1].w);
  }

  let i = 0;
  while (i + 1 < n && points[i + 1].x <= wrapped) i++;
  const xa = points[i].x;
  const xb = points[i + 1].x;
  const t = xb > xa ? (wrapped - xa) / (xb - xa) : 0;
  return interp(points[i].y, points[i + 1].y, t, points[i].w);
}

export function CurveEditor({ shaper }: { shaper: number }) {
  const state = usePluginState();
  const curves = (state.curves as string[] | undefined) ?? [];
  const text = curves[shaper] ?? 'CV1|2|0,0.5,0|1,0.5,0';

  const [points, setPoints] = useState<CurvePoint[]>(() => parseCurve(text));
  const dragRef = useRef<number | null>(null);
  const editingRef = useRef(false);
  const svgRef = useRef<SVGSVGElement>(null);

  // Adopt native state unless the user is mid-gesture.
  useEffect(() => {
    if (!editingRef.current) setPoints(parseCurve(text));
  }, [text]);

  const commit = useCallback(
    (next: CurvePoint[]) => {
      send({ type: 'action', id: 'setCurve', payload: `${shaper}|${serializeCurve(next)}` });
    },
    [shaper],
  );

  const toLocal = (event: ReactPointerEvent | ReactMouseEvent) => {
    const rect = svgRef.current?.getBoundingClientRect();
    if (!rect) return { x: 0, y: 0 };
    return {
      x: ((event.clientX - rect.left) / rect.width) * WIDTH,
      y: ((event.clientY - rect.top) / rect.height) * HEIGHT,
    };
  };

  const onPointDown = (index: number) => (event: ReactPointerEvent) => {
    event.preventDefault();
    event.stopPropagation();
    dragRef.current = index;
    editingRef.current = true;
    svgRef.current?.setPointerCapture(event.pointerId);
  };

  const onMove = (event: ReactPointerEvent) => {
    const index = dragRef.current;
    if (index === null) return;
    const { x, y } = toLocal(event);
    setPoints((previous) =>
      previous.map((point, i) =>
        i === index ? { ...point, x: clamp01(x / WIDTH), y: clamp01(1 - y / HEIGHT) } : point,
      ),
    );
  };

  const onRelease = (event: ReactPointerEvent) => {
    if (dragRef.current === null) return;
    dragRef.current = null;
    editingRef.current = false;
    if (svgRef.current?.hasPointerCapture(event.pointerId)) {
      svgRef.current.releasePointerCapture(event.pointerId);
    }
    const sorted = [...points].sort((a, b) => a.x - b.x);
    setPoints(sorted);
    commit(sorted);
  };

  const onAdd = (event: ReactMouseEvent) => {
    const { x, y } = toLocal(event);
    const next = [...points, { x: clamp01(x / WIDTH), y: clamp01(1 - y / HEIGHT), w: 1 }].sort(
      (a, b) => a.x - b.x,
    );
    setPoints(next);
    commit(next);
  };

  const onRemove = (index: number) => (event: ReactMouseEvent) => {
    event.preventDefault();
    if (points.length <= 2) return;
    const next = points.filter((_, i) => i !== index);
    setPoints(next);
    commit(next);
  };

  const onCycleWeight = (index: number) => (event: ReactMouseEvent) => {
    if (!event.shiftKey) return;
    const next = points.map((point, i) =>
      i === index ? { ...point, w: (point.w + 1) % 3 } : point,
    );
    setPoints(next);
    commit(next);
  };

  const toY = (value: number) => PAD + (1 - value) * (HEIGHT - PAD * 2);

  const line = Array.from({ length: 129 }, (_, i) => {
    const phase = i / 128;
    const x = phase * WIDTH;
    const y = toY(evaluate(points, phase));
    return `${i === 0 ? 'M' : 'L'}${x.toFixed(1)},${y.toFixed(1)}`;
  }).join(' ');
  const area = `${line} L${WIDTH},${HEIGHT} L0,${HEIGHT} Z`;

  return (
    <div className="curve-editor">
      <div className="curve-editor-head">
        <span className="curve-editor-title">{TITLES[shaper] ?? `Shaper ${shaper}`}</span>
        <span className="curve-editor-hint">
          drag · dbl-click add · right-click remove · shift-click shape
        </span>
      </div>
      <svg
        ref={svgRef}
        className="viz"
        viewBox={`0 0 ${WIDTH} ${HEIGHT}`}
        preserveAspectRatio="none"
        role="img"
        aria-label={`${TITLES[shaper] ?? 'Shaper'} curve`}
        onPointerMove={onMove}
        onPointerUp={onRelease}
        onPointerCancel={onRelease}
        onDoubleClick={onAdd}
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
        <path className="ir-area" d={area} />
        <path className="viz-line" d={line} />
        {points.map((point, index) => (
          <circle
            key={index}
            className="curve-point"
            cx={point.x * WIDTH}
            cy={toY(point.y)}
            r={4}
            onPointerDown={onPointDown(index)}
            onContextMenu={onRemove(index)}
            onClick={onCycleWeight(index)}
          >
            <title>{`${point.x.toFixed(2)} · ${point.y.toFixed(2)} · ${WEIGHT_NAMES[point.w]}`}</title>
          </circle>
        ))}
      </svg>
    </div>
  );
}
