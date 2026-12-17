/**
 * @license
 * SPDX-License-Identifier: Apache-2.0
 *
 * Drum-machine hardware kit.
 *
 * These are panel-specific primitives derived from the original instruments:
 * Linn pad slabs and faders, SP-12 plastic performance buttons, RZ-1 voice
 * keys, DMX voice-card switches, plus shared transport, keypad, LED display
 * and step sequencer hardware.
 */

import React, { useEffect, useRef, useState } from 'react';
import { FastForward, Play, Rewind, Square } from 'lucide-react';

export type DrumPadVariant = 'linn' | 'sp12' | 'rz1' | 'dmx' | 'tr808';
export type DrumDisplayTint = 'green' | 'blue' | 'red' | 'amber';

const clamp = (v: number, lo = 0, hi = 1) => Math.max(lo, Math.min(hi, v));

// Lightens a #rrggbb accent so display text keeps AA contrast on the dark
// readout bezel (the raw kit accent can be too dark on a near-black screen).
const liftHex = (hex: string, amount: number) => {
  const m = /^#?([0-9a-f]{6})$/i.exec(hex);
  if (!m) return hex;
  const n = parseInt(m[1], 16);
  const mix = (c: number) => Math.round(c + (255 - c) * amount);
  const r = mix((n >> 16) & 255);
  const g = mix((n >> 8) & 255);
  const b = mix(n & 255);
  return `rgb(${r}, ${g}, ${b})`;
};

const padPalette = (variant: DrumPadVariant, accent: string) => {
  switch (variant) {
    case 'linn':
      return {
        cap: 'linear-gradient(180deg, #e8e5df 0%, #cfcbc2 52%, #aaa69d 100%)',
        edge: '#6c675f',
        ink: '#17150f',
        dim: '#36322c',
        led: '#ff4d3d',
        activeCap: `linear-gradient(180deg, #fff4d0 0%, ${accent} 55%, #8a5a10 100%)`,
        activeInk: '#160f02',
      };
    case 'rz1':
      return {
        cap: 'linear-gradient(180deg, #30373c 0%, #1c2226 55%, #101417 100%)',
        edge: '#4b555b',
        ink: '#e4edf1',
        dim: '#b3c2cb',
        led: '#facc15',
        activeCap: 'linear-gradient(180deg, #4a3c10 0%, #33280a 55%, #1a1405 100%)',
        activeInk: '#facc15',
      };
    case 'dmx':
      return {
        cap: 'linear-gradient(180deg, #292c30 0%, #15181b 55%, #0b0d0f 100%)',
        edge: '#33465c',
        ink: '#e2eefb',
        dim: '#abc2d9',
        led: '#ff4b4b',
        activeCap: 'linear-gradient(180deg, #16304d 0%, #0d1e31 55%, #060d16 100%)',
        activeInk: '#a8d2ff',
      };
    case 'tr808':
      return {
        cap: 'linear-gradient(180deg, #d9d4c6 0%, #b9b3a4 55%, #908b7d 100%)',
        edge: '#6f6a5d',
        ink: '#17140f',
        dim: '#34302a',
        led: '#ef4444',
        activeCap: 'linear-gradient(180deg, #f2a698 0%, #e07a66 55%, #c25743 100%)',
        activeInk: '#1a0a05',
      };
    default:
      return {
        cap: 'linear-gradient(180deg, #30363c 0%, #1b2025 55%, #0d1013 100%)',
        edge: '#46525c',
        ink: '#e8eff5',
        dim: '#b2c0cc',
        led: '#60a5fa',
        activeCap: 'linear-gradient(180deg, #17324e 0%, #0e2034 55%, #071019 100%)',
        activeInk: '#bfe0ff',
      };
  }
};

/* ------------------------------------------------------------------ */
/* Performance pads / voice keys                                       */
/* ------------------------------------------------------------------ */

