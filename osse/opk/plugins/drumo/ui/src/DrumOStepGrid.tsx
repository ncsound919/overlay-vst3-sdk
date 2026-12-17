// Controlled 16 x 16 sequencer page in the SuperSynth DrumKit language: a
// colour-coded channel strip per pad (trigger, swing knob, nudge knob), the
// velocity step grid, and the breakbeat generator. The plugin owns the clock,
// pattern and feel; this component only draws and edits.
//
// The grid follows FL Studio's step sequencer: square step cells with a
// velocity fill, beat-group spacing, an accent lane over the steps, track
// colours per channel and the playhead highlighted in place.

import { useRef, useState } from 'react';
import type { PointerEvent as ReactPointerEvent } from 'react';

import { liftInk } from './Bits';
import './drumo-app.css';

const STEPS = 16;
const BREAK_STYLES = ['AMEN', 'FUNKY DRUMMER', 'IMPEACH', 'LEVEE', 'BOOM BAP', 'JUNGLE'];
const CHANNEL_WIDTH = 228;
const CELL = 19;
const CELL_GAP = 2;

// One colour per drum track (kick -> red, snare -> orange, hats -> cyan, ...).
const TRACK_COLORS = [
  '#ff6b6b',
  '#ff9f43',
  '#ffd43b',
  '#c0eb75',
  '#4dd0e1',
  '#74c0fc',
  '#69db7c',
  '#38d9a9',
  '#a9e34b',
  '#ffa8a8',
  '#f783ac',
  '#9775fa',
  '#e599f7',
  '#748ffc',
  '#ffc078',
  '#66d9e8',
];

// Compact rotary control for the channel strips: drag up/down, double-click
// resets to 0. Coloured arc and pointer show the value.
function MiniKnob({
  value,
  min,
  max,
  step,
  color,
  label,
  caption,
  format,
  onChange,
}: {
  value: number;
  min: number;
  max: number;
  step: number;
  color: string;
  label: string;
  caption: string;
  format: (value: number) => string;
  onChange: (value: number) => void;
}) {
  const drag = useRef<{ y: number; value: number } | null>(null);
  const norm = Math.max(0, Math.min(1, (value - min) / (max - min || 1)));
  const angle = -135 + norm * 270;
  const radius = 12.5;
  const circumference = 2 * Math.PI * radius;

  const down = (event: ReactPointerEvent<HTMLButtonElement>) => {
    event.currentTarget.setPointerCapture(event.pointerId);
    drag.current = { y: event.clientY, value };
  };
  const move = (event: ReactPointerEvent<HTMLButtonElement>) => {
    if (!drag.current) return;
    const range = max - min;
    const raw = drag.current.value + ((drag.current.y - event.clientY) / 90) * range;
    const quantized = Math.round((raw - min) / step) * step + min;
    const clamped = Math.max(min, Math.min(max, quantized));
    if (clamped !== value) onChange(clamped);
  };
  const up = () => {
    drag.current = null;
  };

  return (
    <label className="flex w-[44px] shrink-0 flex-col items-center gap-[1px]" title={`${label}: ${format(value)} · drag up/down, double-click resets`}>
      <button
        type="button"
        aria-label={`${label} ${format(value)}`}
        className="relative h-[32px] w-[32px] shrink-0 cursor-ns-resize touch-none rounded-full border transition-shadow hover:brightness-125 focus:outline-none focus-visible:ring-1 focus-visible:ring-white/50"
        style={{
          borderColor: `${color}66`,
          background: 'radial-gradient(circle at 35% 30%, #2c333b, #0b0e12 72%)',
          boxShadow: '0 1px 3px rgba(0,0,0,0.65), inset 0 1px 0 rgba(255,255,255,0.09)',
        }}
        onPointerDown={down}
        onPointerMove={move}
        onPointerUp={up}
        onPointerCancel={up}
        onDoubleClick={() => onChange(0)}
      >
        <svg viewBox="0 0 32 32" className="absolute inset-0 h-full w-full">
          <circle cx="16" cy="16" r={radius} fill="none" stroke="#232b33" strokeWidth="2.6" />
          <circle
            cx="16"
            cy="16"
            r={radius}
            fill="none"
            stroke={color}
            strokeWidth="2.6"
            strokeLinecap="round"
            strokeDasharray={`${Math.max(0.001, norm) * circumference} ${circumference}`}
            transform="rotate(135 16 16)"
          />
          <line
            x1="16"
            y1="16"
            x2="16"
            y2="7"
            stroke={color}
            strokeWidth="2.2"
            strokeLinecap="round"
            transform={`rotate(${angle} 16 16)`}
          />
          <circle cx="16" cy="16" r="2.5" fill={color} opacity="0.9" />
        </svg>
      </button>
      <span className="whitespace-nowrap font-tech text-[11px] uppercase tracking-[0.04em]" style={{ color }}>
        {caption}
      </span>
    </label>
  );
}

