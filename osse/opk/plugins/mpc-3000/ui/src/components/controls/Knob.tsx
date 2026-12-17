import { useCallback, useMemo, useRef, useState } from 'react';
import { PARAM_BY_ID, denormalise, formatParam, normalise } from '../../types/protocol';
import { engineActions } from '../../hooks/useEngine';
import { useEngineState } from '../../state/store';
import { clamp } from '../../lib/format';

interface KnobProps {
  label: string;
  norm: number;
  display: string;
  bipolar?: boolean;
  size?: number;
  disabled?: boolean;
  onBegin?: () => void;
  onEnd?: () => void;
  onChange: (norm: number) => void;
  /** Parse a typed value (e.g. "250 Hz", "-3.5 dB"). Return true when applied. */
  onTextCommit?: (text: string) => boolean;
}

const START_ANGLE = -135;
const END_ANGLE = 135;
const SWEEP = END_ANGLE - START_ANGLE;

function polar(cx: number, cy: number, radius: number, angleDeg: number) {
  const rad = ((angleDeg - 90) * Math.PI) / 180;
  return { x: cx + radius * Math.cos(rad), y: cy + radius * Math.sin(rad) };
}

function arcPath(cx: number, cy: number, radius: number, fromNorm: number, toNorm: number): string {
  const a0 = START_ANGLE + SWEEP * fromNorm;
  const a1 = START_ANGLE + SWEEP * toNorm;
  const p0 = polar(cx, cy, radius, a0);
  const p1 = polar(cx, cy, radius, a1);
  const large = Math.abs(a1 - a0) > 180 ? 1 : 0;
  const sweep = a1 > a0 ? 1 : 0;
  return `M ${p0.x} ${p0.y} A ${radius} ${radius} 0 ${large} ${sweep} ${p1.x} ${p1.y}`;
}