export const DrumPad: React.FC<{
  label: string;
  sub?: string;
  note?: number | string;
  index?: number;
  accent: string;
  variant?: DrumPadVariant;
  active?: boolean;
  sample?: boolean;
  size?: 'sm' | 'md' | 'lg';
  shape?: 'square' | 'wide';
  onTrigger: (velocity: number) => void;
  className?: string;
}> = ({
  label, sub, note, index, accent, variant = 'sp12', active, sample,
  size = 'md', shape = 'square', onTrigger, className = '',
}) => {
  const [hit, setHit] = useState(false);
  const pal = padPalette(variant, accent);
  const lit = !!active || hit;

  const fire = (velocity: number) => {
    setHit(true);
    window.setTimeout(() => setHit(false), 130);
    onTrigger(clamp(velocity, 0.2, 1));
  };

  const handlePointer = (e: React.PointerEvent<HTMLButtonElement>) => {
    e.preventDefault();
    const r = e.currentTarget.getBoundingClientRect();
    const vel = 0.45 + clamp((e.clientY - r.top) / r.height) * 0.55;
    fire(vel);
  };

  const height = size === 'lg' ? 'min-h-[92px]' : size === 'sm' ? 'min-h-[62px]' : 'min-h-[74px]';
  const capBg = lit
    ? pal.activeCap
    : sample
      ? 'linear-gradient(180deg,#c9ced2,#92999f 55%,#6b7278)'
      : pal.cap;
  const footer = sub ?? (note != null ? `N${note}` : '');

  return (
    <button
      type="button"
      onPointerDown={handlePointer}
      onKeyDown={e => { if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); fire(0.88); } }}
      className={`drum-pad-btn drumo-pad group relative flex flex-col justify-between overflow-hidden rounded-[4px] border-2 px-1.5 py-1.5 text-left transition-all duration-75 active:translate-y-[1px] ${height} ${shape === 'wide' ? 'col-span-2' : ''} ${className}`}
      style={{
        ['--pad-bg' as string]: capBg,
        borderColor: lit ? accent : pal.edge,
        color: lit ? pal.activeInk : (sample ? '#20272c' : pal.ink),
        boxShadow: lit
          ? `inset 0 1px 0 rgba(255,255,255,0.3), inset 0 -3px 6px rgba(0,0,0,0.35), 0 0 0 1px ${accent}55`
          : '0 4px 9px rgba(0,0,0,0.6), 0 1px 2px rgba(0,0,0,0.55), inset 0 1px 0 rgba(255,255,255,0.22), inset 0 -2px 4px rgba(0,0,0,0.28)',
      }}
      title={`${label}${note != null ? ` · NOTE ${note}` : ''}`}
    >
      <span className="pointer-events-none absolute inset-x-1 top-0 h-[1px] bg-white/25" />
      <span className="flex w-full items-start justify-between gap-1">
        <span className="font-tech text-[11px] uppercase tracking-[0.1em]" style={{ color: lit ? pal.activeInk : pal.dim }}>
          {index != null ? `P${String(index).padStart(2, '0')}` : (variant === 'linn' ? 'PAD' : 'VOICE')}
        </span>
        <span
          className="mt-0.5 h-1.5 w-1.5 shrink-0 rounded-full"
          style={{
            background: lit ? accent : pal.led,
            opacity: lit ? 1 : 0.55,
            boxShadow: 'inset 0 -1px 1px rgba(0,0,0,0.35), 0 0 0 1px rgba(0,0,0,0.25)',
          }}
        />
      </span>
      <span className="block w-full truncate font-plate text-[11px] font-black uppercase leading-tight tracking-[0]">
        {label}
      </span>
      <span className="flex min-h-[13px] w-full items-end justify-between gap-1">
        <span className="truncate font-tech text-[11px] uppercase leading-tight tracking-[0.02em]">
          {footer}
        </span>
        {sample && <span className="font-tech text-[11px] uppercase tracking-[0.06em]">SMP</span>}
      </span>
    </button>
  );
};

/** Small rectangular voice key used by RZ-1 and the DMX sound matrix. */
export const DrumVoiceKey: React.FC<{
  label: string;
  sub?: string;
  accent: string;
  active?: boolean;
  sample?: boolean;
  tone?: 'dark' | 'red' | 'orange' | 'yellow' | 'blue' | 'cream';
  onTrigger: () => void;
  className?: string;
}> = ({ label, sub, accent, active, tone = 'dark', onTrigger, className = '' }) => {
  const toneBg: Record<string, string> = {
    dark: 'linear-gradient(180deg,#272d32 0%,#15191d 55%,#0b0e10 100%)',
    red: 'linear-gradient(180deg,#d55345,#8c2419 58%,#54130c)',
    orange: 'linear-gradient(180deg,#e6983a,#a35812 58%,#623207)',
    yellow: 'linear-gradient(180deg,#e7c653,#a98618 58%,#66500a)',
    blue: 'linear-gradient(180deg,#4d8fca,#1e5a8e 58%,#0e3556)',
    cream: 'linear-gradient(180deg,#ded8c8,#b6af9d 58%,#8d8675)',
  };
  const toneInk: Record<string, string> = {
    dark: '#c8d3da', red: '#fff1e8', orange: '#1c1004', yellow: '#1b1404', blue: '#e9f5ff', cream: '#211e18',
  };
  return (
    <button
      type="button"
      onPointerDown={e => { e.preventDefault(); onTrigger(); }}
      title={`${label}${sub ? ` · ${sub}` : ''}`}
      className={`group relative flex min-h-[36px] flex-col justify-center overflow-hidden rounded-[3px] border px-1.5 py-1 text-left transition-all active:translate-y-[1px] ${className}`}
      style={{
        borderColor: active ? accent : '#39434b',
        background: active ? `linear-gradient(180deg, ${accent}2b, rgba(0,0,0,0.4))` : toneBg[tone],
        color: active ? liftHex(accent, 0.32) : toneInk[tone],
        boxShadow: active
          ? `inset 0 1px 0 rgba(255,255,255,0.16)`
          : 'inset 0 1px 0 rgba(255,255,255,0.08), 0 2px 4px rgba(0,0,0,0.45)',
      }}
    >
      <span className="flex items-center justify-between gap-1">
        <span className="truncate font-plate text-[11px] font-bold uppercase tracking-[0.06em]">{label}</span>
        <span className="h-1 w-1 shrink-0 rounded-full" style={{ background: active ? accent : '#4a555e' }} />
      </span>
      {sub && <span className="truncate font-tech text-[11px] uppercase tracking-[0.06em] opacity-65">{sub}</span>}
    </button>
  );
};

