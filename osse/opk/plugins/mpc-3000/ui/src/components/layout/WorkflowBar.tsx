import { ArrowRight } from 'lucide-react';
import { engineActions } from '../../hooks/useEngine';
import { describeNextAction, nextActionLabel, nextWorkspace, stageForWorkspace, stageIndex, STAGES } from '../../lib/workflow';
import { commitSlicesToPads } from '../../lib/commitSlices';
import { getState, useEngineState } from '../../state/store';

/**
 * Production stepper with a working action button: Find -> Chop -> Groove -> Arrange.
 *
 * FL keeps your hands on the work (paint, click, done); the MPC walks a fixed
 * order (sample -> chop -> program -> sequence). The hybrid: the bar shows the
 * step you are on AND its button performs the next step instead of just
 * navigating — Import opens the chooser, Chop it runs threshold detect,
 * To pads commits slices to A01… and jumps to Perform. Advanced screens
 * (Synths/FX/Mixology/MIDI) show the bar in a neutral state instead of
 * pretending they are part of the beat path.
 */
/**
 * The bar button as a callable: Import -> Chop -> To pads -> walk the beat
 * path. Bound to the `N` global shortcut so the guided path never needs the
 * mouse; the bar button and the key share this one implementation.
 */
export function advanceWorkflow(): void {
  const s = getState();
  if (!s.sample) {
    engineActions.importSample();
    return;
  }
  if (s.slices.length === 0) {
    // Same starting point as the Editor's Chop toolbar at defaults.
    engineActions.detectSlices('threshold', { threshold: 0.5, minTimeMs: 25 });
    if (s.workspace !== 'editor') engineActions.selectWorkspace('editor');
    return;
  }
  if (!s.pads.some((p) => p.sliceIndex !== null)) {
    commitSlicesToPads(s.project.bank, s.project.startPad ?? 0, s.slices.length);
    engineActions.selectWorkspace('performance');
    return;
  }
  const next = nextWorkspace(s.workspace);
  if (next) engineActions.selectWorkspace(next);
}

export function WorkflowBar() {
  const workspace = useEngineState((s) => s.workspace);
  const hasSample = useEngineState((s) => s.sample !== null);
  const sliceCount = useEngineState((s) => s.slices.length);
  const hasPattern = useEngineState((s) => (s.sequencer.patterns?.length ?? 0) > 0);
  // Committed = pads already reference the chop. Pads carry sliceIndex when
  // a commit assigned them, so any non-null entry means "sent to pads".
  const committedToPads = useEngineState((s) => s.pads.some((p) => p.sliceIndex !== null));

  const beat = { hasSample, sliceCount, committedToPads, hasPattern };
  const stage = stageForWorkspace(workspace);
  const activeIdx = stage === null ? -1 : stageIndex(stage);
  const hint = describeNextAction(beat);
  const label = nextActionLabel(beat);

  const advance = () => advanceWorkflow();

  return (
    <div
      aria-label="Production flow"
      className="flex shrink-0 items-center gap-2 overflow-x-auto border-b border-[var(--line-soft)] px-3 py-1.5"
    >
      <ol className="flex min-w-0 flex-1 items-center gap-1">
        {STAGES.map((def, idx) => {
          const active = idx === activeIdx;
          const done = activeIdx >= 0 && idx < activeIdx;
          return (
            <li key={def.id} className="flex min-w-0 items-center gap-1">
              <button
                type="button"
                onClick={() => engineActions.selectWorkspace(def.workspaces[0])}
                aria-current={active ? 'step' : undefined}
                title={`${def.label}: ${def.hint}`}
                className={[
                  'flex items-center gap-1.5 whitespace-nowrap rounded px-2 py-1 font-mono-tech text-[10px] uppercase tracking-[0.08em]',
                  active
                    ? 'bg-[rgba(232,163,61,0.14)] text-[var(--mpc-accent)]'
                    : done
                      ? 'text-[var(--mpc-muted)]'
                      : 'text-[var(--mpc-faint)] hover:text-[var(--mpc-muted)]',
                ].join(' ')}
              >
                <span
                  aria-hidden
                  className={[
                    'flex h-4 w-4 items-center justify-center rounded-full border text-[9px]',
                    active
                      ? 'border-[var(--mpc-accent)]'
                      : done
                        ? 'border-[var(--mpc-ok)] text-[var(--mpc-ok)]'
                        : 'border-[var(--mpc-border)]',
                  ].join(' ')}
                >
                  {done ? '✓' : idx + 1}
                </span>
                {def.label.replace(/^\d · /, '')}
              </button>
              {idx < STAGES.length - 1 && (
                <span aria-hidden className="text-[var(--mpc-faint)] opacity-50">
                  ›
                </span>
              )}
            </li>
          );
        })}
      </ol>
      <div className="hidden min-w-0 flex-1 truncate text-right text-[11px] text-[var(--mpc-faint)] md:block" role="status">
        Next: {hint}
      </div>
      <button
        type="button"
        onClick={advance}
        title={hint}
        aria-label={`Production flow action: ${label}. ${hint}`}
        className="hardware-btn flex shrink-0 items-center gap-1 rounded-md px-2.5 py-1 font-mono-tech text-[10px] uppercase tracking-[0.08em] text-[var(--mpc-accent)]"
      >
        {label}
        <ArrowRight size={12} />
      </button>
    </div>
  );
}
