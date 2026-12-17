// @vitest-environment jsdom
import { afterEach, describe, expect, it, vi } from 'vitest';
import { cleanup, fireEvent, render, screen } from '@testing-library/react';
import { BankPadStrip } from './BankPadStrip';
import type { PadState } from '../../types/protocol';

afterEach(() => cleanup());

function padsWithSlice(at: number, slice: number | null): PadState[] {
  const arr = Array.from({ length: 128 }, () => ({ sliceIndex: null }) as PadState);
  arr[at] = { sliceIndex: slice } as PadState;
  return arr;
}

describe('BankPadStrip', () => {
  it('renders 16 pads of the bank with slice values', () => {
    render(
      <BankPadStrip bank="A" pads={padsWithSlice(0, 2)} commitStart={0} commitCount={0} onSelectPad={() => {}} />,
    );
    expect(screen.getByText('bank A pads')).toBeTruthy();
    expect(screen.getByRole('button', { name: /A01 slice 3/ })).toBeTruthy();
    expect(screen.getAllByText('—').length).toBeGreaterThan(0);
  });

  it('clicking a pad forwards its absolute index', () => {
    const onSelectPad = vi.fn();
    render(
      <BankPadStrip bank="B" pads={padsWithSlice(16, null)} commitStart={0} commitCount={0} onSelectPad={onSelectPad} />,
    );
    fireEvent.click(screen.getByRole('button', { name: /B01 empty/ }));
    expect(onSelectPad).toHaveBeenCalledWith(16);
  });

  it('previews where the next explicit Build lands', () => {
    render(
      <BankPadStrip bank="A" pads={padsWithSlice(0, null)} commitStart={14} commitCount={8} onSelectPad={() => {}} />,
    );
    // A14 + 8 slices overflows A, so the next Build steps to B01.
    expect(screen.getByText(/next Build → B01/)).toBeTruthy();
  });

  it('hides the preview when there is nothing to build', () => {
    render(
      <BankPadStrip bank="A" pads={padsWithSlice(0, null)} commitStart={0} commitCount={0} onSelectPad={() => {}} />,
    );
    expect(screen.queryByText(/next Build/)).toBeNull();
  });

  it('falls back to bank A for an unknown bank label', () => {
    const onSelectPad = vi.fn();
    render(
      <BankPadStrip bank="?" pads={padsWithSlice(0, null)} commitStart={0} commitCount={2} onSelectPad={onSelectPad} />,
    );
    fireEvent.click(screen.getByRole('button', { name: /A02 empty/ }));
    expect(onSelectPad).toHaveBeenCalledWith(1);
  });
});