/* ------------------------------------------------------------------ */
/* Displays                                                            */
/* ------------------------------------------------------------------ */

const displayPalette = (tint: DrumDisplayTint, accent: string) => {
  switch (tint) {
    case 'red':
      return { bg: '#100303', edge: '#3a1616', text: accent, ghost: 'rgba(255,75,75,0.07)', bezel: '#050202' };
    case 'amber':
      return { bg: '#100b02', edge: '#3d3014', text: accent, ghost: 'rgba(251,191,36,0.08)', bezel: '#070502' };
    case 'green':
      return { bg: '#02100b', edge: '#1a3a2c', text: accent, ghost: 'rgba(74,222,128,0.06)', bezel: '#020806' };
    default:
      return { bg: '#030b16', edge: '#203b5c', text: accent, ghost: 'rgba(96,165,250,0.08)', bezel: '#02060c' };
  }
};

export const DrumDisplay: React.FC<{
  lines: string[];
  accent: string;
  tint?: DrumDisplayTint;
  label?: string;
  width?: number | string;
  className?: string;
}> = ({ lines, accent, tint = 'green', label, width, className = '' }) => {
  const pal = displayPalette(tint, accent);
  const textColour = liftHex(pal.text, 0.32);
  return (
    <div className={`flex flex-col gap-1 ${className}`}>
      {label && <span className="font-tech text-[11px] uppercase tracking-[0.18em]" style={{ color: '#9aa7b3' }}>{label}</span>}
      <div
        className="drumo-lcd relative overflow-hidden rounded-[3px] border-2 px-2.5 py-1.5"
        style={{
          width,
          borderColor: pal.edge,
          backgroundColor: pal.bg,
          boxShadow: 'inset 0 0 22px rgba(0,0,0,0.92), inset 0 1px 0 rgba(255,255,255,0.05), 0 1px 0 rgba(255,255,255,0.06)',
        }}
      >
        {lines.map((line, i) => (
          <div
            key={i}
            className="relative z-[2] truncate font-tech leading-[1.35]"
            style={{
              color: textColour,
              fontSize: i === 0 ? 13 : 11.5,
              letterSpacing: '0.1em',
              opacity: i === 0 ? 1 : 0.92,
            }}
          >
            {line}
          </div>
        ))}
        <span className="pointer-events-none absolute inset-0 z-[1] bg-[radial-gradient(ellipse_at_28%_0%,rgba(255,255,255,0.08),transparent_58%)]" />
      </div>
    </div>
  );
};

const SEGMENTS: Record<string, Array<'a' | 'b' | 'c' | 'd' | 'e' | 'f' | 'g'>> = {
  '0': ['a', 'b', 'c', 'd', 'e', 'f'],
  '1': ['b', 'c'],
  '2': ['a', 'b', 'g', 'e', 'd'],
  '3': ['a', 'b', 'g', 'c', 'd'],
  '4': ['f', 'g', 'b', 'c'],
  '5': ['a', 'f', 'g', 'c', 'd'],
  '6': ['a', 'f', 'g', 'e', 'c', 'd'],
  '7': ['a', 'b', 'c'],
  '8': ['a', 'b', 'c', 'd', 'e', 'f', 'g'],
  '9': ['a', 'b', 'c', 'd', 'f', 'g'],
  '-': ['g'],
  ' ': [],
};

