// MacroKnob.tsx — circular knob with drag / wheel / keyboard — AGPL-3.0-or-later
//
// All three interaction paths call the same internal `set()` function.
// Changes are propagated upward via `onChange`.

import { useCallback, useEffect, useRef, useState } from "react";

export interface MacroKnobProps {
  label: string;
  sublabel: string;
  value: number; // 0-100
  onChange: (value: number) => void;
}

function clamp(v: number, lo: number, hi: number) {
  return Math.min(hi, Math.max(lo, v));
}

export function MacroKnob({ label, sublabel, value, onChange }: MacroKnobProps) {
  const [local, setLocal] = useState(value);
  const localRef = useRef(local);
  localRef.current = local;

  // Sync from parent when it changes (e.g. snapshot update).
  useEffect(() => setLocal(value), [value]);

  const set = useCallback(
    (next: number) => {
      const clamped = clamp(next, 0, 100);
      setLocal(clamped);
      onChange(clamped);
    },
    [onChange],
  );

  const angle = -135 + (270 * local) / 100;

  // ── Drag ──────────────────────────────────────────────────────────────────
  const startRef = useRef<{ y: number; value: number } | null>(null);

  const onPointerDown = useCallback(
    (e: React.PointerEvent<HTMLDivElement>) => {
      e.preventDefault();
      (e.currentTarget as HTMLDivElement).focus();
      (e.currentTarget as HTMLDivElement).setPointerCapture(e.pointerId);
      startRef.current = { y: e.clientY, value: localRef.current };
    },
    [],
  );

  const onPointerMove = useCallback(
    (e: React.PointerEvent<HTMLDivElement>) => {
      if (!startRef.current) return;
      const delta = (startRef.current.y - e.clientY) * 0.9;
      set(startRef.current.value + delta);
    },
    [set],
  );

  const onPointerUp = useCallback(
    (e: React.PointerEvent<HTMLDivElement>) => {
      (e.currentTarget as HTMLDivElement).releasePointerCapture(e.pointerId);
      startRef.current = null;
    },
    [],
  );

  // ── Wheel ─────────────────────────────────────────────────────────────────
  const onWheel = useCallback(
    (e: WheelEvent) => {
      e.preventDefault();
      set(localRef.current + (e.deltaY < 0 ? 2 : -2));
    },
    [set],
  );

  const knobRef = useRef<HTMLDivElement | null>(null);
  useEffect(() => {
    const el = knobRef.current;
    if (!el) return;
    el.addEventListener("wheel", onWheel, { passive: false });
    return () => el.removeEventListener("wheel", onWheel);
  }, [onWheel]);

  // ── Keyboard ──────────────────────────────────────────────────────────────
  const onKeyDown = useCallback(
    (e: React.KeyboardEvent<HTMLDivElement>) => {
      const step = e.shiftKey ? 10 : 2;
      if (e.key === "ArrowUp" || e.key === "ArrowRight") {
        e.preventDefault();
        set(localRef.current + step);
      } else if (e.key === "ArrowDown" || e.key === "ArrowLeft") {
        e.preventDefault();
        set(localRef.current - step);
      } else if (e.key === "Home") {
        e.preventDefault();
        set(0);
      } else if (e.key === "End") {
        e.preventDefault();
        set(100);
      }
    },
    [set],
  );

  return (
    <div
      style={{
        display: "grid",
        justifyItems: "center",
        gap: 5,
        padding: "2px 0",
      }}
    >
      {/* Knob cap */}
      <div
        ref={knobRef}
        role="slider"
        tabIndex={0}
        aria-label={label}
        aria-valuemin={0}
        aria-valuemax={100}
        aria-valuenow={Math.round(local)}
        style={{
          position: "relative",
          width: 64,
          height: 64,
          borderRadius: "50%",
          border: "1px solid rgba(255,255,255,0.16)",
          background:
            "radial-gradient(circle at 50% 34%, #2c3444 0%, #171d29 55%, #0b0f16 100%)",
          boxShadow:
            "inset 0 1px 0 rgba(255,255,255,0.12), inset 0 -8px 14px rgba(0,0,0,0.45), 0 1px 2px rgba(0,0,0,0.5)",
          cursor: "ns-resize",
          touchAction: "none",
          outline: "none",
        }}
        onPointerDown={onPointerDown}
        onPointerMove={onPointerMove}
        onPointerUp={onPointerUp}
        onKeyDown={onKeyDown}
      >
        {/* Tick ring (CSS-only via inline SVG background would require unsafe
            markup; we replicate the repeating-conic-gradient via a tiny
            pseudo-element equivalent using a wrapping div instead) */}
        <TickRing />

        {/* Inner cap sheen */}
        <div
          aria-hidden
          style={{
            position: "absolute",
            inset: 6,
            borderRadius: "50%",
            border: "1px solid rgba(255,255,255,0.06)",
            background:
              "linear-gradient(180deg, rgba(255,255,255,0.05), rgba(255,255,255,0) 40%)",
            pointerEvents: "none",
          }}
        />

        {/* Pointer */}
        <div
          aria-hidden
          style={{
            position: "absolute",
            inset: 0,
            transform: `rotate(${angle}deg)`,
            transition: `transform var(--ss-duration-fast) var(--ss-ease)`,
          }}
        >
          <div
            style={{
              position: "absolute",
              left: "50%",
              top: 7,
              width: 2,
              height: 16,
              marginLeft: -1,
              borderRadius: 2,
              background: "var(--brand-gold-soft)",
              boxShadow: "0 0 6px rgba(245,196,81,0.4)",
            }}
          />
        </div>
      </div>

      <div
        style={{
          fontSize: 9,
          letterSpacing: "0.16em",
          color: "var(--ss-muted)",
          textTransform: "uppercase",
        }}
      >
        {label}
      </div>
      <div
        style={{
          fontFamily: "var(--ss-font-mono)",
          fontSize: 10,
          color: "var(--ss-ink)",
        }}
      >
        {Math.round(local)}%
      </div>
      <div
        style={{
          fontSize: 8,
          letterSpacing: "0.06em",
          color: "var(--ss-faint)",
          textTransform: "uppercase",
        }}
      >
        {sublabel}
      </div>
    </div>
  );
}

// The tick ring around the knob is purely decorative. We replicate the
// wireframe's repeating-conic-gradient + mask using an absolutely-positioned
// overlay div with an SVG data-URL background, cropped to the annular ring
// shape with a radial-gradient mask.
function TickRing() {
  return (
    <div
      aria-hidden
      style={{
        position: "absolute",
        inset: -8,
        borderRadius: "50%",
        background:
          "repeating-conic-gradient(from -135deg, rgba(246,247,249,0.22) 0deg 1.2deg, transparent 1.2deg 15deg)",
        WebkitMask:
          "radial-gradient(circle, transparent 0 69%, #000 70% 100%)",
        mask: "radial-gradient(circle, transparent 0 69%, #000 70% 100%)",
        pointerEvents: "none",
      }}
    />
  );
}
