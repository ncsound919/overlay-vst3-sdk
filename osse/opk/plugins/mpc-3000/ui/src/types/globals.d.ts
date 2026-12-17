/**
 * Globals injected by the JUCE host and by the mock backend during browser
 * development. Keeping them in one declaration file stops `as any` from
 * leaking into component code.
 */

import type { PeakLevel } from '../lib/peaks';

type JuceBackend = {
  getNativeFunction?: (name: string) => (...args: unknown[]) => Promise<unknown>;
  addEventListener?: (event: string, cb: (payload: unknown) => void) => void;
  /** JUCE 8 native-integration event channel (__juce__invoke, __juce__complete). */
  emitEvent?: (eventId: string, object: unknown) => void;
};

declare global {
  interface Window {
    __JUCE__?: {
      postMessage?: (message: string) => void;
      backend?: JuceBackend;
    };

    /** Set by MockBackend when no native host is present. */
    __MPC_MOCK__?: boolean;
    /** Mock peak provider; the real app fetches binary from the resource provider. */
    __MPC_PEAK_SOURCE__?: (
      sampleId: string,
      level: number,
      bucketHint: number,
    ) => PeakLevel | Promise<PeakLevel>;
    /** Mock LCD renderer replacement. */
    __MPC_MOCK_LCD__?: boolean;
    /** Dev-only handle for inspecting outbound traffic. */
    __mpcBridge?: unknown;
  }
}

export {};
