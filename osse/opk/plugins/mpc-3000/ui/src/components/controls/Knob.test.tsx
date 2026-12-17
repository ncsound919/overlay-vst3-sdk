// @vitest-environment jsdom
import { describe, expect, it, vi } from 'vitest';
import { afterEach } from 'vitest';
import { cleanup, fireEvent, render, screen } from '@testing-library/react';

afterEach(() => cleanup());

vi.mock('../../hooks/useEngine', () => ({
  engineActions: {
    beginGesture: vi.fn(),
    endGesture: vi.fn(),
    setParamNormalised: vi.fn(),
  },
}));

import { engineActions } from '../../hooks/useEngine';
import { applyEvent } from '../../state/store';
import { Knob, ParamKnob, paramDisplay } from './Knob';

const mockedSet = () => vi.mocked(engineActions.setParamNormalised);

describe('Knob', () => {
  it('renders label and value text', () => {
    render(<Knob label="Cutoff" norm={0.5} display="1.2 kHz" onChange={() => {}} />);
    expect(screen.getByText('Cutoff')).toBeTruthy();
    expect(screen.getByText('1.2')).toBeTruthy();
    const slider = screen.getByRole('slider', { name: 'Cutoff' });
    expect(slider.getAttribute('aria-valuenow')).toBe('50');
    expect(slider.getAttribute('aria-valuetext')).toBe('1.2 kHz');
  });

  it('ArrowUp increases and ArrowDown decreases via onChange', () => {
    const onChange = vi.fn();
    const { rerender } = render(<Knob label="Gain" norm={0.5} display="0.0 dB" onChange={onChange} />);
    const slider = screen.getByRole('slider', { name: 'Gain' });
    fireEvent.keyDown(slider, { key: 'ArrowUp' });
    expect(onChange).toHaveBeenLastCalledWith(0.51);
    fireEvent.keyDown(slider, { key: 'ArrowDown' });
    expect(onChange).toHaveBeenLastCalledWith(0.49);
    rerender(<Knob label="Gain" norm={0.5} display="0.0 dB" onChange={onChange} />);
    fireEvent.keyDown(screen.getByRole('slider', { name: 'Gain' }), { key: 'End' });
    expect(onChange).toHaveBeenLastCalledWith(1);
    fireEvent.keyDown(screen.getByRole('slider', { name: 'Gain' }), { key: 'Home' });
    expect(onChange).toHaveBeenLastCalledWith(0);
  });

  it('double-click resets to default (0 unipolar, 0.5 bipolar)', () => {
    const onChange = vi.fn();
    const { rerender } = render(<Knob label="Pan" norm={0.8} display="R" onChange={onChange} />);
    fireEvent.doubleClick(screen.getByRole('slider', { name: 'Pan' }));
    expect(onChange).toHaveBeenLastCalledWith(0);
    rerender(<Knob label="Bal" norm={0.8} display="R" bipolar onChange={onChange} />);
    fireEvent.doubleClick(screen.getByRole('slider', { name: 'Bal' }));
    expect(onChange).toHaveBeenLastCalledWith(0.5);
  });

  it('disabled knob ignores keyboard', () => {
    const onChange = vi.fn();
    render(<Knob label="Off" norm={0.5} display="x" disabled onChange={onChange} />);
    fireEvent.keyDown(screen.getByRole('slider', { name: 'Off' }), { key: 'ArrowUp' });
    expect(onChange).not.toHaveBeenCalled();
  });

  it('Enter opens editor and committing valid text applies it', () => {
    const onTextCommit = vi.fn(() => true);
    const onChange = vi.fn();
    render(<Knob label="Freq" norm={0.5} display="440 Hz" onChange={onChange} onTextCommit={onTextCommit} />);
    fireEvent.keyDown(screen.getByRole('slider', { name: 'Freq' }), { key: 'Enter' });
    const input = screen.getByRole('textbox', { name: 'Freq value' });
    fireEvent.change(input, { target: { value: '250 Hz' } });
    fireEvent.keyDown(input, { key: 'Enter' });
    expect(onTextCommit).toHaveBeenCalledWith('250 Hz');
  });
});

