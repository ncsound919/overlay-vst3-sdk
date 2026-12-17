import {
  useEffect,
  useRef,
  useState,
  type KeyboardEvent,
  type PointerEvent as ReactPointerEvent,
} from "react";
import * as Juce from "../opkBridge";
import { useRelayState } from "../juceHooks";
import { useMidiMapping, useMidiMenu } from "../MidiLearn";
import { formatParamParts, paramDefaults, parseEntry } from "../params";

const MIN_ANGLE = -135;
const MAX_ANGLE = 135;
const SWEEP = MAX_ANGLE - MIN_ANGLE;
const RADIUS = 36.4;
const CX = 50;
const CY = 50;
const DRAG_RANGE_PX = 180;

const clamp01 = (v: number) => Math.max(0, Math.min(1, v));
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
  id,
  size = "md",
  layout = "stack",
  label,
}: {
  id: string;
  size?: "sm" | "md" | "lg" | "xl";
  layout?: "stack" | "inline" | "mini";
  label?: string;
}) {
  const state = useRelayState(Juce.getSliderState(id));
  const openMidiMenu = useMidiMenu();
  const midiMapping = useMidiMapping(id);
  const knobRef = useRef<HTMLDivElement>(null);
  const drag = useRef<{ y: number; norm: number } | null>(null);
  const [dragging, setDragging] = useState(false);
  const [editing, setEditing] = useState<string | null>(null);

  const props = state.properties;
  const norm = clamp01(state.getNormalisedValue());
  const scaled = state.getScaledValue();
  const angle = MIN_ANGLE + norm * SWEEP;
  const bipolar = props.start < 0 && props.end > 0;
  const zeroNorm = bipolar
    ? clamp01(Math.pow((0 - props.start) / (props.end - props.start), props.skew || 1))
    : 0;
  const zeroDeg = MIN_ANGLE + zeroNorm * SWEEP;
  const parts = formatParamParts(scaled, props.label, props.start, props.end, id);
  const displayValue = parts.unit ? `${parts.value} ${parts.unit}` : parts.value;
  const shownName = label ?? props.name;

  const [ix0, iy0] = polar(angle, 0);
  const [ix1, iy1] = polar(angle, 27.2);
  const [tipX, tipY] = polar(angle, 27.2);
  const [tailX, tailY] = polar(angle + 180, 8.5);

  const apply = (value: number) => {
    let v = clamp01(value);
    // Gain params magnetically snap to zero.
    if (props.label === "dB" && props.end > props.start) {
      const skew = props.skew || 1;
      const candidate = Math.pow(v, 1 / skew) * (props.end - props.start) + props.start;
      if (Math.abs(candidate) < 0.3) v = Math.pow((0 - props.start) / (props.end - props.start), skew);
    }
    state.setNormalisedValue(v);
  };

  const endDrag = () => {
    if (!drag.current) return;
    drag.current = null;
    setDragging(false);
    state.sliderDragEnded();
  };

  const reset = () => {
    const def = paramDefaults[id];
    const { start, end, skew } = props;
    if (def === undefined || !(end > start)) return;
    state.sliderDragStarted();
    state.setNormalisedValue(clamp01(Math.pow((def - start) / (end - start), skew || 1)));
    state.sliderDragEnded();
  };

  const nudge = (delta: number) => {
    state.sliderDragStarted();
    apply(norm + delta);
    state.sliderDragEnded();
  };

  const commitEntry = () => {
    if (editing === null) return;
    const parsed = parseEntry(editing);
    const { start, end, skew } = props;
    if (parsed !== null && end > start) {
      state.sliderDragStarted();
      state.setNormalisedValue(clamp01(Math.pow((parsed - start) / (end - start), skew || 1)));
      state.sliderDragEnded();
    }
    setEditing(null);
  };

  // A native listener so the wheel can be prevented from scrolling the page
  // (React attaches wheel handlers as passive).
  useEffect(() => {
    const el = knobRef.current;
    if (!el) return;
    const onWheel = (e: WheelEvent) => {
      e.preventDefault();
      const p = state.properties;
      const step = p.interval > 0 && p.end > p.start ? p.interval / (p.end - p.start) : 0.01;
      const amount = (e.deltaY / 100) * step * (e.shiftKey ? 0.2 : 1);
      state.sliderDragStarted();
      state.setNormalisedValue(clamp01(state.getNormalisedValue() - amount));
      state.sliderDragEnded();
    };
    el.addEventListener("wheel", onWheel, { passive: false });
    return () => el.removeEventListener("wheel", onWheel);
  }, [state]);

  const step = props.interval > 0 && props.end > props.start ? props.interval / (props.end - props.start) : 0.01;

  const onPointerDown = (e: ReactPointerEvent<HTMLDivElement>) => {
    if (e.button !== 0) return;
    e.preventDefault();
    // preventDefault also suppresses focus-on-click; keyboard users still
    // expect the slider to have focus after clicking it.
    e.currentTarget.focus();
    if (e.altKey) {
      reset();
      return;
    }
    e.currentTarget.setPointerCapture(e.pointerId);
    drag.current = { y: e.clientY, norm };
    setDragging(true);
    state.sliderDragStarted();
  };

  const onPointerMove = (e: ReactPointerEvent<HTMLDivElement>) => {
    const current = drag.current;
    if (!current) return;
    const sensitivity = e.shiftKey ? 0.12 : 1;
    apply(current.norm + ((current.y - e.clientY) / DRAG_RANGE_PX) * sensitivity);
  };

  const onKeyDown = (e: KeyboardEvent<HTMLDivElement>) => {
    const amount = e.shiftKey ? step * 0.1 : step;
    switch (e.key) {
      case "ArrowUp":
      case "ArrowRight":
        e.preventDefault();
        nudge(amount);
        break;
      case "ArrowDown":
      case "ArrowLeft":
        e.preventDefault();
        nudge(-amount);
        break;
      case "PageUp":
        e.preventDefault();
        nudge(0.1);
        break;
      case "PageDown":
        e.preventDefault();
        nudge(-0.1);
        break;
      case "Home":
        e.preventDefault();
        state.sliderDragStarted();
        apply(0);
        state.sliderDragEnded();
        break;
      case "End":
        e.preventDefault();
        state.sliderDragStarted();
        apply(1);
        state.sliderDragEnded();
        break;
      case "Backspace":
      case "Delete":
        e.preventDefault();
        reset();
        break;
      case "Enter":
        e.preventDefault();
        setEditing(displayValue);
        break;
      default:
        break;
    }
  };

  const ticks = Array.from({ length: 33 }, (_, i) => {
    const deg = MIN_ANGLE + i * (SWEEP / 32);
    const major = i % 4 === 0;
    const [x1, y1] = polar(deg, major ? 41.2 : 44.2);
    const [x2, y2] = polar(deg, 48.6);
    return (
      <line
        key={i}
        x1={x1}
        y1={y1}
        x2={x2}
        y2={y2}
        stroke={major ? "#6a6a76" : "#3c3c46"}
        strokeWidth={major ? 1.35 : 0.7}
        strokeLinecap="round"
      />
    );
  });

  const zeroTick = bipolar ? (() => {
    const [zx1, zy1] = polar(zeroDeg, 40.8);
    const [zx2, zy2] = polar(zeroDeg, 48.8);
    return <line x1={zx1} y1={zy1} x2={zx2} y2={zy2} stroke="#a39d90" strokeWidth={1.5} strokeLinecap="round" />;
  })() : null;

  const knurl = Array.from({ length: 40 }, (_, i) => {
    const deg = i * 9;
    const [x1, y1] = polar(deg, 27.4);
    const [x2, y2] = polar(deg, 30.5);
    return <line key={`k${i}`} x1={x1} y1={y1} x2={x2} y2={y2} stroke={i % 2 ? "rgba(0,0,0,.42)" : "rgba(255,255,255,.09)"} strokeWidth={0.65} />;
  });

  const fineKnurl =
    size === "lg" || size === "xl"
      ? Array.from({ length: 80 }, (_, i) => {
          const deg = i * 4.5;
          const [x1, y1] = polar(deg, 28.9);
          const [x2, y2] = polar(deg, 30.2);
          return <line key={`f${i}`} x1={x1} y1={y1} x2={x2} y2={y2} stroke={i % 2 ? "rgba(0,0,0,.25)" : "rgba(255,255,255,.05)"} strokeWidth={0.45} />;
        })
      : null;

  const readout =
    editing === null ? (
      <button
        type="button"
        className="knob-readout"
        title="Click to type a value"
        onClick={() => setEditing(displayValue)}
      >
        <span>{parts.value}</span>
        {parts.unit && <i className="knob-unit">{parts.unit}</i>}
      </button>
    ) : (
      <input
        className="knob-entry"
        value={editing}
        autoFocus
        onFocus={(e) => e.currentTarget.select()}
        onChange={(e) => setEditing(e.currentTarget.value)}
        onBlur={commitEntry}
        onKeyDown={(e) => {
          e.stopPropagation();
          if (e.key === "Enter") {
            commitEntry();
            knobRef.current?.focus();
          }
          if (e.key === "Escape") {
            setEditing(null);
            knobRef.current?.focus();
          }
        }}
      />
    );

  return (
    <div className={`knob-param ${layout === "inline" ? "knob-inline" : layout === "mini" ? "knob-mini" : ""} dial-${size}`}>
      {layout === "stack" && (
        <span className="knob-name-row">
          <span className="knob-name" title={props.name}>
            {shownName}
          </span>
          {midiMapping !== undefined && <span className="midi-badge">CC {midiMapping}</span>}
        </span>
      )}

      <div
        ref={knobRef}
        className={dragging ? "knob is-dragging" : "knob"}
        role="slider"
        tabIndex={0}
        aria-label={props.name}
        aria-orientation="vertical"
        aria-valuemin={props.start}
        aria-valuemax={props.end}
        aria-valuenow={Number(scaled.toFixed(3))}
        aria-valuetext={displayValue}
        title={`${props.name}: ${displayValue}`}
        onPointerDown={onPointerDown}
        onPointerMove={onPointerMove}
        onPointerUp={endDrag}
        onPointerCancel={endDrag}
        onLostPointerCapture={endDrag}
        onDoubleClick={reset}
        onKeyDown={onKeyDown}
        onContextMenu={(e) => {
          e.preventDefault();
          openMidiMenu(id, e.clientX, e.clientY);
        }}
      >
        <svg viewBox="0 0 100 100" aria-hidden="true">
          <defs>
            <radialGradient id={`cap-${id}`} cx="50%" cy="36%" r="72%">
              <stop offset="0%" stopColor="#40404c" />
              <stop offset="58%" stopColor="#25252d" />
              <stop offset="100%" stopColor="#0f0f13" />
            </radialGradient>
            <radialGradient id={`hub-${id}`} cx="42%" cy="30%" r="90%">
              <stop offset="0%" stopColor="#4c4c58" />
              <stop offset="55%" stopColor="#26262e" />
              <stop offset="100%" stopColor="#101015" />
            </radialGradient>
            <radialGradient id={`spec-${id}`} cx="50%" cy="50%" r="50%">
              <stop offset="0%" stopColor="#ffffff" stopOpacity=".16" />
              <stop offset="60%" stopColor="#ffffff" stopOpacity=".05" />
              <stop offset="100%" stopColor="#ffffff" stopOpacity="0" />
            </radialGradient>
          </defs>

          <circle cx={CX} cy={CY} r={49.2} fill="none" stroke="rgba(0,0,0,.5)" strokeWidth={1} />
          <circle cx={CX} cy={CY} r={48.2} fill="none" stroke="rgba(255,255,255,.035)" strokeWidth={0.6} />
          {ticks}
          {zeroTick}

          <path d={arcPath(MIN_ANGLE, MAX_ANGLE, RADIUS)} fill="none" stroke="#050507" strokeWidth={5.4} />
          <path d={arcPath(MIN_ANGLE, MAX_ANGLE, RADIUS)} fill="none" stroke="#2e2e36" strokeWidth={2.8} />
          <path d={arcPath(MIN_ANGLE, MAX_ANGLE, RADIUS)} fill="none" stroke="rgba(255,255,255,.05)" strokeWidth={0.6} />

          {Math.abs(norm - zeroNorm) > 0.001 && (
            <>
              <path d={arcPath(zeroDeg, angle, RADIUS)} className="k-fill" strokeWidth={3.6} />
              <circle cx={tipX} cy={tipY} r={2} fill="#ffe3c2" style={{ filter: "drop-shadow(0 0 2.6px rgba(255,138,0,.9))" }} />
            </>
          )}

          <circle cx={CX} cy={CY} r={33.6} fill="none" stroke="rgba(255,255,255,.03)" strokeWidth={0.7} />
          <circle cx={CX} cy={CY} r={30.8} fill={`url(#cap-${id})`} className="k-cap" stroke="rgba(255,255,255,.16)" strokeWidth={1} />
          <path d={arcPath(-168, -12, 30)} fill="none" stroke="rgba(255,255,255,.12)" strokeWidth={1.1} strokeLinecap="round" />
          <path d={arcPath(12, 168, 30)} fill="none" stroke="rgba(0,0,0,.4)" strokeWidth={1.2} strokeLinecap="round" />
          {knurl}
          {fineKnurl}
          <circle cx={CX} cy={CY} r={26.4} fill="none" stroke="rgba(0,0,0,.5)" strokeWidth={0.8} />
          <circle cx={CX} cy={CY} r={23.2} fill="none" stroke="rgba(255,255,255,.06)" strokeWidth={0.7} />
          <circle cx={CX} cy={CY} r={20.5} fill="none" stroke="rgba(255,255,255,.05)" strokeWidth={0.8} />
          <circle cx={CX} cy={CY} r={17.2} fill="none" stroke="rgba(255,255,255,.035)" strokeWidth={0.6} strokeDasharray="1 2" />
          <circle cx={CX} cy={CY} r={14.5} fill="none" stroke="rgba(255,255,255,.03)" strokeWidth={0.8} />
          <ellipse cx={CX} cy={35.5} rx={19} ry={9.5} fill={`url(#spec-${id})`} />
          <line x1={CX} y1={CY} x2={tailX} y2={tailY} stroke="#000" strokeWidth={3.2} strokeLinecap="round" opacity={0.3} />
          <line x1={ix0} y1={iy0} x2={ix1} y2={iy1} stroke="#000" strokeWidth={4.6} strokeLinecap="round" opacity={0.35} />
          <line x1={ix0} y1={iy0} x2={ix1} y2={iy1} className="k-pointer" />
          <circle cx={tipX} cy={tipY} r={1.9} className="k-tip" />
          <circle cx={CX} cy={CY} r={5.1} fill={`url(#hub-${id})`} stroke="rgba(255,255,255,.22)" strokeWidth={0.9} />
          <circle cx={CX} cy={CY} r={3.1} fill="none" stroke="rgba(0,0,0,.55)" strokeWidth={0.8} />
          <circle cx={CX} cy={CY} r={1.7} fill="#0a0a0c" />
        </svg>
      </div>

      {layout === "inline" ? (
        <div className="ki-meta">
          <span className="ki-name" title={props.name}>
            {shownName}
            {midiMapping !== undefined && <span className="midi-badge">CC {midiMapping}</span>}
          </span>
          {readout}
        </div>
      ) : layout === "mini" ? (
        <>
          <span className="km-name" title={props.name}>
            {shownName}
          </span>
          {readout}
        </>
      ) : (
        readout
      )}
    </div>
  );
}