const Digit: React.FC<{ char: string; accent: string; ghost: string }> = ({ char, accent, ghost }) => {
  const on = new Set(SEGMENTS[char] ?? []);
  const bars: Record<string, { x: number; y: number; w: number; h: number }> = {
    a: { x: 4, y: 2, w: 14, h: 3 },
    b: { x: 18, y: 5, w: 3, h: 12 },
    c: { x: 18, y: 19, w: 3, h: 12 },
    d: { x: 4, y: 33, w: 14, h: 3 },
    e: { x: 2, y: 19, w: 3, h: 12 },
    f: { x: 2, y: 5, w: 3, h: 12 },
    g: { x: 4, y: 18, w: 14, h: 3 },
  };
  return (
    <svg viewBox="0 0 24 38" width="19" height="30" aria-hidden>
      {Object.entries(bars).map(([key, bar]) => {
        const lit = on.has(key as 'a');
        return (
          <rect
            key={key}
            x={bar.x} y={bar.y} width={bar.w} height={bar.h} rx={1}
            fill={lit ? accent : ghost}
            opacity={lit ? 0.96 : 1}
            style={lit ? { filter: `drop-shadow(0 0 2px ${accent})` } : undefined}
          />
        );
      })}
    </svg>
  );
};

export const DrumSevenSeg: React.FC<{
  value: string;
  accent: string;
  tint?: DrumDisplayTint;
  digits?: number;
  label?: string;
  className?: string;
}> = ({ value, accent, tint = 'red', digits = 3, label, className = '' }) => {
  const pal = displayPalette(tint, accent);
  const padded = value.replace(/[^0-9-]/g, '').padStart(digits, ' ').slice(-digits);
  return (
    <div className={`flex flex-col gap-1 ${className}`}>
      {label && <span className="font-tech text-[11px] uppercase tracking-[0.2em] opacity-65">{label}</span>}
      <div
        className="flex items-center gap-1 rounded-[3px] border-2 px-2 py-1"
        style={{ borderColor: pal.edge, background: pal.bezel, boxShadow: `inset 0 0 16px rgba(0,0,0,0.92), inset 0 0 18px ${accent}10` }}
      >
        {padded.split('').map((char, i) => (
          <Digit key={`${char}-${i}`} char={char} accent={accent} ghost={pal.ghost} />
        ))}
        <span className="ml-1 h-1 w-1 rounded-full" style={{ background: accent, boxShadow: `0 0 5px ${accent}` }} />
      </div>
    </div>
  );
};

/* ------------------------------------------------------------------ */
/* Keypad                                                              */
/* ------------------------------------------------------------------ */

export const DrumKeypad: React.FC<{
  accent: string;
  onKey: (key: string) => void;
  keys?: string[];
  enterLabel?: string;
  className?: string;
}> = ({
  accent,
  onKey,
  keys = ['7', '8', '9', '4', '5', '6', '1', '2', '3', '<', '0', '>'],
  enterLabel = 'ENTER',
  className = '',
}) => (
  <div className={`flex flex-col gap-1 ${className}`}>
    <div className="grid grid-cols-3 gap-1">
      {keys.map(k => (
        <button
          key={k}
          type="button"
          onClick={() => onKey(k)}
          className="hw-btn flex h-[26px] items-center justify-center rounded-[3px] border border-[#424b53] font-tech text-[12px] font-bold text-[#dbe4eb] transition-colors active:bg-black/40"
          style={{ background: 'linear-gradient(180deg,#2c3238,#161a1e 58%,#0c0f12)', boxShadow: 'inset 0 1px 0 rgba(255,255,255,0.12), 0 2px 0 rgba(0,0,0,0.5)' }}
          onPointerDown={e => { (e.currentTarget as HTMLElement).style.borderColor = accent; }}
          onPointerUp={e => { (e.currentTarget as HTMLElement).style.borderColor = '#424b53'; }}
        >
          {k}
        </button>
      ))}
    </div>
    <button
      type="button"
      onClick={() => onKey('ENTER')}
      className="hw-btn h-[26px] rounded-[3px] border font-tech text-[11px] font-bold uppercase tracking-[0.18em]"
      style={{ borderColor: `${accent}77`, background: `${accent}14`, color: accent, boxShadow: 'inset 0 1px 0 rgba(255,255,255,0.08)' }}
    >
      {enterLabel}
    </button>
  </div>
);

/* ------------------------------------------------------------------ */
/* Transport                                                           */
/* ------------------------------------------------------------------ */

