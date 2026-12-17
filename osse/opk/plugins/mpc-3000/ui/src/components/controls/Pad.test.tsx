// @vitest-environment jsdom
import { cleanup, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { bankColor, Pad } from './Pad';
import type { PadState } from '../../types/protocol';

afterEach(() => cleanup());

function padState(over: Partial<PadState> = {}): PadState {
  return {
    active: false,
    voices: 0,
    sliceIndex: null,
    ...over,
  } as PadState;
}

describe('bankColor', () => {
  it('maps pad index to bank colour', () => {
    expect(bankColor(0)).toContain('bank-a');
    expect(bankColor(16)).toContain('bank-b');
    expect(bankColor(127)).toContain('bank-h');
  });
});

describe('Pad', () => {
  it('renders label and detail, empty dash when null', () => {
    render(
      <Pad
        state={padState()}
        label="A01"
        detailLabel={null}
        selected={false}
        onTrigger={() => {}}
        onRelease={() => {}}
        onSelect={() => {}}
      />,
    );
    expect(screen.getByText('A01')).toBeTruthy();
    const btn = screen.getByRole('button', { name: /A01/ });
    expect(btn.getAttribute('aria-label')).toContain('empty');
  });

  it('pointer down selects and triggers with velocity', () => {
    const onSelect = vi.fn();
    const onTrigger = vi.fn();
    const onRelease = vi.fn();
    render(
      <Pad
        state={padState()}
        label="A01"
        detailLabel="C3"
        detailNoun="note"
        selected={false}
        onTrigger={onTrigger}
        onRelease={onRelease}
        onSelect={onSelect}
      />,
    );
    const btn = screen.getByRole('button', { name: /A01/ });
    // jsdom lacks setPointerCapture
    (btn as HTMLButtonElement).setPointerCapture = vi.fn();
    vi.spyOn(btn, 'getBoundingClientRect').mockReturnValue({
      top: 0,
      height: 100,
    } as DOMRect);
    fireEvent.pointerDown(btn, { clientY: 10, pointerId: 1 });
    expect(onSelect).toHaveBeenCalledTimes(1);
    expect(onTrigger).toHaveBeenCalledTimes(1);
    // velocity near top is a hard hit
    expect(onTrigger.mock.calls[0][0]).toBeGreaterThan(100);
    fireEvent.pointerUp(btn);
    expect(onRelease).toHaveBeenCalled();
  });

  it('drives the backlight level from the hit velocity', () => {
    const { container } = render(
      <Pad
        state={padState({ active: true })}
        label="A01"
        detailLabel="C3"
        detailNoun="note"
        selected
        onTrigger={() => {}}
        onRelease={() => {}}
        onSelect={() => {}}
      />,
    );
    const btn = screen.getByRole('button', { name: /A01/ }) as HTMLButtonElement;
    btn.setPointerCapture = vi.fn();
    vi.spyOn(btn, 'getBoundingClientRect').mockReturnValue({ top: 0, height: 100 } as DOMRect);
    const glow = container.querySelector('.mpc-pad-backlight') as HTMLElement;
    expect(glow).toBeTruthy();

    // Hit near the bottom edge: soft.
    fireEvent.pointerDown(btn, { clientY: 92, pointerId: 1 });
    const soft = Number(glow.style.getPropertyValue('--pad-vel'));
    // Hit near the top edge: hard, so the pad lights up more.
    fireEvent.pointerDown(btn, { clientY: 8, pointerId: 2 });
    const hard = Number(glow.style.getPropertyValue('--pad-vel'));

    expect(soft).toBeGreaterThan(0);
    expect(hard).toBeLessThanOrEqual(1);
    expect(hard).toBeGreaterThan(soft);
  });

  it('shows voices badge and muted dimming', () => {
    render(
      <Pad
        state={padState({ voices: 3 })}
        label="B05"
        detailLabel="MUTE"
        selected
        muted
        onTrigger={() => {}}
        onRelease={() => {}}
        onSelect={() => {}}
      />,
    );
    expect(screen.getByText('3v')).toBeTruthy();
    expect(screen.getByRole('button', { name: /B05/ })).toBeTruthy();
  });

  it('labels details with the requested noun and reflects state', () => {
    const { container } = render(
      <Pad
        state={padState({ active: true, voices: 0 })}
        label="C02"
        detailLabel="C3"
        selected
        onTrigger={() => {}}
        onRelease={() => {}}
        onSelect={() => {}}
      />,
    );
    const btn = screen.getByRole('button', { name: 'C02 slice C3' });
    expect(btn.getAttribute('aria-pressed')).toBe('true');
    const pad = container.querySelector('.mpc-pad') as HTMLElement;
    expect(pad.classList.contains('is-active')).toBe(true);
    expect(pad.classList.contains('is-selected')).toBe(true);
    expect(pad.classList.contains('is-muted')).toBe(false);
  });

  it('paints the bank accent onto the edge and backlight', () => {
    const { container } = render(
      <Pad
        state={padState()}
        label="D01"
        detailLabel={null}
        selected={false}
        accent="#ff0000"
        onTrigger={() => {}}
        onRelease={() => {}}
        onSelect={() => {}}
      />,
    );
    const pad = container.querySelector('.mpc-pad') as HTMLElement;
    expect(pad.style.getPropertyValue('--pad-edge')).toBe('color-mix(in srgb, #ff0000 58%, transparent)');
    const glow = container.querySelector('.mpc-pad-backlight') as HTMLElement;
    expect(glow.style.getPropertyValue('--pad-glow')).toBe('#ff0000');
  });

  it('falls back to the neutral edge without an accent', () => {
    const { container } = render(
      <Pad
        state={padState()}
        label="D01"
        detailLabel={null}
        selected={false}
        onTrigger={() => {}}
        onRelease={() => {}}
        onSelect={() => {}}
      />,
    );
    const pad = container.querySelector('.mpc-pad') as HTMLElement;
    expect(pad.style.getPropertyValue('--pad-edge')).toBe('var(--line-strong)');
  });

  it('lights the edge on contact and holds it while voices ring', () => {
    const props = {
      label: 'A01',
      detailLabel: null,
      selected: false,
      onTrigger: () => {},
      onRelease: () => {},
      onSelect: () => {},
    };
    const { container, rerender } = render(<Pad state={padState()} {...props} />);
    const btn = screen.getByRole('button', { name: /A01/ }) as HTMLButtonElement;
    btn.setPointerCapture = vi.fn();
    vi.spyOn(btn, 'getBoundingClientRect').mockReturnValue({ top: 0, height: 100 } as DOMRect);
    const glow = container.querySelector('.mpc-pad-backlight') as HTMLElement;
    expect(Number(glow.style.getPropertyValue('--pad-vel'))).toBe(0);

    // The engine has not reported yet, but the finger is down.
    fireEvent.pointerDown(btn, { clientY: 20, pointerId: 1 });
    expect(Number(glow.style.getPropertyValue('--pad-vel'))).toBeGreaterThan(0);
    fireEvent.pointerUp(btn);
    expect(Number(glow.style.getPropertyValue('--pad-vel'))).toBe(0);

    // A released one-shot still has voices, so its edge stays lit.
    rerender(<Pad state={padState({ voices: 2 })} {...props} />);
    expect(Number(glow.style.getPropertyValue('--pad-vel'))).toBeGreaterThan(0);
  });
});

function dataTransfer(data: Record<string, string> = {}, types: string[] = Object.keys(data)) {
  return {
    types,
    dropEffect: 'none',
    getData: (type: string) => data[type] ?? '',
  };
}

function renderDropPad(onSampleDrop: (path: string, paths?: string[]) => void, onContextMenu?: (e: React.MouseEvent<HTMLButtonElement>) => void) {
  render(
    <Pad
      state={padState()}
      label="A01"
      detailLabel="C3"
      selected={false}
      onTrigger={() => {}}
      onRelease={() => {}}
      onSelect={() => {}}
      onSampleDrop={onSampleDrop}
      onContextMenu={onContextMenu}
    />,
  );
  return screen.getByRole('button', { name: /A01/ });
}

describe('Pad drag and drop', () => {
  it('accepts supported drags and reports a single dropped path', () => {
    const onSampleDrop = vi.fn();
    const btn = renderDropPad(onSampleDrop);

    const over = dataTransfer({}, ['text/plain']);
    expect(fireEvent.dragOver(btn, { dataTransfer: over })).toBe(false);
    expect(over.dropEffect).toBe('copy');
    const overMulti = dataTransfer({}, ['application/x-mpc-sample-paths']);
    expect(fireEvent.dragOver(btn, { dataTransfer: overMulti })).toBe(false);
    const overPath = dataTransfer({}, ['application/x-mpc-sample-path']);
    expect(fireEvent.dragOver(btn, { dataTransfer: overPath })).toBe(false);
    const overOther = dataTransfer({}, ['application/x-other']);
    expect(fireEvent.dragOver(btn, { dataTransfer: overOther })).toBe(true);
    expect(overOther.dropEffect).toBe('none');

    fireEvent.drop(btn, { dataTransfer: dataTransfer({ 'text/plain': 'C:/samples/kick.wav' }) });
    expect(onSampleDrop).toHaveBeenLastCalledWith('C:/samples/kick.wav', undefined);
  });

  it('prefers the explicit sample path over text/plain', () => {
    const onSampleDrop = vi.fn();
    const btn = renderDropPad(onSampleDrop);
    fireEvent.drop(btn, {
      dataTransfer: dataTransfer({
        'application/x-mpc-sample-path': 'C:/samples/snare.wav',
        'text/plain': 'ignored.wav',
      }),
    });
    expect(onSampleDrop).toHaveBeenLastCalledWith('C:/samples/snare.wav', undefined);
  });

  it('parses a multi-path payload and falls back to its first entry', () => {
    const onSampleDrop = vi.fn();
    const btn = renderDropPad(onSampleDrop);
    fireEvent.drop(btn, {
      dataTransfer: dataTransfer({
        'application/x-mpc-sample-paths': JSON.stringify(['C:/a.wav', '', 7, 'C:/b.wav']),
      }),
    });
    expect(onSampleDrop).toHaveBeenLastCalledWith('C:/a.wav', ['C:/a.wav', 'C:/b.wav']);
  });

  it('ignores an unreadable multi-path payload with no single path', () => {
    const onSampleDrop = vi.fn();
    const btn = renderDropPad(onSampleDrop);
    expect(
      fireEvent.drop(btn, {
        dataTransfer: dataTransfer({ 'application/x-mpc-sample-paths': '{bad' }),
      }),
    ).toBe(true);
    expect(
      fireEvent.drop(btn, {
        dataTransfer: dataTransfer({ 'application/x-mpc-sample-paths': '{"x":1}' }),
      }),
    ).toBe(true);
    expect(
      fireEvent.drop(btn, {
        dataTransfer: dataTransfer({ 'application/x-mpc-sample-paths': '[]' }),
      }),
    ).toBe(true);
    expect(onSampleDrop).not.toHaveBeenCalled();
  });

  it('ignores drops without a handler and empty payloads', () => {
    render(
      <Pad
        state={padState()}
        label="A01"
        detailLabel={null}
        selected={false}
        onTrigger={() => {}}
        onRelease={() => {}}
        onSelect={() => {}}
      />,
    );
    const plain = screen.getByRole('button', { name: /A01/ });
    expect(fireEvent.dragOver(plain, { dataTransfer: dataTransfer({}, ['text/plain']) })).toBe(true);
    expect(fireEvent.drop(plain, { dataTransfer: dataTransfer({ 'text/plain': 'x.wav' }) })).toBe(true);
  });
});

describe('Pad context menu and release edges', () => {
  it('opens the context menu only when a handler is provided', () => {
    const onContextMenu = vi.fn();
    const btn = renderDropPad(vi.fn(), onContextMenu);
    expect(fireEvent.contextMenu(btn)).toBe(false);
    expect(onContextMenu).toHaveBeenCalledTimes(1);

    cleanup();
    render(
      <Pad
        state={padState()}
        label="A02"
        detailLabel={null}
        selected={false}
        onTrigger={() => {}}
        onRelease={() => {}}
        onSelect={() => {}}
      />,
    );
    expect(fireEvent.contextMenu(screen.getByRole('button', { name: /A02/ }))).toBe(true);
  });

  it('releases on pointer up/cancel and only on leave with a button held', () => {
    const onRelease = vi.fn();
    render(
      <Pad
        state={padState()}
        label="A03"
        detailLabel={null}
        selected={false}
        onTrigger={() => {}}
        onRelease={onRelease}
        onSelect={() => {}}
      />,
    );
    const btn = screen.getByRole('button', { name: /A03/ });
    fireEvent.pointerLeave(btn, { buttons: 0 });
    expect(onRelease).not.toHaveBeenCalled();
    fireEvent.pointerLeave(btn, { buttons: 1 });
    expect(onRelease).toHaveBeenCalledTimes(1);
    fireEvent.pointerUp(btn);
    expect(onRelease).toHaveBeenCalledTimes(2);
    fireEvent.pointerCancel(btn);
    expect(onRelease).toHaveBeenCalledTimes(3);
  });
});
