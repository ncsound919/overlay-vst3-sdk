import {
  useEffect,
  useId,
  useRef,
  useState,
  type KeyboardEvent,
  type PointerEvent as ReactPointerEvent,
} from 'react';
import { send, type ParamInfo } from '../bridge';
import { formatValue } from '../lib/format';
import type { WidgetSize } from '../surface';
import { EditableValue } from './EditableValue';

const MIN_ANGLE = -135;
const MAX_ANGLE = 135;
const SWEEP = MAX_ANGLE - MIN_ANGLE;
const CX = 50;
const CY = 50;
const RADIUS = 38;
const DRAG_PX = 180;
const TICKS = 21;

const clamp01 = (value: number) => Math.max(0, Math.min(1, value));

function polar(angleDeg: number, radius: number): [number, number] {
  const rad = (angleDeg * Math.PI) / 180;
  return [CX + radius * Math.sin(rad), CY - radius * Math.cos(rad)];
}

function arcPath(fromDeg: number, toDeg: number, radius: number): string {
  const [x0, y0] = polar(fromDeg, radius);
  const [x1, y1] = polar(toDeg, radius);
  const largeArc = Math.abs(toDeg - fromDeg) > 180 ? 1 : 0;
  const sweep = toDeg >= fromDeg ? 1 : 0;
  return `M ${x0.toFixed(2)} ${y0.toFixed(2)} A ${radius} ${radius} 0 ${largeArc} ${sweep} ${x1.toFixed(2)} ${y1.toFixed(2)}`;
}

