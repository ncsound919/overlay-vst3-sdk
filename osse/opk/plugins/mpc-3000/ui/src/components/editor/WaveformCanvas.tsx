import { palette } from '../../lib/palette';
import { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import { engineActions } from '../../hooks/useEngine';
import { clamp, formatFramesAsClock } from '../../lib/format';
import type { PeakLevel } from '../../lib/peaks';
import type { SampleInfo, Slice } from '../../types/protocol';

export interface ViewRange {
  start: number;
  end: number;
}

export interface SelectionRange {
  start: number;
  end: number;
}

interface WaveformCanvasProps {
  sample: SampleInfo;
  peaks: PeakLevel | null;
  slices: Slice[];
  view: ViewRange;
  playheadFrame: number;
  selectedSlice: number | null;
  selection: SelectionRange | null;
  snapToZero?: boolean;
  onViewChange: (view: ViewRange) => void;
  onSelectSlice: (index: number | null) => void;
  onSelectionChange: (selection: SelectionRange | null) => void;
  /** Fired continuously during a boundary drag. */
  onPreviewSlices: (slices: Slice[]) => void;
  /** Fired once on pointer-up, or for add/remove. */
  onCommitSlices: (slices: Slice[]) => void;
  /** Optional: hear the slice under a simple click (no drag). */
  onAuditionSlice?: (index: number) => void;
}

const HIT_TOLERANCE_PX = 6;
const SLICE_BAND_PX = 18;
const MIN_SPAN_FRAMES = 256;

export function WaveformCanvas({
  sample,
  peaks,
  slices,
  view,
  playheadFrame,
  selectedSlice,
  selection,
  snapToZero = false,
  onViewChange,
  onSelectSlice,
  onSelectionChange,
  onPreviewSlices,
  onCommitSlices,
  onAuditionSlice,
}: WaveformCanvasProps) {
  const containerRef = useRef<HTMLDivElement | null>(null);
  const staticRef = useRef<HTMLCanvasElement | null>(null);
  const overlayRef = useRef<HTMLCanvasElement | null>(null);
  const [size, setSize] = useState({ width: 0, height: 0 });
  const [hover, setHover] = useState<{ x: number; frame: number } | null>(null);
  const [cursor, setCursor] = useState('crosshair');

  const playheadRef = useRef(playheadFrame);
  playheadRef.current = playheadFrame;

  const dragRef = useRef<{ index: number; slices: Slice[] } | null>(null);
  const selectionDragRef = useRef<{ anchor: number; moved: boolean; hit: number | null } | null>(null);
  const selEdgeDragRef = useRef<{ edge: 'start' | 'end'; origin: SelectionRange } | null>(null);
  const viewRef = useRef(view);
  viewRef.current = view;
  const selectionRef = useRef(selection);
  selectionRef.current = selection;
  const slicesRef = useRef(slices);
  slicesRef.current = slices;
  const onCommitSlicesRef = useRef(onCommitSlices);
  onCommitSlicesRef.current = onCommitSlices;
  const onAuditionSliceRef = useRef(onAuditionSlice);
  onAuditionSliceRef.current = onAuditionSlice;
  const onPreviewSlicesRef = useRef(onPreviewSlices);
  onPreviewSlicesRef.current = onPreviewSlices;
  const onSelectionChangeRef = useRef(onSelectionChange);
  onSelectionChangeRef.current = onSelectionChange;
  const sampleRef = useRef(sample);
  sampleRef.current = sample;
  const pendingZcRef = useRef<Map<string, number>>(new Map());
  const dragZcThrottleRef = useRef(0);

  // -- sizing ---------------------------------------------------------------
  useEffect(() => {
    const element = containerRef.current;
    if (!element) return;
    const observer = new ResizeObserver((entries) => {
      const rect = entries[0]?.contentRect;
      if (!rect) return;
      setSize({ width: Math.max(1, Math.floor(rect.width)), height: Math.max(1, Math.floor(rect.height)) });
    });
    observer.observe(element);
    return () => observer.disconnect();
  }, []);

  const frameToX = useCallback(
    (frame: number, width: number, range: ViewRange) =>
      ((frame - range.start) / Math.max(1, range.end - range.start)) * width,
    [],
  );

  const xToFrame = useCallback(
    (x: number, width: number, range: ViewRange) =>
      range.start + (x / Math.max(1, width)) * (range.end - range.start),
    [],
  );

  const snapFrame = useCallback(
    (frame: number) => {
      const f = Math.round(frame);
      if (!snapToZero) return f;
      if (!peaks || peaks.bucketCount <= 0) return Math.round(f / 512) * 512;
      const framesPerBucket = sample.frames / peaks.bucketCount;
      const center = clamp(Math.floor(f / framesPerBucket), 0, peaks.bucketCount - 1);
      const radius = 8;
      let best = f;
      let bestDist = Infinity;
      for (let d = 0; d <= radius; d++) {
        for (const sign of d === 0 ? [0] : [-1, 1]) {
          const b = center + sign * d;
          if (b < 0 || b >= peaks.bucketCount) continue;
          const i = b * peaks.channels;
          const minV = peaks.min[i] ?? 0;
          const maxV = peaks.max[i] ?? 0;
          if (minV <= 0 && maxV >= 0) {
            const candidate = Math.round(b * framesPerBucket);
            const dist = Math.abs(candidate - f);
            if (dist < bestDist) { bestDist = dist; best = candidate; }
          }
        }
        if (bestDist < Infinity && d > 2) break;
      }
      return bestDist < Infinity ? best : Math.round(f / 512) * 512;
    },
    [snapToZero, peaks, sample.frames],
  );

  // -- static layer ---------------------------------------------------------
  useEffect(() => {
    const canvas = staticRef.current;
    if (!canvas || size.width === 0) return;
    const dpr = window.devicePixelRatio || 1;
    canvas.width = Math.floor(size.width * dpr);
    canvas.height = Math.floor(size.height * dpr);
    canvas.style.width = `${size.width}px`;
    canvas.style.height = `${size.height}px`;

    const ctx = canvas.getContext('2d');
    if (!ctx) return;
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    ctx.clearRect(0, 0, size.width, size.height);

    const band = SLICE_BAND_PX;
    const mid = band + (size.height - band) / 2;
    const half = (size.height - band) / 2 - 8;

    // Backdrop depth
    const bg = ctx.createLinearGradient(0, 0, 0, size.height);
    bg.addColorStop(0, palette['panel']);
    bg.addColorStop(0.45, palette['panel']);
    bg.addColorStop(1, palette['bg']);
    ctx.fillStyle = bg;
    ctx.fillRect(0, 0, size.width, size.height);

    // Time ruler ticks
    const span = Math.max(1, view.end - view.start);
    const targetTicks = 10;
    const rawStep = span / targetTicks;
    const pow = Math.pow(10, Math.floor(Math.log10(rawStep)));
    const mult = rawStep / pow >= 5 ? 10 : rawStep / pow >= 2 ? 5 : rawStep / pow >= 1 ? 2 : 1;
    const tickStep = Math.max(1, mult * pow);
    const firstTick = Math.ceil(view.start / tickStep) * tickStep;
    ctx.strokeStyle = 'rgba(255,255,255,0.045)';
    ctx.fillStyle = 'rgba(181,176,166,0.55)';
    ctx.font = '9px "JetBrains Mono", monospace';
    ctx.textBaseline = 'bottom';
    for (let f = firstTick; f <= view.end; f += tickStep) {
      const x = Math.round(frameToX(f, size.width, view)) + 0.5;
      if (x < 0 || x > size.width) continue;
      ctx.beginPath();
      ctx.moveTo(x, band);
      ctx.lineTo(x, size.height);
      ctx.stroke();
      const sec = f / sample.sampleRate;
      const label = sec >= 60 ? `${Math.floor(sec / 60)}:${(sec % 60).toFixed(1).padStart(4, '0')}` : `${sec.toFixed(sec < 10 ? 2 : 1)}s`;
      ctx.fillText(label, x + 3, size.height - 2);
    }

    // Slice shading + selection tint
    slices.forEach((slice, index) => {
      const x0 = frameToX(slice.startFrame, size.width, view);
      const x1 = frameToX(slice.endFrame, size.width, view);
      if (x1 < 0 || x0 > size.width) return;
      if (index % 2 === 1) {
        ctx.fillStyle = 'rgba(255,255,255,0.015)';
        ctx.fillRect(x0, band, x1 - x0, size.height - band);
      }
      if (index === selectedSlice) {
        ctx.fillStyle = 'rgba(232,163,61,0.08)';
        ctx.fillRect(x0, band, x1 - x0, size.height - band);
        ctx.strokeStyle = 'rgba(232,163,61,0.18)';
        ctx.strokeRect(x0 + 0.5, band + 0.5, Math.max(0, x1 - x0 - 1), size.height - band - 1);
      }
    });

    // Zero line
    ctx.strokeStyle = 'rgba(255,255,255,0.07)';
    ctx.lineWidth = 1;
    ctx.beginPath();
    ctx.moveTo(0, mid + 0.5);
    ctx.lineTo(size.width, mid + 0.5);
    ctx.stroke();

    // Waveform
    if (peaks && peaks.bucketCount > 0) {
      const framesPerBucket = sample.frames / peaks.bucketCount;
      const channels = peaks.channels;
      for (let x = 0; x < size.width; x++) {
        const f0 = view.start + (x / size.width) * (view.end - view.start);
        const f1 = view.start + ((x + 1) / size.width) * (view.end - view.start);
        let b0 = Math.floor(f0 / framesPerBucket);
        let b1 = Math.ceil(f1 / framesPerBucket);
        b0 = clamp(b0, 0, peaks.bucketCount - 1);
        b1 = clamp(Math.max(b1, b0 + 1), 1, peaks.bucketCount);
        let lo = 0;
        let hi = 0;
        let rmsPeak = 0;
        for (let b = b0; b < b1; b++) {
          const i = b * channels;
          const minV = peaks.min[i];
          const maxV = peaks.max[i];
          if (minV < lo) lo = minV;
          if (maxV > hi) hi = maxV;
          const rmsV = peaks.rms[i];
          if (rmsV > rmsPeak) rmsPeak = rmsV;
        }
        const yTop = mid - (hi / 32767) * half;
        const yBottom = mid - (lo / 32767) * half;
        const height = Math.max(1, yBottom - yTop);
        ctx.fillStyle = 'rgba(181,176,166,0.82)';
        ctx.fillRect(x, yTop, 1, height);
        const rmsHeight = Math.max(0, (rmsPeak / 32767) * half);
        if (rmsHeight > 0.5) {
          ctx.fillStyle = 'rgba(232,163,61,0.38)';
          ctx.fillRect(x, mid - rmsHeight * 0.55, 1, rmsHeight * 1.1);
        }
      }
    }

    // Slice band
    const bandGrad = ctx.createLinearGradient(0, 0, 0, band);
    bandGrad.addColorStop(0, 'rgba(10,10,12,0.98)');
    bandGrad.addColorStop(1, 'rgba(8,8,10,0.95)');
    ctx.fillStyle = bandGrad;
    ctx.fillRect(0, 0, size.width, band);
    ctx.strokeStyle = 'rgba(255,255,255,0.06)';
    ctx.beginPath();
    ctx.moveTo(0, band + 0.5);
    ctx.lineTo(size.width, band + 0.5);
    ctx.stroke();

    if (selection && selection.end > selection.start) {
      const sx0 = frameToX(selection.start, size.width, view);
      const sx1 = frameToX(selection.end, size.width, view);
      ctx.fillStyle = 'rgba(106,176,255,0.12)';
      ctx.fillRect(sx0, band, sx1 - sx0, size.height - band);
      ctx.strokeStyle = 'rgba(106,176,255,0.55)';
      ctx.lineWidth = 1;
      ctx.strokeRect(sx0 + 0.5, band + 0.5, Math.max(0, sx1 - sx0 - 1), size.height - band - 1);
      for (const edgeX of [sx0, sx1]) {
        const ex = Math.round(edgeX);
        ctx.fillStyle = 'rgba(106,176,255,0.95)';
        ctx.fillRect(ex, band, 1, size.height - band);
        ctx.fillStyle = 'rgba(106,176,255,0.95)';
        ctx.fillRect(ex - 3, band, 7, 7);
        ctx.fillStyle = palette['panel'];
        ctx.fillRect(ex - 1, band + 2, 3, 1);
        ctx.fillRect(ex - 1, band + 4, 3, 1);
        ctx.fillStyle = 'rgba(106,176,255,0.95)';
        ctx.fillRect(ex - 3, size.height - 7, 7, 7);
      }
    }

    slices.forEach((slice, index) => {
      const x0 = frameToX(slice.startFrame, size.width, view);
      const x1 = frameToX(slice.endFrame, size.width, view);
      if (x1 >= 0 && x0 <= size.width) {
        const confidence = slice.confidence;
        const alpha = 0.28 + confidence * 0.55;
        ctx.fillStyle = `rgba(232,163,61,${alpha.toFixed(3)})`;
        ctx.fillRect(Math.max(0, x0) + 1, band - 6, Math.max(1, x1 - x0 - 2), 4);
      }
      if (x0 >= -8 && x0 <= size.width + 8) {
        const isSelected = index === selectedSlice;
        const bx = Math.round(x0) + 0.5;
        ctx.strokeStyle = isSelected ? 'rgba(243,194,116,1)' : 'rgba(232,163,61,0.55)';
        ctx.lineWidth = isSelected ? 2 : 1;
        ctx.beginPath();
        ctx.moveTo(bx, 0);
        ctx.lineTo(bx, size.height);
        ctx.stroke();
        // handle cap
        ctx.fillStyle = isSelected ? palette['ok'] : 'rgba(232,163,61,0.85)';
        ctx.fillRect(Math.round(x0) - 3, 0, 7, 7);
        ctx.fillStyle = palette['panel'];
        ctx.fillRect(Math.round(x0) - 1, 2, 3, 1);
        ctx.fillRect(Math.round(x0) - 1, 4, 3, 1);
        ctx.fillStyle = isSelected ? palette['ok'] : 'rgba(232,163,61,0.9)';
        ctx.font = '9px "JetBrains Mono", monospace';
        ctx.textBaseline = 'top';
        ctx.fillText(String(index + 1).padStart(2, '0'), Math.round(x0) + 6, 1);
      }
    });

    // End-cap marker
    const endX = frameToX(slices[slices.length - 1]?.endFrame ?? sample.frames, size.width, view);
    if (endX >= 0 && endX <= size.width) {
      ctx.strokeStyle = 'rgba(232,163,61,0.35)';
      ctx.setLineDash([3, 3]);
      ctx.beginPath();
      ctx.moveTo(endX + 0.5, 0);
      ctx.lineTo(endX + 0.5, size.height);
      ctx.stroke();
      ctx.setLineDash([]);
    }

    if (snapToZero) {
      ctx.fillStyle = 'rgba(232,163,61,0.8)';
      ctx.font = '9px "JetBrains Mono", monospace';
      ctx.textAlign = 'right';
      ctx.fillText('ZC', size.width - 6, 2);
      ctx.textAlign = 'left';
    }

    if (!peaks) {
      ctx.fillStyle = 'rgba(139,134,125,0.75)';
      ctx.font = '11px "Archivo Variable", sans-serif';
      ctx.textAlign = 'center';
      ctx.fillText('building peak cache…', size.width / 2, mid + 4);
      ctx.textAlign = 'left';
    }
  }, [peaks, slices, selectedSlice, selection, sample.frames, sample.sampleRate, size, view, frameToX, snapToZero]);

  // -- playhead overlay -----------------------------------------------------
  useEffect(() => {
    const canvas = overlayRef.current;
    if (!canvas || size.width === 0) return;
    const ctx = canvas.getContext('2d');
    if (!ctx) return;

    const dpr = window.devicePixelRatio || 1;
    canvas.width = Math.floor(size.width * dpr);
    canvas.height = Math.floor(size.height * dpr);
    canvas.style.width = `${size.width}px`;
    canvas.style.height = `${size.height}px`;

    let frameHandle = 0;
    const render = () => {
      frameHandle = requestAnimationFrame(render);
      ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
      ctx.clearRect(0, 0, size.width, size.height);

      const x = frameToX(playheadRef.current, size.width, viewRef.current);
      if (x < 0 || x > size.width) return;

      ctx.fillStyle = 'rgba(232,163,61,0.9)';
      ctx.fillRect(Math.round(x), 0, 1, size.height);
      ctx.beginPath();
      ctx.moveTo(Math.round(x) - 4, 0);
      ctx.lineTo(Math.round(x) + 4, 0);
      ctx.lineTo(Math.round(x), 5);
      ctx.closePath();
      ctx.fill();
    };

    render();
    return () => cancelAnimationFrame(frameHandle);
  }, [size, frameToX]);

  // -- wheel zoom / pan (native so preventDefault works) --------------------
  useEffect(() => {
    const element = containerRef.current;
    if (!element) return;

    const onWheel = (event: WheelEvent) => {
      event.preventDefault();
      const rect = element.getBoundingClientRect();
      const width = rect.width;
      const x = clamp(event.clientX - rect.left, 0, width);
      const range = viewRef.current;
      const span = Math.max(MIN_SPAN_FRAMES, range.end - range.start);

      if (event.shiftKey) {
        const delta = (event.deltaY / 400) * span;
        let start = range.start + delta;
        let end = range.end + delta;
        if (start < 0) {
          start = 0;
          end = span;
        }
        if (end > sample.frames) {
          end = sample.frames;
          start = Math.max(0, end - span);
        }
        onViewChange({ start, end });
        return;
      }

      const anchor = xToFrame(x, width, range);
      const factor = Math.exp(event.deltaY * 0.0015);
      const nextSpan = clamp(span * factor, MIN_SPAN_FRAMES, sample.frames);
      let start = anchor - (x / width) * nextSpan;
      let end = start + nextSpan;
      if (start < 0) {
        start = 0;
        end = nextSpan;
      }
      if (end > sample.frames) {
        end = sample.frames;
        start = Math.max(0, end - nextSpan);
      }
      onViewChange({ start, end });
    };

    element.addEventListener('wheel', onWheel, { passive: false });
    return () => element.removeEventListener('wheel', onWheel);
  }, [onViewChange, sample.frames, xToFrame]);

  // -- pointer interaction --------------------------------------------------
  const hitBoundary = useCallback(
    (x: number, width: number, range: ViewRange): number | null => {
      let best: { index: number; distance: number } | null = null;
      for (let index = 1; index < slices.length; index++) {
        const bx = frameToX(slices[index].startFrame, width, range);
        const distance = Math.abs(bx - x);
        if (distance <= HIT_TOLERANCE_PX && (!best || distance < best.distance)) {
          best = { index, distance };
        }
      }
      return best?.index ?? null;
    },
    [slices, frameToX],
  );

  const hitSelectionEdge = useCallback(
    (x: number, width: number, range: ViewRange): 'start' | 'end' | null => {
      const sel = selectionRef.current;
      if (!sel || sel.end <= sel.start) return null;
      const sx0 = frameToX(sel.start, width, range);
      const sx1 = frameToX(sel.end, width, range);
      const d0 = Math.abs(sx0 - x);
      const d1 = Math.abs(sx1 - x);
      const tol = HIT_TOLERANCE_PX + 2;
      if (d0 <= tol && d0 <= d1) return 'start';
      if (d1 <= tol) return 'end';
      return null;
    },
    [frameToX],
  );

  const handlePointerDown = useCallback(
    (event: React.PointerEvent<HTMLDivElement>) => {
      const rect = event.currentTarget.getBoundingClientRect();
      const x = event.clientX - rect.left;
      const selEdge = hitSelectionEdge(x, rect.width, viewRef.current);
      if (selEdge && selectionRef.current) {
        event.currentTarget.setPointerCapture(event.pointerId);
        selEdgeDragRef.current = { edge: selEdge, origin: { ...selectionRef.current } };
        return;
      }

      const boundary = hitBoundary(x, rect.width, viewRef.current);
      if (boundary !== null) {
        event.currentTarget.setPointerCapture(event.pointerId);
        dragRef.current = { index: boundary, slices: slices.map((s) => ({ ...s })) };
        onSelectSlice(boundary);
        return;
      }

      const frame = clamp(snapFrame(xToFrame(x, rect.width, viewRef.current)), 0, sample.frames);
      event.currentTarget.setPointerCapture(event.pointerId);
      const hit = slices.findIndex((s) => frame >= s.startFrame && frame < s.endFrame);
      selectionDragRef.current = { anchor: frame, moved: false, hit: hit >= 0 ? hit : null };
      onSelectSlice(hit >= 0 ? hit : null);
    },
    [hitBoundary, hitSelectionEdge, onSelectSlice, sample.frames, slices, snapFrame, xToFrame],
  );

  const handlePointerMove = useCallback(
    (event: React.PointerEvent<HTMLDivElement>) => {
      const rect = event.currentTarget.getBoundingClientRect();
      const x = event.clientX - rect.left;
      const frame = xToFrame(x, rect.width, viewRef.current);
      const selEdge = hitSelectionEdge(x, rect.width, viewRef.current);
      const boundary = hitBoundary(x, rect.width, viewRef.current);
      setHover({ x, frame: clamp(frame, 0, sample.frames) });
      setCursor(
        selEdgeDragRef.current || selEdge
          ? 'ew-resize'
          : boundary !== null
            ? 'ew-resize'
            : selectionDragRef.current
              ? 'col-resize'
              : 'crosshair',
      );

      const edgeDrag = selEdgeDragRef.current;
      if (edgeDrag) {
        const f = clamp(snapFrame(frame), 0, sample.frames);
        const cur = selectionRef.current ?? edgeDrag.origin;
        let start = cur.start;
        let end = cur.end;
        if (edgeDrag.edge === 'start') start = Math.min(f, end - 1);
        else end = Math.max(f, start + 1);
        start = clamp(start, 0, sample.frames - 1);
        end = clamp(end, start + 1, sample.frames);
        onSelectionChange({ start, end });
        if (snapToZero) {
          const now = performance.now();
          if (now - dragZcThrottleRef.current > 100) {
            dragZcThrottleRef.current = now;
            const target = edgeDrag.edge === 'start' ? 'selection.start' : 'selection.end';
            const zcFrame = edgeDrag.edge === 'start' ? start : end;
            pendingZcRef.current.set(target, zcFrame);
            engineActions.findZeroCrossing(zcFrame, 512, target);
          }
        }
        return;
      }

      const drag = dragRef.current;
      if (drag) {
        const previous = drag.slices[drag.index - 1];
        const current = drag.slices[drag.index];
        if (!previous || !current) return;
        const next = clamp(snapFrame(frame), previous.startFrame + 1, current.endFrame - 1);
        previous.endFrame = next;
        current.startFrame = next;
        onPreviewSlices(drag.slices.map((s) => ({ ...s })));
        if (snapToZero) {
          const now = performance.now();
          if (now - dragZcThrottleRef.current > 100) {
            dragZcThrottleRef.current = now;
            const target = `slice.boundary.${drag.index}`;
            pendingZcRef.current.set(target, next);
            engineActions.findZeroCrossing(next, 512, target);
          }
        }
        return;
      }

      const selDrag = selectionDragRef.current;
      if (selDrag) {
        const f = clamp(snapFrame(frame), 0, sample.frames);
        if (Math.abs(f - selDrag.anchor) > 2) selDrag.moved = true;
        if (selDrag.moved) {
          const start = Math.min(selDrag.anchor, f);
          const end = Math.max(selDrag.anchor, f);
          if (end > start) onSelectionChange({ start, end });
        }
      }
    },
    [hitBoundary, hitSelectionEdge, onPreviewSlices, onSelectionChange, sample.frames, snapFrame, xToFrame],
  );

  const handlePointerUp = useCallback(
    (event: React.PointerEvent<HTMLDivElement>) => {
      const edgeDrag = selEdgeDragRef.current;
      if (edgeDrag) {
        selEdgeDragRef.current = null;
        event.currentTarget.releasePointerCapture(event.pointerId);
        if (snapToZero && selectionRef.current) {
          const sel = selectionRef.current;
          const target = edgeDrag.edge === 'start' ? 'selection.start' : 'selection.end';
          const frame = edgeDrag.edge === 'start' ? sel.start : sel.end;
          pendingZcRef.current.set(target, frame);
          engineActions.findZeroCrossing(frame, 512, target);
        }
        return;
      }
      const drag = dragRef.current;
      if (drag) {
        dragRef.current = null;
        event.currentTarget.releasePointerCapture(event.pointerId);
        onCommitSlices(drag.slices.map((s) => ({ ...s })));
        if (snapToZero) {
          const frame = drag.slices[drag.index]?.startFrame;
          if (typeof frame === 'number') {
            const target = `slice.boundary.${drag.index}`;
            pendingZcRef.current.set(target, frame);
            engineActions.findZeroCrossing(frame, 512, target);
          }
        }
        return;
      }
      const selDrag = selectionDragRef.current;
      if (selDrag) {
        selectionDragRef.current = null;
        event.currentTarget.releasePointerCapture(event.pointerId);
        if (!selDrag.moved) {
          onSelectionChange(null);
          // Simple click on a slice: hear it immediately, no second click needed.
          if (selDrag.hit !== null) onAuditionSliceRef.current?.(selDrag.hit);
        } else if (snapToZero && selectionRef.current) {
          const sel = selectionRef.current;
          pendingZcRef.current.set('selection.start', sel.start);
          pendingZcRef.current.set('selection.end', sel.end);
          engineActions.findZeroCrossing(sel.start, 512, 'selection.start');
          engineActions.findZeroCrossing(sel.end, 512, 'selection.end');
        }
      }
    },
    [onCommitSlices, onSelectionChange, snapToZero],
  );

  const handleDoubleClick = useCallback(
    (event: React.MouseEvent<HTMLDivElement>) => {
      const rect = event.currentTarget.getBoundingClientRect();
      const x = event.clientX - rect.left;
      const boundary = hitBoundary(x, rect.width, viewRef.current);

      if (boundary !== null) {
        // Remove the boundary: the slice to its right is absorbed.
        const next = slices
          .filter((_, index) => index !== boundary)
          .map((slice, index) => ({ ...slice, index }));
        onCommitSlices(next);
        onSelectSlice(null);
        return;
      }

      const frame = clamp(snapFrame(xToFrame(x, rect.width, viewRef.current)), 1, sample.frames - 1);
      if (slices.length === 0) {
        const minGap = 512;
        if (frame <= minGap || frame >= sample.frames - minGap) return;
        const next: Slice[] = [
          { index: 0, startFrame: 0, endFrame: frame, confidence: 1 },
          { index: 1, startFrame: frame, endFrame: sample.frames, confidence: 1 },
        ];
        onCommitSlices(next);
        onSelectSlice(1);
        if (snapToZero) {
          const target = 'slice.boundary.1';
          pendingZcRef.current.set(target, frame);
          engineActions.findZeroCrossing(frame, 512, target);
        }
        return;
      }

      const hostIndex = slices.findIndex((s) => frame > s.startFrame && frame < s.endFrame);
      if (hostIndex < 0) return;

      const host = slices[hostIndex];
      const left: Slice = { ...host, endFrame: frame, confidence: 1 };
      const right: Slice = {
        index: hostIndex + 1,
        startFrame: frame,
        endFrame: host.endFrame,
        confidence: 1,
      };
      const next = [...slices.slice(0, hostIndex), left, right, ...slices.slice(hostIndex + 1)].map(
        (slice, index) => ({ ...slice, index }),
      );
      onCommitSlices(next);
      onSelectSlice(hostIndex + 1);
      if (snapToZero) {
        const boundaryIdx = hostIndex + 1;
        const target = `slice.boundary.${boundaryIdx}`;
        pendingZcRef.current.set(target, frame);
        engineActions.findZeroCrossing(frame, 512, target);
      }
    },
    [hitBoundary, onCommitSlices, onSelectSlice, sample.frames, slices, snapFrame, snapToZero, xToFrame],
  );

  useEffect(() => {
    const onZc = (ev: Event) => {
      const d = (ev as CustomEvent).detail as { frame?: number; snappedFrame?: number; target?: string } | undefined;
      if (!d || typeof d.snappedFrame !== 'number' || typeof d.target !== 'string') return;
      const pending = pendingZcRef.current.get(d.target);
      if (pending !== undefined && typeof d.frame === 'number' && Math.abs(pending - d.frame) > 1) return;
      pendingZcRef.current.delete(d.target);
      const smp = sampleRef.current;
      const snapped = clamp(Math.round(d.snappedFrame), 0, smp.frames);
      if (d.target === 'selection.start' || d.target === 'selection.end') {
        const sel = selectionRef.current;
        if (!sel) return;
        if (d.target === 'selection.start') {
          const start = Math.min(snapped, sel.end - 1);
          onSelectionChangeRef.current({ start: Math.max(0, start), end: sel.end });
        } else {
          const end = Math.max(snapped, sel.start + 1);
          onSelectionChangeRef.current({ start: sel.start, end: Math.min(smp.frames, end) });
        }
        return;
      }
      if (d.target.startsWith('slice.boundary.')) {
        const idx = Number(d.target.slice('slice.boundary.'.length));
        const drag = dragRef.current;
        const cur = drag && drag.index === idx ? drag.slices : slicesRef.current;
        if (!Number.isInteger(idx) || idx <= 0 || idx >= cur.length) return;
        const next = cur.map((s) => ({ ...s }));
        const prev = next[idx - 1];
        const curr = next[idx];
        if (!prev || !curr) return;
        const bound = clamp(snapped, prev.startFrame + 1, curr.endFrame - 1);
        prev.endFrame = bound;
        curr.startFrame = bound;
        if (drag && drag.index === idx) {
          drag.slices = next;
          onPreviewSlicesRef.current(next.map((s) => ({ ...s })));
        } else {
          onCommitSlicesRef.current(next);
        }
      }
    };
    window.addEventListener('mpc:zero-crossing', onZc as EventListener);
    return () => window.removeEventListener('mpc:zero-crossing', onZc as EventListener);
  }, []);

  return (
    <div
      ref={containerRef}
      className="waveform-display relative h-full w-full select-none overflow-hidden rounded-md"
      style={{ cursor }}
      onPointerDown={handlePointerDown}
      onPointerMove={handlePointerMove}
      onPointerUp={handlePointerUp}
      onPointerCancel={handlePointerUp}
      onPointerLeave={() => { setHover(null); setCursor('crosshair'); }}
      onDoubleClick={handleDoubleClick}
    >
      <div className="pointer-events-none absolute inset-x-0 top-0 z-[1] h-14 bg-gradient-to-b from-white/[0.025] to-transparent" />
      <canvas ref={staticRef} className="absolute inset-0" />
      <canvas ref={overlayRef} className="pointer-events-none absolute inset-0" />
      {hover && (
        <div
          className="pointer-events-none absolute top-6 z-10 -translate-x-1/2 rounded border border-[rgba(232,163,61,0.25)] bg-[rgba(10,14,18,0.92)] px-1.5 py-0.5 font-mono-tech text-[11px] text-[var(--mpc-muted)] shadow-lg"
          style={{ left: clamp(hover.x, 40, Math.max(40, size.width - 40)) }}
        >
          {formatFramesAsClock(Math.max(0, Math.round(hover.frame)), sample.sampleRate)}
        </div>
      )}
    </div>
  );
}