export function Knob({ label, norm, display, bipolar, size = 56, disabled, onBegin, onEnd, onChange, onTextCommit }: KnobProps) {
  const drag = useRef<{ startY: number; startNorm: number } | null>(null);
  const [dragging, setDragging] = useState(false);
  const [editing, setEditing] = useState(false);
  const [draft, setDraft] = useState('');

  const handlePointerDown = useCallback(
    (event: React.PointerEvent<HTMLDivElement>) => {
      if (disabled) return;
      if (event.altKey) {
        onChange(bipolar ? 0.5 : 0);
        return;
      }
      event.currentTarget.setPointerCapture(event.pointerId);
      drag.current = { startY: event.clientY, startNorm: norm };
      setDragging(true);
      onBegin?.();
    },
    [bipolar, disabled, norm, onBegin, onChange],
  );

  const handlePointerMove = useCallback(
    (event: React.PointerEvent<HTMLDivElement>) => {
      const state = drag.current;
      if (!state) return;
      const sensitivity = event.shiftKey ? 1 / 180 * 0.12 : 1 / 180;
      const delta = (state.startY - event.clientY) * sensitivity;
      onChange(clamp(state.startNorm + delta, 0, 1));
    },
    [onChange],
  );

  const handlePointerUp = useCallback(
    (event: React.PointerEvent<HTMLDivElement>) => {
      if (!drag.current) return;
      drag.current = null;
      setDragging(false);
      event.currentTarget.releasePointerCapture(event.pointerId);
      onEnd?.();
    },
    [onEnd],
  );

  const geometry = useMemo(() => {
    const centre = size / 2;
    const radius = size / 2 - 9;
    const startNorm = bipolar ? 0.5 : 0;
    const ticks = Array.from({ length: 13 }, (_, i) => {
      const t = i / 12;
      const a = START_ANGLE + SWEEP * t;
      const outer = polar(centre, centre, radius + 5, a);
      const inner = polar(centre, centre, radius + (i % 3 === 0 ? 1.5 : 2.5), a);
      const major = i % 3 === 0;
      return { outer, inner, major, a };
    });
    return { centre, radius, startNorm, ticks };
  }, [size, bipolar]);

  const angle = START_ANGLE + SWEEP * norm;
  const pointer = polar(geometry.centre, geometry.centre, geometry.radius - 8, angle);
  const pointerBase = polar(geometry.centre, geometry.centre, 4, angle);
  const defAngle = START_ANGLE + SWEEP * geometry.startNorm;
  const defMarker = polar(geometry.centre, geometry.centre, geometry.radius + 5.5, defAngle);
  const defMarkerInner = polar(geometry.centre, geometry.centre, geometry.radius + 1.5, defAngle);
  const uid = useMemo(() => `k${Math.random().toString(36).slice(2, 9)}`, []);
  const valueMatch = /^(-?[0-9.,]+)\s*(.*)$/.exec(display);
  const valueText = valueMatch ? valueMatch[1] : display;
  const unitText = valueMatch ? valueMatch[2] : '';

  return (
    <div className={`group ${disabled ? 'opacity-40' : ''}`} style={{ width: size }}>
      <div
        role="slider"
        tabIndex={disabled ? -1 : 0}
        aria-label={label}
        aria-valuenow={Math.round(norm * 100)}
        aria-valuemin={0}
        aria-valuemax={100}
        aria-valuetext={display}
        className={[
          'touch-none select-none rounded-full outline-none transition-transform duration-100',
          'focus-visible:ring-2 focus-visible:ring-[var(--mpc-accent)]/50',
          dragging ? 'scale-[1.03]' : '',
        ].join(' ')}
        onPointerDown={handlePointerDown}
        onPointerMove={handlePointerMove}
        onPointerUp={handlePointerUp}
        onPointerCancel={handlePointerUp}
        onWheel={(event) => {
          if (disabled) return;
          event.preventDefault();
          const step = event.shiftKey ? 0.002 : 0.01;
          onChange(clamp(norm + (event.deltaY < 0 ? step : -step), 0, 1));
        }}
        onKeyDown={(event) => {
          if (disabled) return;
          const fine = event.shiftKey ? 0.001 : 0.01;
          if (event.key === 'ArrowUp' || event.key === 'ArrowRight') {
            event.preventDefault();
            onChange(clamp(norm + fine, 0, 1));
          }
          if (event.key === 'ArrowDown' || event.key === 'ArrowLeft') {
            event.preventDefault();
            onChange(clamp(norm - fine, 0, 1));
          }
          if (event.key === 'PageUp') {
            event.preventDefault();
            onChange(clamp(norm + 0.1, 0, 1));
          }
          if (event.key === 'PageDown') {
            event.preventDefault();
            onChange(clamp(norm - 0.1, 0, 1));
          }
          if (event.key === 'Home') {
            event.preventDefault();
            onChange(0);
          }
          if (event.key === 'End') {
            event.preventDefault();
            onChange(1);
          }
          if (event.key === 'Enter' && onTextCommit) {
            event.preventDefault();
            setDraft(display);
            setEditing(true);
          }
        }}
        onDoubleClick={() => onChange(geometry.startNorm)}
        style={{ width: size, height: size, cursor: disabled ? 'default' : 'ns-resize' }}
      >
        <svg width={size} height={size} aria-hidden className="overflow-visible">
          <defs>
            <radialGradient id={`${uid}-cap`} cx="35%" cy="26%" r="72%">
              <stop offset="0%" stopColor="#2d2d34" />
              <stop offset="56%" stopColor="#1b1b20" />
              <stop offset="100%" stopColor="#101014" />
            </radialGradient>
            <radialGradient id={`${uid}-capHi`} cx="30%" cy="22%" r="48%">
              <stop offset="0%" stopColor="rgba(255,255,255,0.18)" />
              <stop offset="100%" stopColor="rgba(255,255,255,0)" />
            </radialGradient>
            <linearGradient id={`${uid}-edge`} x1="0" y1="0" x2="0" y2="1">
              <stop offset="0%" stopColor="rgba(255,255,255,0.2)" />
              <stop offset="55%" stopColor="rgba(0,0,0,0.12)" />
              <stop offset="100%" stopColor="rgba(0,0,0,0.55)" />
            </linearGradient>
            <filter id={`${uid}-shadow`} x="-30%" y="-30%" width="160%" height="170%">
              <feDropShadow dx="0" dy="2" stdDeviation="2" floodColor="#000" floodOpacity="0.45" />
            </filter>
          </defs>

          {/* outer recess */}
          <circle cx={geometry.centre} cy={geometry.centre} r={geometry.radius + 4} fill="var(--s-inset)" />
          <circle cx={geometry.centre} cy={geometry.centre} r={geometry.radius + 4} fill="none" stroke="var(--line-soft)" strokeWidth="1" />
          <circle cx={geometry.centre} cy={geometry.centre} r={geometry.radius + 1} fill="none" stroke="rgba(229,166,63,0.07)" strokeWidth="1" />

          {/* tick marks */}
          {geometry.ticks.map((t, i) => (
            <line
              key={i}
              x1={t.inner.x} y1={t.inner.y} x2={t.outer.x} y2={t.outer.y}
              stroke={t.major ? 'rgba(241,238,231,0.34)' : 'rgba(241,238,231,0.13)'}
              strokeWidth={t.major ? 1.4 : 1}
              strokeLinecap="round"
            />
          ))}

          {/* track */}
          <path
            d={arcPath(geometry.centre, geometry.centre, geometry.radius, 0, 1)}
            fill="none" stroke="var(--mpc-border)" strokeWidth={4} strokeLinecap="round"
          />
          {/* value arc */}
          <path
            d={arcPath(geometry.centre, geometry.centre, geometry.radius, geometry.startNorm, norm)}
            fill="none"
            stroke={dragging ? 'var(--a-hot)' : 'var(--a)'}
            strokeWidth={4}
            strokeLinecap="round"
            style={{ filter: dragging ? 'drop-shadow(0 0 4px var(--a-glow))' : undefined }}
          />

          {/* default marker */}
          <line
            x1={defMarkerInner.x} y1={defMarkerInner.y} x2={defMarker.x} y2={defMarker.y}
            stroke="rgba(232,163,61,0.45)" strokeWidth={1.5} strokeLinecap="round"
          />

          {/* knob body */}
          <g filter={`url(#${uid}-shadow)`}>
            <circle cx={geometry.centre} cy={geometry.centre} r={geometry.radius - 5} fill={`url(#${uid}-cap)`} />
            <circle cx={geometry.centre} cy={geometry.centre} r={geometry.radius - 5} fill="none" stroke={`url(#${uid}-edge)`} strokeWidth="1" />
          </g>
          <circle cx={geometry.centre} cy={geometry.centre} r={geometry.radius - 5} fill={`url(#${uid}-capHi)`} />
          {/* knurl ring hint */}
          <circle cx={geometry.centre} cy={geometry.centre} r={geometry.radius - 6.5} fill="none" stroke="rgba(0,0,0,0.26)" strokeWidth="3" strokeDasharray="1.5 2.5" opacity="0.45" />
          {/* inner dish */}
          <circle cx={geometry.centre} cy={geometry.centre} r={geometry.radius - 11} fill="rgba(0,0,0,0.16)" />
          <circle cx={geometry.centre} cy={geometry.centre} r={geometry.radius - 11} fill="none" stroke="rgba(255,255,255,0.14)" />

          {/* pointer */}
          <line
            x1={pointerBase.x} y1={pointerBase.y} x2={pointer.x} y2={pointer.y}
            stroke="var(--t-hi)" strokeWidth={2.6} strokeLinecap="round"
          />
          <circle cx={pointer.x} cy={pointer.y} r={2.1} fill="var(--a-hot)" style={{ filter: 'drop-shadow(0 0 3px var(--a-glow))' }} />
        </svg>
      </div>
      <div className="mt-1 text-center">
        <div className="truncate font-mono-tech text-[10px] font-medium uppercase tracking-[0.12em] text-[var(--t-low)]" title={label}>
          {label}
        </div>
        {editing ? (
          <input
            autoFocus
            value={draft}
            aria-label={`${label} value`}
            onChange={(event) => setDraft(event.target.value)}
            onPointerDown={(event) => event.stopPropagation()}
            onKeyDown={(event) => {
              event.stopPropagation();
              if (event.key === 'Escape') {
                setEditing(false);
              }
              if (event.key === 'Enter') {
                if (onTextCommit?.(draft)) setEditing(false);
              }
            }}
            onBlur={() => setEditing(false)}
            className="mt-0.5 w-full rounded-[4px] border border-[var(--a-line)] bg-[var(--s-inset)] px-1 py-0.5 text-center font-mono-tech text-[11px] text-[var(--t-white)] outline-none"
          />
        ) : (
          <button
            type="button"
            tabIndex={-1}
            onClick={() => {
              if (!onTextCommit) return;
              setDraft(display);
              setEditing(true);
            }}
            className="mt-0.5 inline-flex w-full items-baseline justify-center gap-0.5 font-mono-tech text-[11px] tnum"
          >
            <span className={dragging ? 'text-[var(--t-white)]' : 'text-[var(--t-hi)]'}>{valueText}</span>
            {unitText && <span className="text-[9px] text-[var(--t-low)]">{unitText}</span>}
          </button>
        )}
      </div>
    </div>
  );
}

