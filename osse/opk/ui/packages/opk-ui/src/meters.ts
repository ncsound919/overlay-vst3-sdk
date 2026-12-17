// Meter store: the bridge pushes frames, each meter component subscribes to
// its own id. A 30 Hz update re-renders only the meters, never the knob rack.
import { useCallback, useSyncExternalStore } from 'react';

export interface MeterDescriptor {
  id: string;
  name: string;
  unit: string;
  min: number;
  max: number;
}

let values: Record<string, number> = {};
let info: Record<string, MeterDescriptor> = {};
const listeners = new Map<string, Set<() => void>>();

function subscribeTo(id: string, listener: () => void): () => void {
  let set = listeners.get(id);
  if (!set) {
    set = new Set();
    listeners.set(id, set);
  }
  set.add(listener);
  return () => {
    set.delete(listener);
    if (set.size === 0) listeners.delete(id);
  };
}

/** Descriptors arrive once in the init message. */
export function setMeterInfo(descriptors: MeterDescriptor[]): void {
  info = Object.fromEntries(descriptors.map((descriptor) => [descriptor.id, descriptor]));
}

export function pushMeters(next: Record<string, number>): void {
  let changed = false;
  const merged = { ...values };
  for (const [id, value] of Object.entries(next)) {
    if (merged[id] !== value) {
      merged[id] = value;
      changed = true;
    }
  }
  if (!changed) return;

  values = merged;
  for (const id of Object.keys(next)) {
    listeners.get(id)?.forEach((listener) => listener());
  }
}

export function useMeter(id: string): number {
  const subscribe = useCallback((listener: () => void) => subscribeTo(id, listener), [id]);
  return useSyncExternalStore(subscribe, () => values[id] ?? Number.NEGATIVE_INFINITY);
}

/**
 * Current meter value without subscribing. For components that already
 * re-render on a frame (scope, meters) and need many related values at once.
 */
export function meterValue(id: string): number {
  return values[id] ?? Number.NEGATIVE_INFINITY;
}

export function useMeterInfo(id: string): MeterDescriptor | undefined {
  const subscribe = useCallback((listener: () => void) => subscribeTo(id, listener), [id]);
  return useSyncExternalStore(subscribe, () => info[id]);
}
