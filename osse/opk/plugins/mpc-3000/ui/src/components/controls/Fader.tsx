import { useCallback, useRef, useState } from 'react';
import { PARAM_BY_ID, denormalise, formatParam } from '../../types/protocol';
import { engineActions } from '../../hooks/useEngine';
import { useEngineState } from '../../state/store';
import { clamp } from '../../lib/format';

/**
 * Horizontal hardware fader bound to a protocol parameter. The compact variant
 * is used by the FX rack faceplates; the full variant suits larger mix controls.
 */
export function ParamFader({ id, compact = false }: { id: string; compact?: boolean }) {
  const spec = PARAM_BY_ID[id];
  const norm = useEngineState((s) => s.params[id] ?? 0);
  const trackRef = useRef<HTMLDivElement | null>(null);
  const [dragging, setDragging] = useState(false);

  const setFromClientX = useCallback(
    (clientX: number) => {
      const track = trackRef.current;
      if (!track) return;
      const rect = track.getBoundingClientRect();
      if (rect.width <= 0) return;
      engineActions.setParamNormalised(id, clamp((clientX - rect.left) / rect.width, 0, 1));
    },
    [id],
  );

  if (!spec) {
    return <div className="text-[11px] text-[var(--mpc-danger)]">unknown param {id}</div>;
  }

  const display = formatParam(spec, denormalise(spec, norm));
  const compactLabel = spec.label
    .replace('Comp Thr', 'Thresh')
    .replace('Downsample', 'Down')
    .replace('Feedback', 'Fdbk')
    .replace('Ceiling', 'Ceil');

  return (
    <div className="w-full">
      {compact ? (
        <div className="mb-0.5 truncate text-[8px] font-medium uppercase tracking-wider text-[var(--mpc-faint)]" title={spec.label}>
          {compactLabel}
        </div>
      ) : (
        <div className="mb-1 flex items-baseline justify-between">
          <span className="truncate text-[11px] font-medium uppercase tracking-wider text-[var(--mpc-faint)]" title={spec.label}>
            {spec.label}
          </span>
          <span
            className={[
              'shrink-0 font-mono-tech text-[11px] tnum',
              dragging ? 'text-[var(--mpc-text)]' : 'text-[var(--mpc-muted)]',
            ].join(' ')}
          >
            {display}
          </span>
        </div>
      )}

      <div
        role="slider"
        tabIndex={0}
        aria-label={spec.label}
        aria-valuenow={Math.round(norm * 100)}
        aria-valuemin={0}
        aria-valuemax={100}
        aria-valuetext={display}
        className={[
          'relative flex w-full cursor-ew-resize touch-none select-none items-center outline-none focus-visible:ring-2 focus-visible:ring-[var(--mpc-accent)]/50',
          compact ? 'h-4' : 'h-8',
        ].join(' ')}
        onPointerDown={(event) => {
          event.currentTarget.setPointerCapture(event.pointerId);
          setDragging(true);
          engineActions.beginGesture(id);
          setFromClientX(event.clientX);
        }}
        onPointerMove={(event) => {
          if (!dragging) return;
          setFromClientX(event.clientX);
        }}
        onPointerUp={(event) => {
          if (!dragging) return;
          setDragging(false);
          event.currentTarget.releasePointerCapture(event.pointerId);
          engineActions.endGesture(id);
        }}
        onPointerCancel={() => {
          setDragging(false);
          engineActions.endGesture(id);
        }}
        onKeyDown={(event) => {
          if (event.key === 'ArrowRight' || event.key === 'ArrowUp') {
            event.preventDefault();
            engineActions.setParamNormalised(id, clamp(norm + (event.shiftKey ? 0.002 : 0.02), 0, 1));
          }
          if (event.key === 'ArrowLeft' || event.key === 'ArrowDown') {
            event.preventDefault();
            engineActions.setParamNormalised(id, clamp(norm - (event.shiftKey ? 0.002 : 0.02), 0, 1));
          }
        }}
        onDoubleClick={() => engineActions.setParamNormalised(id, spec.bipolar ? 0.5 : 0)}
      >
        <div
          ref={trackRef}
          className={[
            'relative w-full overflow-hidden rounded-sm border border-black/55 bg-[var(--mpc-bg)] shadow-[inset_0_2px_4px_rgba(0,0,0,0.75),0_1px_0_rgba(255,255,255,0.05)]',
            compact ? 'h-1.5' : 'h-2.5',
          ].join(' ')}
        >
          <div
            className="h-full rounded-[1px]"
            style={{
              width: `${norm * 100}%`,
              background: 'linear-gradient(180deg, rgba(232,163,61,0.9) 0%, rgba(232,163,61,0.55) 100%)',
              boxShadow: norm > 0 ? '0 0 8px rgba(232,163,61,0.3)' : undefined,
            }}
          />
          <div className="pointer-events-none absolute inset-x-0 top-0 h-px bg-white/10" />
        </div>

        {!compact && (
          <div className="pointer-events-none absolute inset-x-0 bottom-0 flex justify-between px-0.5">
            {Array.from({ length: 11 }, (_, index) => (
              <span
                key={index}
                aria-hidden
                className="h-1 w-px"
                style={{
                  backgroundColor:
                    index <= Math.round(norm * 10) ? 'rgba(232,163,61,0.55)' : 'rgba(255,255,255,0.1)',
                }}
              />
            ))}
          </div>
        )}

        <div
          aria-hidden
          className={[
            'pointer-events-none absolute top-1/2 -translate-x-1/2 -translate-y-1/2',
            compact ? 'h-3.5 w-2.5' : 'h-6 w-4',
          ].join(' ')}
          style={{ left: `${norm * 100}%` }}
        >
          <div
            className={[
              'relative h-full w-full border border-black/60',
              compact ? 'rounded-[1px]' : 'rounded-[3px]',
            ].join(' ')}
            style={{
              background: 'var(--s-control)',
              boxShadow:
                'inset 0 1px 0 var(--seam-hi), inset 0 -1px 0 var(--seam-lo), 0 2px 4px rgba(0,0,0,0.45)',
            }}
          >
            <div className="absolute inset-x-[2px] top-1/2 h-px -translate-y-1/2 bg-[var(--a)]" />
          </div>
        </div>
      </div>

      {compact && (
        <div
          className={[
            'mt-0.5 truncate text-[8px] font-mono-tech tnum',
            dragging ? 'text-[var(--mpc-text)]' : 'text-[var(--mpc-muted)]',
          ].join(' ')}
        >
          {display}
        </div>
      )}
    </div>
  );
}

