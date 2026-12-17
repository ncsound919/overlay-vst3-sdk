import { useSyncExternalStore } from 'react';
import type { WorkspaceId } from '../types/protocol';

/**
 * UI visibility preferences.
 *
 * The engine never sees these: they only decide which chrome and which panel
 * groups are rendered. Everything is persisted to localStorage and merged with
 * the catalogue on load so a new section simply appears next to older prefs.
 */

export type PresetId = 'simple' | 'standard' | 'advanced';

export type SectionId =
  // global chrome
  | 'chrome.transport'
  | 'chrome.program'
  | 'chrome.readouts'
  | 'chrome.memory'
  | 'chrome.import'
  // editor
  | 'editor.toolbar'
  | 'editor.minimap'
  | 'editor.sliceStrip'
  | 'editor.bankStrip'
  | 'editor.inspector'
  | 'editor.chopPad'
  | 'editor.sampleEdit'
  | 'editor.externalFx'
  // perform
  | 'performance.controls'
  | 'performance.display'
  | 'performance.voice'
  | 'performance.pads'
  | 'performance.steps'
  // piano roll
  | 'pianoroll.advanced'
  | 'pianoroll.sidebar'
  // playlist
  | 'playlist.toolbar'
  | 'playlist.blocks'
  // mixer
  | 'mixer.analyzer'
  // fx
  | 'fx.instrumentBay'
  | 'fx.modMatrix'
  | 'fx.library'
  // synths
  | 'synths.browser'
  | 'synths.routing'
  // midi
  | 'midi.io'
  | 'midi.autoMap'
  | 'midi.targets'
  | 'midi.templates'
  | 'midi.notes'
  // browser
  | 'browser.sendTo'
  | 'browser.kitCreator'
  | 'browser.programCreator'
  // mixology
  | 'mixology.pipeline'
  | 'mixology.targets'
  | 'mixology.audit';

export interface SectionDef {
  id: SectionId;
  workspace: WorkspaceId | 'global';
  label: string;
  description: string;
  /** Advanced sections are hidden by the Simple and Standard presets. */
  advanced?: boolean;
}

export const SECTION_CATALOGUE: SectionDef[] = [
  { id: 'chrome.transport', workspace: 'global', label: 'Transport controls', description: 'Rewind, play/stop and record in the top bar.' },
  { id: 'chrome.program', workspace: 'global', label: 'Program mode button', description: 'Drum / sample program switch with its guide panel.' },
  { id: 'chrome.readouts', workspace: 'global', label: 'Position, tempo and swing readouts', description: 'The amber instrument display in the top bar.' },
  { id: 'chrome.memory', workspace: 'global', label: 'Sample RAM meter', description: 'Memory usage bar above the import button.' },
  { id: 'chrome.import', workspace: 'global', label: 'Import button', description: 'Quick sample import in the top bar.' },

  { id: 'editor.toolbar', workspace: 'editor', label: 'Chop toolbar', description: 'Detect mode, grid, sensitivity and zoom controls.' },
  { id: 'editor.inspector', workspace: 'editor', label: 'Slice inspector', description: 'Slice bounds and commit-to-pads panel.' },
  { id: 'editor.chopPad', workspace: 'editor', label: 'Tap chop pad', description: 'Large tap-to-chop pad and quick assign buttons.' },
  { id: 'editor.sliceStrip', workspace: 'editor', label: 'Slice strip', description: 'Strip of detected slices under the waveform.' },
  { id: 'editor.bankStrip', workspace: 'editor', label: 'Bank pad strip', description: '16 pads of the commit bank, showing which slices the next commit will fill.' },
  // Not advanced: MPC's sample Edit tab is a first-class page, and hiding it
  // also hid sample Undo/Redo and loop audition behind Settings.
  { id: 'editor.sampleEdit', workspace: 'editor', label: 'Destructive sample edit', description: 'Normalize, reverse, fades, time-stretch and undo.' },
  { id: 'editor.minimap', workspace: 'editor', label: 'Waveform minimap', description: 'Overview of the whole sample under the waveform.', advanced: true },
  { id: 'editor.externalFx', workspace: 'editor', label: 'External sample FX', description: 'VE-1 vinyl engine and Overlay tape processing.', advanced: true },

  { id: 'performance.controls', workspace: 'performance', label: 'Performance controls', description: 'Note repeat, 16 levels, pad mute, erase and sequence queue.' },
  { id: 'performance.pads', workspace: 'performance', label: 'Pad grid', description: 'The 16-pad playing surface.' },
  { id: 'performance.steps', workspace: 'performance', label: 'Step sequencer', description: '16-step drum grid beside the pads; taps write into the active pattern.' },
  { id: 'performance.voice', workspace: 'performance', label: 'Voice controls', description: 'Pad filter and per-pad level, tune, decay knobs.', advanced: true },
  { id: 'performance.display', workspace: 'performance', label: 'Machine display', description: 'Emulated LCD, data wheel and soft keys.', advanced: true },

  { id: 'pianoroll.advanced', workspace: 'piano-roll', label: 'Advanced controls', description: 'Ghost notes, humanize, swing, zoom and mapped-only filters. (Quantize lives in the TC strip.)', advanced: true },
  { id: 'pianoroll.sidebar', workspace: 'piano-roll', label: 'Note properties sidebar', description: 'Selected-note inspector on the right.' },

  { id: 'playlist.toolbar', workspace: 'playlist', label: 'Arrangement toolbar', description: 'Play mode, tools, snap, zoom and clip actions.' },
  { id: 'playlist.blocks', workspace: 'playlist', label: 'Pattern block list', description: 'Draggable pattern blocks and the pattern inspector.' },

  { id: 'mixer.analyzer', workspace: 'mixer', label: 'Channel analyzers', description: 'SPAN-style level, spectrum and correlation displays.' },

  { id: 'fx.instrumentBay', workspace: 'fx', label: 'Program instrument bay', description: 'Hosted VST3 instrument above the FX chain.' },
  { id: 'fx.library', workspace: 'fx', label: 'Module library', description: 'Built-in and VST3 effect browser.' },
  { id: 'fx.modMatrix', workspace: 'fx', label: 'Mini mod matrix', description: 'Quick modulation routing panel.', advanced: true },

  { id: 'synths.browser', workspace: 'synths', label: 'VST3 instrument browser', description: 'Scan results and loaded instrument list.' },

  { id: 'midi.io', workspace: 'midi', label: 'Import / export row', description: 'MPC project, .mcn, .xpm, .sxq, .mid, .pgm and .aps actions.' },
  { id: 'midi.targets', workspace: 'midi', label: 'Learn targets', description: 'Searchable list of every MIDI-learnable target.' },
  { id: 'midi.templates', workspace: 'midi', label: 'VST3 templates', description: 'Stored per-plugin CC templates.' },
  { id: 'midi.autoMap', workspace: 'midi', label: 'Auto-map controls', description: 'Automatic CC assignment and revert.', advanced: true },
  { id: 'midi.notes', workspace: 'midi', label: 'Quick notes', description: 'Explanatory notes about mapping behaviour.', advanced: true },

  { id: 'browser.sendTo', workspace: 'browser', label: 'Send-to actions', description: 'Mini send-to panel with pad and kit destinations.' },
  { id: 'browser.kitCreator', workspace: 'browser', label: '16-pad kit creator', description: 'Kit slot editor and layer controls.' },
  { id: 'browser.programCreator', workspace: 'browser', label: 'Program creator', description: 'Export program / kit and save-to-bank actions.', advanced: true },

  { id: 'mixology.pipeline', workspace: 'mixology', label: 'Pipeline controls', description: 'Start, step, run-all, revert and report export.' },
  { id: 'mixology.targets', workspace: 'mixology', label: 'Target status', description: 'Loaded / mapped / blocked readiness per target.', advanced: true },
  { id: 'mixology.audit', workspace: 'mixology', label: 'Audit log', description: 'Execution history and revert notes.', advanced: true },
];