describe('paramDisplay', () => {
  it('returns em dash for unknown param', () => {
    expect(paramDisplay('no.such.param')).toBe('—');
  });

  it('formats the default of a known param', () => {
    expect(paramDisplay('fx.delay.mix')).toBe('15 %');
  });
});

function sliderEl(name = 'Gain'): HTMLElement {
  return screen.getByRole('slider', { name });
}

function withPointerCapture(el: HTMLElement) {
  (el as unknown as { setPointerCapture: (id: number) => void }).setPointerCapture = vi.fn();
  (el as unknown as { releasePointerCapture: (id: number) => void }).releasePointerCapture = vi.fn();
}

describe('Knob value layout', () => {
  it('splits the numeric value from its unit', () => {
    render(<Knob label="Cutoff" norm={0.5} display="1.2 kHz" onChange={() => {}} />);
    const button = screen.getByRole('button');
    expect(button.textContent).toContain('1.2');
    expect(button.textContent).toContain('kHz');
  });

  it('keeps unitless values whole', () => {
    render(<Knob label="Shape" norm={0.5} display="Triangle" onChange={() => {}} />);
    expect(screen.getByRole('button').textContent).toContain('Triangle');
  });

  it('renders a custom size', () => {
    const { container } = render(<Knob label="Big" norm={0.2} display="0.2" size={96} onChange={() => {}} />);
    expect(sliderEl('Big')).toBeTruthy();
    expect(container.querySelector('svg')?.getAttribute('width')).toBe('96');
  });
});

describe('Knob text entry', () => {
  it('opens from the value button and closes on Escape', () => {
    const onTextCommit = vi.fn(() => true);
    render(<Knob label="Freq" norm={0.5} display="440 Hz" onChange={() => {}} onTextCommit={onTextCommit} />);
    fireEvent.click(screen.getByRole('button'));
    const input = screen.getByRole('textbox', { name: 'Freq value' }) as HTMLInputElement;
    expect(input.value).toBe('440 Hz');
    fireEvent.change(input, { target: { value: '250' } });
    expect(input.value).toBe('250');
    fireEvent.keyDown(input, { key: 'Escape' });
    expect(screen.queryByRole('textbox')).toBeNull();
    expect(onTextCommit).not.toHaveBeenCalled();
  });

  it('keeps editing when the commit is rejected and stops on blur', () => {
    const onTextCommit = vi.fn(() => false);
    render(<Knob label="Drive" norm={0.4} display="5 dB" onChange={() => {}} onTextCommit={onTextCommit} />);
    fireEvent.keyDown(sliderEl('Drive'), { key: 'Enter' });
    const input = screen.getByRole('textbox', { name: 'Drive value' });
    fireEvent.change(input, { target: { value: 'nope' } });
    fireEvent.keyDown(input, { key: 'Enter' });
    expect(onTextCommit).toHaveBeenCalledWith('nope');
    expect(screen.getByRole('textbox')).toBeTruthy();
    fireEvent.blur(screen.getByRole('textbox'));
    expect(screen.queryByRole('textbox')).toBeNull();
  });

  it('stops editing when the commit succeeds and ignores pointer down bubbling', () => {
    const onTextCommit = vi.fn(() => true);
    render(<Knob label="Rate" norm={0.3} display="2 Hz" onChange={() => {}} onTextCommit={onTextCommit} />);
    fireEvent.click(screen.getByRole('button'));
    const input = screen.getByRole('textbox', { name: 'Rate value' });
    fireEvent.pointerDown(input, { pointerId: 1 });
    fireEvent.change(input, { target: { value: '3 Hz' } });
    fireEvent.keyDown(input, { key: 'Enter' });
    expect(onTextCommit).toHaveBeenCalledWith('3 Hz');
    expect(screen.queryByRole('textbox')).toBeNull();
  });

  it('does not open an editor without onTextCommit', () => {
    render(<Knob label="Mix" norm={0.5} display="50 %" onChange={() => {}} />);
    fireEvent.click(screen.getByRole('button'));
    expect(screen.queryByRole('textbox')).toBeNull();
  });

  it('Enter on the knob is ignored without onTextCommit', () => {
    render(<Knob label="Mix" norm={0.5} display="50 %" onChange={() => {}} />);
    fireEvent.keyDown(sliderEl('Mix'), { key: 'Enter' });
    expect(screen.queryByRole('textbox')).toBeNull();
  });
});

