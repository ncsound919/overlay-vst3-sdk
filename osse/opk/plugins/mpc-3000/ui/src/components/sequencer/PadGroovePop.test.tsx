// @vitest-environment jsdom
import { cleanup, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { PadGroovePop } from './PadGroovePop';

afterEach(() => cleanup());

function renderPop(overrides: Partial<Parameters<typeof PadGroovePop>[0]> = {}) {
  const props = {
    label: 'A01',
    groove: { swing: 50, nudgeBeats: 0 },
    onChange: vi.fn(),
    onAudition: vi.fn(),
    onAddSound: vi.fn(),
    onEraseRow: vi.fn(),
    onClearPad: vi.fn(),
    onOpenFx: vi.fn(),
    onClose: vi.fn(),
    ...overrides,
  };
  const view = render(<PadGroovePop {...props} />);
  return { ...props, view };
}

describe('PadGroovePop', () => {
  it('renders the swing and nudge values for the row', () => {
    renderPop();
    expect(screen.getByRole('dialog', { name: 'Row groove A01' })).toBeTruthy();
    const swing = screen.getByLabelText('A01 swing percent') as HTMLInputElement;
    expect(swing.value).toBe('50');
    const nudge = screen.getByLabelText('A01 nudge ticks') as HTMLInputElement;
    expect(nudge.value).toBe('0');
    expect(screen.getByLabelText('Swing preset 54 percent')).toBeTruthy();
    expect(screen.getByLabelText('Swing preset 58 percent')).toBeTruthy();
    expect(screen.getByLabelText('Swing preset 61 percent')).toBeTruthy();
  });

  it('commits swing presets and slider drags', () => {
    const onChange = vi.fn();
    renderPop({ onChange });
    fireEvent.click(screen.getByLabelText('Swing preset 61 percent'));
    expect(onChange).toHaveBeenLastCalledWith({ swing: 61, nudgeBeats: 0 });
    fireEvent.click(screen.getByLabelText('Swing preset 54 percent'));
    expect(onChange).toHaveBeenLastCalledWith({ swing: 54, nudgeBeats: 0 });
    fireEvent.change(screen.getByLabelText('A01 swing percent'), { target: { value: '70' } });
    expect(onChange).toHaveBeenLastCalledWith({ swing: 70, nudgeBeats: 0 });
  });

  it('commits nudges in ticks and resets on double click', () => {
    const onChange = vi.fn();
    renderPop({ onChange });
    const nudge = screen.getByLabelText('A01 nudge ticks');
    fireEvent.change(nudge, { target: { value: '6' } });
    expect(onChange).toHaveBeenLastCalledWith({ swing: 50, nudgeBeats: 0.0625 });
    fireEvent.change(nudge, { target: { value: '48' } });
    // Half a 16th is the maximum nudge, so 48 ticks clamps to 12.
    expect(onChange).toHaveBeenLastCalledWith({ swing: 50, nudgeBeats: 0.125 });
    expect((screen.getByLabelText('A01 nudge ticks') as HTMLInputElement).value).toBe('12');
    fireEvent.doubleClick(nudge);
    expect(onChange).toHaveBeenLastCalledWith({ swing: 50, nudgeBeats: 0 });
  });

  it('follows mutated groove props', () => {
    const props = renderPop();
    props.view.rerender(<PadGroovePop {...props} groove={{ swing: 61, nudgeBeats: -0.025 }} />);
    expect((screen.getByLabelText('A01 swing percent') as HTMLInputElement).value).toBe('61');
    expect((screen.getByLabelText('A01 nudge ticks') as HTMLInputElement).value).toBe('-2');
  });

  it('wires every action button', () => {
    const props = renderPop();
    fireEvent.click(screen.getByTitle('Hear this row'));
    expect(props.onAudition).toHaveBeenCalledTimes(1);
    fireEvent.click(screen.getByTitle('Open browser to load a sound onto this pad'));
    expect(props.onAddSound).toHaveBeenCalledTimes(1);
    fireEvent.click(screen.getByTitle("Remove this row's steps from the pattern"));
    expect(props.onEraseRow).toHaveBeenCalledTimes(1);
    fireEvent.click(screen.getByTitle('Unload the sample from this pad'));
    expect(props.onClearPad).toHaveBeenCalledTimes(1);
    fireEvent.click(screen.getByTitle('Open FX rack for this channel'));
    expect(props.onOpenFx).toHaveBeenCalledTimes(1);
    fireEvent.click(screen.getByLabelText('Close row groove'));
    expect(props.onClose).toHaveBeenCalledTimes(1);
  });

  it('hides the knobs and destructive actions in minimal mode', () => {
    const props = renderPop({ minimal: true });
    expect(screen.queryByLabelText('A01 swing percent')).toBeNull();
    expect(screen.queryByText('＋ Sound')).toBeNull();
    expect(screen.queryByText('Erase row')).toBeNull();
    expect(screen.queryByText('Clear pad')).toBeNull();
    fireEvent.click(screen.getByTitle('Hear this row'));
    expect(props.onAudition).toHaveBeenCalled();
    expect(screen.getByTitle('Open FX rack for this channel')).toBeTruthy();
  });

  it('still shows audition when sound actions and audition flags differ', () => {
    renderPop({ showSoundActions: false, showAudition: false });
    expect(screen.queryByText('＋ Sound')).toBeNull();
    expect(screen.queryByText('Clear pad')).toBeNull();
    expect(screen.queryByTitle('Hear this row')).toBeNull();
    expect(screen.getByText('Erase row')).toBeTruthy();
  });

  it('renders children and the last-sound reload shortcut', () => {
    const props = renderPop({
      lastSoundName: 'kick_808_01.wav',
      onReloadLast: vi.fn(),
      children: <div>extra actions</div>,
    });
    expect(screen.getByText('last: kick_808_01.wav')).toBeTruthy();
    fireEvent.click(screen.getByTitle('Reload the last sample onto this pad'));
    expect(props.onReloadLast).toHaveBeenCalledTimes(1);
    expect(screen.getByText('extra actions')).toBeTruthy();
  });

  it('shows the last sound without a reload button when no handler exists', () => {
    renderPop({ lastSoundName: 'snare.wav' });
    expect(screen.getByText('last: snare.wav')).toBeTruthy();
    expect(screen.queryByTitle('Reload the last sample onto this pad')).toBeNull();
  });

  it('stops clicks from bubbling to the grid behind it', () => {
    const onBubble = vi.fn();
    render(
      <div onClick={onBubble}>
        <PadGroovePop
          label="A01"
          groove={{ swing: 50, nudgeBeats: 0 }}
          onChange={vi.fn()}
          onAudition={vi.fn()}
          onAddSound={vi.fn()}
          onEraseRow={vi.fn()}
          onClearPad={vi.fn()}
          onOpenFx={vi.fn()}
          onClose={vi.fn()}
        />
      </div>,
    );
    fireEvent.click(screen.getByRole('dialog'));
    expect(onBubble).not.toHaveBeenCalled();
  });
});
