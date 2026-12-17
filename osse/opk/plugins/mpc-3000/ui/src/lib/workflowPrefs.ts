import { useSyncExternalStore } from 'react';

/**
 * "It just works" workflow automation prefs.
 *
 * The engine never sees these: they only decide whether the UI chains the
 * obvious next step (detect after import, commit after detect, navigation
 * after send-to, pad advance after send-to-pad) instead of waiting for a
 * second click. Everything defaults to ON — a new user gets the one-tap
 * beat path — and Settings can turn each facet off independently.
 */

export type WorkflowAutoRoute = 'none' | 'by-bank' | 'by-pad-group' | 'single';

export interface WorkflowPrefs {
  /** Run threshold detect automatically when a sample arrives with no slices. */
  autoDetectOnImport: boolean;
  /** Commit fresh slices to pads automatically (drum programs only). */
  autoCommitAfterDetect: boolean;
  /** Mixer routing applied by the automatic commit. 'none' leaves routing alone. */
  autoRoute: WorkflowAutoRoute;
  /** Jump to the Editor when Browser sends a sample to it. */
  autoOpenEditorOnSend: boolean;
  /** Advance the Browser target pad to the next empty pad after Send to Pad. */
  autoAdvancePad: boolean;
}

const STORAGE_KEY = 'beathouse.workflow.prefs.v1';

export function defaultWorkflowPrefs(): WorkflowPrefs {
  return {
    autoDetectOnImport: true,
    autoCommitAfterDetect: true,
    autoRoute: 'none',
    autoOpenEditorOnSend: true,
    autoAdvancePad: true,
  };
}

function sanitise(raw: unknown): WorkflowPrefs {
  const base = defaultWorkflowPrefs();
  if (!raw || typeof raw !== 'object') return base;
  const value = raw as Partial<WorkflowPrefs>;
  const routes: WorkflowAutoRoute[] = ['none', 'by-bank', 'by-pad-group', 'single'];
  return {
    autoDetectOnImport: typeof value.autoDetectOnImport === 'boolean' ? value.autoDetectOnImport : base.autoDetectOnImport,
    autoCommitAfterDetect: typeof value.autoCommitAfterDetect === 'boolean' ? value.autoCommitAfterDetect : base.autoCommitAfterDetect,
    autoRoute: routes.includes(value.autoRoute as WorkflowAutoRoute) ? (value.autoRoute as WorkflowAutoRoute) : base.autoRoute,
    autoOpenEditorOnSend: typeof value.autoOpenEditorOnSend === 'boolean' ? value.autoOpenEditorOnSend : base.autoOpenEditorOnSend,
    autoAdvancePad: typeof value.autoAdvancePad === 'boolean' ? value.autoAdvancePad : base.autoAdvancePad,
  };
}

function load(): WorkflowPrefs {
  if (typeof localStorage === 'undefined') return defaultWorkflowPrefs();
  try {
    const stored = localStorage.getItem(STORAGE_KEY);
    if (!stored) return defaultWorkflowPrefs();
    return sanitise(JSON.parse(stored));
  } catch {
    return defaultWorkflowPrefs();
  }
}

let state: WorkflowPrefs = load();
const listeners = new Set<() => void>();

function commit(next: WorkflowPrefs): void {
  state = next;
  if (typeof localStorage !== 'undefined') {
    try {
      localStorage.setItem(STORAGE_KEY, JSON.stringify(next));
    } catch {
      // Blocked storage must not break the UI; prefs stay in memory.
    }
  }
  for (const listener of listeners) listener();
}

export function getWorkflowPrefs(): WorkflowPrefs {
  return state;
}

export function subscribeWorkflowPrefs(listener: () => void): () => void {
  listeners.add(listener);
  return () => {
    listeners.delete(listener);
  };
}

export function useWorkflowPrefs(): WorkflowPrefs {
  return useSyncExternalStore(subscribeWorkflowPrefs, getWorkflowPrefs, getWorkflowPrefs);
}

export function setWorkflowPrefs(patch: Partial<WorkflowPrefs>): void {
  commit({ ...state, ...patch });
}

export function resetWorkflowPrefs(): void {
  commit(defaultWorkflowPrefs());
}

/**
 * Editor chop auto-commit stays off in sample programs by default:
 * committing chop slices to pads would destroy the chromatic keyboard map.
 * The shared `autoCommitAfterDetect` pref remains the single override switch
 * (same toggle as Settings) — this only gates the automatic chop paths, and
 * only in sample mode. Drum programs follow the pref, and the manual Build
 * button always commits regardless of mode.
 */
export function shouldEditorAutoCommit(
  programMode: string,
  autoCommitPref: boolean,
): boolean {
  if (programMode === 'sample') return false;
  return autoCommitPref;
}

/**
 * Single builder for every commit-to-pads call in the beat path, so the
 * Editor, the WorkflowBar, and the background automation cannot drift apart.
 * An explicit route override wins; otherwise the preferred auto-route
 * applies, and 'none' leaves mixer routing alone.
 */
export function workflowCommitOptions(route?: WorkflowAutoRoute): {
  clearUnmapped: true;
  autoRoute?: WorkflowAutoRoute;
} {
  const effective = route ?? state.autoRoute;
  return effective !== 'none' ? { clearUnmapped: true, autoRoute: effective } : { clearUnmapped: true };
}
