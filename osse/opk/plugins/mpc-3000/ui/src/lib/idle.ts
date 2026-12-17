/**
 * Runs a low-priority callback once the browser is idle.
 *
 * Used to warm work (code-split chunk preloading) without delaying first
 * paint or input handling. Falls back to a zero-delay timer where
 * `requestIdleCallback` is unavailable (older WebViews, jsdom), and returns
 * a cancel function for effect cleanup.
 */
export function onIdle(callback: () => void, timeoutMs = 1500): () => void {
  if (typeof window !== 'undefined' && typeof window.requestIdleCallback === 'function') {
    const id = window.requestIdleCallback(callback, { timeout: timeoutMs });
    return () => window.cancelIdleCallback(id);
  }
  const timer = window.setTimeout(callback, 0);
  return () => window.clearTimeout(timer);
}
