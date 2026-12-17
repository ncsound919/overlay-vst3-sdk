// @vitest-environment jsdom
import { afterEach, describe, expect, it, vi } from 'vitest';
import { EVENT_ID, PROTOCOL_VERSION, type ReceivedEvent } from '../types/protocol';
import { JuceBridge } from './JuceBridge';

const savedJuce = () => (window as unknown as { __JUCE__?: unknown }).__JUCE__;

afterEach(() => {
  delete (window as unknown as { __JUCE__?: unknown }).__JUCE__;
  vi.restoreAllMocks();
});

describe('JuceBridge native emitEvent path', () => {
  it('stamps protocolVersion+seq and invokes __juce__invoke with postMessage params', () => {
    const emitEvent = vi.fn();
    let captured: ((payload: unknown) => void) | null = null;
    (window as never as { __JUCE__: unknown }).__JUCE__ = {
      backend: {
        emitEvent,
        addEventListener: (_id: string, cb: (payload: unknown) => void) => {
          captured = cb;
        },
      },
    };

    const bridge = new JuceBridge();
    expect(bridge.mode).toBe('native');
    expect(captured).not.toBeNull();

    const seq = bridge.send({ type: 'UI_READY' });
    expect(emitEvent).toHaveBeenCalledTimes(1);
    const [eventId, obj] = emitEvent.mock.calls[0] as [string, { name: string; params: string[]; resultId: number }];
    expect(eventId).toBe('__juce__invoke');
    expect(obj.name).toBe('postMessage');
    expect(obj.params).toHaveLength(1);
    const envelope = JSON.parse(obj.params[0]) as { type: string; protocolVersion: string; seq: number };
    expect(envelope.type).toBe('UI_READY');
    expect(envelope.protocolVersion).toBe(PROTOCOL_VERSION);
    expect(envelope.seq).toBe(seq);

    const seq2 = bridge.send({ type: 'UI_READY' });
    expect(seq2).toBe(seq + 1);
  });

  it('delivers native events to subscribers and stops after unsubscribe', () => {
    let captured: ((payload: unknown) => void) | null = null;
    (window as never as { __JUCE__: unknown }).__JUCE__ = {
      backend: {
        emitEvent: vi.fn(),
        addEventListener: (id: string, cb: (payload: unknown) => void) => {
          expect(id).toBe(EVENT_ID);
          captured = cb;
        },
      },
    };

    const bridge = new JuceBridge();
    const seen: ReceivedEvent[] = [];
    const unsubscribe = bridge.subscribe((event) => {
      seen.push(event);
    });

    captured!({ type: 'ACK', refSeq: 1 });
    expect(seen).toEqual([{ type: 'ACK', refSeq: 1 }]);

    unsubscribe();
    captured!({ type: 'ACK', refSeq: 2 });
    expect(seen).toHaveLength(1);
  });

  it('accepts stringified payloads but drops malformed or typeless ones', () => {
    let captured: ((payload: unknown) => void) | null = null;
    (window as never as { __JUCE__: unknown }).__JUCE__ = {
      backend: {
        emitEvent: vi.fn(),
        addEventListener: (_id: string, cb: (payload: unknown) => void) => {
          captured = cb;
        },
      },
    };

    const bridge = new JuceBridge();
    const seen: ReceivedEvent[] = [];
    bridge.subscribe((event) => {
      seen.push(event);
    });

    captured!(JSON.stringify({ type: 'ACK', refSeq: 7 }));
    expect(seen).toEqual([{ type: 'ACK', refSeq: 7 }]);

    expect(() => captured!('not-json{{{')).not.toThrow();
    expect(() => captured!({ noType: true })).not.toThrow();
    expect(seen).toHaveLength(1);
  });
});

describe('JuceBridge legacy postMessage path', () => {
  it('sends the envelope string straight to postMessage', () => {
    const postMessage = vi.fn();
    (window as never as { __JUCE__: unknown }).__JUCE__ = { postMessage };

    const bridge = new JuceBridge();
    expect(bridge.mode).toBe('native');
    const seq = bridge.send({ type: 'UI_READY' });
    expect(postMessage).toHaveBeenCalledTimes(1);
    const envelope = JSON.parse(postMessage.mock.calls[0][0] as string) as {
      type: string;
      protocolVersion: string;
      seq: number;
    };
    expect(envelope.type).toBe('UI_READY');
    expect(envelope.protocolVersion).toBe(PROTOCOL_VERSION);
    expect(envelope.seq).toBe(seq);
  });
});

describe('JuceBridge getNativeFunction path', () => {
  it('sends through the native postMessage function', () => {
    const nativePost = vi.fn();
    (window as never as { __JUCE__: unknown }).__JUCE__ = {
      backend: {
        getNativeFunction: (name: string) => {
          expect(name).toBe('postMessage');
          return nativePost;
        },
      },
    };

    const bridge = new JuceBridge();
    expect(bridge.mode).toBe('native');
    const seq = bridge.send({ type: 'UI_READY' });
    expect(nativePost).toHaveBeenCalledTimes(1);
    const envelope = JSON.parse(nativePost.mock.calls[0][0] as string) as {
      type: string;
      protocolVersion: string;
      seq: number;
    };
    expect(envelope.protocolVersion).toBe(PROTOCOL_VERSION);
    expect(envelope.seq).toBe(seq);
  });
});

describe('JuceBridge mock fallback', () => {
  it('uses the mock backend when no host is present and sequences sends', () => {
    expect(savedJuce()).toBeUndefined();
    const bridge = new JuceBridge();
    expect(bridge.mode).toBe('mock');
    const first = bridge.send({ type: 'UI_READY' });
    const second = bridge.send({ type: 'UI_READY' });
    expect(second).toBe(first + 1);
  });
});
