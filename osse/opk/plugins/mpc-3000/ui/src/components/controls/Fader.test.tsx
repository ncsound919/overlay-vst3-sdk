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
import { ParamFader, ParamVFader } from './Fader';

const mockedSet = () => vi.mocked(engineActions.setParamNormalised);

describe('ParamFader', () => {
  it('renders label and value for a known param', () => {
    render(<ParamFader id="program.transpose" />);
    expect(screen.getByRole('slider', { name: 'Transpose' })).toBeTruthy();
  });

  it('shows unknown-param fallback', () => {
    render(<ParamFader id="no.such.param" />);
    expect(screen.getByText(/unknown param/)).toBeTruthy();
  });

  it('ArrowRight increases norm via engineActions', () => {
    render(<ParamFader id="program.transpose" />);
    const slider = screen.getByRole('slider', { name: 'Transpose' });
    fireEvent.keyDown(slider, { key: 'ArrowRight' });
    expect(mockedSet()).toHaveBeenCalled();
    const last = mockedSet().mock.calls.at(-1)?.[1] as number;
    expect(last).toBeGreaterThan(0);
  });

  it('double-click resets bipolar param to 0.5', () => {
    render(<ParamFader id="program.transpose" />);
    fireEvent.doubleClick(screen.getByRole('slider', { name: 'Transpose' }));
    expect(mockedSet()).toHaveBeenLastCalledWith('program.transpose', 0.5);
  });
});

describe('ParamVFader', () => {
  it('renders vertical fader and handles ArrowUp', () => {
    render(<ParamVFader id="program.transpose" />);
    const slider = screen.getByRole('slider', { name: 'Transpose' });
    fireEvent.keyDown(slider, { key: 'ArrowUp' });
    expect(mockedSet()).toHaveBeenCalled();
  });

  it('shows unknown-param fallback', () => {
    render(<ParamVFader id="no.such.param" />);
    expect(screen.getByText(/unknown param/)).toBeTruthy();
  });
});

function trackOf(slider: HTMLElement): HTMLElement {
  return slider.firstElementChild as HTMLElement;
}

function withPointerCapture(slider: HTMLElement) {
  (slider as unknown as { setPointerCapture: (id: number) => void }).setPointerCapture = vi.fn();
  (slider as unknown as { releasePointerCapture: (id: number) => void }).releasePointerCapture = vi.fn();
}

function mockRect(track: HTMLElement, rect: Partial<DOMRect>) {
  vi.spyOn(track, 'getBoundingClientRect').mockReturnValue({ left: 0, top: 0, width: 200, height: 100, ...rect } as DOMRect);
}

describe('ParamFader compact + display', () => {
  it('uses the short label and shows the value underneath', () => {
    render(<ParamFader id="fx.comp.threshold" compact />);
    expect(screen.getByText('Thresh')).toBeTruthy();
    expect(screen.getByText('-12.0 dB')).toBeTruthy();
    expect(screen.queryByText('Comp Thr')).toBeNull();
  });

  it('shortens every compact label substitution', () => {
    render(
      <>
        <ParamFader id="fx.crush.rate" compact />
        <ParamFader id="fx.delay.feedback" compact />
        <ParamFader id="fx.limiter.ceiling" compact />
      </>,
    );
    expect(screen.getByText('Down')).toBeTruthy();
    expect(screen.getByText('Fdbk')).toBeTruthy();
    expect(screen.getByText('Ceil')).toBeTruthy();
  });

  it('exposes slider semantics and the formatted value', () => {
    render(<ParamFader id="program.transpose" />);
    const slider = screen.getByRole('slider', { name: 'Transpose' });
    expect(slider.getAttribute('aria-valuenow')).toBe('50');
    expect(slider.getAttribute('aria-valuemin')).toBe('0');
    expect(slider.getAttribute('aria-valuemax')).toBe('100');
    expect(slider.getAttribute('aria-valuetext')).toBe('0 st');
    expect(slider.getAttribute('tabindex')).toBe('0');
    expect(screen.getByTitle('Transpose')).toBeTruthy();
  });
});

