import { useRef, type PointerEvent as ReactPointerEvent } from 'react';
import { send, type ParamInfo } from '../bridge';

const clamp01 = (value: number) => Math.max(0, Math.min(1, value));

export function XY({ x, y }: { x: ParamInfo; y: ParamInfo }) {
  const pad = useRef<HTMLDivElement>(null);
  const dragging = useRef(false);

  const apply = (event: ReactPointerEvent<HTMLDivElement>) => {
    const element = pad.current;
    if (!element) return;
    const rect = element.getBoundingClientRect();
    const nx = clamp01((event.clientX - rect.left) / rect.width);
    const ny = clamp01(1 - (event.clientY - rect.top) / rect.height);
    send({ type: 'param.set', id: x.id, value: nx });
    send({ type: 'param.set', id: y.id, value: ny });
  };

  const begin = (event: ReactPointerEvent<HTMLDivElement>) => {
    event.currentTarget.setPointerCapture(event.pointerId);
    dragging.current = true;
    send({ type: 'param.begin', id: x.id });
    send({ type: 'param.begin', id: y.id });
    apply(event);
  };

  const move = (event: ReactPointerEvent<HTMLDivElement>) => {
    if (dragging.current) apply(event);
  };

  const end = () => {
    if (!dragging.current) return;
    dragging.current = false;
    send({ type: 'param.end', id: x.id });
    send({ type: 'param.end', id: y.id });
  };

  return (
    <div className="xy">
      <span className="xy-name">
        {x.name} / {y.name}
      </span>
      <div
        ref={pad}
        className="xy-pad"
        role="application"
        aria-label={`${x.name} and ${y.name}`}
        onPointerDown={begin}
        onPointerMove={move}
        onPointerUp={end}
        onPointerCancel={end}
      >
        <span className="xy-crosshair" />
        <span
          className="xy-dot"
          style={{ left: `${x.normalized * 100}%`, top: `${(1 - y.normalized) * 100}%` }}
        />
      </div>
      <span className="xy-value">
        {x.value.toFixed(2)} / {y.value.toFixed(2)}
      </span>
    </div>
  );
}