describe('Knob dragging', () => {
  it('alt-click resets unipolar and bipolar knobs', () => {
    const onChange = vi.fn();
    const { rerender } = render(<Knob label="Pan" norm={0.8} display="R" onChange={onChange} />);
    fireEvent.pointerDown(sliderEl('Pan'), { altKey: true, pointerId: 1 });
    expect(onChange).toHaveBeenLastCalledWith(0);
    rerender(<Knob label="Pan" norm={0.8} display="R" bipolar onChange={onChange} />);
    fireEvent.pointerDown(sliderEl('Pan'), { altKey: true, pointerId: 1 });
    expect(onChange).toHaveBeenLastCalledWith(0.5);
  });

  it('drags vertically to change the value and ends the gesture', () => {
    const onChange = vi.fn();
    const onBegin = vi.fn();
    const onEnd = vi.fn();
    render(
      <Knob label="Gain" norm={0.5} display="0.0 dB" onChange={onChange} onBegin={onBegin} onEnd={onEnd} />,
    );
    const slider = sliderEl('Gain');
    withPointerCapture(slider);

    fireEvent.pointerDown(slider, { clientY: 100, pointerId: 1 });
    expect(onBegin).toHaveBeenCalledTimes(1);
    fireEvent.pointerMove(slider, { clientY: 64, pointerId: 1 });
    expect(onChange).toHaveBeenLastCalledWith(expect.closeTo(0.7, 6));
    fireEvent.pointerUp(slider, { pointerId: 1 });
    expect(onEnd).toHaveBeenCalledTimes(1);

    onChange.mockClear();
    fireEvent.pointerMove(slider, { clientY: 20, pointerId: 1 });
    expect(onChange).not.toHaveBeenCalled();
  });

  it('uses a fine drag with Shift and clamps at the ends', () => {
    const onChange = vi.fn();
    render(<Knob label="Gain" norm={0.5} display="0.0 dB" onChange={onChange} />);
    const slider = sliderEl('Gain');
    withPointerCapture(slider);
    fireEvent.pointerDown(slider, { clientY: 100, pointerId: 1 });
    fireEvent.pointerMove(slider, { clientY: 64, pointerId: 1, shiftKey: true });
    expect(onChange).toHaveBeenLastCalledWith(expect.closeTo(0.5 + 36 * (1 / 180) * 0.12, 6));
    fireEvent.pointerMove(slider, { clientY: -1000, pointerId: 1 });
    expect(onChange).toHaveBeenLastCalledWith(1);
    fireEvent.pointerMove(slider, { clientY: 5000, pointerId: 1 });
    expect(onChange).toHaveBeenLastCalledWith(0);
    fireEvent.pointerCancel(slider, { pointerId: 1 });
  });

  it('cancels without a drag and does not end a gesture twice', () => {
    const onEnd = vi.fn();
    render(<Knob label="Gain" norm={0.5} display="0 dB" onChange={() => {}} onEnd={onEnd} />);
    const slider = sliderEl('Gain');
    withPointerCapture(slider);
    fireEvent.pointerUp(slider, { pointerId: 1 });
    expect(onEnd).not.toHaveBeenCalled();
    fireEvent.pointerDown(slider, { clientY: 100, pointerId: 1 });
    fireEvent.pointerCancel(slider, { pointerId: 1 });
    expect(onEnd).toHaveBeenCalledTimes(1);
  });
});