export interface WorkspaceDef {
  id: WorkspaceId;
  label: string;
  /** Core screens stay visible in the Simple preset. */
  core?: boolean;
}

// Catalogue order is the beat path and drives the rail, Alt+digits, Tab and
// the Settings screen list — keep it in sync with Shell WORKSPACES. Core =
// the FL Studio five plus our chop step: Find (Browser), Chop (Editor),
// Groove (Perform + Piano Roll), Arrange (Playlist + Mixer). Synths / FX /
// Mixology / MIDI stay one click away in Settings, like FL's Edison and
// Patcher: there when sound design needs them, not in the daily beat path.
export const WORKSPACE_CATALOGUE: WorkspaceDef[] = [
  { id: 'browser', label: 'Browser', core: true },
  { id: 'editor', label: 'Editor', core: true },
  { id: 'performance', label: 'Perform', core: true },
  { id: 'piano-roll', label: 'Piano Roll', core: true },
  { id: 'playlist', label: 'Playlist', core: true },
  { id: 'mixer', label: 'Mixer', core: true },
  { id: 'synths', label: 'Synths' },
  { id: 'fx', label: 'FX' },
  { id: 'mixology', label: 'Mixology' },
  { id: 'midi', label: 'MIDI' },
];

export type DensityId = 'comfortable' | 'compact';

export interface UiPreferences {
  sections: Record<SectionId, boolean>;
  workspaces: Record<string, boolean>;
  preset: PresetId | 'custom';
  /** Global interface scale (0.85 - 1.25). Applied as root font-size. */
  uiScale: number;
  density: DensityId;
  railCollapsed: boolean;
}

const STORAGE_KEY = 'beathouse.ui.preferences.v1';

function buildSections(includeAdvanced: boolean): Record<SectionId, boolean> {
  return Object.fromEntries(
    SECTION_CATALOGUE.map((section) => [section.id, includeAdvanced ? true : section.advanced !== true]),
  ) as Record<SectionId, boolean>;
}

function allWorkspaces(coreOnly: boolean): Record<string, boolean> {
  return Object.fromEntries(WORKSPACE_CATALOGUE.map((ws) => [ws.id, coreOnly ? ws.core === true : true]));
}

