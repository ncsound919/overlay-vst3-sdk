// Shared bridge schema types for JUCE WebView <-> React synth UIs.
// Start with pilot (VectorChip), then adapt per synth via thin adapters.

export const BRIDGE_SCHEMA_VERSION = 1 as const;

export type BridgeSchemaVersion = typeof BRIDGE_SCHEMA_VERSION;

export type ParamValueKind = "normalized" | "plain";

export interface BridgeEnvelope<TType extends string, TPayload> {
  type: TType;
  version: BridgeSchemaVersion;
  payload: TPayload;
}

export interface ParamState {
  id: string;
  value: number;
  normalized?: boolean;
  defaultValue?: number;
  label?: string;
  min?: number;
  max?: number;
  step?: number;
  unit?: string;
  automatable?: boolean;
  modulatable?: boolean;
}

export interface MacroState {
  id: string; // macro1..macroN or named
  value: number; // normalized 0..1
  label?: string;
  targets?: Array<{ destination: string; depth: number; min?: number; max?: number }>;
}

export interface ModSlotState {
  index: number;
  source: string;
  destination: string;
  depth: number; // -1..1
  enabled: boolean;
  bipolar?: boolean;
  curve?: "linear" | "exp+" | "exp-" | "bipolarExp";
}

export interface TelemetryState {
  peakL?: number;
  peakR?: number;
  rmsL?: number;
  rmsR?: number;
  cpu?: number;
  voices?: number;
  [key: string]: number | undefined;
}

export interface SynthStatePayload {
  schemaVersion: number; // state/preset schema version, not bridge version
  synth: string;
  params: Record<string, number | ParamState>;
  macros?: MacroState[];
  modMatrix?: ModSlotState[];
  preset?: { id?: string; name?: string; factory?: boolean };
  telemetry?: TelemetryState;
}

export interface SetParamPayload {
  id: string;
  value: number;
  normalized?: ParamValueKind | boolean;
  gesture?: "begin" | "change" | "end";
}

export interface SetMacroPayload { id: string; value: number; }
export interface SetModSlotPayload extends ModSlotState {}
export interface LoadPresetPayload { id?: string; name?: string; path?: string; data?: unknown; }
export interface StateMigrationResult { ok: boolean; fromVersion: number; toVersion: number; warnings?: string[]; }

export type GetStateMessage = BridgeEnvelope<"getState", Record<string, never>>;
export type StateMessage = BridgeEnvelope<"state", SynthStatePayload>;
export type SetParamMessage = BridgeEnvelope<"setParam", SetParamPayload>;
export type ParamChangedMessage = BridgeEnvelope<"paramChanged", SetParamPayload>;
export type SetMacroMessage = BridgeEnvelope<"setMacro", SetMacroPayload>;
export type SetModSlotMessage = BridgeEnvelope<"setModSlot", SetModSlotPayload>;
export type TelemetryMessage = BridgeEnvelope<"telemetry", TelemetryState>;
export type LoadPresetMessage = BridgeEnvelope<"loadPreset", LoadPresetPayload>;
export type ErrorMessage = BridgeEnvelope<"error", { message: string; requestType?: string; details?: unknown }>;

export type BridgeMessage =
  | GetStateMessage
  | StateMessage
  | SetParamMessage
  | ParamChangedMessage
  | SetMacroMessage
  | SetModSlotMessage
  | TelemetryMessage
  | LoadPresetMessage
  | ErrorMessage;

export function isBridgeEnvelope(value: unknown): value is BridgeEnvelope<string, unknown> {
  return !!value && typeof value === "object" && "type" in value && "version" in value && "payload" in value;
}
