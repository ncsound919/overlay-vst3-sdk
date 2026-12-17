// @vitest-environment jsdom
import { act, cleanup, renderHook } from '@testing-library/react';
import { afterEach, describe, expect, it, vi } from 'vitest';
import {
  defaultWorkflowPrefs,
  getWorkflowPrefs,
  resetWorkflowPrefs,
  setWorkflowPrefs,
  shouldEditorAutoCommit,
  subscribeWorkflowPrefs,
  useWorkflowPrefs,
  workflowCommitOptions,
} from './workflowPrefs';

const KEY = 'beathouse.workflow.prefs.v1';

afterEach(() => {
  cleanup();
  resetWorkflowPrefs();
  try {
    localStorage.removeItem(KEY);
  } catch {
    /* ignore */
  }
  vi.unstubAllGlobals();
});

describe('workflowPrefs', () => {
  it('defaults to the full it-just-works path with routing left alone', () => {
    expect(defaultWorkflowPrefs()).toEqual({
      autoDetectOnImport: true,
      autoCommitAfterDetect: true,
      autoRoute: 'none',
      autoOpenEditorOnSend: true,
      autoAdvancePad: true,
    });
  });

  it('builds one shared commit payload for every beat-path caller', () => {
    expect(workflowCommitOptions()).toEqual({ clearUnmapped: true });
    setWorkflowPrefs({ autoRoute: 'by-pad-group' });
    expect(workflowCommitOptions()).toEqual({ clearUnmapped: true, autoRoute: 'by-pad-group' });
    expect(workflowCommitOptions('single')).toEqual({ clearUnmapped: true, autoRoute: 'single' });
  });

  it('keeps chop auto-commit off in sample programs while the pref stays the override', () => {
    // Drum programs follow the shared pref.
    expect(shouldEditorAutoCommit('drum', true)).toBe(true);
    expect(shouldEditorAutoCommit('drum', false)).toBe(false);
    // Sample programs stay off by default to protect the chromatic map —
    // even when the shared pref is on. Manual Build still commits.
    expect(shouldEditorAutoCommit('sample', true)).toBe(false);
    expect(shouldEditorAutoCommit('sample', false)).toBe(false);
  });

  it('persists patches and sanitises stored values', () => {
    setWorkflowPrefs({ autoDetectOnImport: false, autoRoute: 'by-bank' });
    expect(getWorkflowPrefs().autoDetectOnImport).toBe(false);
    expect(getWorkflowPrefs().autoRoute).toBe('by-bank');
    localStorage.setItem('beathouse.workflow.prefs.v1', JSON.stringify({ autoRoute: 'bogus', autoCommitAfterDetect: 'yes' }));
    resetWorkflowPrefs();
    expect(getWorkflowPrefs()).toEqual(defaultWorkflowPrefs());
  });

  it('honours an explicit none route override', () => {
    setWorkflowPrefs({ autoRoute: 'by-bank' });
    expect(workflowCommitOptions('none')).toEqual({ clearUnmapped: true });
  });

  it('notifies subscribers until they unsubscribe', () => {
    const listener = vi.fn();
    const unsubscribe = subscribeWorkflowPrefs(listener);
    setWorkflowPrefs({ autoAdvancePad: false });
    expect(listener).toHaveBeenCalledTimes(1);
    unsubscribe();
    resetWorkflowPrefs();
    expect(listener).toHaveBeenCalledTimes(1);
  });

  it('exposes the prefs through the hook', () => {
    const { result } = renderHook(() => useWorkflowPrefs());
    expect(result.current.autoAdvancePad).toBe(true);
    act(() => setWorkflowPrefs({ autoAdvancePad: false }));
    expect(result.current.autoAdvancePad).toBe(false);
  });

  it('keeps prefs in memory and still notifies when storage writes fail', () => {
    vi.spyOn(Storage.prototype, 'setItem').mockImplementation(() => {
      throw new Error('quota exceeded');
    });
    const listener = vi.fn();
    const unsubscribe = subscribeWorkflowPrefs(listener);
    expect(() => setWorkflowPrefs({ autoRoute: 'single' })).not.toThrow();
    expect(getWorkflowPrefs().autoRoute).toBe('single');
    expect(listener).toHaveBeenCalledTimes(1);
    unsubscribe();
  });
});

describe('workflowPrefs boot from storage', () => {
  it('honours fully valid stored values', async () => {
    localStorage.setItem(KEY, JSON.stringify({
      autoDetectOnImport: false,
      autoCommitAfterDetect: false,
      autoRoute: 'by-bank',
      autoOpenEditorOnSend: false,
      autoAdvancePad: false,
    }));
    vi.resetModules();
    const fresh = await import('./workflowPrefs');
    expect(fresh.getWorkflowPrefs()).toEqual({
      autoDetectOnImport: false,
      autoCommitAfterDetect: false,
      autoRoute: 'by-bank',
      autoOpenEditorOnSend: false,
      autoAdvancePad: false,
    });
  });

  it('falls back per field for junk values', async () => {
    localStorage.setItem(KEY, JSON.stringify({
      autoDetectOnImport: 'yes',
      autoCommitAfterDetect: null,
      autoRoute: 'bogus',
      autoOpenEditorOnSend: 1,
      autoAdvancePad: 'x',
    }));
    vi.resetModules();
    const fresh = await import('./workflowPrefs');
    expect(fresh.getWorkflowPrefs()).toEqual(fresh.defaultWorkflowPrefs());
  });

  it('falls back for non-object and unparsable payloads', async () => {
    for (const payload of ['"text"', 'null', '[1]', '{bad']) {
      localStorage.setItem(KEY, payload);
      vi.resetModules();
      const fresh = await import('./workflowPrefs');
      expect(fresh.getWorkflowPrefs()).toEqual(fresh.defaultWorkflowPrefs());
    }
  });

  it('boots with defaults when storage is unavailable and commits in memory', async () => {
    vi.resetModules();
    vi.stubGlobal('localStorage', undefined);
    const fresh = await import('./workflowPrefs');
    expect(fresh.getWorkflowPrefs()).toEqual(fresh.defaultWorkflowPrefs());
    fresh.setWorkflowPrefs({ autoAdvancePad: false });
    expect(fresh.getWorkflowPrefs().autoAdvancePad).toBe(false);
  });

  it('boots with defaults when reading storage throws', async () => {
    const getItem = vi.spyOn(Storage.prototype, 'getItem').mockImplementation(() => {
      throw new Error('blocked');
    });
    vi.resetModules();
    const fresh = await import('./workflowPrefs');
    expect(fresh.getWorkflowPrefs()).toEqual(fresh.defaultWorkflowPrefs());
    getItem.mockRestore();
  });
});
