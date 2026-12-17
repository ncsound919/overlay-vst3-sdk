/**
 * Shared session-musician take bookkeeping: given the known pattern ids and a
 * source pattern, derive the generated lane id (`session-<src>`), the
 * numbered takes under it, and the next take id. Used by the Piano Roll
 * toolbar and the Perform song mini-menu so both number takes identically
 * and promote the same latest take.
 */
/**
 * Menu summary for a session result. The result's takes are the run's scored
 * candidates, not the ::take-N lanes, so the label names the generated lane
 * (and its take number) instead of the run's chosen-candidate index.
 */
export function sessionSummaryFor(
  result: { patternId: string; styleArchetype: string; seed: number } | null,
  base: string | null,
): string | null {
  if (!result || !base) return null;
  if (result.patternId !== base && !result.patternId.startsWith(`${base}::take-`)) return null;
  const take = /::take-(\d+)$/.exec(result.patternId);
  return `Session ${result.styleArchetype} · seed ${result.seed}${take ? ` · take ${take[1]}` : ''}`;
}

export interface SessionTakeInfo {
  /** Source with any ::take-N suffix stripped. */
  baseSrc: string;
  /** Generated lane id. */
  base: string;
  /** Highest ::take-N under the generated lane (0 = none yet). */
  maxN: number;
  /** Id the next Take should generate. */
  nextTakeId: string;
  /** Latest take id, or null when no takes exist yet. */
  latestTakeId: string | null;
}

export function sessionTakeInfo(patternIds: string[], sourceId: string): SessionTakeInfo {
  const baseSrc = sourceId.replace(/::take-\d+$/, '');
  // Takes generate from a generated lane: don't stack session- prefixes.
  const base = baseSrc.startsWith('session-') ? baseSrc : `session-${baseSrc}`;
  let maxN = 0;
  for (const id of patternIds) {
    if (id === base) continue;
    if (!id.startsWith(`${base}::take-`)) continue;
    const m = /::take-(\d+)$/.exec(id);
    if (m) maxN = Math.max(maxN, Number(m[1]));
  }
  return {
    baseSrc,
    base,
    maxN,
    nextTakeId: `${base}::take-${maxN + 1}`,
    latestTakeId: maxN > 0 ? `${base}::take-${maxN}` : null,
  };
}
