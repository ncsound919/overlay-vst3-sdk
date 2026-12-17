// Production flow, simplified from FL Studio + MPC Software.
//
// FL Studio: Browser -> Channel Rack -> Piano Roll -> Playlist -> Mixer.
// MPC Software: Sample -> Chop (Trim/Chop) -> Program (pads) -> Sequence/Track.
//
// Both agree on one thing this codebase did not: making a beat is FOUR steps,
// not eleven screens. The rail still lists every workspace, but this module is
// the single map of which screen belongs to which step, what the next click
// is, and where "Next" should take the user. WorkflowBar and the help overlay
// both read from here so the guidance can never drift from the rail.

import type { WorkspaceId } from '../types/protocol';

export type StageId = 'find' | 'chop' | 'groove' | 'arrange';

export interface StageDef {
  id: StageId;
  /** Short rail-sized label. */
  label: string;
  /** One line, no jargon: what you do here. */
  hint: string;
  /** Screens in this step, in the order a beginner should visit them. */
  workspaces: WorkspaceId[];
}

export const STAGES: StageDef[] = [
  {
    id: 'find',
    label: '1 · Find',
    hint: 'Pick a loop or kit',
    workspaces: ['browser', 'editor'],
  },
  {
    id: 'chop',
    label: '2 · Chop',
    hint: 'Cut it, send to pads',
    workspaces: ['editor', 'performance'],
  },
  {
    id: 'groove',
    label: '3 · Groove',
    hint: 'Play pads, fix notes',
    workspaces: ['performance', 'piano-roll'],
  },
  {
    id: 'arrange',
    label: '4 · Arrange',
    hint: 'Lay out + balance',
    workspaces: ['playlist', 'mixer'],
  },
];

/** Advanced screens live outside the four steps (FL's Edison/Patcher pattern). */
export const ADVANCED_WORKSPACES: WorkspaceId[] = ['synths', 'fx', 'mixology', 'midi'];

/** Which production step is this screen part of? Advanced screens return null. */
export function stageForWorkspace(workspace: WorkspaceId): StageId | null {
  if (workspace === 'browser') return 'find';
  if (workspace === 'editor') return 'chop';
  if (workspace === 'performance' || workspace === 'piano-roll') return 'groove';
  if (workspace === 'playlist' || workspace === 'mixer') return 'arrange';
  return null;
}

/** 0-based position of a stage for progress rendering. */
export function stageIndex(stage: StageId): number {
  return STAGES.findIndex((s) => s.id === stage);
}

/** Workspace the "Next" button should jump to from here. Null = stay. */
export function nextWorkspace(workspace: WorkspaceId): WorkspaceId | null {
  switch (workspace) {
    case 'browser':
      return 'editor';
    case 'editor':
      return 'performance';
    case 'performance':
      return 'piano-roll';
    case 'piano-roll':
      return 'playlist';
    case 'playlist':
      return 'mixer';
    default:
      return null;
  }
}

export interface BeatState {
  hasSample: boolean;
  sliceCount: number;
  /** True once slices have been sent to pads at least once this session. */
  committedToPads: boolean;
  hasPattern: boolean;
}

/**
 * Short verb for the bar's action button. Pairs with describeNextAction:
 * the hint says what, the label says the one tap that does it.
 */
export function nextActionLabel(state: BeatState): string {
  if (!state.hasSample) return 'Import';
  if (state.sliceCount === 0) return 'Chop it';
  if (!state.committedToPads) return 'To pads';
  if (!state.hasPattern) return 'Play';
  return 'Arrange';
}

/**
 * The single next click, FL-Studio-hint style. Pure so the bar, the help
 * overlay and tests all agree. Order mirrors the MPC: you cannot groove
 * before you chop, and arranging an empty pattern is a dead end.
 */
export function describeNextAction(state: BeatState): string {
  if (!state.hasSample) return 'Import a loop — Browser, then Chop';
  if (state.sliceCount === 0) return 'Chop it — Detect or tap S at the playhead';
  if (!state.committedToPads) return 'Send to pads — one click, A01… fills up';
  if (!state.hasPattern) return 'Play the pads — it records into the pattern';
  return 'Arrange it — Playlist, then balance in Mixer';
}