export const DrumTransport: React.FC<{
  accent: string;
  playing?: boolean;
  recording?: boolean;
  compact?: boolean;
  onPlay?: () => void;
  onStop?: () => void;
  onRecord?: () => void;
  onRewind?: () => void;
  onForward?: () => void;
  labels?: string[];
  className?: string;
}> = ({ accent, playing, recording, compact, onPlay, onStop, onRecord, onRewind, onForward, labels, className = '' }) => {
  const iconSize = compact ? 'h-3 w-3' : 'h-3.5 w-3.5';
  const key = (label: string, icon: React.ReactNode, onClick?: () => void, lit?: boolean, danger?: boolean) => (
    <button
      key={label}
      type="button"
      onClick={onClick}
      className={`hw-btn flex min-w-0 flex-1 items-center justify-center rounded-[3px] border ${compact ? 'gap-1 px-2 py-[3px]' : 'flex-col gap-0.5 px-1 py-1.5'}`}
      style={{
        borderColor: lit ? (danger ? '#ef4444' : accent) : '#3e474f',
        background: lit
          ? danger ? 'linear-gradient(180deg,#5c1616,#260808)' : `linear-gradient(180deg, ${accent}30, rgba(0,0,0,0.45))`
          : 'linear-gradient(180deg,#2b3137,#14181c 58%,#0b0e11)',
        color: lit ? (danger ? '#fca5a5' : liftHex(accent, 0.32)) : '#c6d1d9',
        boxShadow: lit
          ? 'inset 0 1px 0 rgba(255,255,255,0.16)'
          : 'inset 0 1px 0 rgba(255,255,255,0.1), 0 2px 3px rgba(0,0,0,0.55)',
      }}
      title={label}
    >
      {icon}
      <span className="font-tech text-[11px] uppercase tracking-[0.08em]">{label}</span>
    </button>
  );
  return (
    <div className={`flex items-stretch gap-1 ${className}`}>
      {onRewind && key(labels?.[0] ?? 'REW', <Rewind className={iconSize} />, onRewind)}
      {key(labels?.[1] ?? 'PLAY', <Play className={`${iconSize} fill-current`} />, onPlay, !!playing)}
      {key(labels?.[2] ?? 'STOP', <Square className={`${iconSize} fill-current`} />, onStop)}
      {key(labels?.[3] ?? 'REC', <span className={`${compact ? 'h-2 w-2' : 'h-2.5 w-2.5'} rounded-full border border-current`} />, onRecord, !!recording, true)}
      {onForward && key(labels?.[4] ?? 'FF', <FastForward className={iconSize} />, onForward)}
    </div>
  );
};

/* ------------------------------------------------------------------ */
/* Soft / mode buttons                                                 */
/* ------------------------------------------------------------------ */

export const DrumSoftButton: React.FC<{
  label: string;
  accent: string;
  active?: boolean;
  tone?: 'dark' | 'yellow' | 'purple' | 'blue' | 'red' | 'orange';
  onClick?: () => void;
  className?: string;
}> = ({ label, accent, active, tone = 'dark', onClick, className = '' }) => {
  const toneBg = {
    dark: 'linear-gradient(180deg,#2a3035,#14181c 58%,#0b0e10)',
    yellow: 'linear-gradient(180deg,#f4d35e,#c99a1a 55%,#8a650c)',
    purple: 'linear-gradient(180deg,#9b7bb8,#60457a 55%,#3c2a50)',
    blue: 'linear-gradient(180deg,#3d86c9,#1d5a90 55%,#123a60)',
    red: 'linear-gradient(180deg,#b93a3a,#741d1d 55%,#4a1010)',
    orange: 'linear-gradient(180deg,#e07a2f,#b45309 55%,#7c2d12)',
  }[tone];
  const toneInk = tone === 'yellow' ? '#1b1404' : tone === 'purple' ? '#efe6ff' : tone === 'blue' ? '#e4f2ff' : tone === 'red' ? '#ffe3e3' : tone === 'orange' ? '#fff1e6' : '#c7d2da';
  return (
    <button
      type="button"
      onClick={onClick}
      title={label}
      className={`hw-btn flex min-h-[28px] items-center justify-center rounded-[3px] border px-2.5 py-1 font-plate text-[11px] font-bold uppercase tracking-[0.06em] ${className}`}
      style={{
        borderColor: active ? accent : '#3d464e',
        background: active ? `linear-gradient(180deg, ${accent}33, rgba(0,0,0,0.4))` : toneBg,
        color: active ? liftHex(accent, 0.32) : toneInk,
        boxShadow: active
          ? 'inset 0 1px 0 rgba(255,255,255,0.16)'
          : 'inset 0 1px 0 rgba(255,255,255,0.08), 0 2px 3px rgba(0,0,0,0.45)',
      }}
    >
      <span className="truncate">{label}</span>
    </button>
  );
};

