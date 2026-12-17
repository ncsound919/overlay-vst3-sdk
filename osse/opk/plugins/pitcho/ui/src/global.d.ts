export {};

// The handle JUCE's WebBrowserComponent returns from addEventListener and
// expects back in removeEventListener - a [eventId, id] tuple, not a number.
type WebViewEventHandle = [eventId: string, id: number];

declare global {
  interface Window {
    __JUCE__: {
      backend: {
        addEventListener: (
          id: string,
          callback: (payload?: any) => void,
        ) => WebViewEventHandle;
        removeEventListener: (handle: WebViewEventHandle) => void;
        emitEvent: (id: string, payload?: any) => void;
      };
      initialisationData: Record<string, any>;
    };
  }
}