describe('ParamFader pointer drags', () => {
  it('maps pointer x to the normalised value and wraps a gesture', () => {
    vi.clearAllMocks();
    render(<ParamFader id="program.transpose" />);
    const slider = screen.getByRole('slider', { name: 'Transpose' });
    withPointerCapture(slider);
    mockRect(trackOf(slider), { left: 0, width: 200 });

    fireEvent.pointerDown(slider, { clientX: 50, pointerId: 1 });
    expect(mockedSet()).toHaveBeenLastCalledWith('program.transpose', 0.25);
    expect(vi.mocked(engineActions.beginGesture)).toHaveBeenLastCalledWith('program.transpose');

    fireEvent.pointerMove(slider, { clientX: 150, pointerId: 1 });
    expect(mockedSet()).toHaveBeenLastCalledWith('program.transpose', 0.75);

    fireEvent.pointerUp(slider, { pointerId: 1 });
    expect(vi.mocked(engineActions.endGesture)).toHaveBeenLastCalledWith('program.transpose');

    mockedSet().mockClear();
    fireEvent.pointerMove(slider, { clientX: 10, pointerId: 1 });
    expect(mockedSet()).not.toHaveBeenCalled();
  });

  it('ignores moves without a drag and clamps to the track', () => {
    vi.clearAllMocks();
    render(<ParamFader id="program.transpose" />);
    const slider = screen.getByRole('slider', { name: 'Transpose' });
    withPointerCapture(slider);
    mockRect(trackOf(slider), { left: 10, width: 100 });

    fireEvent.pointerMove(slider, { clientX: 60, pointerId: 1 });
    expect(mockedSet()).not.toHaveBeenCalled();

    fireEvent.pointerDown(slider, { clientX: 5, pointerId: 1 });
    expect(mockedSet()).toHaveBeenLastCalledWith('program.transpose', 0);
    fireEvent.pointerMove(slider, { clientX: 500, pointerId: 1 });
    expect(mockedSet()).toHaveBeenLastCalledWith('program.transpose', 1);
    fireEvent.pointerUp(slider, { pointerId: 1 });
  });

  it('does nothing when the track has no width', () => {
    vi.clearAllMocks();
    render(<ParamFader id="program.transpose" />);
    const slider = screen.getByRole('slider', { name: 'Transpose' });
    withPointerCapture(slider);
    mockRect(trackOf(slider), { width: 0 });
    fireEvent.pointerDown(slider, { clientX: 50, pointerId: 1 });
    expect(mockedSet()).not.toHaveBeenCalled();
    fireEvent.pointerCancel(slider, { pointerId: 1 });
  });

  it('cancels the gesture without moving', () => {
    vi.clearAllMocks();
    render(<ParamFader id="program.transpose" />);
    const slider = screen.getByRole('slider', { name: 'Transpose' });
    withPointerCapture(slider);
    mockRect(trackOf(slider), { left: 0, width: 100 });
    fireEvent.pointerDown(slider, { clientX: 50, pointerId: 1 });
    fireEvent.pointerCancel(slider, { pointerId: 1 });
    expect(vi.mocked(engineActions.endGesture)).toHaveBeenCalledWith('program.transpose');
    mockedSet().mockClear();
    fireEvent.pointerMove(slider, { clientX: 80, pointerId: 1 });
    expect(mockedSet()).not.toHaveBeenCalled();
  });
});

describe('ParamFader keyboard', () => {
  it('steps coarsely and finely in both directions', () => {
    vi.clearAllMocks();
    render(<ParamFader id="program.transpose" />);
    const slider = screen.getByRole('slider', { name: 'Transpose' });
    fireEvent.keyDown(slider, { key: 'ArrowRight' });
    expect(mockedSet()).toHaveBeenLastCalledWith('program.transpose', 0.52);
    fireEvent.keyDown(slider, { key: 'ArrowUp' });
    expect(mockedSet()).toHaveBeenLastCalledWith('program.transpose', 0.52);
    fireEvent.keyDown(slider, { key: 'ArrowLeft' });
    expect(mockedSet()).toHaveBeenLastCalledWith('program.transpose', 0.48);
    fireEvent.keyDown(slider, { key: 'ArrowDown' });
    expect(mockedSet()).toHaveBeenLastCalledWith('program.transpose', 0.48);
    fireEvent.keyDown(slider, { key: 'ArrowRight', shiftKey: true });
    expect(mockedSet()).toHaveBeenLastCalledWith('program.transpose', 0.502);
    fireEvent.keyDown(slider, { key: 'ArrowLeft', shiftKey: true });
    expect(mockedSet()).toHaveBeenLastCalledWith('program.transpose', 0.498);
  });

  it('clamps arrow steps at the ends and ignores other keys', () => {
    vi.clearAllMocks();
    render(<ParamFader id="program.transpose" />);
    const slider = screen.getByRole('slider', { name: 'Transpose' });
    fireEvent.keyDown(slider, { key: 'Home' });
    expect(mockedSet()).not.toHaveBeenCalled();
    fireEvent.keyDown(slider, { key: 'ArrowRight', shiftKey: false });
    expect(mockedSet()).toHaveBeenLastCalledWith('program.transpose', 0.52);
  });

  it('double-click resets unipolar params to zero', () => {
    vi.clearAllMocks();
    render(<ParamFader id="fx.delay.mix" />);
    fireEvent.doubleClick(screen.getByRole('slider', { name: 'Mix' }));
    expect(mockedSet()).toHaveBeenLastCalledWith('fx.delay.mix', 0);
  });
});