/* ------------------------------------------------------------------ */
/* Faders / pan rails                                                  */
/* ------------------------------------------------------------------ */

export const DrumFader: React.FC<{
  label: string;
  value: number;
  onChange: (v: number) => void;
  accent: string;
  height?: number;
  min?: number;
  max?: number;
  step?: number;
  defaultValue?: number;
  output?: number;
  muted?: boolean;
  onMute?: () => void;
  labelPosition?: 'top' | 'bottom';
  className?: string;
}> = ({
  label, value, onChange, accent, height = 64, min = 0, max = 1, step = 0.01,
  defaultValue = 0.8, output, muted, onMute, labelPosition = 'bottom', className = '',
}) => {
  const norm = clamp((value - min) / (max - min));
  const dragging = useRef(false);

  const setFrom = (clientY: number, rect: DOMRect) => {
    const ratio = clamp((rect.bottom - clientY) / rect.height);
    const raw = min + ratio * (max - min);
    onChange(Math.max(min, Math.min(max, Math.round(raw / step) * step)));
  };

  return (
    <div className={`flex w-[40px] shrink-0 flex-col items-center gap-0.5 ${className}`}>
      {labelPosition === 'top' && (
        <span className="w-full truncate text-center font-tech text-[11px] uppercase tracking-[0.04em] text-[#9aa6b0]">{label}</span>
      )}
      <div className="flex items-center gap-0.5">
        {onMute && (
          <button
            type="button"
            onClick={onMute}
            className="h-3 w-3 rounded-[2px] border"
            style={{
              borderColor: muted ? '#ef4444' : '#46515a',
              background: muted ? '#5a1717' : '#0b0e11',
              boxShadow: muted ? '0 0 4px #ef444488' : 'none',
            }}
            title={muted ? 'Unmute' : 'Mute'}
          />
        )}
        <div
          className="relative w-[22px] cursor-ns-resize touch-none py-0.5 focus:outline-none focus-visible:ring-1 focus-visible:ring-white/40"
          style={{ height }}
          role="slider"
          tabIndex={0}
          aria-label={label}
          aria-valuemin={min}
          aria-valuemax={max}
          aria-valuenow={Number(value.toFixed(2))}
          aria-valuetext={`${Math.round(norm * 100)}%`}
          onPointerDown={e => {
            e.preventDefault();
            dragging.current = true;
            e.currentTarget.setPointerCapture(e.pointerId);
            setFrom(e.clientY, e.currentTarget.getBoundingClientRect());
          }}
          onPointerMove={e => {
            if (dragging.current) setFrom(e.clientY, e.currentTarget.getBoundingClientRect());
          }}
          onPointerUp={() => { dragging.current = false; }}
          onPointerCancel={() => { dragging.current = false; }}
          onDoubleClick={() => onChange(defaultValue)}
          onKeyDown={e => {
            const up = e.key === 'ArrowUp' || e.key === 'ArrowRight';
            const down = e.key === 'ArrowDown' || e.key === 'ArrowLeft';
            if (!up && !down) return;
            e.preventDefault();
            const delta = (max - min) * (e.shiftKey ? 0.01 : 0.04);
            onChange(Math.max(min, Math.min(max, value + (up ? delta : -delta))));
          }}
          onWheel={e => {
            e.preventDefault();
            const dir = e.deltaY < 0 ? 1 : -1;
            onChange(Math.max(min, Math.min(max, value + dir * (max - min) * 0.04)));
          }}
          title={`${label}: ${Math.round(norm * 100)}% — drag, wheel, or arrow keys`}
        >
          <div className="fader-rail absolute left-1/2 top-0 bottom-0 w-[6px] -translate-x-1/2 rounded-full">
            {[0, 0.25, 0.5, 0.75, 1].map(t => (
              <span
                key={t}
                className="absolute left-1/2 h-px -translate-x-1/2"
                style={{ bottom: `${t * 100}%`, width: t === 0.5 ? 9 : 6, background: t === 0.5 ? `${accent}88` : 'rgba(255,255,255,0.22)' }}
              />
            ))}
            <span
              className="absolute bottom-0 left-1/2 w-[3px] -translate-x-1/2 rounded-full"
              style={{ height: `${norm * 100}%`, background: `${accent}aa` }}
            />
          </div>
          <span
            className="fader-cap absolute left-1/2 h-[13px] w-[22px] -translate-x-1/2 rounded-[2px]"
            style={{ bottom: `calc(${norm * 100}% - 6px)`, boxShadow: `0 2px 4px rgba(0,0,0,0.8), 0 0 0 1px ${accent}33` }}
          >
            <span className="absolute left-1/2 top-1/2 h-[2px] w-[12px] -translate-x-1/2 -translate-y-1/2 rounded-full" style={{ background: accent, boxShadow: `0 0 4px ${accent}` }} />
          </span>
        </div>
        {output != null && <span className="sr-only">{output}</span>}
      </div>
      {labelPosition === 'bottom' && (
        <span className="w-full truncate text-center font-tech text-[11px] uppercase tracking-[0.03em] text-[#9aa6b0]">{label}</span>
      )}
    </div>
  );
};