export function DrumOStepGrid({
  accent,
  rows,
  velocities,
  accents,
  playhead,
  running,
  length,
  onToggle,
  onCycle,
  onAccent,
  onTrigger,
  onSwing,
  onNudge,
  onBreak,
  className = '',
}: {
  accent: string;
  rows: { label: string; note: number; swing: number; nudge: number }[];
  /** Per step, per pad velocity 0..15. */
  velocities: number[][];
  accents: number;
  playhead: number;
  running: boolean;
  length: number;
  onToggle: (pad: number, step: number) => void;
  onCycle: (pad: number, step: number) => void;
  onAccent: (step: number) => void;
  onTrigger: (note: number) => void;
  onSwing: (pad: number, value: number) => void;
  onNudge: (pad: number, value: number) => void;
  onBreak: (style: number, intensity: number, seed: number) => void;
  className?: string;
}) {
  const [style, setStyle] = useState(0);
  const [intensity, setIntensity] = useState(0.6);
  const [locked, setLocked] = useState(false);
  const [seed, setSeed] = useState(1);

  const generate = () => {
    const next = locked ? seed : (seed % 2147483646) + 1;
    if (!locked) setSeed(next);
    onBreak(style, intensity, next);
  };

  // Every 4th step starts a beat: extra spacing there.
  const accentInk = liftInk(accent);
  const groupGap = (step: number) => (step > 0 && step % 4 === 0 ? 4 : 0);
  const colorOf = (pad: number) => TRACK_COLORS[pad % TRACK_COLORS.length];

  return (
    <div className={`drumo-app-grid ${className}`}>
      <div className="mb-1 flex flex-wrap items-center justify-between gap-2">
        <span className="font-tech text-[11px] uppercase tracking-[0.22em]" style={{ color: accentInk }}>
          STEP SEQUENCER
        </span>
        <span className="font-tech text-[11px] uppercase tracking-[0.16em] text-[#8b98a3]">
          16 STEPS · CLICK = ON/OFF · SHIFT-CLICK = GHOST/NORMAL/ACCENT · KNOBS: SWING / NUDGE (MS)
        </span>
      </div>

      {/* Breakbeat generator toolbar */}
      <div className="mb-2 flex flex-wrap items-center gap-1.5 rounded-[2px] border border-[#232b33] bg-[#05080b] px-2 py-1">
        <span className="font-tech text-[11px] uppercase tracking-[0.16em] text-[#8b98a3]">
          BREAK
        </span>
        <select
          value={style}
          onChange={(event) => setStyle(Number(event.target.value))}
          className="drumo-select font-tech text-[11px] uppercase tracking-[0.08em] text-[#dbe4eb]"
          title="Break style"
        >
          {BREAK_STYLES.map((name, index) => (
            <option key={name} value={index}>
              {name}
            </option>
          ))}
        </select>
        <label className="flex items-center gap-1 font-tech text-[11px] uppercase tracking-[0.1em] text-[#8b98a3]">
          INT
          <input
            type="range"
            min={0}
            max={1}
            step={0.05}
            value={intensity}
            onChange={(event) => setIntensity(Number(event.target.value))}
            className="h-[3px] w-16"
            style={{ accentColor: accent }}
            title="Break intensity: ghost notes, fills and density"
          />
        </label>
        <button
          type="button"
          onClick={generate}
          className="rounded-[2px] border px-1.5 py-[1px] font-tech text-[11px] uppercase tracking-[0.12em] transition-colors hover:brightness-125"
          style={{ borderColor: `${accent}66`, color: accentInk }}
          title="Generate a breakbeat"
        >
          GENERATE
        </button>
        <button
          type="button"
          onClick={() => setLocked(!locked)}
          className="rounded-[2px] border px-1.5 py-[1px] font-tech text-[11px] uppercase tracking-[0.12em]"
          style={{
            borderColor: locked ? `${accent}66` : '#232b33',
            color: locked ? accent : '#64717b',
          }}
          title="Lock the seed: generate variations of the same break"
        >
          {locked ? 'LOCKED' : 'LOCK'}
        </button>
        <span className="ml-auto font-tech text-[11px] uppercase tracking-[0.12em] text-[#8b98a3]">
          SEED {seed}
        </span>
      </div>

      <div className="overflow-x-auto">
        <div className="min-w-[600px]">
          {/* Accent / step-number lane */}
          <div className="mb-1 flex items-center" style={{ paddingLeft: CHANNEL_WIDTH }}>
            {Array.from({ length: STEPS }, (_, step) => {
              const accented = (accents & (1 << step)) !== 0;
              const current = playhead === step && running;
              return (
                <button
                  key={step}
                  type="button"
                  onClick={() => onAccent(step)}
                  title={`Toggle accent on step ${step + 1}`}
                  className="flex flex-col items-center justify-end rounded-[1px] pt-[1px] font-tech text-[11px] tabular-nums"
                  style={{
                    width: CELL,
                    marginLeft: groupGap(step),
                    marginRight: CELL_GAP,
                    color: current ? '#ffffff' : accented ? '#ff7a7a' : step % 4 === 0 ? '#9aa7b3' : '#6b7785',
                  }}
                >
                  {step + 1}
                  <span
                    className="mt-[1px] h-[2px] w-[6px] rounded-full"
                    style={{
                      background: accented ? '#ef4444' : current ? accent : '#2a333c',
                    }}
                  />
                </button>
              );
            })}
          </div>

          {rows.map((row, pad) => {
            const color = colorOf(pad);
            return (
              <div
                key={`${row.label}-${pad}`}
                className="mb-[2px] flex items-center rounded-[2px] py-[1px] transition-colors hover:bg-white/[0.035]"
              >
                {/* Channel strip */}
                <div className="flex shrink-0 items-center gap-1" style={{ width: CHANNEL_WIDTH }}>
                  <span
                    className="w-[20px] rounded-[2px] py-[1px] text-center font-tech text-[11px] tabular-nums"
                    style={{ color, background: `${color}1a`, border: `1px solid ${color}40` }}
                  >
                    {String(pad + 1).padStart(2, '0')}
                  </span>
                  <button
                    type="button"
                    onClick={() => onTrigger(row.note)}
                    className="flex w-[62px] items-center gap-1 text-left"
                    title={`Trigger ${row.label}`}
                  >
                    <span className="h-1.5 w-1.5 shrink-0 rounded-full" style={{ background: color }} />
                    <span
                      className="truncate font-tech text-[11px] uppercase tracking-[0.03em]"
                      style={{ color: '#c6d0d8' }}
                    >
                      {row.label}
                    </span>
                  </button>
                  <MiniKnob
                    value={row.swing}
                    min={0}
                    max={1}
                    step={0.05}
                    color={color}
                    label={`Swing ${row.label}`}
                    caption={`S ${Math.round(row.swing * 100)}%`}
                    format={(value) => `${Math.round(value * 100)}%`}
                    onChange={(value) => onSwing(pad, value)}
                  />
                  <MiniKnob
                    value={row.nudge}
                    min={-30}
                    max={30}
                    step={1}
                    color={color}
                    label={`Nudge ${row.label}`}
                    caption={`N ${Math.round(row.nudge) > 0 ? '+' : ''}${Math.round(row.nudge)}ms`}
                    format={(value) => `${value > 0 ? '+' : ''}${Math.round(value)} ms`}
                    onChange={(value) => onNudge(pad, value)}
                  />
                </div>

                {/* Steps */}
                {Array.from({ length: STEPS }, (_, step) => {
                  const velocity = velocities[step]?.[pad] ?? 0;
                  const on = velocity > 0;
                  const current = playhead === step && running;
                  const accented = (accents & (1 << step)) !== 0;
                  const level = velocity / 15;
                  const dim = step >= length;
                  return (
                    <button
                      key={step}
                      type="button"
                      onClick={(event) => (event.shiftKey ? onCycle(pad, step) : onToggle(pad, step))}
                      aria-pressed={on}
                      aria-label={`Pad ${pad + 1} step ${step + 1} velocity ${velocity}`}
                      className="relative shrink-0 overflow-hidden rounded-[2px] border transition-all active:translate-y-[1px]"
                      style={{
                        width: CELL,
                        height: CELL,
                        marginLeft: groupGap(step),
                        marginRight: CELL_GAP,
                        borderColor: on
                          ? accented
                            ? '#ef4444'
                            : color
                          : current
                            ? `${color}aa`
                            : step % 4 === 0
                              ? '#2e3943'
                              : '#1b232b',
                        background: current ? `${color}26` : '#090d11',
                        boxShadow: on
                          ? 'inset 0 1px 0 rgba(255,255,255,0.28)'
                          : 'inset 0 1px 2px rgba(0,0,0,0.6)',
                        opacity: dim ? 0.4 : 1,
                      }}
                    >
                      {on ? (
                        <span
                          className="absolute inset-x-0 bottom-0"
                          style={{
                            height: `${Math.max(12, Math.round(level * 100))}%`,
                            background: accented ? '#ef4444' : color,
                            opacity: current ? 1 : 0.85,
                          }}
                        />
                      ) : null}
                    </button>
                  );
                })}
              </div>
            );
          })}
        </div>
      </div>
    </div>
  );
}
