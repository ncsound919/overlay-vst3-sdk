// @vitest-environment jsdom
import { beforeEach, describe, expect, it, vi } from 'vitest';

const STORAGE_KEY = 'beathouse.ui.preferences.v1';

/** Preferences read localStorage at import time, so each case needs a fresh module. */
async function loadPreferences() {
  vi.resetModules();
  return import('./preferences');
}

describe('ui preferences', () => {
  beforeEach(() => {
    localStorage.clear();
  });

  it('standard keeps every screen and tucks advanced panels away', async () => {
    const preferences = await loadPreferences();
    const standard = preferences.standardPreferences();
    expect(standard.preset).toBe('standard');
    expect(standard.sections['editor.toolbar']).toBe(true);
    expect(standard.sections['editor.minimap']).toBe(false);
    expect(Object.values(standard.workspaces).every(Boolean)).toBe(true);
  });

  it('starts fresh users on the simple core flow', async () => {
    const fresh = await loadPreferences();
    expect(fresh.getPreferences().preset).toBe('simple');
    expect(fresh.visibleWorkspaceIds()).toEqual(
      expect.arrayContaining(['browser', 'editor', 'performance', 'piano-roll', 'playlist', 'mixer']),
    );
    expect(fresh.visibleWorkspaceIds()).not.toContain('mixology');
  });

  it('simple keeps only the core screens', async () => {
    const preferences = await loadPreferences();
    const simple = preferences.presetPreferences('simple');
    expect(simple.workspaces.editor).toBe(true);
    expect(simple.workspaces.browser).toBe(true);
    expect(simple.workspaces.synths).toBe(false);
    expect(simple.workspaces.mixology).toBe(false);
  });

  it('keeps the sample edit panel in the simple preset', async () => {
    const preferences = await loadPreferences();
    // MPC treats sample Edit as a core page; hiding it also hid Undo/Redo.
    expect(preferences.presetPreferences('simple').sections['editor.sampleEdit']).toBe(true);
    expect(preferences.presetPreferences('standard').sections['editor.sampleEdit']).toBe(true);
  });

  it('advanced reveals every section', async () => {
    const preferences = await loadPreferences();
    expect(Object.values(preferences.presetPreferences('advanced').sections).every(Boolean)).toBe(true);
  });

  it('never hides the last visible workspace', async () => {
    const preferences = await loadPreferences();
    for (const workspace of preferences.WORKSPACE_CATALOGUE) {
      preferences.setWorkspaceVisible(workspace.id, false);
    }
    expect(preferences.visibleWorkspaceIds().length).toBeGreaterThan(0);
  });

  it('keeps a stored standard preset instead of reporting it as custom', async () => {
    localStorage.setItem(
      STORAGE_KEY,
      JSON.stringify({ sections: { 'editor.minimap': true }, workspaces: { synths: false }, preset: 'standard' }),
    );
    const preferences = await loadPreferences();
    const stored = preferences.getPreferences();
    expect(stored.preset).toBe('standard');
    expect(stored.sections['editor.minimap']).toBe(true);
    expect(stored.workspaces.synths).toBe(false);
  });

  it('falls back to custom for an unknown preset', async () => {
    localStorage.setItem(STORAGE_KEY, JSON.stringify({ preset: 'nonsense' }));
    const preferences = await loadPreferences();
    expect(preferences.getPreferences().preset).toBe('custom');
  });

  it('ignores malformed storage', async () => {
    localStorage.setItem(STORAGE_KEY, '{not json');
    const preferences = await loadPreferences();
    expect(preferences.getPreferences().preset).toBe('simple');
  });
});