export const DrumPanSlider: React.FC<{
  value: number; // -1..1
  onChange: (v: number) => void;
  accent: string;
  label?: string;
}> = ({ value, onChange, accent, label }) => {
  const pct = clamp((value + 1) / 2);
  const setFrom = (clientX: number, rect: DOMRect) => {
    onChange(clamp((clientX - rect.left) / rect.width) * 2 - 1);
  };
  return (
    <div className="flex w-[36px] shrink-0 flex-col items-center gap-0.5">
      <div
        className="relative h-[8px] w-full cursor-ew-resize touch-none rounded-full border border-[#3d464e] bg-[#07090b] focus:outline-none focus-visible:ring-1 focus-visible:ring-white/40"
        role="slider"
        tabIndex={0}
        aria-label={label ?? 'Pan'}
        aria-valuemin={-1}
        aria-valuemax={1}
        aria-valuenow={Number(value.toFixed(2))}
        onPointerDown={e => {
          e.preventDefault();
          e.currentTarget.setPointerCapture(e.pointerId);
          setFrom(e.clientX, e.currentTarget.getBoundingClientRect());
        }}
        onPointerMove={e => {
          if (e.buttons === 1) setFrom(e.clientX, e.currentTarget.getBoundingClientRect());
        }}
        onDoubleClick={() => onChange(0)}
        onKeyDown={e => {
          const left = e.key === 'ArrowLeft' || e.key === 'ArrowDown';
          const right = e.key === 'ArrowRight' || e.key === 'ArrowUp';
          if (!left && !right) return;
          e.preventDefault();
          onChange(clamp(value + (right ? 0.05 : -0.05), -1, 1));
        }}
      >
        <span className="absolute left-1/2 top-0 bottom-0 w-px bg-white/10" />
        <span
          className="absolute top-1/2 h-[10px] w-[5px] -translate-y-1/2 rounded-[1px] border border-[#1b2026] bg-gradient-to-b from-[#dfe4ea] to-[#5f666d]"
          style={{ left: `calc(${pct * 100}% - 2px)`, boxShadow: `0 0 3px ${accent}55` }}
        />
      </div>
      {label && <span className="font-tech text-[11px] uppercase text-[#5f6a74]">{label}</span>}
    </div>
  );
};

/* ------------------------------------------------------------------ */
/* Interactive step sequencer                                          */
/* ------------------------------------------------------------------ */

export interface DrumSeqRow {
  label: string;
  note: number;
}

