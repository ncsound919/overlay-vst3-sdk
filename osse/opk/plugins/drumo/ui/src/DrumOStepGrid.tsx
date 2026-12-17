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
const CHANNEL_WIDTH = 200;
const CELL = 28;
const CELL_GAP = 3;
const GROUP_GAP = 6;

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

const tint = (hex: string, alpha: number) => {
  const n = parseInt(hex.slice(1), 16);
  return `rgba(${(n >> 16) & 255}, ${(n >> 8) & 255}, ${n & 255}, ${alpha})`;
};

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
  const radius = 14;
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
    <label className="flex w-[46px] shrink-0 flex-col items-center gap-[2px]" title={`${label}: ${format(value)} · drag up/down, double-click resets`}>
      <button
        type="button"
        aria-label={`${label} ${format(value)}`}
        className="relative h-[36px] w-[36px] shrink-0 cursor-ns-resize touch-none rounded-full border transition-shadow hover:brightness-125 focus:outline-none focus-visible:ring-1 focus-visible:ring-white/50"
        style={{
          borderColor: `${color}77`,
          background: `radial-gradient(circle at 35% 28%, #343c45, #0c1014 72%), radial-gradient(circle at 50% 50%, transparent 58%, ${color}18 100%)`,
          boxShadow: '0 2px 4px rgba(0,0,0,0.7), inset 0 1px 0 rgba(255,255,255,0.12), inset 0 -2px 3px rgba(0,0,0,0.5)',
        }}
        onPointerDown={down}
        onPointerMove={move}
        onPointerUp={up}
        onPointerCancel={up}
        onDoubleClick={() => onChange(0)}
      >
        <svg viewBox="0 0 36 36" className="absolute inset-0 h-full w-full">
          <circle cx="18" cy="18" r={radius} fill="none" stroke="#232b33" strokeWidth="3" />
          <circle
            cx="18"
            cy="18"
            r={radius}
            fill="none"
            stroke={color}
            strokeWidth="3"
            strokeLinecap="round"
            strokeDasharray={`${Math.max(0.001, norm) * circumference} ${circumference}`}
            transform="rotate(135 18 18)"
          />
          <line
            x1="18"
            y1="18"
            x2="18"
            y2="8"
            stroke={color}
            strokeWidth="2.4"
            strokeLinecap="round"
            transform={`rotate(${angle} 18 18)`}
          />
          <circle cx="18" cy="18" r="2.8" fill={color} opacity="0.95" />
        </svg>
      </button>
      <span className="whitespace-nowrap font-tech text-[11px] uppercase tracking-[0.02em]" style={{ color }}>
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
  const groupGap = (step: number) => (step > 0 && step % 4 === 0 ? GROUP_GAP : 0);
  const colorOf = (pad: number) => TRACK_COLORS[pad % TRACK_COLORS.length];

  return (
    <div className={`drumo-app-grid ${className}`}>
      {/* Breakbeat generator toolbar */}
      <div className="mb-2 flex flex-wrap items-center gap-1.5 rounded-[3px] border border-[#232b33] bg-[#05080b]/80 px-2 py-1">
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
          style={{ borderColor: `${accent}88`, color: accentInk, background: `${accent}14` }}
          title="Generate a breakbeat"
        >
          GENERATE
        </button>
        <button
          type="button"
          onClick={() => setLocked(!locked)}
          className="rounded-[2px] border px-1.5 py-[1px] font-tech text-[11px] uppercase tracking-[0.12em]"
          style={{
            borderColor: locked ? `${accent}88` : '#2a333c',
            color: locked ? accentInk : '#8b98a3',
            background: locked ? `${accent}14` : 'transparent',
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
        <div className="min-w-[720px]">
          {/* Accent / step-number lane */}
          <div className="mb-1.5 flex items-center" style={{ paddingLeft: CHANNEL_WIDTH }}>
            {Array.from({ length: STEPS }, (_, step) => {
              const accented = (accents & (1 << step)) !== 0;
              const current = playhead === step && running;
              return (
                <button
                  key={step}
                  type="button"
                  onClick={() => onAccent(step)}
                  title={`Toggle accent on step ${step + 1}`}
                  className="flex flex-col items-center justify-end gap-[2px] rounded-[2px] pt-[1px] font-tech text-[11px] tabular-nums transition-colors hover:text-white"
                  style={{
                    width: CELL,
                    marginLeft: groupGap(step),
                    marginRight: CELL_GAP,
                    color: current ? '#ffffff' : accented ? '#ff8b8b' : step % 4 === 0 ? '#b5c1cc' : '#7b8795',
                  }}
                >
                  {step + 1}
                  <span
                    className="h-[3px] w-[9px] rounded-full"
                    style={{
                      background: accented ? '#f87171' : current ? accentInk : '#2a333c',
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
                className="mb-[3px] flex items-center rounded-[3px] py-[2px] pr-1 transition-colors hover:bg-white/[0.04]"
              >
                {/* Channel strip */}
                <div className="flex shrink-0 items-center gap-[4px]" style={{ width: CHANNEL_WIDTH }}>
                  <span
                    className="w-[24px] rounded-[3px] py-[2px] text-center font-tech text-[11px] font-bold tabular-nums"
                    style={{ color, background: tint(color, 0.12), border: `1px solid ${tint(color, 0.32)}` }}
                  >
                    {String(pad + 1).padStart(2, '0')}
                  </span>
                  <button
                    type="button"
                    onClick={() => onTrigger(row.note)}
                    className="flex w-[68px] items-center gap-1.5 text-left"
                    title={`Trigger ${row.label}`}
                  >
                    <span
                      className="h-2 w-2 shrink-0 rounded-full"
                      style={{ background: color, boxShadow: `0 0 0 1px rgba(0,0,0,0.4)` }}
                    />
                    <span
                      className="truncate font-tech text-[11px] uppercase tracking-[0.02em]"
                      style={{ color }}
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
                      className="relative shrink-0 overflow-hidden rounded-[3px] border transition-all duration-75 hover:brightness-125 active:translate-y-[1px]"
                      style={{
                        width: CELL,
                        height: CELL,
                        marginLeft: groupGap(step),
                        marginRight: CELL_GAP,
                        borderColor: on
                          ? accented
                            ? '#f87171'
                            : color
                          : current
                            ? tint(color, 0.8)
                            : step % 4 === 0
                              ? '#34414d'
                              : '#1c252e',
                        background: on
                          ? `linear-gradient(180deg, ${tint(color, 0.2)}, #070b0f 72%)`
                          : current
                            ? tint(color, 0.24)
                            : 'linear-gradient(180deg, #10161c, #070a0d)',
                        boxShadow: on
                          ? 'inset 0 1px 0 rgba(255,255,255,0.35), 0 1px 2px rgba(0,0,0,0.55)'
                          : 'inset 0 1px 2px rgba(0,0,0,0.7), 0 1px 0 rgba(255,255,255,0.04)',
                        opacity: dim ? 0.35 : 1,
                      }}
                    >
                      {on ? (
                        <>
                          <span
                            className="absolute inset-x-0 bottom-0"
                            style={{
                              height: `${Math.max(14, Math.round(level * 100))}%`,
                              background: accented
                                ? 'linear-gradient(180deg, #ff9a8a, #ef4444 55%, #b91c1c)'
                                : `linear-gradient(180deg, ${color}, ${tint(color, 0.72)})`,
                              opacity: current ? 1 : 0.9,
                            }}
                          />
                          <span className="pointer-events-none absolute inset-x-[2px] top-[2px] h-[2px] rounded-full bg-white/25" />
                        </>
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
