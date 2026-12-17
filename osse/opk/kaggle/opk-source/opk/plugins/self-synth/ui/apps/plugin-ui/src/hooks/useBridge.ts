// useBridge — React hook wrapping the bridge protocol — AGPL-3.0-or-later
//
// Provides:
//  - `snapshot`: latest SessionSnapshot (null until the host sends one).
//  - `mixer`: latest MixerSnapshot (null until the host sends one).
//  - `visualRef`: latest VisualFrame, held in a ref on purpose — it arrives at
//    ~30 Hz and must not re-render the whole app.
//  - `linked`: whether a native transport exists at all.
//  - `dispatch`: typed wrapper around sendToNative; safe when the bridge is
//    absent (the message is dropped so the UI still runs in dev mode).

import { useCallback, useEffect, useReducer, useRef } from "react";
import {
  type FromNative,
  type IngestStatus,
  type MixerSnapshot,
  type PackSnapshot,
  type SessionSnapshot,
  type ToNative,
  type VisualFrame,
  bridgeAvailable,
  onFromNative,
  sendToNative,
} from "selfsynth-ui-protocol";

export interface IngestFrame {
  status: IngestStatus;
  detail: string;
}

export interface BridgeState {
  snapshot: SessionSnapshot | null;
  mixer: MixerSnapshot | null;
  pack: PackSnapshot | null;
  connected: boolean;
  lastError: string | null;
  notice: string | null;
  /** Latest host report per ingested reference id. */
  ingest: Record<string, IngestFrame>;
}

type Action =
  | { type: "snapshot"; data: SessionSnapshot }
  | { type: "mixer"; data: MixerSnapshot }
  | { type: "pack"; data: PackSnapshot }
  | { type: "notice"; message: string }
  | { type: "ingest"; id: string; status: IngestStatus; detail: string }
  | { type: "error"; message: string };

function reducer(state: BridgeState, action: Action): BridgeState {
  switch (action.type) {
    case "snapshot":
      return { ...state, snapshot: action.data, connected: true, lastError: null };
    case "mixer":
      return { ...state, mixer: action.data, connected: true };
    case "pack":
      return { ...state, pack: action.data, connected: true };
    case "notice":
      return { ...state, notice: action.message, connected: true };
    case "ingest":
      return {
        ...state,
        connected: true,
        ingest: { ...state.ingest, [action.id]: { status: action.status, detail: action.detail } },
      };
    case "error":
      return { ...state, lastError: action.message };
  }
}

const INITIAL: BridgeState = {
  snapshot: null,
  mixer: null,
  pack: null,
  connected: false,
  lastError: null,
  notice: null,
  ingest: {},
};

export function useBridge() {
  const [state, dispatch] = useReducer(reducer, INITIAL);
  const visualRef = useRef<VisualFrame | null>(null);

  useEffect(() => {
    const unsub = onFromNative((msg: FromNative) => {
      switch (msg.type) {
        case "snapshot":
          dispatch({ type: "snapshot", data: msg.data });
          break;
        case "mixer":
          dispatch({ type: "mixer", data: msg.data });
          break;
        case "pack":
          dispatch({ type: "pack", data: msg.data });
          break;
        case "notice":
          dispatch({ type: "notice", message: msg.message });
          break;
        case "ingest":
          dispatch({ type: "ingest", id: msg.id, status: msg.status, detail: msg.detail });
          break;
        case "error":
          dispatch({ type: "error", message: msg.message });
          break;
        case "visual":
          visualRef.current = msg.data;
          break;
      }
    });

    // Ask for a full snapshot so a re-opened plugin window repopulates at once.
    sendToNative({ type: "requestSnapshot" });
    sendToNative({ type: "requestMixer" });
    sendToNative({ type: "requestPack" });

    return unsub;
  }, []);

  const send = useCallback((msg: ToNative) => {
    sendToNative(msg);
  }, []);

  return {
    ...state,
    linked: bridgeAvailable(),
    visualRef,
    dispatch: send,
  };
}
