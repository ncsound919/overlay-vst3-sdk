// Plugin-specific state pushed by the native side (IR name and envelope, ...).
// The bridge owns delivery; only interested widgets subscribe.
import { useSyncExternalStore } from 'react';

export interface IrInfo {
  name?: string;
  envelope?: number[];
}

export interface PluginState {
  ir?: IrInfo;
  [key: string]: unknown;
}

let state: PluginState = {};
const listeners = new Set<() => void>();

export interface ProgramState {
  programs: string[];
  program: number;
}

let programState: ProgramState = { programs: [], program: 0 };

export function pushPluginState(next: unknown): void {
  state = (next && typeof next === 'object' ? next : {}) as PluginState;
  listeners.forEach((listener) => listener());
}

export function pushPrograms(programs: string[], program: number): void {
  programState = { programs, program };
  listeners.forEach((listener) => listener());
}

function subscribe(listener: () => void): () => void {
  listeners.add(listener);
  return () => listeners.delete(listener);
}

export function usePluginState(): PluginState {
  return useSyncExternalStore(subscribe, () => state);
}

export function usePrograms(): ProgramState {
  return useSyncExternalStore(subscribe, () => programState);
}
