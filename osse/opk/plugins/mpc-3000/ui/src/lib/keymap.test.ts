// @vitest-environment jsdom
import { describe, expect, it } from 'vitest';
import {
  KEY_TO_PAD,
  PAD_ROWS_BOTTOM_UP,
  PAD_ROWS_DISPLAY,
  isTypingTarget,
  resolveShortcut,
  workspaceShortcutIndex,
  workspaceShortcutKey,
} from './keymap';

const key = (init: KeyboardEventInit): KeyboardEvent => new KeyboardEvent('keydown', init);

describe('KEY_TO_PAD', () => {
  it('covers pads 0..15 exactly once', () => {
    const pads = Object.values(KEY_TO_PAD).sort((a, b) => a - b);
    expect(pads).toEqual(Array.from({ length: 16 }, (_, i) => i));
  });

  it('matches the MPC Software default rows', () => {
    expect(KEY_TO_PAD['1']).toBe(0);
    expect(KEY_TO_PAD.v).toBe(15);
  });
});

describe('pad rows', () => {
  it('flattens to 0..15 and display order is reversed', () => {
    const bottom = PAD_ROWS_BOTTOM_UP.flat();
    expect(bottom).toEqual(Array.from({ length: 16 }, (_, i) => i));
    expect(PAD_ROWS_DISPLAY[0]).toEqual([12, 13, 14, 15]);
    expect(PAD_ROWS_DISPLAY.at(-1)).toEqual([0, 1, 2, 3]);
  });
});

describe('resolveShortcut', () => {
  it('toggles transport with space or enter', () => {
    expect(resolveShortcut(key({ code: 'Space' }))).toBe('toggle-transport');
    expect(resolveShortcut(key({ code: 'Enter' }))).toBe('toggle-transport');
  });

  it('cycles workspaces with tab and slices with brackets', () => {
    expect(resolveShortcut(key({ code: 'Tab' }))).toBe('next-workspace');
    expect(resolveShortcut(key({ key: ']' }))).toBe('next-slice');
    expect(resolveShortcut(key({ key: '[' }))).toBe('prev-slice');
  });

  it('advances the guided workflow with bare N', () => {
    expect(resolveShortcut(key({ key: 'n' }))).toBe('next-action');
    expect(resolveShortcut(key({ key: 'N' }))).toBe('next-action');
    expect(resolveShortcut(key({ key: 'n', ctrlKey: true }))).toBeNull();
    // N is not a pad key, so the shortcut never steals a note.
    expect(KEY_TO_PAD['n']).toBeUndefined();
  });

  it('ignores modified keys so browser and OS shortcuts win', () => {
    expect(resolveShortcut(key({ code: 'Space', ctrlKey: true }))).toBeNull();
    expect(resolveShortcut(key({ code: 'Space', altKey: true }))).toBeNull();
    expect(resolveShortcut(key({ code: 'Tab', metaKey: true }))).toBeNull();
    expect(resolveShortcut(key({ code: 'KeyA' }))).toBeNull();
  });
});

describe('workspace shortcuts', () => {
  it('maps 1..9 to the first nine screens and 0 to the tenth', () => {
    expect(workspaceShortcutIndex('1', 10)).toBe(0);
    expect(workspaceShortcutIndex('9', 10)).toBe(8);
    expect(workspaceShortcutIndex('0', 10)).toBe(9);
  });

  it('rejects out-of-range and non-digit keys', () => {
    expect(workspaceShortcutIndex('0', 9)).toBeNull();
    expect(workspaceShortcutIndex('9', 8)).toBeNull();
    expect(workspaceShortcutIndex('a', 10)).toBeNull();
    expect(workspaceShortcutIndex('', 10)).toBeNull();
  });

  it('badges rail positions 1..9 then 0', () => {
    expect(workspaceShortcutKey(0)).toBe('1');
    expect(workspaceShortcutKey(8)).toBe('9');
    expect(workspaceShortcutKey(9)).toBe('0');
    expect(workspaceShortcutKey(10)).toBeUndefined();
  });
});

describe('isTypingTarget', () => {
  it('rejects null and non-elements', () => {
    expect(isTypingTarget(null)).toBe(false);
    expect(isTypingTarget({} as EventTarget)).toBe(false);
  });

  it('detects inputs, textareas and contenteditable hosts', () => {
    expect(isTypingTarget(document.createElement('input'))).toBe(true);
    expect(isTypingTarget(document.createElement('textarea'))).toBe(true);
    const editable = document.createElement('div');
    editable.contentEditable = 'true';
    expect(isTypingTarget(editable)).toBe(true);
    expect(isTypingTarget(document.createElement('button'))).toBe(false);
  });
});
