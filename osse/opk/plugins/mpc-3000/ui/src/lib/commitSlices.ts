import { engineActions } from '../hooks/useEngine';
import type { BankId } from '../types/protocol';
import { clampCommitPad, commitSummary, type RouteId } from './chop';
import { workflowCommitOptions } from './workflowPrefs';

export interface CommitResult {
  /** 0-based pad the engine actually wrote to, inside the 16-pad limit. */
  startPad: number;
  /** Slices that fit starting at `startPad`. */
  mapped: number;
  /** Slices past the last pad — the summary names them explicitly. */
  overflow: number;
  /** Toast/log line: "Built 2 slices → A16-A16 · cleared unmapped · … · +1 overflow". */
  summary: string;
}

/**
 * The one commit every Beat-path caller goes through: the Editor's Build
 * button and shortcut, the WorkflowBar action, and the background
 * automation. It clamps the start pad to the engine's 16-pad limit *before*
 * sending, so an automated commit lands where a manual Build does, and
 * returns the same summary the Editor shows. Null for no slices, which no
 * caller should send.
 */
export function commitSlicesToPads(
  bank: BankId,
  startPad: number,
  sliceCount: number,
  route?: RouteId,
): CommitResult | null {
  const count = Math.max(0, Math.round(sliceCount) || 0);
  if (count === 0) return null;
  const pad = clampCommitPad(startPad);
  engineActions.commitToPads(bank, pad, workflowCommitOptions(route));
  const mapped = Math.min(count, 16 - pad);
  return {
    startPad: pad,
    mapped,
    overflow: count - mapped,
    summary: commitSummary(count, bank, pad, route ?? 'none'),
  };
}