export function Knob({
  param,
  size = 'md',
  label,
  disabled = false,
}: {
  param: ParamInfo;
  size?: WidgetSize;
  label?: string;
  /**
   * Lock the control to its current value. Used where the value is fixed by a
   * model choice rather than free (for example a single-pattern mic capsule).
   */
  disabled?: boolean;
}) {
  const displayName = label ?? param.name;
  const drag = useRef<{ y: number; norm: number } | null>(null);
  const dial = useRef<HTMLDivElement>(null);
  const [dragging, setDragging] = useState(false);
  const uid = useId().replace(/[^a-zA-Z0-9_-]/g, '');
  const faceId = `knobFace${uid}`;
  const bevelId = `knobBevel${uid}`;

  const normalised = clamp01(param.normalized);
  const angle = MIN_ANGLE + normalised * SWEEP;
  const [tipX, tipY] = polar(angle, RADIUS - 12);
  const [tailX, tailY] = polar(angle + 180, 9);

  const zeroAngle =
    param.min < 0 && param.max > 0
      ? MIN_ANGLE + ((0 - param.min) / (param.max - param.min)) * SWEEP
      : null;

  const set = (value: number) => {
    if (disabled) return;
    send({ type: 'param.set', id: param.id, value: clamp01(value) });
  };
  const begin = () => {
    if (disabled) return;
    send({ type: 'param.begin', id: param.id });
  };
  const end = () => {
    if (disabled) return;
    send({ type: 'param.end', id: param.id });
  };

  // Wheel must be a native non-passive listener to prevent host scrolling.
  useEffect(() => {
    const element = dial.current;
    if (!element) return;
    const onWheel = (event: WheelEvent) => {
      event.preventDefault();
      const step = event.shiftKey ? 0.001 : 0.01;
      begin();
      set(param.normalized - Math.sign(event.deltaY) * step);
      end();
    };
    element.addEventListener('wheel', onWheel, { passive: false });
    return () => element.removeEventListener('wheel', onWheel);
    // Re-registering on each value keeps the closure current; it is cheap.
  });

  const onPointerDown = (event: ReactPointerEvent<HTMLDivElement>) => {
    if (disabled) return;
    event.currentTarget.setPointerCapture(event.pointerId);
    drag.current = { y: event.clientY, norm: normalised };
    setDragging(true);
    begin();
  };

  const onPointerMove = (event: ReactPointerEvent<HTMLDivElement>) => {
    if (disabled) return;
    const current = drag.current;
    if (!current) return;
    const sensitivity = event.shiftKey ? 0.2 : 1;
    set(current.norm + ((current.y - event.clientY) / DRAG_PX) * sensitivity);
  };

  const onPointerEnd = () => {
    if (!drag.current) return;
    drag.current = null;
    setDragging(false);
    end();
  };

  const onKeyDown = (event: KeyboardEvent<HTMLDivElement>) => {
    if (disabled) return;
    const step = event.shiftKey ? 0.001 : 0.01;
    let delta = 0;
    if (event.key === 'ArrowUp' || event.key === 'ArrowRight') delta = step;
    else if (event.key === 'ArrowDown' || event.key === 'ArrowLeft') delta = -step;
    else if (event.key === 'PageUp') delta = 0.1;
    else if (event.key === 'PageDown') delta = -0.1;
    else if (event.key === 'Home') delta = -1;
    else if (event.key === 'End') delta = 1;
    else return;
    event.preventDefault();
    begin();
    set(normalised + delta);
    end();
  };

  const resetToDefault = () => {
    if (disabled) return;
    const range = param.max - param.min;
    const fallback = range > 0 ? (param.default - param.min) / range : 0;
    begin();
    set(fallback);
    end();
  };

  return (
    <div
      ref={dial}
      className={`knob knob-${size}${dragging ? ' is-dragging' : ''}${disabled ? ' is-disabled' : ''}`}
      role="slider"
      tabIndex={disabled ? -1 : 0}
      aria-label={displayName}
      aria-disabled={disabled || undefined}
      aria-valuemin={param.min}
      aria-valuemax={param.max}
      aria-valuenow={param.value}
      aria-valuetext={formatValue(param)}
      title={disabled ? `${displayName} is fixed for this model` : undefined}
      onPointerDown={onPointerDown}
      onPointerMove={onPointerMove}
      onPointerUp={onPointerEnd}
      onPointerCancel={onPointerEnd}
      onKeyDown={onKeyDown}
      onDoubleClick={resetToDefault}
    >
      <svg className="knob-svg" viewBox="0 0 100 100" aria-hidden="true">
        <defs>
          <radialGradient id={faceId} cx="0.34" cy="0.26" r="0.9">
            <stop offset="0" stopColor="var(--knob-face-hi, #454d55)" />
            <stop offset="0.5" stopColor="var(--knob-face-mid, #232930)" />
            <stop offset="1" stopColor="var(--knob-face-lo, #0c0f12)" />
          </radialGradient>
          <linearGradient id={bevelId} x1="0" y1="0" x2="0" y2="1">
            <stop offset="0" stopColor="var(--knob-bevel-hi, rgba(255,255,255,0.35))" />
            <stop offset="0.5" stopColor="var(--knob-bevel-mid, rgba(255,255,255,0.05))" />
            <stop offset="1" stopColor="var(--knob-bevel-lo, rgba(0,0,0,0.55))" />
          </linearGradient>
        </defs>
        <circle className="knob-rim" cx={CX} cy={CY} r={RADIUS + 3} />
        {Array.from({ length: TICKS }, (_, index) => {
          const tickAngle = MIN_ANGLE + (index / (TICKS - 1)) * SWEEP;
          const [x1, y1] = polar(tickAngle, RADIUS + 2);
          const [x2, y2] = polar(tickAngle, RADIUS + (index % 5 === 0 ? 8 : 5));
          return (
            <line
              key={index}
              className={`knob-tick${index % 5 === 0 ? ' major' : ''}`}
              x1={x1}
              y1={y1}
              x2={x2}
              y2={y2}
            />
          );
        })}
        <path className="knob-track" d={arcPath(MIN_ANGLE, MAX_ANGLE, RADIUS)} />
        <path className="knob-arc" d={arcPath(MIN_ANGLE, angle, RADIUS)} />
        {zeroAngle !== null && (
          <line
            className="knob-zero"
            x1={polar(zeroAngle, RADIUS - 11)[0]}
            y1={polar(zeroAngle, RADIUS - 11)[1]}
            x2={polar(zeroAngle, RADIUS - 3)[0]}
            y2={polar(zeroAngle, RADIUS - 3)[1]}
          />
        )}
        <circle className="knob-shadow" cx={CX} cy={CY + 2} r={RADIUS - 12} />
        <circle
          className="knob-face"
          cx={CX}
          cy={CY}
          r={RADIUS - 13}
          fill={`url(#${faceId})`}
        />
        <circle
          className="knob-bevel"
          cx={CX}
          cy={CY}
          r={RADIUS - 13}
          stroke={`url(#${bevelId})`}
        />
        <path className="knob-highlight" d={arcPath(-118, -28, RADIUS - 18)} />
        <line
          className="knob-pointer-shadow"
          x1={tailX + 0.6}
          y1={tailY + 0.8}
          x2={tipX + 0.6}
          y2={tipY + 0.8}
        />
        <line className="knob-pointer" x1={tailX} y1={tailY} x2={tipX} y2={tipY} />
        <circle className="knob-tip" cx={tipX} cy={tipY} r={2.2} />
      </svg>
      <span className="knob-name">{displayName}</span>
      <EditableValue param={param} disabled={disabled} />
    </div>
  );
}