/** Compact vertical fader used by graphic-EQ style faceplates. */
export function ParamVFader({ id }: { id: string }) {
  const spec = PARAM_BY_ID[id];
  const norm = useEngineState((s) => s.params[id] ?? 0);
  const trackRef = useRef<HTMLDivElement | null>(null);
  const [dragging, setDragging] = useState(false);

  const setFromClientY = useCallback(
    (clientY: number) => {
      const track = trackRef.current;
      if (!track) return;
      const rect = track.getBoundingClientRect();
      if (rect.height <= 0) return;
      engineActions.setParamNormalised(id, clamp(1 - (clientY - rect.top) / rect.height, 0, 1));
    },
    [id],
  );

  if (!spec) {
    return <div className="text-[11px] text-[var(--mpc-danger)]">unknown param {id}</div>;
  }

  const display = formatParam(spec, denormalise(spec, norm));

  return (
    <div className="flex w-8 flex-col items-center gap-0.5">
      <span className="w-full truncate text-center text-[8px] font-medium uppercase tracking-wider text-[var(--mpc-faint)]" title={spec.label}>
        {spec.label}
      </span>
      <div
        role="slider"
        tabIndex={0}
        aria-label={spec.label}
        aria-valuenow={Math.round(norm * 100)}
        aria-valuemin={0}
        aria-valuemax={100}
        aria-valuetext={display}
        className="relative h-9 w-6 cursor-ns-resize touch-none select-none outline-none focus-visible:ring-2 focus-visible:ring-[var(--mpc-accent)]/50"
        onPointerDown={(event) => {
          event.currentTarget.setPointerCapture(event.pointerId);
          setDragging(true);
          engineActions.beginGesture(id);
          setFromClientY(event.clientY);
        }}
        onPointerMove={(event) => {
          if (!dragging) return;
          setFromClientY(event.clientY);
        }}
        onPointerUp={(event) => {
          if (!dragging) return;
          setDragging(false);
          event.currentTarget.releasePointerCapture(event.pointerId);
          engineActions.endGesture(id);
        }}
        onPointerCancel={() => {
          setDragging(false);
          engineActions.endGesture(id);
        }}
        onKeyDown={(event) => {
          if (event.key === 'ArrowUp' || event.key === 'ArrowRight') {
            event.preventDefault();
            engineActions.setParamNormalised(id, clamp(norm + (event.shiftKey ? 0.002 : 0.02), 0, 1));
          }
          if (event.key === 'ArrowDown' || event.key === 'ArrowLeft') {
            event.preventDefault();
            engineActions.setParamNormalised(id, clamp(norm - (event.shiftKey ? 0.002 : 0.02), 0, 1));
          }
        }}
        onDoubleClick={() => engineActions.setParamNormalised(id, spec.bipolar ? 0.5 : 0)}
      >
        <div
          ref={trackRef}
          className="absolute left-1/2 top-0 h-full w-1.5 -translate-x-1/2 overflow-hidden rounded-sm border border-black/50 bg-[var(--mpc-bg)] shadow-[inset_0_1px_3px_rgba(0,0,0,0.7)]"
        >
          <div
            className="absolute inset-x-0 top-0"
            style={{
              height: `${norm * 100}%`,
              background: 'linear-gradient(180deg, rgba(232,163,61,0.4), rgba(232,163,61,0.75))',
            }}
          />
        </div>
        <div
          aria-hidden
          className="pointer-events-none absolute left-1/2 h-3 w-4 -translate-x-1/2 rounded-[1px] border border-black/60"
          style={{
            top: `calc(${(1 - norm) * 100}% - 6px)`,
            background: 'var(--s-control)',
            boxShadow: 'inset 0 1px 0 var(--seam-hi), 0 1px 3px rgba(0,0,0,0.45)',
          }}
        />
      </div>
      <span
        className={[
          'w-full truncate text-center font-mono-tech text-[8px] tnum',
          dragging ? 'text-[var(--mpc-text)]' : 'text-[var(--mpc-muted)]',
        ].join(' ')}
      >
        {display}
      </span>
    </div>
  );
}
