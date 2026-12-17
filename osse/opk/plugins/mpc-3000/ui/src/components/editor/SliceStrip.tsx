import { ChevronLeft, ChevronRight } from 'lucide-react';
import { formatFramesAsClock } from '../../lib/format';
import type { PadState, SampleInfo, Slice } from '../../types/protocol';
import { bankColor } from '../controls/Pad';
import { bankOffset, padLabel } from '../../lib/pads';

interface SliceStripProps {
  sample: SampleInfo;
  slices: Slice[];
  selected: number | null;
  pads?: PadState[];
  /** Bank the strip reports pad assignments for (commit target). */
  bank?: string;
  onSelect: (index: number) => void;
  onAudition?: (index: number) => void;
  onRotate?: (direction: -1 | 1) => void;
}

export function SliceStrip({ sample, slices, selected, pads, bank = 'A', onSelect, onAudition, onRotate }: SliceStripProps) {
  const firstPad = bankOffset(bank);
  if (slices.length === 0) {
    return (
      <div className="instrument-panel-inset flex h-12 items-center justify-center rounded-md font-mono-tech text-[11px] text-[var(--mpc-faint)]">
        no slices
      </div>
    );
  }

  const root = selected !== null && selected >= 0 && selected < slices.length ? selected : 0;

  return (
    <div className="flex h-14 w-full items-stretch gap-1">
      <button
        type="button"
        onClick={() => onRotate?.(-1)}
        aria-label="Previous slice"
        title="Rotate root slice left"
        className="flex w-6 shrink-0 items-center justify-center rounded border border-[var(--mpc-border)] bg-[var(--mpc-panel-2)] text-[var(--mpc-muted)] transition-colors hover:border-[rgba(232,163,61,0.35)] hover:text-[var(--mpc-accent)]"
      >
        <ChevronLeft size={14} />
      </button>
      <div className="flex h-14 min-w-0 flex-1 gap-[3px]">
        {slices.map((slice, index) => {
          const duration = Math.max(1, slice.endFrame - slice.startFrame);
          const active = index === selected;
          const weak = slice.confidence < 0.7;
          const mappedPad = pads?.find(
            (p) => p.pad >= firstPad && p.pad < firstPad + 16 && p.sliceIndex === index,
          )?.pad;
          const mappedColor = mappedPad !== undefined ? bankColor(mappedPad) : null;

          return (
            <button
              key={slice.index}
              type="button"
              onClick={() => {
                onSelect(index);
                onAudition?.(index);
              }}
              title={`Slice ${index + 1} - ${formatFramesAsClock(duration, sample.sampleRate)} - ${Math.round(
                slice.confidence * 100,
              )}% confidence${mappedPad !== undefined ? ` - ${padLabel(mappedPad)}` : ''}${index === root ? ' - ROOT' : ''}`}
              style={{ flexGrow: duration, flexBasis: 0 }}
              className={[
                'group relative flex min-w-0 flex-col justify-between rounded border px-1.5 py-1 text-left transition-all duration-150',
                active
                  ? 'border-[var(--mpc-accent)] bg-[linear-gradient(180deg,rgba(232,163,61,0.18),rgba(232,163,61,0.08))] shadow-[inset_0_0_0_1px_rgba(232,163,61,0.15),0_0_12px_rgba(232,163,61,0.08)]'
                  : 'border-[var(--mpc-border)] bg-[linear-gradient(180deg,var(--mpc-elevated),var(--mpc-panel-2))] hover:border-[rgba(232,163,61,0.3)]',
              ].join(' ')}
            >
              <div className="flex items-center justify-between gap-1">
                <span className="font-mono-tech text-[11px] text-[var(--mpc-faint)]">
                  {String(index + 1).padStart(2, '0')}
                </span>
                {index === root && (
                  <span className="rounded bg-[rgba(232,163,61,0.18)] px-1 font-mono-tech text-[9px] uppercase leading-4 tracking-[0.08em] text-[var(--mpc-accent)]">
                    root
                  </span>
                )}
                {mappedPad !== undefined && index !== root && (
                  <span
                    className="rounded px-1 font-mono-tech text-[11px] leading-4"
                    style={{ color: mappedColor ?? 'var(--mpc-muted)', backgroundColor: 'rgba(0,0,0,0.22)' }}
                  >
                    {padLabel(mappedPad)}
                  </span>
                )}
              </div>
              <span className="truncate font-mono-tech text-[11px] text-[var(--mpc-muted)] tnum">
                {formatFramesAsClock(duration, sample.sampleRate)}
              </span>
              {weak && (
                <span
                  className="absolute right-1 bottom-1 h-1.5 w-1.5 rounded-full"
                  style={{ backgroundColor: 'var(--mpc-warn)' }}
                  title="low detector confidence"
                />
              )}
            </button>
          );
        })}
      </div>
      <button
        type="button"
        onClick={() => onRotate?.(1)}
        aria-label="Next slice"
        title="Rotate root slice right"
        className="flex w-6 shrink-0 items-center justify-center rounded border border-[var(--mpc-border)] bg-[var(--mpc-panel-2)] text-[var(--mpc-muted)] transition-colors hover:border-[rgba(232,163,61,0.35)] hover:text-[var(--mpc-accent)]"
      >
        <ChevronRight size={14} />
      </button>
    </div>
  );
}
