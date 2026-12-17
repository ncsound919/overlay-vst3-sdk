// @vitest-environment jsdom
import { afterEach, describe, expect, it, vi } from 'vitest';
import { act, cleanup, fireEvent, render, screen } from '@testing-library/react';
import { ChipStringOverlay } from './ChipStringOverlay';

afterEach(() => {
  cleanup();
  vi.useRealTimers();
});

describe('ChipStringOverlay', () => {
  it('renders the dialog with the embedded synth frame', () => {
    render(<ChipStringOverlay onClose={() => {}} />);
    expect(screen.getByRole('dialog', { name: 'ChipString synth editor' })).toBeTruthy();
    expect(screen.getByTitle('ChipString synth editor')).toBeTruthy();
    expect(screen.getByText('ChipString')).toBeTruthy();
  });

  it('close button and Escape both call onClose', () => {
    const onClose = vi.fn();
    render(<ChipStringOverlay onClose={onClose} />);
    fireEvent.click(screen.getByRole('button', { name: 'Close ChipString editor' }));
    expect(onClose).toHaveBeenCalledTimes(1);
    fireEvent.keyDown(window, { key: 'Escape' });
    expect(onClose).toHaveBeenCalledTimes(2);
  });

  it('reload button re-keys the frame without closing', () => {
    const onClose = vi.fn();
    render(<ChipStringOverlay onClose={onClose} />);
    const frameBefore = screen.getByTitle('ChipString synth editor');
    fireEvent.click(screen.getByRole('button', { name: 'Reload ChipString UI' }));
    expect(onClose).not.toHaveBeenCalled();
    expect(screen.getByTitle('ChipString synth editor')).toBeTruthy();
    expect(screen.getByTitle('ChipString synth editor')).not.toBe(frameBefore);
  });
});

describe('ChipStringOverlay embedded loader', () => {
  function frame(): HTMLIFrameElement {
    return screen.getByTitle('ChipString synth editor') as HTMLIFrameElement;
  }

  function serveRoot(node: Node | null): void {
    const doc = document.implementation.createHTMLDocument('frame');
    if (node) doc.body.appendChild(node);
    Object.defineProperty(frame(), 'contentDocument', {
      configurable: true,
      get: () => doc,
    });
  }

  it('shows a retry banner when the frame never renders a root', () => {
    vi.useFakeTimers();
    render(<ChipStringOverlay onClose={() => {}} />);
    expect(screen.queryByText(/embedded UI did not load/)).toBeNull();

    act(() => {
      vi.advanceTimersByTime(5999);
    });
    expect(screen.queryByText(/embedded UI did not load/)).toBeNull();

    act(() => {
      vi.advanceTimersByTime(1);
    });
    expect(screen.getByText(/embedded UI did not load/)).toBeTruthy();

    fireEvent.click(screen.getByRole('button', { name: 'Reload' }));
    expect(screen.queryByText(/embedded UI did not load/)).toBeNull();

    act(() => {
      vi.advanceTimersByTime(6000);
    });
    expect(screen.getByText(/embedded UI did not load/)).toBeTruthy();
  });

  it('stays quiet when the embedded app rendered content', () => {
    vi.useFakeTimers();
    render(<ChipStringOverlay onClose={() => {}} />);
    const filled = document.createElement('div');
    filled.id = 'root';
    filled.appendChild(document.createElement('canvas'));
    serveRoot(filled);

    act(() => {
      vi.advanceTimersByTime(6000);
    });
    expect(screen.queryByText(/embedded UI did not load/)).toBeNull();
  });

  it('stays quiet on an empty root element (the app mounts into it)', () => {
    vi.useFakeTimers();
    render(<ChipStringOverlay onClose={() => {}} />);
    const empty = document.createElement('div');
    empty.id = 'root';
    serveRoot(empty);

    act(() => {
      vi.advanceTimersByTime(6000);
    });
    expect(screen.getByText(/embedded UI did not load/)).toBeTruthy();
  });

  it('treats an inaccessible document as a load failure', () => {
    vi.useFakeTimers();
    render(<ChipStringOverlay onClose={() => {}} />);
    Object.defineProperty(frame(), 'contentDocument', {
      configurable: true,
      get() {
        throw new Error('cross-origin');
      },
    });

    expect(() =>
      act(() => {
        vi.advanceTimersByTime(6000);
      }),
    ).not.toThrow();
    expect(screen.getByText(/embedded UI did not load/)).toBeTruthy();
  });

  it('cancels the load timer and the Escape listener on unmount', () => {
    vi.useFakeTimers();
    const onClose = vi.fn();
    const { unmount } = render(<ChipStringOverlay onClose={onClose} />);
    unmount();

    act(() => {
      vi.advanceTimersByTime(6000);
    });
    fireEvent.keyDown(window, { key: 'Escape' });
    expect(onClose).not.toHaveBeenCalled();
  });
});
