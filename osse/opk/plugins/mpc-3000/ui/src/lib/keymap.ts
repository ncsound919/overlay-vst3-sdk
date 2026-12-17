/**
 * QWERTY -> pad mapping, matching MPC Software's default layout:
 *   1234 / QWER / ASDF / ZXCV  ->  pads 0..15 of the current bank.
 *
 * Pads are laid out with pad 1 bottom-left, as on the hardware, so the grid
 * component reverses these rows when rendering.
 */

export const KEY_TO_PAD: Record<string, number> = {
  '1': 0, '2': 1, '3': 2, '4': 3,
  q: 4, w: 5, e: 6, r: 7,
  a: 8, s: 9, d: 10, f: 11,
  z: 12, x: 13, c: 14, v: 15,
};

export const PAD_ROWS_BOTTOM_UP: number[][] = [
  [0, 1, 2, 3],
  [4, 5, 6, 7],
  [8, 9, 10, 11],
  [12, 13, 14, 15],
];

/** Rows as displayed (top row = highest pad numbers). */
export const PAD_ROWS_DISPLAY: number[][] = [...PAD_ROWS_BOTTOM_UP].reverse();

export type GlobalShortcut = 'toggle-transport' | 'next-slice' | 'prev-slice' | 'next-workspace' | 'next-action';

export function resolveShortcut(event: KeyboardEvent): GlobalShortcut | null {
  if (event.metaKey || event.ctrlKey || event.altKey) return null;

  if (event.code === 'Space' || event.code === 'Enter') return 'toggle-transport';
  if (event.code === 'Tab') return 'next-workspace';
  if (event.key === ']') return 'next-slice';
  if (event.key === '[') return 'prev-slice';
  // `N` performs the WorkflowBar's guided next step (Import -> Chop ->
  // To pads -> walk the beat path). No workspace claims bare `n`, and pads
  // live on 1-4/QWER/ASDF/ZXCV, so this never steals a note or a chop key.
  if (event.key.toLowerCase() === 'n') return 'next-action';
  return null;
}

/**
 * Single source of truth for the Alt+number workspace shortcuts.
 *
 * Digits 1..9 select the first nine visible screens and 0 selects the tenth,
 * matching the badges rendered on the sidebar rail. Both directions live here
 * so the key handler (App) and the badges (Shell) can never drift apart.
 */

/** 0-based index into `count` visible workspaces for a digit key, or null. */
export function workspaceShortcutIndex(key: string, count: number): number | null {
  const digit = key === '0' ? 10 : Number(key);
  if (!Number.isInteger(digit) || digit < 1 || digit > count) return null;
  return digit - 1;
}

/** Badge digit for a 0-based rail position: 1..9 then 0, undefined past ten. */
export function workspaceShortcutKey(index: number): string | undefined {
  if (!Number.isInteger(index) || index < 0 || index >= 10) return undefined;
  return String((index + 1) % 10);
}

/**
 * Workspace modals (the sample-edit confirmation) own the keyboard while they
 * are open: global shortcuts must not select slices, switch workspaces or
 * toggle transport underneath a pending confirmation.
 */
let modalOpen = false;

export function setModalOpen(open: boolean): void {
  modalOpen = open;
}

export function isModalOpen(): boolean {
  return modalOpen;
}

export function isTypingTarget(target: EventTarget | null): boolean {
  if (!(target instanceof HTMLElement)) return false;
  const tag = target.tagName;
  if (tag === 'INPUT' || tag === 'TEXTAREA') return true;
  // Some environments (jsdom) reflect `contentEditable` only as a property.
  if (target.isContentEditable || target.contentEditable === 'true' || target.contentEditable === 'plaintext-only') {
    return true;
  }
  const attr = target.getAttribute('contenteditable');
  return attr !== null && attr !== 'false';
}