function parseKnobText(spec: (typeof PARAM_BY_ID)[string], text: string): number | null {
  const cleaned = text.trim().toLowerCase().replace(',', '.');
  const match = /^(-?\d*\.?\d+)\s*([a-z%:]*)$/.exec(cleaned);
  if (!match) return null;
  let value = Number.parseFloat(match[1]);
  const unit = match[2];
  if (!Number.isFinite(value)) return null;
  if (spec.unit === 'Hz' && (unit === 'k' || unit === 'khz')) value *= 1000;
  const expected = spec.unit.toLowerCase().replace(/[^a-z%]/g, '');
  const unitOk = !unit || unit === expected || (spec.unit === 'Hz' && (unit === 'k' || unit === 'khz'));
  if (!unitOk) return null;
  return normalise(spec, clamp(value, spec.min, spec.max));
}

export function ParamKnob({ id, size, shortLabel = false }: { id: string; size?: number; shortLabel?: boolean }) {
  const spec = PARAM_BY_ID[id];
  const norm = useEngineState((s) => s.params[id] ?? 0);

  if (!spec) {
    return <div className="text-[11px] text-[var(--mpc-danger)]">unknown param {id}</div>;
  }

  return (
    <Knob
      label={shortLabel ? spec.label.replace(/^[A-D]\d{2}\s+/, '') : spec.label}
      norm={norm}
      display={formatParam(spec, denormalise(spec, norm))}
      bipolar={spec.bipolar}
      size={size}
      onBegin={() => engineActions.beginGesture(id)}
      onEnd={() => engineActions.endGesture(id)}
      onChange={(next) => {
        // Gain params magnetically snap to 0 within 0.3 dB (protocol).
        let value = next;
        if (spec.unit === 'dB' && Math.abs(denormalise(spec, next)) < 0.3) value = normalise(spec, 0);
        engineActions.setParamNormalised(id, value);
      }}
      onTextCommit={(text) => {
        const parsed = parseKnobText(spec, text);
        if (parsed === null) return false;
        engineActions.setParamNormalised(id, parsed);
        return true;
      }}
    />
  );
}

export function paramDisplay(id: string): string {
  const spec = PARAM_BY_ID[id];
  if (!spec) return '—';
  const norm = normalise(spec, spec.def);
  return formatParam(spec, denormalise(spec, norm));
}