export function clampUiScale(value: unknown): number {
  const n = typeof value === 'number' ? value : Number(value);
  if (!Number.isFinite(n)) return 1;
  return Math.min(1.25, Math.max(0.85, Math.round(n * 100) / 100));
}

/** The default: every screen, with only the technical extras tucked away. */
export function standardPreferences(): UiPreferences {
  return { sections: buildSections(false), workspaces: allWorkspaces(false), preset: 'standard', uiScale: 1, density: 'comfortable', railCollapsed: false };
}

export function presetPreferences(preset: PresetId): UiPreferences {
  const base = standardPreferences();
  // Presets change visibility only: keep the user's zoom/density/rail choices.
  if (preset === 'advanced') {
    return { ...base, sections: buildSections(true), workspaces: allWorkspaces(false), preset };
  }
  return { ...base, sections: buildSections(false), workspaces: allWorkspaces(preset === 'simple'), preset };
}

function sanitise(raw: unknown): UiPreferences {
  const base = standardPreferences();
  if (!raw || typeof raw !== 'object') return base;
  const value = raw as Partial<UiPreferences>;
  const sections = { ...base.sections };
  for (const section of SECTION_CATALOGUE) {
    const stored = value.sections?.[section.id];
    if (typeof stored === 'boolean') sections[section.id] = stored;
  }
  const workspaces = { ...base.workspaces };
  for (const ws of WORKSPACE_CATALOGUE) {
    const stored = value.workspaces?.[ws.id];
    if (typeof stored === 'boolean') workspaces[ws.id] = stored;
  }
  // The rail may never become empty: keep at least one real workspace visible.
  if (!WORKSPACE_CATALOGUE.some((ws) => workspaces[ws.id])) workspaces.editor = true;
  const preset =
    value.preset === 'simple' || value.preset === 'standard' || value.preset === 'advanced'
      ? value.preset
      : 'custom';
  const uiScale = clampUiScale((value as Partial<UiPreferences>).uiScale ?? 1);
  const density: DensityId = (value as Partial<UiPreferences>).density === 'compact' ? 'compact' : 'comfortable';
  const railCollapsed = (value as Partial<UiPreferences>).railCollapsed === true;
  return { sections, workspaces, preset, uiScale, density, railCollapsed };
}

/**
 * First run starts Simple (FL-style core flow: Find/Chop/Groove/Arrange).
 * Stored prefs are honoured untouched, so existing users keep their rail.
 */
function load(): UiPreferences {
  if (typeof localStorage === 'undefined') return presetPreferences('simple');
  try {
    const stored = localStorage.getItem(STORAGE_KEY);
    if (!stored) return presetPreferences('simple');
    return sanitise(JSON.parse(stored));
  } catch {
    return presetPreferences('simple');
  }
}

let state: UiPreferences = load();
const listeners = new Set<() => void>();

function commit(next: UiPreferences): void {
  state = next;
  if (typeof localStorage !== 'undefined') {
    try {
      localStorage.setItem(STORAGE_KEY, JSON.stringify(next));
    } catch {
      // A full or blocked storage should not break the UI; prefs stay in memory.
    }
  }
  for (const listener of listeners) listener();
}

export function getPreferences(): UiPreferences {
  return state;
}

export function subscribePreferences(listener: () => void): () => void {
  listeners.add(listener);
  return () => {
    listeners.delete(listener);
  };
}

export function usePreferences(): UiPreferences {
  return useSyncExternalStore(subscribePreferences, getPreferences, getPreferences);
}

/** True when a section should render. Sections default to visible. */
export function useVisible(section: SectionId): boolean {
  return useSyncExternalStore(
    subscribePreferences,
    () => state.sections[section] !== false,
    () => state.sections[section] !== false,
  );
}

export function visibleWorkspaceIds(): WorkspaceId[] {
  return WORKSPACE_CATALOGUE.filter((ws) => state.workspaces[ws.id] !== false).map((ws) => ws.id);
}

export function setSectionVisible(section: SectionId, visible: boolean): void {
  if (state.sections[section] === visible) return;
  commit({ ...state, sections: { ...state.sections, [section]: visible }, preset: 'custom' });
}

export function setWorkspaceVisible(id: WorkspaceId, visible: boolean): void {
  if (state.workspaces[id] === visible) return;
  const workspaces = { ...state.workspaces, [id]: visible };
  if (!WORKSPACE_CATALOGUE.some((ws) => workspaces[ws.id])) return;
  commit({ ...state, workspaces, preset: 'custom' });
}

export function applyPreset(preset: PresetId): void {
  commit(presetPreferences(preset));
}

export function resetPreferences(): void {
  commit(standardPreferences());
}

export function setUiScale(scale: number): void {
  const uiScale = clampUiScale(scale);
  if (state.uiScale === uiScale) return;
  commit({ ...state, uiScale });
}

export function setDensity(density: DensityId): void {
  if (state.density === density) return;
  commit({ ...state, density });
}

export function setRailCollapsed(collapsed: boolean): void {
  if (state.railCollapsed === collapsed) return;
  commit({ ...state, railCollapsed: collapsed });
}
