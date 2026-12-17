import type { PadState } from '../../types/protocol';
import { nextCommitTarget } from '../../lib/chop';
import { bankColor } from '../controls/Pad';
import { bankOffset, isBank } from '../../lib/pads';

interface BankPadStripProps {
  bank: string;
  pads: PadState[];
  /** Local pad index (0–15) where the next commit starts. */
  commitStart: number;
  /** How many slices the next commit will write. */
  commitCount: number;
  onSelectPad: (pad: number) => void;
}

/**
 * Shows the 16 pads of the commit bank that is selected on the Commit to pads
 * card, so switching bank A → B → C immediately reveals what lives there.
 * Pads inside the pending commit range are outlined; the count itself lives on
 * the Assign button.
 */
export function BankPadStrip({ bank, pads, commitStart, commitCount, onSelectPad }: BankPadStripProps) {
  const label = isBank(bank) ? bank : 'A';
  const offset = bankOffset(label);
  const next = nextCommitTarget(label, commitStart, commitCount);
  const nextName = `${next.bank}${String(next.startPad + 1).padStart(2, '0')}`;

  return (
    <div className="flex shrink-0 flex-col gap-1">
      <div className="flex items-center gap-2 px-0.5">
        <span className="silkscreen text-[10px] text-[var(--mpc-faint)]">bank {label} pads</span>
        <div className="etched-line flex-1" />
        {commitCount > 0 && (
          <span
            className="font-mono-tech text-[10px] text-[var(--mpc-faint)]"
            title="Where the next explicit Build lands"
          >
            next Build → {nextName}
          </span>
        )}
      </div>
      <div className="flex gap-1">
        {Array.from({ length: 16 }, (_, local) => {
          const index = offset + local;
          const slice = pads[index]?.sliceIndex ?? null;
          const inCommitRange =
            commitCount > 0 && local >= commitStart && local < Math.min(16, commitStart + commitCount);
          const padLabel = `${label}${String(local + 1).padStart(2, '0')}`;
          return (
            <button
              key={index}
              type="button"
              onClick={() => onSelectPad(index)}
              title={`${padLabel} · ${slice === null ? 'empty' : `slice ${String(slice + 1).padStart(2, '0')}`}`}
              aria-label={`${padLabel} ${slice === null ? 'empty' : `slice ${slice + 1}`}`}
              className="relative flex h-9 min-w-0 flex-1 flex-col items-center justify-center rounded-[4px] px-0.5 transition-colors"
              style={{
                background: slice === null ? 'var(--s-inset)' : 'var(--s-control)',
                border: `1px solid ${
                  inCommitRange ? 'var(--a-line)' : `color-mix(in srgb, ${bankColor(index)} 42%, transparent)`
                }`,
                boxShadow: inCommitRange
                  ? 'inset 0 0 0 1px var(--a-dim), 0 0 8px rgba(229,166,63,0.12)'
                  : 'inset 0 1px 0 var(--seam-hi)',
              }}
            >
              <span className="font-mono-tech text-[8px] leading-none text-[var(--mpc-faint)]">{padLabel}</span>
              <span
                className="mt-1 font-mono-tech text-[10px] leading-none tnum"
                style={{ color: slice === null ? 'var(--t-dim)' : 'var(--t-white)' }}
              >
                {slice === null ? '—' : String(slice + 1).padStart(2, '0')}
              </span>
            </button>
          );
        })}
      </div>
    </div>
  );
}
