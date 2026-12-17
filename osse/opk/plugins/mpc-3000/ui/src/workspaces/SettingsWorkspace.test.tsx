// @vitest-environment jsdom
import { act, cleanup, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, beforeEach, describe, expect, test } from 'vitest';
import {
  getPreferences,
  resetPreferences,
  setSectionVisible,
  setWorkspaceVisible,
  WORKSPACE_CATALOGUE,
} from '../lib/preferences';
import {
  getWorkflowPrefs,
  resetWorkflowPrefs,
  setWorkflowPrefs,
} from '../lib/workflowPrefs';
import { setWorkspace } from '../state/store';
import { SettingsWorkspace } from './SettingsWorkspace';

beforeEach(() => {
  localStorage.clear();
  resetPreferences();
  resetWorkflowPrefs();
  setWorkspace('editor');
});

afterEach(() => {
  cleanup();
  resetWorkflowPrefs();
  resetPreferences();
  setWorkspace('editor');
});

describe('SettingsWorkspace', () => {
  test('renders presets and toggles a section switch', () => {
    render(<SettingsWorkspace />);
    // Preset buttons
    expect(screen.getByText('Simple')).toBeTruthy();
    expect(screen.getByText('Standard')).toBeTruthy();
    expect(screen.getByText('Advanced')).toBeTruthy();
    fireEvent.click(screen.getByText('Advanced'));
    // At least one switch exists; toggle the first
    const switches = screen.getAllByRole('switch');
    expect(switches.length).toBeGreaterThan(0);
    const first = switches[0];
    const before = first.getAttribute('aria-checked');
    fireEvent.click(first);
    expect(first.getAttribute('aria-checked')).not.toBe(before);
  });

  test('applies each preset and restores the standard layout', () => {
    render(<SettingsWorkspace />);

    fireEvent.click(screen.getByText('Simple'));
    expect(getPreferences().preset).toBe('simple');
    expect(getPreferences().workspaces.synths).toBe(false);
    expect(getPreferences().workspaces.browser).toBe(true);
    expect(getPreferences().sections['fx.modMatrix']).toBe(false);

    fireEvent.click(screen.getByText('Advanced'));
    expect(getPreferences().preset).toBe('advanced');
    expect(getPreferences().sections['fx.modMatrix']).toBe(true);
    expect(getPreferences().sections['mixology.audit']).toBe(true);
    expect(getPreferences().workspaces.mixology).toBe(true);

    fireEvent.click(screen.getByText('Standard'));
    expect(getPreferences().preset).toBe('standard');
    expect(getPreferences().sections['fx.modMatrix']).toBe(false);
    expect(getPreferences().workspaces.mixology).toBe(true);

    act(() => setSectionVisible('chrome.transport', false));
    expect(getPreferences().sections['chrome.transport']).toBe(false);
    fireEvent.click(screen.getByTitle('Restore the standard layout'));
    expect(getPreferences().sections['chrome.transport']).toBe(true);
    expect(getPreferences().preset).toBe('standard');
  });

  test('changes the interface zoom within its clamp', () => {
    render(<SettingsWorkspace />);
    const zoom = screen.getByLabelText('Interface zoom') as HTMLInputElement;
    expect(zoom.value).toBe('1');
    expect(screen.getByText('100%')).toBeTruthy();

    fireEvent.change(zoom, { target: { value: '1.15' } });
    expect(getPreferences().uiScale).toBeCloseTo(1.15, 5);
    expect(screen.getByText('115%')).toBeTruthy();

    fireEvent.change(zoom, { target: { value: '9' } });
    expect(getPreferences().uiScale).toBe(1.25);
    fireEvent.change(zoom, { target: { value: '0.1' } });
    expect(getPreferences().uiScale).toBe(0.85);
  });

  test('toggles compact density and the collapsed rail', () => {
    render(<SettingsWorkspace />);
    const density = screen.getByRole('switch', { name: /Compact density/i });
    expect(density.getAttribute('aria-checked')).toBe('false');
    fireEvent.click(density);
    expect(getPreferences().density).toBe('compact');
    expect(screen.getByRole('switch', { name: /Compact density/i }).getAttribute('aria-checked')).toBe('true');
    fireEvent.click(screen.getByRole('switch', { name: /Compact density/i }));
    expect(getPreferences().density).toBe('comfortable');

    const rail = screen.getByRole('switch', { name: /Collapse workspace rail/i });
    expect(getPreferences().railCollapsed).toBe(false);
    fireEvent.click(rail);
    expect(getPreferences().railCollapsed).toBe(true);
    expect(screen.getByRole('switch', { name: /Collapse workspace rail/i }).getAttribute('aria-checked')).toBe('true');
  });

  test('exposes workflow automation toggles that flip the stored prefs', () => {
    render(<SettingsWorkspace />);
    expect(screen.getByText('Workflow automation')).toBeTruthy();
    const autoDetect = screen.getByRole('switch', { name: /Auto-detect on import/i });
    expect(autoDetect.getAttribute('aria-checked')).toBe('true');
    fireEvent.click(autoDetect);
    expect(autoDetect.getAttribute('aria-checked')).toBe('false');
    expect(getWorkflowPrefs().autoDetectOnImport).toBe(false);

    for (const name of [/Auto-commit after detect/i, /Open Editor on send/i, /Advance pad after send/i]) {
      const toggle = screen.getByRole('switch', { name });
      expect(toggle.getAttribute('aria-checked')).toBe('true');
      fireEvent.click(toggle);
      expect(toggle.getAttribute('aria-checked')).toBe('false');
    }
    expect(getWorkflowPrefs()).toMatchObject({
      autoCommitAfterDetect: false,
      autoOpenEditorOnSend: false,
      autoAdvancePad: false,
    });

    const route = screen.getByLabelText('auto-commit mixer route') as HTMLSelectElement;
    fireEvent.change(route, { target: { value: 'by-bank' } });
    expect(route.value).toBe('by-bank');
    expect(getWorkflowPrefs().autoRoute).toBe('by-bank');
    fireEvent.change(route, { target: { value: 'single' } });
    expect(getWorkflowPrefs().autoRoute).toBe('single');

    fireEvent.click(screen.getByTitle('Restore workflow automation defaults'));
    expect(getWorkflowPrefs()).toMatchObject({
      autoDetectOnImport: true,
      autoCommitAfterDetect: true,
      autoRoute: 'none',
      autoOpenEditorOnSend: true,
      autoAdvancePad: true,
    });
  });

  test('hides screens but never leaves the rail empty', () => {
    render(<SettingsWorkspace />);
    // Accessible switch names concatenate the label and the on/off word.
    const mixology = screen.getByRole('switch', { name: /^Mixology/ });
    expect(mixology.getAttribute('aria-checked')).toBe('true');
    fireEvent.click(mixology);
    expect(getPreferences().workspaces.mixology).toBe(false);
    expect(
      screen.getByRole('switch', { name: /^Mixology/ }).getAttribute('aria-checked'),
    ).toBe('false');

    // Hide everything except the Editor, then try to hide the Editor too.
    // (The switch names concatenate labels without spaces, so hide the rest
    // through the same setter the switches call.)
    for (const ws of WORKSPACE_CATALOGUE) {
      if (ws.id !== 'editor') act(() => setWorkspaceVisible(ws.id, false));
    }
    expect(getPreferences().workspaces.editor).toBe(true);
    fireEvent.click(screen.getByRole('switch', { name: /^Editor/ }));
    // The last visible workspace is protected.
    expect(getPreferences().workspaces.editor).toBe(true);
  });

  test('hides and shows all sections of a group', () => {
    render(<SettingsWorkspace />);
    expect(screen.getByText('5/5 visible')).toBeTruthy();

    const hideAll = screen.getAllByRole('button', { name: /hide all/i });
    fireEvent.click(hideAll[0]);
    expect(getPreferences().sections['chrome.transport']).toBe(false);
    expect(getPreferences().sections['chrome.import']).toBe(false);
    expect(screen.getByText('0/5 visible')).toBeTruthy();

    const showAll = screen.getAllByRole('button', { name: /show all/i });
    fireEvent.click(showAll[0]);
    expect(getPreferences().sections['chrome.transport']).toBe(true);
    expect(getPreferences().sections['chrome.import']).toBe(true);
    expect(screen.getByText('5/5 visible')).toBeTruthy();

    fireEvent.click(screen.getByRole('switch', { name: /Transport controls/i }));
    expect(getPreferences().sections['chrome.transport']).toBe(false);
    expect(screen.getByText('4/5 visible')).toBeTruthy();
  });

  test('persists section visibility preferences', () => {
    render(<SettingsWorkspace />);
    fireEvent.click(screen.getByRole('switch', { name: /Sample RAM meter/i }));
    expect(getPreferences().sections['chrome.memory']).toBe(false);
    const stored = JSON.parse(localStorage.getItem('beathouse.ui.preferences.v1') || '{}');
    expect(stored.sections['chrome.memory']).toBe(false);
  });

  test('keeps workflow prefs in sync with external changes', () => {
    render(<SettingsWorkspace />);
    act(() => setWorkflowPrefs({ autoOpenEditorOnSend: false }));
    expect(
      screen.getByRole('switch', { name: /Open Editor on send/i }).getAttribute('aria-checked'),
    ).toBe('false');
  });
});
