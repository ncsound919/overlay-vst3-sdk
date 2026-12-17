/**
 * Per-pad last-sound memory: remembers which sample file went to each pad so
 * the row popup's "+ Sound" can reopen the browser pre-filtered to that
 * folder/sample instead of a blank list.
 */

export interface PadSoundRef {
  name: string;
  path: string;
}

const LAST_SOUND_KEY = 'mpc-pad-last-sound-v1';
const PENDING_Q_KEY = 'mpc-browser-q';

/** All remembered pad sounds (one localStorage read for list rendering). */
export function allPadSounds(): Record<string, PadSoundRef> {
  return readAll();
}

function readAll(): Record<string, PadSoundRef> {
  try {
    const raw = localStorage.getItem(LAST_SOUND_KEY);
    if (!raw) return {};
    const parsed = JSON.parse(raw) as Record<string, PadSoundRef>;
    return parsed && typeof parsed === 'object' ? parsed : {};
  } catch {
    return {};
  }
}

/** Remember the sample loaded onto an absolute pad index (0-127). */
export function savePadSound(pad: number, ref: PadSoundRef): void {
  try {
    const all = readAll();
    all[String(pad)] = ref;
    localStorage.setItem(LAST_SOUND_KEY, JSON.stringify(all));
  } catch {
    /* storage unavailable — memory only */
  }
}

export function lastPadSound(pad: number): PadSoundRef | null {
  return readAll()[String(pad)] ?? null;
}

/** Basename without extension, used as the browser pre-filter. */
export function soundSearchHint(ref: PadSoundRef): string {
  const base = ref.path.split(/[\\/]/).pop() ?? ref.name;
  const noExt = base.replace(/\.[^.]+$/, '');
  // First token (e.g. "kick_808_01" -> "kick") keeps the filter broad enough
  // to show siblings from the same folder.
  const token = noExt.split(/[_\- ]+/)[0];
  return token || noExt || ref.name;
}

/** Queue a browser search string for the next Browser mount. */
export function setPendingBrowserQuery(q: string): void {
  try {
    sessionStorage.setItem(PENDING_Q_KEY, q);
  } catch {
    /* ignore */
  }
}

/** Read the queued browser search without consuming it (StrictMode-safe). */
export function peekPendingBrowserQuery(): string | null {
  try {
    return sessionStorage.getItem(PENDING_Q_KEY) || null;
  } catch {
    return null;
  }
}

/** Consume the queued browser search (one-shot). */
export function takePendingBrowserQuery(): string | null {
  try {
    const q = sessionStorage.getItem(PENDING_Q_KEY);
    if (q) sessionStorage.removeItem(PENDING_Q_KEY);
    return q || null;
  } catch {
    return null;
  }
}
