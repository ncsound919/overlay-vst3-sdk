// Visualizer — canvas spectrum + waveform — AGPL-3.0-or-later
//
// Reads the newest VisualFrame from a ref inside its own requestAnimationFrame
// loop: 30 Hz telemetry never re-renders React. When no engine is attached it
// draws a deterministic synthetic frame and says so.

import { useEffect, useRef } from "react";
import type { MutableRefObject } from "react";
import type { VisualFrame } from "selfsynth-ui-protocol";
import { syntheticFrame } from "../data/demo";

export interface VisualizerProps {
  frameRef: MutableRefObject<VisualFrame | null>;
  /** True when engine telemetry is arriving from the native host. */
  live: boolean;
}

const BAND_COUNT = 32;

export function Visualizer({ frameRef, live }: VisualizerProps) {
  const canvasRef = useRef<HTMLCanvasElement | null>(null);
  const liveRef = useRef(live);
  liveRef.current = live;

  useEffect(() => {
    const canvas = canvasRef.current;
    const ctx = canvas?.getContext("2d");
    if (!canvas || !ctx) {
      return;
    }

    const smooth = new Array<number>(BAND_COUNT).fill(0);
    const hold = new Array<number>(BAND_COUNT).fill(0);
    let raf = 0;
    let started = performance.now();

    const draw = (now: number) => {
      const seconds = (now - started) / 1000;
      const dpr = Math.min(2, window.devicePixelRatio || 1);
      const rect = canvas.getBoundingClientRect();
      const width = Math.max(1, rect.width);
      const height = Math.max(1, rect.height);
      const pixelWidth = Math.round(width * dpr);
      const pixelHeight = Math.round(height * dpr);

      if (canvas.width !== pixelWidth || canvas.height !== pixelHeight) {
        canvas.width = pixelWidth;
        canvas.height = pixelHeight;
      }
      ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
      ctx.clearRect(0, 0, width, height);

      const frame = liveRef.current ? frameRef.current : syntheticFrame(seconds);
      const bands = frame?.bands ?? [];
      const wave = frame?.wave ?? [];

      // ── background ──────────────────────────────────────────────────────
      const backdrop = ctx.createLinearGradient(0, 0, 0, height);
      backdrop.addColorStop(0, "#0b1019");
      backdrop.addColorStop(0.55, "#070a11");
      backdrop.addColorStop(1, "#05070c");
      ctx.fillStyle = backdrop;
      ctx.fillRect(0, 0, width, height);

      const padding = 10;
      const waveHeight = height * 0.26;
      const spectrumTop = padding + waveHeight + 6;
      const spectrumBottom = height - padding - 8;
      const spectrumHeight = Math.max(10, spectrumBottom - spectrumTop);

      // ── grid ────────────────────────────────────────────────────────────
      ctx.strokeStyle = "rgba(255,255,255,0.05)";
      ctx.lineWidth = 1;
      for (let line = 0; line <= 4; line += 1) {
        const y = spectrumTop + (spectrumHeight * line) / 4;
        ctx.beginPath();
        ctx.moveTo(padding, Math.round(y) + 0.5);
        ctx.lineTo(width - padding, Math.round(y) + 0.5);
        ctx.stroke();
      }
      for (let band = 4; band < BAND_COUNT; band += 4) {
        const x = padding + ((width - padding * 2) * band) / BAND_COUNT;
        ctx.beginPath();
        ctx.moveTo(Math.round(x) + 0.5, spectrumTop);
        ctx.lineTo(Math.round(x) + 0.5, spectrumBottom);
        ctx.stroke();
      }

      // ── spectrum ────────────────────────────────────────────────────────
      const innerWidth = width - padding * 2;
      const slot = innerWidth / BAND_COUNT;
      const barWidth = Math.max(2, slot * 0.66);

      const barGradient = ctx.createLinearGradient(0, spectrumBottom, 0, spectrumTop);
      barGradient.addColorStop(0, "rgba(245,196,81,0.55)");
      barGradient.addColorStop(0.45, "rgba(247,217,131,0.92)");
      barGradient.addColorStop(1, "rgba(34,211,238,0.92)");

      for (let band = 0; band < BAND_COUNT; band += 1) {
        const target = Math.max(0, Math.min(1, bands[band] ?? 0));
        smooth[band] += (target - smooth[band]) * (target > smooth[band] ? 0.55 : 0.12);
        const level = smooth[band];

        hold[band] = Math.max(level, hold[band] - 0.006);

        const x = padding + slot * band + (slot - barWidth) / 2;
        const barHeight = Math.max(1.5, level * spectrumHeight);
        const y = spectrumBottom - barHeight;

        ctx.fillStyle = barGradient;
        ctx.globalAlpha = 0.35 + 0.65 * level;
        ctx.beginPath();
        ctx.roundRect(x, y, barWidth, barHeight, [2, 2, 0, 0]);
        ctx.fill();

        if (hold[band] > 0.02) {
          const holdY = spectrumBottom - hold[band] * spectrumHeight;
          ctx.globalAlpha = 0.85;
          ctx.fillStyle = "#22d3ee";
          ctx.fillRect(x, Math.max(spectrumTop, holdY), barWidth, 2);
        }

        // faint reflection under the baseline
        ctx.globalAlpha = 0.1 + 0.12 * level;
        ctx.fillStyle = "#f5c451";
        ctx.beginPath();
        ctx.roundRect(x, spectrumBottom + 1, barWidth, Math.min(6, barHeight * 0.16), [
          0,
          0,
          2,
          2,
        ]);
        ctx.fill();
      }
      ctx.globalAlpha = 1;

      // ── waveform lane ───────────────────────────────────────────────────
      const centreY = padding + waveHeight * 0.5;
      const amplitude = waveHeight * 0.42;
      const points = wave.length || 1;

      ctx.beginPath();
      for (let index = 0; index < points; index += 1) {
        const x = padding + (innerWidth * index) / (points - 1 || 1);
        const sample = Math.max(-1, Math.min(1, wave[index] ?? 0));
        const y = centreY - sample * amplitude;
        if (index === 0) {
          ctx.moveTo(x, y);
        } else {
          ctx.lineTo(x, y);
        }
      }
      ctx.strokeStyle = "#22d3ee";
      ctx.lineWidth = 1.25;
      ctx.lineJoin = "round";
      ctx.shadowColor = "rgba(34,211,238,0.55)";
      ctx.shadowBlur = 9;
      ctx.stroke();
      ctx.shadowBlur = 0;

      // centre line
      ctx.strokeStyle = "rgba(255,255,255,0.08)";
      ctx.beginPath();
      ctx.moveTo(padding, centreY + 0.5);
      ctx.lineTo(width - padding, centreY + 0.5);
      ctx.stroke();

      // ── frequency ticks ─────────────────────────────────────────────────
      ctx.fillStyle = "rgba(246,247,249,0.42)";
      ctx.font = '8px "JetBrains Mono", monospace';
      ctx.textBaseline = "bottom";
      const ticks = [
        { label: "63", hz: 63 },
        { label: "250", hz: 250 },
        { label: "1k", hz: 1000 },
        { label: "4k", hz: 4000 },
        { label: "16k", hz: 16000 },
      ];
      for (const tick of ticks) {
        const position =
          Math.log(tick.hz / 40) / Math.log(16000 / 40);
        const x = padding + innerWidth * Math.max(0, Math.min(1, position));
        ctx.textAlign =
          position > 0.9 ? "right" : position < 0.05 ? "left" : "center";
        ctx.fillText(tick.label, x, height - 1);
      }
      ctx.textAlign = "left";

      raf = requestAnimationFrame(draw);
    };

    started = performance.now();
    raf = requestAnimationFrame(draw);
    return () => cancelAnimationFrame(raf);
  }, [frameRef]);

  return (
    <div className="ss-viz" data-testid="visualizer">
      <div className="ss-viz-head">
        <span className="ss-eyebrow">Spectrum</span>
        <span className={`ss-badge ${live ? "is-live" : "is-preview"}`}>
          <span className="ss-led" data-state={live ? "live" : "off"} />
          {live ? "ENGINE" : "PREVIEW"}
        </span>
      </div>
      <canvas ref={canvasRef} className="ss-viz-canvas" aria-label="Live spectrum and waveform" />
    </div>
  );
}
