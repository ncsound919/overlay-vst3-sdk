// @vitest-environment jsdom
import { afterEach, describe, expect, it, vi } from 'vitest';
import { cleanup, fireEvent, render, screen } from '@testing-library/react';
import { EditorInspector } from './EditorInspector';

afterEach(() => cleanup());

const baseProps = {
  slices: [],
  commitBank: 'A' as const,
  startPad: 0,
  programMode: 'drum' as const,
  autoCommit: false,
  autoRoute: 'none' as const,
  onCommitBankChange: () => {},
  onStartPadChange: () => {},
  onAutoCommitChange: () => {},
  onAutoRouteChange: () => {},
  onCommit: () => {},
  onSendSlices: () => {},
};

describe('EditorInspector', () => {
  it('renders chop banks, auto-commit switch and disabled commit with no slices', () => {
    render(<EditorInspector {...baseProps} />);
    expect(screen.getByText('Chop & Build Program')).toBeTruthy();
    expect(screen.getByRole('button', { name: 'H' })).toBeTruthy();
    const commit = screen.getByRole('button', { name: /Build program \(0 slices\)/ });
    expect((commit as HTMLButtonElement).disabled).toBe(true);
  });

  it('bank click, switch toggle and commit fire their callbacks', () => {
    const onCommitBankChange = vi.fn();
    const onAutoCommitChange = vi.fn();
    const onCommit = vi.fn();
    render(
      <EditorInspector
        {...baseProps}
        slices={[{ start: 0, end: 100 } as never, { start: 100, end: 200 } as never]}
        onCommitBankChange={onCommitBankChange}
        onAutoCommitChange={onAutoCommitChange}
        onCommit={onCommit}
      />,
    );
    fireEvent.click(screen.getByRole('button', { name: 'C' }));
    expect(onCommitBankChange).toHaveBeenCalledWith('C');
    fireEvent.click(screen.getByRole('switch'));
    expect(onAutoCommitChange).toHaveBeenCalledWith(true);
    fireEvent.click(screen.getByRole('button', { name: /Build program \(2 slices\)/ }));
    expect(onCommit).toHaveBeenCalledTimes(1);
  });

  it('program switch fires without leaving the panel', () => {
    const onProgramModeChange = vi.fn();
    render(<EditorInspector {...baseProps} onProgramModeChange={onProgramModeChange} />);
    fireEvent.click(screen.getByRole('button', { name: 'sample' }));
    expect(onProgramModeChange).toHaveBeenCalledWith('sample');
  });

  it('send buttons offer normal and original placement', () => {
    const onSendSlices = vi.fn();
    render(
      <EditorInspector
        {...baseProps}
        slices={[{ startFrame: 0, endFrame: 100 } as never, { startFrame: 100, endFrame: 200 } as never]}
        onSendSlices={onSendSlices}
      />,
    );
    fireEvent.click(screen.getByRole('button', { name: 'Normal' }));
    expect(onSendSlices).toHaveBeenCalledWith('normal');
    fireEvent.click(screen.getByRole('button', { name: 'Original' }));
    expect(onSendSlices).toHaveBeenCalledWith('original');
  });

  it('selected slice shows the mapped pad with tune/decay knobs', () => {
    render(
      <EditorInspector
        {...baseProps}
        slices={[{ startFrame: 0, endFrame: 100 } as never, { startFrame: 100, endFrame: 200 } as never]}
        selectedSlice={1}
        onSendSlices={() => {}}
      />,
    );
    expect(screen.getByText('Slice 2 → A02')).toBeTruthy();
  });

  it('slice region name commits on blur and shows in the panel title', () => {
    const onRenameSlice = vi.fn();
    render(
      <EditorInspector
        {...baseProps}
        slices={[{ index: 0, startFrame: 0, endFrame: 100, confidence: 1, name: 'kick' }]}
        selectedSlice={0}
        onRenameSlice={onRenameSlice}
      />,
    );
    expect(screen.getByText('Slice 1 “kick” → A01')).toBeTruthy();
    const input = screen.getByPlaceholderText(/Region name/) as HTMLInputElement;
    fireEvent.change(input, { target: { value: 'snare' } });
    fireEvent.blur(input);
    expect(onRenameSlice).toHaveBeenCalledWith(0, 'snare');
  });

  it('sample mode shows the keyboard-mapping label and pad input clamps', () => {
    const onStartPadChange = vi.fn();
    render(<EditorInspector {...baseProps} programMode="sample" onStartPadChange={onStartPadChange} />);
    expect(screen.getByText(/Sample mode: one root slice maps across keyboard\./)).toBeTruthy();
    const input = screen.getByRole('spinbutton');
    fireEvent.change(input, { target: { value: '99' } });
    expect(onStartPadChange).toHaveBeenCalledWith(15);
  });

  it('drum mode explains slice order and marks the pressed program button', () => {
    render(<EditorInspector {...baseProps} />);
    expect(screen.getByText(/Drum mode: slices assign to pads in order\./)).toBeTruthy();
    const drum = screen.getByRole('button', { name: 'drum' });
    const sampleMode = screen.getByRole('button', { name: 'sample' });
    expect(drum.getAttribute('aria-pressed')).toBe('true');
    expect(sampleMode.getAttribute('aria-pressed')).toBe('false');
  });

  it('program toggle is inert without a handler', () => {
    render(<EditorInspector {...baseProps} />);
    expect(() => fireEvent.click(screen.getByRole('button', { name: 'sample' }))).not.toThrow();
  });

  it('pad input clamps junk and zero to the first pad', () => {
    const onStartPadChange = vi.fn();
    render(<EditorInspector {...baseProps} onStartPadChange={onStartPadChange} />);
    const input = screen.getByRole('spinbutton');
    fireEvent.change(input, { target: { value: '0' } });
    expect(onStartPadChange).toHaveBeenLastCalledWith(0);
    fireEvent.change(input, { target: { value: '-5' } });
    expect(onStartPadChange).toHaveBeenLastCalledWith(0);
    fireEvent.change(input, { target: { value: 'junk' } });
    expect(onStartPadChange).toHaveBeenLastCalledWith(0);
  });

  it('auto-route select forwards the chosen policy', () => {
    const onAutoRouteChange = vi.fn();
    render(<EditorInspector {...baseProps} onAutoRouteChange={onAutoRouteChange} />);
    fireEvent.change(screen.getByRole('combobox'), { target: { value: 'by-bank' } });
    expect(onAutoRouteChange).toHaveBeenCalledWith('by-bank');
  });

  it('uses the singular slice word for a one-slice build', () => {
    render(
      <EditorInspector
        {...baseProps}
        slices={[{ index: 0, startFrame: 0, endFrame: 100, confidence: 1 }]}
      />,
    );
    expect(screen.getByRole('button', { name: /Build program \(1 slice\)/ })).toBeTruthy();
  });

  it('blocks build with the default message and no suggestion', () => {
    render(
      <EditorInspector
        {...baseProps}
        slices={[{ index: 0, startFrame: 0, endFrame: 100, confidence: 1 }]}
        commitBlocked
      />,
    );
    const build = screen.getByRole('button', { name: /Build program/ }) as HTMLButtonElement;
    expect(build.disabled).toBe(true);
    expect(build.title).toBe('Bank full — pick a target');
    expect(screen.getAllByText('Bank full — pick a target').length).toBeGreaterThan(0);
    expect(screen.queryByRole('button', { name: /^Use / })).toBeNull();
  });

  it('shows the blocked target, hint and applies the free suggestion', () => {
    const onApplySuggestion = vi.fn();
    render(
      <EditorInspector
        {...baseProps}
        slices={[{ index: 0, startFrame: 0, endFrame: 100, confidence: 1 }]}
        commitBlocked
        commitBlockedMessage="A is full"
        commitSuggestion={{ bank: 'B', startPad: 1 }}
        onApplySuggestion={onApplySuggestion}
      />,
    );
    expect(screen.getByText('A is full')).toBeTruthy();
    expect(screen.getByText(/A repeat Build would overwrite/)).toBeTruthy();
    const use = screen.getByRole('button', { name: 'Use B02' });
    expect(use.getAttribute('title')).toContain('B02');
    fireEvent.click(use);
    expect(onApplySuggestion).toHaveBeenCalledTimes(1);
  });

  it('hides the suggestion button when there is no apply handler', () => {
    render(
      <EditorInspector
        {...baseProps}
        slices={[{ index: 0, startFrame: 0, endFrame: 100, confidence: 1 }]}
        commitBlocked
        commitSuggestion={{ bank: 'B', startPad: 1 }}
      />,
    );
    expect(screen.getByText(/A repeat Build would overwrite/)).toBeTruthy();
    expect(screen.queryByRole('button', { name: /^Use / })).toBeNull();
  });

  it('renames the selected slice on Enter as well as blur', () => {
    const onRenameSlice = vi.fn();
    render(
      <EditorInspector
        {...baseProps}
        slices={[{ index: 0, startFrame: 0, endFrame: 100, confidence: 1 }]}
        selectedSlice={0}
        onRenameSlice={onRenameSlice}
      />,
    );
    const input = screen.getByPlaceholderText(/Region name/) as HTMLInputElement;
    fireEvent.change(input, { target: { value: '  snare  ' } });
    input.focus();
    fireEvent.keyDown(input, { key: 'Enter' });
    expect(onRenameSlice).toHaveBeenCalledWith(0, 'snare');
  });

  it('shows a nameless slice title and tolerates no rename handler', () => {
    render(
      <EditorInspector
        {...baseProps}
        slices={[{ index: 0, startFrame: 0, endFrame: 100, confidence: 1 }]}
        selectedSlice={0}
      />,
    );
    expect(screen.getByText('Slice 1 → A01')).toBeTruthy();
    const input = screen.getByPlaceholderText(/Region name/);
    fireEvent.change(input, { target: { value: 'kick' } });
    expect(() => fireEvent.blur(input)).not.toThrow();
  });

  it('hides the slice panel when selected, missing or off the pad map', () => {
    const slice = { index: 0, startFrame: 0, endFrame: 100, confidence: 1 };
    const { rerender } = render(<EditorInspector {...baseProps} slices={[slice]} />);
    expect(screen.queryByPlaceholderText(/Region name/)).toBeNull();

    rerender(<EditorInspector {...baseProps} slices={[slice]} selectedSlice={3} />);
    expect(screen.queryByPlaceholderText(/Region name/)).toBeNull();

    rerender(
      <EditorInspector {...baseProps} slices={[slice, { ...slice, index: 1 }]} selectedSlice={1} />,
    );
    expect(screen.getByPlaceholderText(/Region name/)).toBeTruthy();

    // H15 + slice 1 would land on pad 129: outside the 128-pad map.
    rerender(
      <EditorInspector
        {...baseProps}
        slices={[slice, { ...slice, index: 1 }]}
        selectedSlice={1}
        commitBank="H"
        startPad={15}
      />,
    );
    expect(screen.queryByPlaceholderText(/Region name/)).toBeNull();

    // H15 + slice 0 is pad 128 (H16), the last valid pad.
    rerender(
      <EditorInspector
        {...baseProps}
        slices={[slice]}
        selectedSlice={0}
        commitBank="H"
        startPad={15}
      />,
    );
    expect(screen.getByText(/Slice 1 → H16/)).toBeTruthy();
  });
});