describe('ParamVFader pointer + keys', () => {
  it('maps pointer y to the normalised value', () => {
    vi.clearAllMocks();
    render(<ParamVFader id="program.transpose" />);
    const slider = screen.getByRole('slider', { name: 'Transpose' });
    withPointerCapture(slider);
    mockRect(trackOf(slider), { top: 0, height: 100 });

    fireEvent.pointerDown(slider, { clientY: 25, pointerId: 1 });
    expect(mockedSet()).toHaveBeenLastCalledWith('program.transpose', 0.75);
    expect(vi.mocked(engineActions.beginGesture)).toHaveBeenLastCalledWith('program.transpose');
    fireEvent.pointerMove(slider, { clientY: 75, pointerId: 1 });
    expect(mockedSet()).toHaveBeenLastCalledWith('program.transpose', 0.25);
    fireEvent.pointerUp(slider, { pointerId: 1 });
    expect(vi.mocked(engineActions.endGesture)).toHaveBeenCalled();

    mockedSet().mockClear();
    fireEvent.pointerMove(slider, { clientY: 50, pointerId: 1 });
    expect(mockedSet()).not.toHaveBeenCalled();
  });

  it('clamps, ignores zero height and cancels', () => {
    vi.clearAllMocks();
    render(<ParamVFader id="program.transpose" />);
    const slider = screen.getByRole('slider', { name: 'Transpose' });
    withPointerCapture(slider);
    mockRect(trackOf(slider), { top: 10, height: 100 });

    fireEvent.pointerDown(slider, { clientY: -50, pointerId: 1 });
    expect(mockedSet()).toHaveBeenLastCalledWith('program.transpose', 1);
    fireEvent.pointerMove(slider, { clientY: 500, pointerId: 1 });
    expect(mockedSet()).toHaveBeenLastCalledWith('program.transpose', 0);
    fireEvent.pointerCancel(slider, { pointerId: 1 });
    expect(vi.mocked(engineActions.endGesture)).toHaveBeenCalled();

    vi.clearAllMocks();
    mockRect(trackOf(slider), { height: 0 });
    fireEvent.pointerDown(slider, { clientY: 20, pointerId: 1 });
    expect(mockedSet()).not.toHaveBeenCalled();
  });

  it('steps with the keyboard and resets on double-click', () => {
    vi.clearAllMocks();
    render(<ParamVFader id="program.transpose" />);
    const slider = screen.getByRole('slider', { name: 'Transpose' });
    fireEvent.keyDown(slider, { key: 'ArrowUp' });
    expect(mockedSet()).toHaveBeenLastCalledWith('program.transpose', 0.52);
    fireEvent.keyDown(slider, { key: 'ArrowRight' });
    expect(mockedSet()).toHaveBeenLastCalledWith('program.transpose', 0.52);
    fireEvent.keyDown(slider, { key: 'ArrowDown' });
    expect(mockedSet()).toHaveBeenLastCalledWith('program.transpose', 0.48);
    fireEvent.keyDown(slider, { key: 'ArrowLeft' });
    expect(mockedSet()).toHaveBeenLastCalledWith('program.transpose', 0.48);
    fireEvent.keyDown(slider, { key: 'ArrowUp', shiftKey: true });
    expect(mockedSet()).toHaveBeenLastCalledWith('program.transpose', 0.502);
    fireEvent.keyDown(slider, { key: 'ArrowDown', shiftKey: true });
    expect(mockedSet()).toHaveBeenLastCalledWith('program.transpose', 0.498);
    fireEvent.doubleClick(slider);
    expect(mockedSet()).toHaveBeenLastCalledWith('program.transpose', 0.5);
  });
});
