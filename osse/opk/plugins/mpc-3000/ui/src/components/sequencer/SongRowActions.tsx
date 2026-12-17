import { useState } from 'react';

export interface SongSessionOpts {
  styleId: string;
  role: string;
  seed: number;
  take: boolean;
}

const STYLES = ['classic-melody', 'classic-chords', 'classic-arpeggio', 'classic-bass'] as const;
const ROLES = ['melody', 'counterline', 'chords', 'arpeggio', 'bass'] as const;

/**
 * Song program mini-menu: quick actions that skip workspace hops (select /
 * piano-roll / duplicate / quantize) plus the session-musician generator.
 * Rendered inside PadGroovePop above the swing/nudge knobs. Instrument rows
 * never reach this menu — clicking one opens its VST editor directly.
 */
export function SongRowActions({
  isActive,
  noteCount,
  onSelect,
  onOpenPianoRoll,
  onDuplicate,
  onQuantize,
  sourceId,
  onSession,
  sessionSummary,
  promote,
}: {
  isActive: boolean;
  noteCount: number;
  onSelect: () => void;
  onOpenPianoRoll: () => void;
  onDuplicate: () => void;
  onQuantize: () => void;
  /** Backing pattern id for session generation. */
  sourceId: string;
  onSession: (opts: SongSessionOpts) => void;
  sessionSummary: string | null;
  /** Latest take to comp; null hides the promote button. */
  promote: { n: number; onPromote: () => void } | null;
}) {
  const [styleId, setStyleId] = useState<string>(STYLES[0]);
  const [role, setRole] = useState<string>(ROLES[0]);
  const [seed, setSeed] = useState(7);

  return (
    <div className="mb-2 border-b border-[var(--mpc-border)] pb-2">
      <div className="mb-1 flex items-center gap-2 font-mono-tech text-[10px] text-[var(--mpc-faint)]">
        <span className="silkscreen text-[9px]">program</span>
        <span className="tnum">{noteCount} notes</span>
        {isActive && <span className="text-[var(--mpc-accent)]">● active</span>}
      </div>
      <div className="flex flex-wrap gap-1">
        {!isActive && (
          <button
            type="button"
            onClick={onSelect}
            title="Make this the active pattern without leaving Perform"
            className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-accent)]"
          >
            Select
          </button>
        )}
        <button
          type="button"
          onClick={onOpenPianoRoll}
          title="Edit this program in the piano roll"
          className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-muted)]"
        >
          Piano Roll
        </button>
        <button
          type="button"
          onClick={onDuplicate}
          title="Duplicate this program into a new pattern"
          className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-muted)]"
        >
          Duplicate
        </button>
        <button
          type="button"
          onClick={onQuantize}
          title="Quantize this whole program to 16ths at full strength"
          className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-muted)]"
        >
          Q 16ths
        </button>
      </div>
      <div className="mt-2">
        <div className="mb-1 font-mono-tech text-[10px] text-[var(--mpc-faint)]">session musician</div>
        <div className="flex flex-wrap items-center gap-1">
          <select
            aria-label="Session style"
            className="hardware-btn rounded px-1 py-1 font-mono-tech text-[10px] bg-transparent text-[var(--mpc-text)]"
            value={styleId}
            onChange={(e) => setStyleId(e.target.value)}
            title="Session style archetype"
          >
            {STYLES.map((s) => (
              <option key={s} value={s} style={{ color: '#111' }}>
                {s.replace('classic-', '')}
              </option>
            ))}
          </select>
          <select
            aria-label="Session role"
            className="hardware-btn rounded px-1 py-1 font-mono-tech text-[10px] bg-transparent text-[var(--mpc-text)]"
            value={role}
            onChange={(e) => setRole(e.target.value)}
            title="Generation role: how the generated lane behaves"
          >
            {ROLES.map((r) => (
              <option key={r} value={r} style={{ color: '#111' }}>
                {r}
              </option>
            ))}
          </select>
          <input
            type="number"
            aria-label="Session seed"
            min={0}
            max={9999}
            step={1}
            value={seed}
            onChange={(e) => setSeed(Math.max(0, Number(e.target.value) || 0))}
            className="w-14 rounded border border-[var(--mpc-border)] bg-[var(--mpc-bg)] px-1 py-0.5 font-mono-tech text-[10px] text-[var(--mpc-text)] focus-ring"
            title="Generation seed"
          />
          <button
            type="button"
            onClick={() => onSession({ styleId, role, seed, take: false })}
            title={`Generate session-player accompaniment from ${sourceId}`}
            className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-accent)]"
          >
            Session
          </button>
          <button
            type="button"
            onClick={() => onSession({ styleId, role, seed, take: true })}
            title="Generate another take as a separate lane"
            className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-muted)]"
          >
            Take
          </button>
        </div>
                  {promote && (
            <div className="mt-1">
              <button
                type="button"
                onClick={promote.onPromote}
                title="Copy the latest take into the generated lane and select it"
                className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-muted)]"
              >
                Promote take {promote.n}
              </button>
            </div>
          )}
          {sessionSummary && (
          <div className="mt-1 truncate font-mono-tech text-[10px] text-[var(--mpc-faint)]" title={sessionSummary}>
            {sessionSummary}
          </div>
        )}
      </div>
    </div>
  );
}
