import { noteAtCell, stepAtBeat, stepCount, STEP_GRID_BEATS } from '../../lib/steps';

/**
 * FL Channel Rack as a grid: one row per drum pad, one column per 16th step,
 * click toggles. Beat groups of 4 get a hair more separation so bars read at
 * a glance; the playhead column lights while the transport runs.
 */
export function StepGrid({
  notes,
  pitches,
  lengthBeats,
  rowLabel,
  currentBeat,
  playing,
  onToggle,
  gridBeats = STEP_GRID_BEATS,
  activePitch,
  soundingPitches,
  onRowOptions,
  onRowAudition,
  onRowErase,
  onRowDrop,
  getRowNotes,
  notePitchFor,
  rowTitleFor,
}: {
  notes: { id: string; pitch: number; startBeat: number; velocity: number; mute?: boolean }[];
  pitches: number[];
  lengthBeats: number;
  rowLabel: (pitch: number) => string;
  currentBeat: number;
  playing: boolean;
  onToggle: (pitch: number, startBeat: number) => void;
  gridBeats?: number;
  /** Pad selected on the perform surface: its row lights so both stay in sync. */
  activePitch?: number;
  /** Rows whose pad is sounding right now (pad hit, step audition, playback). */
  soundingPitches?: ReadonlySet<number>;
  /** Open the per-row swing/nudge popup (fast groove fix without leaving the grid). */
  onRowOptions?: (pitch: number) => void;
  /** Double-click a row header: hear the pad. */
  onRowAudition?: (pitch: number) => void;
  /** Alt+click a row header: erase the row's steps. */
  onRowErase?: (pitch: number) => void;
  /** Drop sample paths from the browser onto a row header to load its pad. */
  onRowDrop?: (pitch: number, paths: string[]) => void;
  /**
   * Multi-target mode (song programs): each row reads its own pattern's
   * notes instead of the shared `notes` array. Defaults to `notes`.
   */
  getRowNotes?: (pitch: number) => { id: string; pitch: number; startBeat: number; velocity: number; mute?: boolean }[];
  /** Note pitch looked up within a row; defaults to the row pitch. */
  notePitchFor?: (pitch: number) => number;
  /** Per-row header tooltip; defaults to the generic gesture hint. */
  rowTitleFor?: (pitch: number) => string | undefined;
}) {
  const count = stepCount(lengthBeats, gridBeats);
  const currentStep = playing ? stepAtBeat(currentBeat, count, gridBeats) : -1;

  return (
    <div
      role="grid"
      aria-label="Step sequencer"
      className="grid min-w-0 gap-px overflow-auto"
      style={{ gridTemplateColumns: `minmax(64px, auto) repeat(${count}, minmax(22px, 1fr))` }}
    >
      <div aria-hidden className="sticky left-0 z-10 bg-[var(--mpc-panel,#1b1f24)]" />
      {Array.from({ length: count }, (_, step) => (
        <div
          key={`h-${step}`}
          aria-hidden
          className={[
            'pb-1 text-center font-mono-tech text-[9px]',
            step % 4 === 0 ? 'text-[var(--mpc-accent)]' : 'text-[var(--mpc-faint)] opacity-60',
          ].join(' ')}
        >
          {step % 4 === 0 ? step / 4 + 1 : '·'}
        </div>
      ))}
      {pitches.map((pitch) => {
        const label = rowLabel(pitch);
        const sounding = soundingPitches?.has(pitch) ?? false;
        return (
          <div key={pitch} role="row" className="contents">
            <button
              type="button"
              role="rowheader"
              aria-current={pitch === activePitch ? 'true' : undefined}
              data-sounding={sounding ? 'true' : undefined}
              aria-label={`${label} row options: swing and nudge`}
              onClick={(e) => {
                // A double-click fires two clicks first: let the dbl handler own them.
                if (e.detail > 1) return;
                if (e.altKey) { e.stopPropagation(); onRowErase?.(pitch); return; }
                onRowOptions?.(pitch);
              }}
              onDoubleClick={(e) => { e.stopPropagation(); onRowAudition?.(pitch); }}
              // Drop target lives on the header button: the `contents` row has
              // no box, so drop handlers on it never fire.
              onDragOver={onRowDrop ? (e) => {
                if (e.dataTransfer.types.includes('application/x-mpc-sample-path') || e.dataTransfer.types.includes('application/x-mpc-sample-paths') || e.dataTransfer.types.includes('text/plain')) {
                  e.preventDefault();
                  e.dataTransfer.dropEffect = 'copy';
                }
              } : undefined}
              onDrop={onRowDrop ? (e) => {
                const multi = e.dataTransfer.getData('application/x-mpc-sample-paths');
                let paths: string[] = [];
                if (multi) {
                  try {
                    const parsed: unknown = JSON.parse(multi);
                    if (Array.isArray(parsed)) paths = parsed.filter((p): p is string => typeof p === 'string' && p.length > 0);
                  } catch { /* fall through to single */ }
                }
                if (paths.length === 0) {
                  const single = e.dataTransfer.getData('application/x-mpc-sample-path') || e.dataTransfer.getData('text/plain');
                  if (single) paths = [single];
                }
                if (paths.length === 0) return;
                e.preventDefault();
                e.stopPropagation();
                onRowDrop(pitch, paths);
              } : undefined}
              className={[
                'sticky left-0 z-10 truncate border-l-2 bg-[var(--mpc-panel,#1b1f24)] py-1 pr-2 text-right font-mono-tech text-[10px] hover:text-[var(--mpc-accent)] focus-ring',
                sounding ? 'border-[var(--mpc-accent)]' : 'border-transparent',
                pitch === activePitch || sounding ? 'text-[var(--mpc-accent)]' : 'text-[var(--mpc-muted)]',
              ].join(' ')}
              title={rowTitleFor?.(pitch) ?? `${label} — click swing/nudge/sound · double-click audition · Alt+click erase row · drop sample here`}
            >
              {label} ⚙
            </button>
            {Array.from({ length: count }, (_, step) => {
              const startBeat = step * gridBeats;
              const rowNotes = getRowNotes ? getRowNotes(pitch) : notes;
              const lookPitch = notePitchFor ? notePitchFor(pitch) : pitch;
              const note = noteAtCell(rowNotes, lookPitch, startBeat);
              const on = note !== undefined;
              const muted = on && note.mute === true;
              const isCurrent = step === currentStep;
              return (
                <button
                  key={step}
                  type="button"
                  role="gridcell"
                  aria-label={`Step ${step + 1} ${label}, ${on ? (muted ? 'muted' : 'on') : 'off'}`}
                  aria-pressed={on}
                  onClick={() => onToggle(pitch, startBeat)}
                  title={`${label} · step ${step + 1}${on ? ` · vel ${note.velocity}` : ''}`}
                  className={[
                    'h-7 rounded-[3px] border transition-colors',
                    on
                      ? muted
                        ? 'border-[var(--mpc-faint)]/40 bg-[var(--mpc-faint)]/15'
                        : 'border-[var(--mpc-accent)]/60 bg-[var(--mpc-accent)]/80 shadow-[0_0_6px_rgba(232,163,61,0.35)]'
                      : step % 4 === 0
                        ? 'border-[rgba(255,255,255,0.10)] bg-[rgba(255,255,255,0.045)] hover:bg-[rgba(255,255,255,0.12)]'
                        : 'border-[rgba(255,255,255,0.05)] bg-[rgba(255,255,255,0.02)] hover:bg-[rgba(255,255,255,0.10)]',
                    isCurrent ? 'outline outline-1 outline-[var(--mpc-lcd)]' : '',
                    step % 4 === 3 ? 'mr-1' : '',
                  ].join(' ')}
                  style={on && !muted ? { opacity: 0.45 + 0.55 * (note.velocity / 127) } : undefined}
                />
              );
            })}
          </div>
        );
      })}
    </div>
  );
}
