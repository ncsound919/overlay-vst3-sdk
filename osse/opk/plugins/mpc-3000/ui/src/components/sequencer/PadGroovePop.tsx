import { useEffect, useState, type ReactNode } from 'react';
import {
  clampGroove,
  nudgeBeatsToTicks,
  nudgeTicksToBeats,
  NUDGE_RANGE_BEATS,
  SWING_MAX,
  SWING_MIN,
  TICKS_PER_BEAT,
  type PadGroove,
} from '../../lib/padGroove';

/**
 * Quick groove popup for one step row: swing + nudge knobs plus the three
 * actions you need without leaving the grid (audition, add sound, erase row).
 * Controlled by PerformanceWorkspace; all state stays in the caller.
 */
const SWING_PRESETS = [54, 58, 61];

export function PadGroovePop({
  label,
  groove,
  onChange,
  onAudition,
  onAddSound,
  onEraseRow,
  onClearPad,
  onOpenFx,
  onClose,
  lastSoundName,
  onReloadLast,
  showSoundActions = true,
  showAudition = true,
  children,
  minimal = false,
}: {
  label: string;
  groove: PadGroove;
  onChange: (next: PadGroove) => void;
  onAudition: () => void;
  onAddSound: () => void;
  onEraseRow: () => void;
  onClearPad: () => void;
  onOpenFx: () => void;
  onClose: () => void;
  /** Last sample loaded onto this pad (from per-pad memory). */
  lastSoundName?: string | null;
  /** Reload the last sample without opening the browser. */
  onReloadLast?: () => void;
  /** Hide pad-sound actions (program rows without a pad). Defaults true. */
  showSoundActions?: boolean;
  /** Hide the audition button (rows with no preview). Defaults true. */
  showAudition?: boolean;
  /** Extra mini-menu section (song program actions, session musician) above the knobs. */
  children?: ReactNode;
  /**
   * Bare audition menu (hosted VST rows): hides swing/nudge knobs and the
   * erase/clear/sound actions whose lanes would be no-ops. Keeps audition.
   */
  minimal?: boolean;
}) {
  const [swing, setSwing] = useState(groove.swing);
  const [ticks, setTicks] = useState(nudgeBeatsToTicks(groove.nudgeBeats));

  useEffect(() => {
    setSwing(groove.swing);
    setTicks(nudgeBeatsToTicks(groove.nudgeBeats));
  }, [groove.swing, groove.nudgeBeats]);

  const commitSwing = (v: number) => {
    const next = clampGroove({ swing: v, nudgeBeats: nudgeTicksToBeats(ticks) });
    setSwing(next.swing);
    onChange(next);
  };

  const commitNudgeTicks = (t: number) => {
    const next = clampGroove({ swing, nudgeBeats: nudgeTicksToBeats(t) });
    setTicks(nudgeBeatsToTicks(next.nudgeBeats));
    onChange(next);
  };

  // Hidden in bare audition menus (hosted VST rows): per-lane groove would
  // edit an empty shared lane, so only audition + navigation stay visible.
  const grooveSection = (
    <>
      <label className="mb-1 block font-mono-tech text-[10px] text-[var(--mpc-muted)]">
        <span className="flex items-center gap-1">
          <span>Swing <span className="tnum text-[var(--mpc-text)]">{Math.round(swing)}%</span></span>
          <span className="ml-auto flex gap-1">
            {SWING_PRESETS.map((p) => (
              <button
                key={p}
                type="button"
                onClick={() => commitSwing(p)}
                title={`MPC swing ${p}%`}
                aria-label={`Swing preset ${p} percent`}
                className={`rounded border px-1 py-px font-mono-tech text-[9px] ${Math.round(swing) === p ? 'border-[var(--mpc-accent)] text-[var(--mpc-accent)]' : 'border-[var(--mpc-border)] text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]'}`}
              >
                {p}
              </button>
            ))}
          </span>
        </span>
        <input
          type="range"
          aria-label={`${label} swing percent`}
          min={SWING_MIN}
          max={SWING_MAX}
          step={1}
          value={swing}
          onChange={(e) => commitSwing(Number(e.target.value))}
          className="w-full"
        />
      </label>
      {lastSoundName && (
        <div className="mb-2 flex items-center gap-1 font-mono-tech text-[10px] text-[var(--mpc-faint)]">
          <span className="truncate" title={lastSoundName}>last: {lastSoundName}</span>
          {onReloadLast && (
            <button type="button" onClick={onReloadLast} title="Reload the last sample onto this pad" className="ml-auto shrink-0 hardware-btn rounded px-1.5 py-0.5 text-[var(--mpc-accent)]">reload</button>
          )}
        </div>
      )}
      <label className="mb-2 block font-mono-tech text-[10px] text-[var(--mpc-muted)]">
        Nudge <span className="tnum text-[var(--mpc-text)]">{ticks > 0 ? `+${ticks}` : ticks} tk</span>
        <input
          type="range"
          aria-label={`${label} nudge ticks`}
          min={-NUDGE_RANGE_BEATS * TICKS_PER_BEAT}
          max={NUDGE_RANGE_BEATS * TICKS_PER_BEAT}
          step={1}
          value={ticks}
          onChange={(e) => commitNudgeTicks(Number(e.target.value))}
          onDoubleClick={() => commitNudgeTicks(0)}
          className="w-full"
        />
      </label>
    </>
  );

  return (
    <div
      role="dialog"
      aria-label={`Row groove ${label}`}
      className="absolute left-16 top-8 z-30 w-64 rounded-lg border border-[var(--mpc-border)] bg-[var(--mpc-panel,#1b1f24)] p-3 shadow-xl"
      onClick={(e) => e.stopPropagation()}
    >
      <div className="mb-2 flex items-center gap-2">
        <span className="silkscreen text-[10px] text-[var(--mpc-faint)]">row</span>
        <span className="font-mono-tech text-[11px] text-[var(--mpc-accent)]">{label}</span>
        <button
          type="button"
          aria-label="Close row groove"
          onClick={onClose}
          className="ml-auto hardware-btn rounded px-1.5 py-0.5 font-mono-tech text-[10px] text-[var(--mpc-muted)]"
        >
          ✕
        </button>
      </div>

      {children}

      {!minimal && grooveSection}

      <div className="flex flex-wrap gap-1">
        {showAudition && (
          <button type="button" onClick={onAudition} title="Hear this row" className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-muted)]">▶ Pad</button>
        )}
        {!minimal && showSoundActions && (
          <button type="button" onClick={onAddSound} title="Open browser to load a sound onto this pad" className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-accent)]">＋ Sound</button>
        )}
        {!minimal && (
        <button type="button" onClick={onEraseRow} title="Remove this row's steps from the pattern" className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-muted)]">Erase row</button>
        )}
        {!minimal && showSoundActions && (
          <button type="button" onClick={onClearPad} title="Unload the sample from this pad" className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-muted)]">Clear pad</button>
        )}
        <button type="button" onClick={onOpenFx} title="Open FX rack for this channel" className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-muted)]">FX →</button>
      </div>
    </div>
  );
}