export const DrumStepGrid: React.FC<{
  accent: string;
  rows: DrumSeqRow[];
  steps?: number;
  bpm: number;
  swing?: number;
  playing: boolean;
  initial?: number[][];
  onTrigger?: (note: number, velocity: number) => void;
  onStep?: (step: number) => void;
  variant?: DrumPadVariant;
  className?: string;
}> = ({ accent, rows, steps = 16, bpm, swing = 0, playing, initial, onTrigger, onStep, variant = 'dmx', className = '' }) => {
  const [grid, setGrid] = useState<boolean[][]>(() =>
    rows.map((_, r) => Array.from({ length: steps }, (_, c) => {
      if (initial?.[r]) return !!initial[r][c];
      return c % 4 === 0 && r === 0 ? true : c === 4 || c === 12 ? r === 1 : c % 2 === 0 ? r === 2 : false;
    })),
  );
  const [playhead, setPlayhead] = useState(-1);
  const [muted, setMuted] = useState<Set<number>>(new Set());
  const gridRef = useRef(grid);
  const rowsRef = useRef(rows);
  const mutedRef = useRef(muted);
  const triggerRef = useRef(onTrigger);
  const stepRef = useRef(onStep);
  gridRef.current = grid;
  rowsRef.current = rows;
  mutedRef.current = muted;
  triggerRef.current = onTrigger;
  stepRef.current = onStep;

  useEffect(() => {
    if (!playing) {
      setPlayhead(-1);
      return;
    }
    let cancelled = false;
    let step = 0;
    let timer = 0;
    const tick = () => {
      if (cancelled) return;
      setPlayhead(step);
      stepRef.current?.(step);
      const g = gridRef.current;
      rowsRef.current.forEach((row, ri) => {
        if (!mutedRef.current.has(ri) && g[ri]?.[step]) {
          triggerRef.current?.(row.note, step % 4 === 0 ? 1 : 0.78);
        }
      });
      const base = 60000 / Math.max(40, bpm) / 4;
      const s = Math.max(0, Math.min(0.6, swing));
      const delay = step % 2 === 0 ? base * (1 + s) : base * (1 - s);
      step = (step + 1) % steps;
      timer = window.setTimeout(tick, delay);
    };
    tick();
    return () => { cancelled = true; window.clearTimeout(timer); };
  }, [playing, bpm, swing, steps]);

  const toggle = (r: number, c: number) => {
    setGrid(prev => prev.map((row, ri) => ri === r ? row.map((on, ci) => ci === c ? !on : on) : row));
  };

  const cellTone = variant === 'linn'
    ? { on: '#f5efe2', onInk: '#15140f' }
    : variant === 'rz1'
      ? { on: '#facc15', onInk: '#151003' }
      : variant === 'sp12'
        ? { on: '#7dd3fc', onInk: '#04131c' }
        : variant === 'tr808'
          ? { on: '#ef4444', onInk: '#fff2ea' }
          : { on: '#60a5fa', onInk: '#04101f' };

  return (
    <div className={`rounded-[4px] border border-[#232b33] bg-[#05080b] p-2 ${className}`} style={{ boxShadow: 'inset 0 2px 10px rgba(0,0,0,0.65)' }}>
      <div className="mb-1 flex items-center justify-between gap-2">
        <span className="font-tech text-[11px] uppercase tracking-[0.22em]" style={{ color: accent }}>STEP SEQUENCER</span>
        <span className="font-tech text-[11px] uppercase tracking-[0.16em] text-[#8b98a3]">{steps} STEPS · 1/16 · {muted.size ? `${muted.size} MUTED` : 'ALL VOICES'}</span>
      </div>
      <div className="overflow-x-auto">
        <div className="min-w-[560px]">
          <div className="mb-1 flex items-center gap-1 pl-[52px]">
            {Array.from({ length: steps }, (_, i) => (
              <span
                key={i}
                className="flex-1 text-center font-tech text-[11px] tabular-nums"
                style={{ color: i === playhead ? accent : i % 4 === 0 ? '#8b98a3' : '#4a555e' }}
              >
                {i % 4 === 0 ? i / 4 + 1 : '·'}
              </span>
            ))}
          </div>
          {rows.map((row, r) => (
            <div key={row.label} className="mb-1 flex items-center gap-1">
              <button
                type="button"
                onClick={() => setMuted(prev => {
                  const next = new Set(prev);
                  if (next.has(r)) next.delete(r); else next.add(r);
                  return next;
                })}
                className="flex w-[54px] shrink-0 items-center gap-1 text-left"
                title={muted.has(r) ? 'Unmute row' : 'Mute row'}
              >
                <span
                  className="h-1.5 w-1.5 shrink-0 rounded-full"
                  style={{ background: muted.has(r) ? '#5b2020' : accent, opacity: muted.has(r) ? 0.6 : 0.9, boxShadow: muted.has(r) ? 'none' : `0 0 4px ${accent}88` }}
                />
                <span className="truncate font-tech text-[11px] uppercase tracking-[0.03em]" style={{ color: muted.has(r) ? '#59636c' : '#9aa7b1' }}>{row.label}</span>
              </button>
              {grid[r].map((on, c) => {
                const current = c === playhead;
                const beat = c % 4 === 0;
                return (
                  <button
                    key={c}
                    type="button"
                    onClick={() => toggle(r, c)}
                    className="h-4 flex-1 rounded-[2px] border transition-all active:translate-y-[1px]"
                    style={{
                      borderColor: current ? accent : on ? `${accent}aa` : beat ? '#2e3943' : '#212a32',
                      background: current ? accent : on ? cellTone.on : beat ? '#0e1318' : '#090d11',
                      color: cellTone.onInk,
                      boxShadow: current ? `0 0 8px ${accent}` : on ? `0 0 5px ${accent}55` : 'inset 0 1px 2px rgba(0,0,0,0.5)',
                      opacity: muted.has(r) ? 0.4 : 1,
                    }}
                    title={`${row.label} · step ${c + 1}`}
                  />
                );
              })}
            </div>
          ))}
        </div>
      </div>
    </div>
  );
};
