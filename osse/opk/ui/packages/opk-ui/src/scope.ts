// Scope store: the bridge pushes interleaved stereo frames at 30 Hz; only
// visualizer components subscribe.
import { useSyncExternalStore } from 'react';

export interface ScopeFrame {
  frames: number;
  data: number[];
}

let frame: ScopeFrame = { frames: 0, data: [] };
const listeners = new Set<() => void>();

export function pushScope(next: ScopeFrame): void {
  frame = next;
  listeners.forEach((listener) => listener());
}

function subscribe(listener: () => void): () => void {
  listeners.add(listener);
  return () => listeners.delete(listener);
}

export function useScope(): ScopeFrame {
  return useSyncExternalStore(subscribe, () => frame);
}
