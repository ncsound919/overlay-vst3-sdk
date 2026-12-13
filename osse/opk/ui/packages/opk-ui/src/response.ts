// Frequency-response store: [Hz, dB] points pushed by the plugin at 30 Hz.
import { useSyncExternalStore } from 'react';

export type ResponsePoint = [number, number];

let points: ResponsePoint[] = [];
const listeners = new Set<() => void>();

export function pushResponse(next: ResponsePoint[]): void {
  points = next;
  listeners.forEach((listener) => listener());
}

function subscribe(listener: () => void): () => void {
  listeners.add(listener);
  return () => listeners.delete(listener);
}

export function useResponse(): ResponsePoint[] {
  return useSyncExternalStore(subscribe, () => points);
}