describe('Knob wheel + keyboard extras', () => {
  it('steps with the wheel and a finer step with Shift', () => {
    const onChange = vi.fn();
    render(<Knob label="Gain" norm={0.5} display="0 dB" onChange={onChange} />);
    const slider = sliderEl('Gain');
    fireEvent.wheel(slider, { deltaY: -1 });
    expect(onChange).toHaveBeenLastCalledWith(0.51);
    fireEvent.wheel(slider, { deltaY: -1, shiftKey: true });
    expect(onChange).toHaveBeenLastCalledWith(0.502);
    fireEvent.wheel(slider, { deltaY: 1 });
    expect(onChange).toHaveBeenLastCalledWith(0.49);
  });

  it('pages, ticks finely and jumps with Home/End', () => {
    const onChange = vi.fn();
    render(<Knob label="Gain" norm={0.5} display="0 dB" onChange={onChange} />);
    const slider = sliderEl('Gain');
    fireEvent.keyDown(slider, { key: 'PageUp' });
    expect(onChange).toHaveBeenLastCalledWith(0.6);
    fireEvent.keyDown(slider, { key: 'PageDown' });
    expect(onChange).toHaveBeenLastCalledWith(0.4);
    fireEvent.keyDown(slider, { key: 'ArrowUp', shiftKey: true });
    expect(onChange).toHaveBeenLastCalledWith(0.501);
    fireEvent.keyDown(slider, { key: 'ArrowDown', shiftKey: true });
    expect(onChange).toHaveBeenLastCalledWith(0.499);
    fireEvent.keyDown(slider, { key: 'End' });
    expect(onChange).toHaveBeenLastCalledWith(1);
    fireEvent.keyDown(slider, { key: 'Home' });
    expect(onChange).toHaveBeenLastCalledWith(0);
    onChange.mockClear();
    fireEvent.keyDown(slider, { key: 'Tab' });
    expect(onChange).not.toHaveBeenCalled();
  });

  it('clamps keyboard steps at the limits', () => {
    const onChange = vi.fn();
    render(<Knob label="Low" norm={0.005} display="0" onChange={onChange} />);
    const slider = sliderEl('Low');
    fireEvent.keyDown(slider, { key: 'ArrowDown' });
    expect(onChange).toHaveBeenLastCalledWith(0);
    fireEvent.keyDown(slider, { key: 'ArrowUp' });
    expect(onChange).toHaveBeenLastCalledWith(expect.closeTo(0.015, 6));
  });
});

describe('Knob disabled', () => {
  it('ignores pointer, wheel and keyboard input', () => {
    const onChange = vi.fn();
    const onBegin = vi.fn();
    render(
      <Knob label="Locked" norm={0.5} display="x" disabled onChange={onChange} onBegin={onBegin} />,
    );
    const slider = sliderEl('Locked');
    withPointerCapture(slider);
    fireEvent.pointerDown(slider, { clientY: 20, pointerId: 1 });
    fireEvent.pointerMove(slider, { clientY: 0, pointerId: 1 });
    fireEvent.wheel(slider, { deltaY: -1 });
    fireEvent.keyDown(slider, { key: 'End' });
    expect(onChange).not.toHaveBeenCalled();
    expect(onBegin).not.toHaveBeenCalled();
    expect(slider.getAttribute('tabindex')).toBe('-1');
    expect(slider.style.cursor).toBe('default');
  });
});

