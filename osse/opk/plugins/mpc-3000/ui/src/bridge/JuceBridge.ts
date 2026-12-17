import {
  EVENT_ID,
  PROTOCOL_VERSION,
  type ReceivedEvent,
  type UiMessage,
} from '../types/protocol';
import { MockBackend } from './MockBackend';

/**
 * Transport shim over the JUCE WebBrowserComponent.
 *
 * Host shapes supported:
 *  - OPK WebView2 host: `window.chrome.webview.postMessage(string)` and a
 *    `message` event whose `data` is the JSON object posted by the plugin.
 *  - JUCE 8 with `withNativeIntegrationEnabled()`: `window.__JUCE__.backend`
 *    exposes `getNativeFunction(name)` and `addEventListener(id, cb)`.
 *  - Older/embedded hosts: `window.__JUCE__.postMessage` takes the string.
 *
 * When none is present we fall back to MockBackend so `npm run dev` renders
 * a fully interactive UI in a plain browser.
 */
interface WebView2MessageEvent {
  data: unknown;
}

interface WebView2Bridge {
  postMessage(message: string): void;
  addEventListener(type: 'message', handler: (event: WebView2MessageEvent) => void): void;
}

export class JuceBridge {
  private seq = 1;
  private invocationId = 1;
  private readonly listeners = new Set<(event: ReceivedEvent) => void>();
  private readonly post: ((message: string) => void) | null = null;
  private readonly mock: MockBackend | null = null;

  public readonly mode: 'native' | 'mock';

  constructor() {
    const juce = typeof window !== 'undefined' ? window.__JUCE__ : undefined;
    const backend = juce?.backend;
    const webview =
      typeof window !== 'undefined'
        ? (window as unknown as { chrome?: { webview?: WebView2Bridge } }).chrome?.webview
        : undefined;

    // JUCE 8 native integration: a native function is invoked through the
    // `__juce__invoke` event, not through the low-level postMessage channel.
    // Sending a raw string here is silently ignored by the backend (which
    // explains UI commands working in the mock but not in the plugin).
    if (backend && typeof backend.emitEvent === 'function' && typeof backend.addEventListener === 'function') {
      const emit = backend.emitEvent;
      this.post = (message: string) => {
        emit('__juce__invoke', {
          name: 'postMessage',
          params: [message],
          resultId: this.invocationId++,
        });
      };
    } else if (juce && typeof juce.postMessage === 'function') {
      // Legacy/embedded host: postMessage takes the message directly.
      this.post = (message: string) => juce.postMessage?.(message);
    } else if (backend && typeof backend.getNativeFunction === 'function') {
      // Older JUCE 8 build with the getNativeFunction helper.
      const nativePost = backend.getNativeFunction('postMessage');
      this.post = (message: string) => {
        void nativePost(message);
      };
    } else if (webview && typeof webview.postMessage === 'function') {
      // OPK WebView2 host: raw JSON strings in, parsed objects/arrays out.
      this.post = (message: string) => webview.postMessage(message);
    }

    this.mode = this.post ? 'native' : 'mock';

    const deliver = (payload: unknown): void => {
      try {
        const parsed = typeof payload === 'string' ? JSON.parse(payload) : payload;
        if (Array.isArray(parsed)) {
          for (const item of parsed) deliver(item);
          return;
        }
        if (parsed && typeof parsed === 'object' && 'type' in parsed) {
          this.dispatch(parsed as ReceivedEvent);
        }
      } catch {
        // Malformed native payloads are dropped rather than crashing the UI.
      }
    };

    if (backend && typeof backend.addEventListener === 'function') {
      backend.addEventListener(EVENT_ID, deliver);
    }

    if (webview && typeof webview.addEventListener === 'function') {
      webview.addEventListener('message', (event) => deliver(event.data));
    }

    if (!this.post) {
      this.mock = new MockBackend();
      this.mock.subscribe((event) => this.dispatch(event));
    }
  }

  private dispatch(event: ReceivedEvent): void {
    for (const listener of this.listeners) {
      listener(event);
    }
  }

  public subscribe(listener: (event: ReceivedEvent) => void): () => void {
    this.listeners.add(listener);
    return () => {
      this.listeners.delete(listener);
    };
  }

  /** Serialises one UI message, stamping protocol version and sequence. */
  public send(message: UiMessage): number {
    const seq = this.seq++;
    const envelope = { ...message, protocolVersion: PROTOCOL_VERSION, seq };

    if (this.post) {
      this.post(JSON.stringify(envelope));
    } else {
      this.mock?.handleMessage(envelope);
    }
    return seq;
  }
}

export const bridge = new JuceBridge();

// Devtools convenience: inspect outbound traffic from the embedded WebView.
if (typeof window !== 'undefined') {
  window.__mpcBridge = bridge;
}
