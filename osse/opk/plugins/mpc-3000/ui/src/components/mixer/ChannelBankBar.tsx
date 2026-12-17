import type { MixerBank } from '../../lib/stripAccent';

/**
 * Bank pager for the console: eight strips per screen, the rest a click away.
 * Pure presentation — the bank maths lives in lib/stripAccent.
 */
export function ChannelBankBar({
  banks,
  current,
  liveCount,
  onSelect,
}: {
  banks: MixerBank[];
  current: number;
  liveCount: number;
  onSelect: (index: number) => void;
}) {
  return (
    <div className="mb-1 flex flex-wrap items-center gap-1 px-1 pb-1 font-mono-tech text-[10px]" role="group" aria-label="Channel bank">
      <span className="silkscreen mr-1 text-[9px] text-[var(--mpc-faint)]">bank</span>
      {banks.map((item) => (
        <button
          key={item.index}
          type="button"
          aria-pressed={current === item.index}
          onClick={() => onSelect(item.index)}
          title={item.allocated ? `Channels ${item.label}` : `Channels ${item.label} — engine has no channels here`}
          className={[
            'hardware-btn rounded px-2 py-0.5 text-[10px]',
            current === item.index
              ? 'hardware-btn-active text-[var(--mpc-console-paper-3)]'
              : item.allocated
                ? 'text-[var(--mpc-console-paper-2)]'
                : 'text-[var(--mpc-console-muted)] opacity-55',
          ].join(' ')}
        >
          {item.label}
        </button>
      ))}
      <span className="ml-1 text-[var(--mpc-console-muted)]">
        8 per bank · {liveCount} channel{liveCount === 1 ? '' : 's'} live
      </span>
    </div>
  );
}
