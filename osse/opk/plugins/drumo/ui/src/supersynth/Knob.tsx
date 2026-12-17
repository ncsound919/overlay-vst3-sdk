/**
 * @license
 * SPDX-License-Identifier: Apache-2.0
 */

import React, { useState, useRef, useCallback } from 'react';

interface KnobProps {
  label: string;
  value: number;
  min: number;
  max: number;
  step?: number;
  unit?: string;
  defaultValue?: number;
  size?: 'sm' | 'md' | 'lg';
  variant?: 'aluminum' | 'brass' | 'bakelite' | 'mauve' | 'roland' | 'korg' | 'emu' | 'kurzweil' | 'dwgs' | 'linn';
  onChange: (val: number) => void;
  displayFormatter?: (val: number) => string;
}

export const Knob: React.FC<KnobProps> = ({
  label,
  value,
  min,
  max,
  step = 1,
  unit = '',
  defaultValue,
  size = 'md',
  variant = 'aluminum',
  onChange,
  displayFormatter,
}) => {
  const [isDragging, setIsDragging] = useState(false);
  const [isFocused, setIsFocused] = useState(false);
  const startYRef = useRef(0);
  const startValRef = useRef(value);

  const resetValue = defaultValue !== undefined ? defaultValue : (min + max) / 2;

  // Map value to angle (-135deg to +135deg, total 270deg rotation)
  const normVal = Math.max(0, Math.min(1, (value - min) / (max - min)));
  const angle = -135 + normVal * 270;
  const resetNorm = Math.max(0, Math.min(1, (resetValue - min) / (max - min)));
  const resetAngle = -135 + resetNorm * 270;

  const handlePointerDown = (e: React.PointerEvent) => {
    e.preventDefault();
    setIsDragging(true);
    startYRef.current = e.clientY;
    startValRef.current = value;
    (e.currentTarget as HTMLElement).setPointerCapture(e.pointerId);
  };

  const handlePointerMove = useCallback((e: React.PointerEvent) => {
    if (!isDragging) return;
    const dy = startYRef.current - e.clientY;
    // Shift key enables fine 0.2x adjustment
    const speed = e.shiftKey ? 0.001 : 0.005;
    const range = max - min;
    const deltaVal = dy * speed * range;
    let nextVal = startValRef.current + deltaVal;

    if (step) {
      nextVal = Math.round(nextVal / step) * step;
    }
    nextVal = Math.max(min, Math.min(max, nextVal));
    onChange(nextVal);
  }, [isDragging, min, max, step, onChange]);

  const handlePointerUp = (e: React.PointerEvent) => {
    setIsDragging(false);
    try {
      (e.currentTarget as HTMLElement).releasePointerCapture(e.pointerId);
    } catch {
      // Ignore
    }
  };

  const handleDoubleClick = () => {
    onChange(resetValue);
  };

  const handleWheel = (e: React.WheelEvent) => {
    e.preventDefault();
    const dir = e.deltaY < 0 ? 1 : -1;
    const factor = e.shiftKey ? 0.01 : 0.04;
    const range = max - min;
    let nextVal = value + dir * range * factor;
    if (step) {
      const snapped = Math.round(nextVal / step) * step;
      nextVal = snapped === value ? value + dir * step : snapped;
    }
    onChange(Math.max(min, Math.min(max, nextVal)));
  };

  const handleKeyDown = (e: React.KeyboardEvent) => {
    const range = max - min;
    const small = step || range / 100;
    const big = range / 10;
    let next: number | null = null;
    switch (e.key) {
      case 'ArrowUp':
      case 'ArrowRight':
        next = value + (e.shiftKey ? big : small);
        break;
      case 'ArrowDown':
      case 'ArrowLeft':
        next = value - (e.shiftKey ? big : small);
        break;
      case 'PageUp':
        next = value + big;
        break;
      case 'PageDown':
        next = value - big;
        break;
      case 'Home':
        next = min;
        break;
      case 'End':
        next = max;
        break;
      case 'Delete':
      case 'Backspace':
      case 'Enter':
        next = resetValue;
        break;
      default:
        return;
    }
    e.preventDefault();
    let clamped = Math.max(min, Math.min(max, next));
    if (step) clamped = Math.round(clamped / step) * step;
    onChange(Math.max(min, Math.min(max, clamped)));
  };

  const sizeDimensions = {
    sm: { box: 'w-9 h-9', outer: 36, dial: 'w-7 h-7' },
    md: { box: 'w-11 h-11', outer: 44, dial: 'w-9 h-9' },
    lg: { box: 'w-14 h-14', outer: 56, dial: 'w-12 h-12' },
  }[size];

  const variantStyles = {
    aluminum: {
      knurl: 'repeating-conic-gradient(#1f2124 0deg 4deg, #4f535a 4deg 8deg, #26292d 8deg 12deg)',
      face: 'radial-gradient(circle at 45% 40%, #5d6169 0%, #36393e 55%, #222428 100%)',
      pointer: 'bg-[#fff5e6] shadow-[0_0_3px_#fff]',
      collar: 'bg-gradient-to-tr from-[#2d3036] via-[#636873] to-[#1c1d21]',
      centerRing: 'border-[#737882]',
      tick: '#e2e5eb',
    },
    brass: {
      knurl: 'repeating-conic-gradient(#3a270f 0deg 4deg, #997534 4deg 8deg, #4a3416 8deg 12deg)',
      face: 'radial-gradient(circle at 45% 40%, #c49e4d 0%, #876226 55%, #422d0d 100%)',
      pointer: 'bg-[#fffae0] shadow-[0_0_4px_#ffea88]',
      collar: 'bg-gradient-to-tr from-[#593e18] via-[#cca756] to-[#36240d]',
      centerRing: 'border-[#deb762]',
      tick: '#d4ab59',
    },
    bakelite: {
      knurl: 'repeating-conic-gradient(#121315 0deg 4deg, #2e3034 4deg 8deg, #18191c 8deg 12deg)',
      face: 'radial-gradient(circle at 45% 40%, #2e3035 0%, #1a1b1e 55%, #0f1012 100%)',
      pointer: 'bg-[#e07b53] shadow-[0_0_3px_#e07b53]',
      collar: 'bg-gradient-to-tr from-[#161719] via-[#3a3c42] to-[#0c0d0e]',
      centerRing: 'border-[#45474f]',
      tick: '#e07b53',
    },
    mauve: {
      knurl: 'repeating-conic-gradient(#301f2b 0deg 4deg, #7d546f 4deg 8deg, #3d2737 8deg 12deg)',
      face: 'radial-gradient(circle at 45% 40%, #9e6d8d 0%, #633f57 55%, #331f2d 100%)',
      pointer: 'bg-[#ffedf8] shadow-[0_0_3px_#ffedf8]',
      collar: 'bg-gradient-to-tr from-[#422939] via-[#9e6d8d] to-[#24151f]',
      centerRing: 'border-[#b584a4]',
      tick: '#c4a7e7',
    },
    roland: {
      knurl: 'repeating-conic-gradient(#201512 0deg 4deg, #5a3526 4deg 8deg, #2a1812 8deg 12deg)',
      face: 'radial-gradient(circle at 45% 40%, #6a3a28 0%, #3f2118 55%, #1f100c 100%)',
      pointer: 'bg-[#ffb07a] shadow-[0_0_4px_#ff7a59]',
      collar: 'bg-gradient-to-tr from-[#3a1d14] via-[#8a4a32] to-[#1f100c]',
      centerRing: 'border-[#ff7a59]',
      tick: '#ff7a59',
    },
    korg: {
      knurl: 'repeating-conic-gradient(#2a2010 0deg 4deg, #6e5420 4deg 8deg, #332612 8deg 12deg)',
      face: 'radial-gradient(circle at 45% 40%, #8a6a2a 0%, #554018 55%, #2b200c 100%)',
      pointer: 'bg-[#fff0cc] shadow-[0_0_4px_#ffd36a]',
      collar: 'bg-gradient-to-tr from-[#4a3512] via-[#b8913a] to-[#2b200c]',
      centerRing: 'border-[#d4ab59]',
      tick: '#d4ab59',
    },
    emu: {
      knurl: 'repeating-conic-gradient(#141a10 0deg 4deg, #3d4a2a 4deg 8deg, #1a2114 8deg 12deg)',
      face: 'radial-gradient(circle at 45% 40%, #4a5a30 0%, #2c3820 55%, #161c12 100%)',
      pointer: 'bg-[#eaffc7] shadow-[0_0_4px_#a3e635]',
      collar: 'bg-gradient-to-tr from-[#263018] via-[#6b8442] to-[#161c12]',
      centerRing: 'border-[#84cc16]',
      tick: '#a3e635',
    },
    kurzweil: {
      knurl: 'repeating-conic-gradient(#240f14 0deg 4deg, #5a2630 4deg 8deg, #2d1218 8deg 12deg)',
      face: 'radial-gradient(circle at 45% 40%, #6b2a36 0%, #421922 55%, #200c11 100%)',
      pointer: 'bg-[#ffe0e6] shadow-[0_0_4px_#fb7185]',
      collar: 'bg-gradient-to-tr from-[#3d161d] via-[#933344] to-[#200c11]',
      centerRing: 'border-[#f43f5e]',
      tick: '#fb7185',
    },
    dwgs: {
      knurl: 'repeating-conic-gradient(#0f1a24 0deg 4deg, #2a4a64 4deg 8deg, #142230 8deg 12deg)',
      face: 'radial-gradient(circle at 45% 40%, #355a78 0%, #203a50 55%, #101e2a 100%)',
      pointer: 'bg-[#dff4ff] shadow-[0_0_4px_#38bdf8]',
      collar: 'bg-gradient-to-tr from-[#183044] via-[#4a86b0] to-[#101e2a]',
      centerRing: 'border-[#38bdf8]',
      tick: '#38bdf8',
    },
    linn: {
      knurl: 'repeating-conic-gradient(#151515 0deg 3deg, #3a3a3a 3deg 6deg, #1d1d1d 6deg 9deg)',
      face: 'radial-gradient(circle at 45% 40%, #444 0%, #282828 55%, #141414 100%)',
      pointer: 'bg-[#f5f5f5] shadow-[0_0_3px_#fff]',
      collar: 'bg-gradient-to-tr from-[#222] via-[#5a5a5a] to-[#111]',
      centerRing: 'border-[#9a9a9a]',
      tick: '#d4d4d4',
    },
  }[variant];

  const formattedValue = displayFormatter
    ? displayFormatter(value)
    : `${Number(value.toFixed(1))}${unit}`;

  // 9 Perimeter tick markings along 270 degree arc
  const ticks = [-135, -101.25, -67.5, -33.75, 0, 33.75, 67.5, 101.25, 135];

  return (
    <div className="flex flex-col items-center gap-1 select-none group">
      {/* Label */}
      <span className="font-plate text-[12px] tracking-wider uppercase text-[#a9b3bc] group-hover:text-[#e5e5dd] transition-colors truncate max-w-[124px] text-center">
        {label}
      </span>

      {/* Assembly Frame with Perimeter Tick Marks */}
      <div
        role="slider"
        tabIndex={0}
        aria-label={label}
        aria-valuemin={min}
        aria-valuemax={max}
        aria-valuenow={Number(value.toFixed(3))}
        aria-valuetext={formattedValue}
        className={`relative ${sizeDimensions.box} flex items-center justify-center cursor-ns-resize rounded-full focus-visible:outline-none focus-visible:ring-2 focus-visible:ring-[#c69a58] focus-visible:ring-offset-2 focus-visible:ring-offset-[#121417]`}
        onPointerDown={handlePointerDown}
        onPointerMove={handlePointerMove}
        onPointerUp={handlePointerUp}
        onDoubleClick={handleDoubleClick}
        onWheel={handleWheel}
        onKeyDown={handleKeyDown}
        onFocus={() => setIsFocused(true)}
        onBlur={() => setIsFocused(false)}
        title={`${label}: ${formattedValue} (Drag, wheel, or arrow keys. Shift for fine. Home/End min/max. Enter resets.)`}
      >
        {/* Upgrade 1: Live floating value pill while dragging or focused */}
        {(isDragging || isFocused) && (
          <div className="absolute -top-6 left-1/2 -translate-x-1/2 z-40 px-1.5 py-0.5 rounded bg-[#0c0e12]/95 border border-[#c69a58] text-[#f5ebd7] font-tech text-[12px] font-bold whitespace-nowrap shadow-[0_4px_12px_rgba(0,0,0,0.9)] pointer-events-none">
            {formattedValue}
          </div>
        )}

        {/* Upgrade 2: Default-value reset marker dot */}
        <div className="absolute inset-0 pointer-events-none flex items-center justify-center">
          <div
            className="absolute w-1 h-1 rounded-full bg-[#c69a58]/70"
            style={{
              transform: `rotate(${resetAngle}deg) translateY(-${size === 'sm' ? 18 : size === 'md' ? 22 : 27}px)`,
            }}
          />
        </div>

        {/* Subtle radial perimeter ticks */}
        <div className="absolute inset-0 pointer-events-none flex items-center justify-center">
          {ticks.map((tickAngle, i) => {
            const isZero = i === 4;
            const isFilled = angle >= tickAngle;
            return (
              <div
                key={i}
                className="absolute w-[1.5px] h-[3px] rounded-full origin-bottom"
                style={{
                  transform: `rotate(${tickAngle}deg) translateY(-${size === 'sm' ? 16 : size === 'md' ? 20 : 25}px)`,
                  backgroundColor: isFilled ? variantStyles.tick : '#373c44',
                  boxShadow: isFilled ? '0 0 3px rgba(255,255,255,0.45)' : 'none',
                  height: isZero ? '4.5px' : '3px',
                }}
              />
            );
          })}
        </div>

        {/* Machined Knob Body with Knurled Teeth & Recessed Shadow */}
        <div
          className={`relative ${sizeDimensions.dial} rounded-full p-0.5 shadow-[0_5px_10px_rgba(0,0,0,0.85),0_1px_2px_rgba(0,0,0,0.9)] flex items-center justify-center ${
            isDragging ? 'ring-1 ring-[#c69a58]' : 'transition-all'
          }`}
          style={{
            background: variantStyles.knurl,
          }}
        >
          {/* Inner Machined Brushed Face */}
          <div
            className="w-full h-full rounded-full relative flex items-center justify-center border border-black/80 shadow-[inset_0_1px_1px_rgba(255,255,255,0.3),inset_0_-2px_4px_rgba(0,0,0,0.8)]"
            style={{
              background: variantStyles.face,
            }}
          >
            {/* Rotating Rotor */}
            <div
              className={`w-full h-full rounded-full relative flex items-center justify-center ${
                isDragging ? '' : 'transition-transform duration-75'
              }`}
              style={{ transform: `rotate(${angle}deg)` }}
            >
              {/* Ultra-crisp pointer notch with tip */}
              <div
                className={`absolute top-0.5 w-[2px] h-[38%] rounded-full ${variantStyles.pointer}`}
              />

              {/* Concentric Center Bevel Cap */}
              <div
                className={`w-[48%] h-[48%] rounded-full ${variantStyles.collar} shadow-[inset_0_1px_2px_rgba(255,255,255,0.4),0_1px_3px_rgba(0,0,0,0.8)] border ${variantStyles.centerRing} flex items-center justify-center`}
              >
                <div className="w-1.5 h-1.5 rounded-full bg-[#111215] border border-black/80" />
              </div>
            </div>
          </div>
        </div>
      </div>

      {/* Numeric Readout Badge */}
      <span className="font-tech text-[12px] tabular-nums text-[#e5e5dd]/90 bg-[#121417] px-1 py-0.5 rounded border border-[#2c3036] shadow-inner text-center min-w-[36px] truncate">
        {formattedValue}
      </span>
    </div>
  );
};