describe('ParamKnob', () => {
  it('renders a known id and the unknown fallback', () => {
    const { unmount } = render(<ParamKnob id="fx.delay.mix" />);
    expect(screen.getByRole('slider', { name: 'Mix' })).toBeTruthy();
    expect(screen.getByText('15')).toBeTruthy();
    unmount();
    render(<ParamKnob id="no.such.param" />);
    expect(screen.getByText(/unknown param/)).toBeTruthy();
  });

  it('strips the bank prefix in short form', () => {
    const { unmount } = render(<ParamKnob id="pad.0.level" shortLabel />);
    expect(screen.getByRole('slider', { name: 'Level' })).toBeTruthy();
    unmount();
    render(<ParamKnob id="pad.0.level" />);
    expect(screen.getByRole('slider', { name: 'A01 Level' })).toBeTruthy();
  });

  it('snaps a dB value that lands within 0.3 dB of zero', () => {
    vi.clearAllMocks();
    applyEvent({ type: 'PARAM_CHANGED', id: 'pad.0.level', value: 60 / 66, origin: 'host' });
    render(<ParamKnob id="pad.0.level" />);
    fireEvent.keyDown(screen.getByRole('slider', { name: 'A01 Level' }), {
      key: 'ArrowUp',
      shiftKey: true,
    });
    expect(mockedSet()).toHaveBeenLastCalledWith('pad.0.level', expect.closeTo(60 / 66, 6));
  });

  it('keeps an ordinary step when far from 0 dB', () => {
    vi.clearAllMocks();
    applyEvent({ type: 'PARAM_CHANGED', id: 'pad.0.level', value: 0.5, origin: 'host' });
    render(<ParamKnob id="pad.0.level" />);
    fireEvent.keyDown(screen.getByRole('slider', { name: 'A01 Level' }), { key: 'ArrowUp' });
    expect(mockedSet()).toHaveBeenLastCalledWith('pad.0.level', expect.closeTo(0.51, 6));
  });

  it('commits typed Hz values and rejects bad text or units', () => {
    vi.clearAllMocks();
    render(<ParamKnob id="pad.0.cutoff" />);
    const open = () =>
      fireEvent.keyDown(screen.getByRole('slider', { name: 'A01 Cutoff' }), { key: 'Enter' });

    open();
    let input = screen.getByRole('textbox', { name: 'A01 Cutoff value' });
    fireEvent.change(input, { target: { value: '1.5k' } });
    fireEvent.keyDown(input, { key: 'Enter' });
    expect(screen.queryByRole('textbox')).toBeNull();
    expect(mockedSet()).toHaveBeenLastCalledWith('pad.0.cutoff', expect.any(Number));

    open();
    input = screen.getByRole('textbox', { name: 'A01 Cutoff value' });
    fireEvent.change(input, { target: { value: '250 hz' } });
    fireEvent.keyDown(input, { key: 'Enter' });
    expect(screen.queryByRole('textbox')).toBeNull();

    mockedSet().mockClear();
    open();
    input = screen.getByRole('textbox', { name: 'A01 Cutoff value' });
    fireEvent.change(input, { target: { value: '250 ms' } });
    fireEvent.keyDown(input, { key: 'Enter' });
    expect(screen.getByRole('textbox')).toBeTruthy();
    expect(mockedSet()).not.toHaveBeenCalled();
    fireEvent.keyDown(input, { key: 'Escape' });
    expect(screen.queryByRole('textbox')).toBeNull();

    open();
    input = screen.getByRole('textbox', { name: 'A01 Cutoff value' });
    fireEvent.change(input, { target: { value: 'abc' } });
    fireEvent.keyDown(input, { key: 'Enter' });
    expect(screen.getByRole('textbox')).toBeTruthy();
    expect(mockedSet()).not.toHaveBeenCalled();
    fireEvent.blur(input);
  });

  it('accepts a comma decimal with an explicit Hz unit', () => {
    vi.clearAllMocks();
    render(<ParamKnob id="pad.0.cutoff" />);
    fireEvent.keyDown(screen.getByRole('slider', { name: 'A01 Cutoff' }), { key: 'Enter' });
    const input = screen.getByRole('textbox', { name: 'A01 Cutoff value' });
    fireEvent.change(input, { target: { value: '2,5 kHz' } });
    fireEvent.keyDown(input, { key: 'Enter' });
    expect(screen.queryByRole('textbox')).toBeNull();
    expect(mockedSet()).toHaveBeenLastCalledWith('pad.0.cutoff', expect.any(Number));
  });
});
