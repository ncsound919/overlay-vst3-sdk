import { palette } from '../../lib/palette';
import { useCallback, useEffect, useRef, useState } from 'react';
import { clamp } from '../../lib/format';
import type { PeakLevel } from '../../lib/peaks';
import type { SampleInfo, Slice } from '../../types/protocol';
import type { ViewRange } from './WaveformCanvas';

interface WaveformMinimapProps {
  sample: SampleInfo;
  peaks: PeakLevel | null;
  slices: Slice[];
  view: ViewRange;
  onViewChange: (view: ViewRange) => void;
}

export function WaveformMinimap({ sample, peaks, slices, view, onViewChange }: WaveformMinimapProps) {
  const ref = useRef<HTMLCanvasElement | null>(null);
  const wrapRef = useRef<HTMLDivElement | null>(null);
  const [width, setWidth] = useState(0);
  const dragRef = useRef<{ offset: number } | null>(null);

  useEffect(() => {
    const el = wrapRef.current;
    if (!el) return;
    const ro = new ResizeObserver((entries) => {
      const w = Math.floor(entries[0]?.contentRect.width ?? 0);
      if (w > 0) setWidth(w);
    });
    ro.observe(el);
    return () => ro.disconnect();
  }, []);

  useEffect(() => {
    const canvas = ref.current;
    if (!canvas || width === 0) return;
    const h = 44;
    const dpr = window.devicePixelRatio || 1;
    canvas.width = Math.floor(width * dpr);
    canvas.height = Math.floor(h * dpr);
    canvas.style.width = `${width}px`;
    canvas.style.height = `${h}px`;
    const ctx = canvas.getContext('2d');
    if (!ctx) return;
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    ctx.clearRect(0, 0, width, h);

    ctx.fillStyle = palette['bg'];
    ctx.fillRect(0, 0, width, h);

    const mid = h / 2;
    const half = h / 2 - 4;
    if (peaks && peaks.bucketCount > 0) {
      const framesPerBucket = sample.frames / peaks.bucketCount;
      for (let x = 0; x < width; x++) {
        const f0 = (x / width) * sample.frames;
        const f1 = ((x + 1) / width) * sample.frames;
        let b0 = Math.floor(f0 / framesPerBucket);
        let b1 = Math.ceil(f1 / framesPerBucket);
        b0 = clamp(b0, 0, peaks.bucketCount - 1);
        b1 = clamp(Math.max(b1, b0 + 1), 1, peaks.bucketCount);
        let lo = 0;
        let hi = 0;
        for (let b = b0; b < b1; b++) {
          const i = b * peaks.channels;
          if (peaks.min[i] < lo) lo = peaks.min[i];
          if (peaks.max[i] > hi) hi = peaks.max[i];
        }
        ctx.fillStyle = 'rgba(181,176,166,0.55)';
        ctx.fillRect(x, mid - (hi / 32767) * half, 1, Math.max(1, ((hi - lo) / 32767) * half));
      }
    }

    ctx.strokeStyle = 'rgba(232,163,61,0.25)';
    for (const s of slices) {
      const x = (s.startFrame / sample.frames) * width;
      ctx.beginPath();
      ctx.moveTo(x + 0.5, 0);
      ctx.lineTo(x + 0.5, h);
      ctx.stroke();
    }

    const x0 = (view.start / sample.frames) * width;
    const x1 = (view.end / sample.frames) * width;
    ctx.fillStyle = 'rgba(232,163,61,0.08)';
    ctx.fillRect(x0, 0, Math.max(2, x1 - x0), h);
    ctx.strokeStyle = 'rgba(232,163,61,0.7)';
    ctx.lineWidth = 1;
    ctx.strokeRect(x0 + 0.5, 0.5, Math.max(1, x1 - x0 - 1), h - 1);
  }, [peaks, sample.frames, slices, view, width]);

  const setViewFromClientX = useCallback(
    (clientX: number, offsetFrames = 0) => {
      const el = wrapRef.current;
      if (!el) return;
      const rect = el.getBoundingClientRect();
      const x = clamp(clientX - rect.left, 0, rect.width);
      const span = Math.max(256, view.end - view.start);
      let start = (x / rect.width) * sample.frames - span / 2 - offsetFrames;
      start = clamp(start, 0, Math.max(0, sample.frames - span));
      onViewChange({ start, end: Math.min(sample.frames, start + span) });
    },
    [onViewChange, sample.frames, view.end, view.start],
  );

  return (
    <div
      ref={wrapRef}
      className="instrument-panel-inset relative h-[44px] shrink-0 overflow-hidden rounded-md"
      onPointerDown={(e) => {
        const rect = e.currentTarget.getBoundingClientRect();
        const x = e.clientX - rect.left;
        const x0 = (view.start / sample.frames) * rect.width;
        const x1 = (view.end / sample.frames) * rect.width;
        const span = view.end - view.start;
        const frameAtX = (x / rect.width) * sample.frames;
        const offset = frameAtX >= x0 && frameAtX <= x1 ? frameAtX - (view.start + span / 2) : 0;
        dragRef.current = { offset };
        e.currentTarget.setPointerCapture(e.pointerId);
        setViewFromClientX(e.clientX, offset);
      }}
      onPointerMove={(e) => {
        if (!dragRef.current) return;
        setViewFromClientX(e.clientX, dragRef.current.offset);
      }}
      onPointerUp={(e) => {
        dragRef.current = null;
        e.currentTarget.releasePointerCapture(e.pointerId);
      }}
      onPointerCancel={() => { dragRef.current = null; }}
    >
      <canvas ref={ref} className="absolute inset-0" />
    </div>
  );
}
