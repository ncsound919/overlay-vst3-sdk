// @vitest-environment jsdom
import { cleanup, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { EditorToolbar } from './EditorToolbar';
import type { MemoryState, SampleInfo, Slice } from '../../types/protocol';

afterEach(cleanup);

const sample: SampleInfo = {
  id: 's1',
  name: 'break.wav',
  frames: 44100 * 2,
  channels: 2,
  sampleRate: 44100,
};

const memory: MemoryState = { liveBytes: 1024, liveCap: 8192, slotsUsed: 1, slotsCap: 8 };

function baseProps(overrides = {}) {
  return {
    mode: 'threshold' as const,
    onModeChange: vi.fn(),
    slices: 8,
    onSlicesChange: vi.fn(),
    gridDivisions: 16,
    onGridDivisionsChange: vi.fn(),
    sensitivity: 50,
    onSensitivityChange: vi.fn(),
    onDetect: vi.fn(),
    onZoomOut: vi.fn(),
    onZoomIn: vi.fn(),
    onFit: vi.fn(),
    snapToZero: false,
    onSnapToZeroChange: vi.fn(),
    sample,
    selected: null,
    selection: null,
    memory,
    ...overrides,
  };
}

describe('EditorToolbar', () => {
  it('renders mode buttons, sample name and zoom controls', () => {
    render(<EditorToolbar {...baseProps()} />);
    for (const label of ['Threshold', 'Grid', 'Regions', 'BPM', 'Manual']) {
      expect(screen.getByRole('button', { name: label })).toBeTruthy();
    }
    expect(screen.getByText('break.wav')).toBeTruthy();
    expect(screen.getByRole('button', { name: /Detect/ })).toBeTruthy();
    expect(screen.getByRole('button', { name: 'Zoom in' })).toBeTruthy();
    expect(screen.getByRole('button', { name: 'Zoom out' })).toBeTruthy();
    expect(screen.getByRole('button', { name: 'Fit sample to view' })).toBeTruthy();
  });

  it('calls onModeChange when a mode button is clicked', () => {
    const onModeChange = vi.fn();
    render(<EditorToolbar {...baseProps({ onModeChange })} />);
    fireEvent.click(screen.getByRole('button', { name: 'Grid' }));
    expect(onModeChange).toHaveBeenCalledWith('grid');
  });

  it('shows sensitivity input in threshold mode and forwards clamped changes', () => {
    const onSensitivityChange = vi.fn();
    render(<EditorToolbar {...baseProps({ onSensitivityChange })} />);
    const input = screen.getByDisplayValue('50') as HTMLInputElement;
    expect(input).toBeTruthy();
    fireEvent.change(input, { target: { value: '70' } });
    expect(onSensitivityChange).toHaveBeenCalledWith(70);
  });

  it('calls detect, snap, and zoom callbacks', () => {
    const props = baseProps();
    render(<EditorToolbar {...props} />);
    fireEvent.click(screen.getByRole('button', { name: /Detect/ }));
    expect(props.onDetect).toHaveBeenCalledTimes(1);
    fireEvent.click(screen.getByRole('button', { name: 'ZC' }));
    expect(props.onSnapToZeroChange).toHaveBeenCalledWith(true);
    fireEvent.click(screen.getByRole('button', { name: 'Zoom in' }));
    expect(props.onZoomIn).toHaveBeenCalledTimes(1);
    fireEvent.click(screen.getByRole('button', { name: 'Zoom out' }));
    expect(props.onZoomOut).toHaveBeenCalledTimes(1);
    fireEvent.click(screen.getByRole('button', { name: 'Fit sample to view' }));
    expect(props.onFit).toHaveBeenCalledTimes(1);
  });

  it('marks the active mode and swaps the numeric input per mode', () => {
    const { rerender } = render(<EditorToolbar {...baseProps()} />);
    expect(screen.getByRole('button', { name: 'Threshold' }).getAttribute('aria-pressed')).toBe('true');
    expect(screen.getByRole('button', { name: 'Grid' }).getAttribute('aria-pressed')).toBe('false');

    rerender(<EditorToolbar {...baseProps({ mode: 'grid' })} />);
    expect(screen.getByRole('button', { name: 'Grid' }).getAttribute('aria-pressed')).toBe('true');
    expect(screen.getByText(/divisions/)).toBeTruthy();
    expect(screen.getByRole('spinbutton')).toBeTruthy();

    rerender(<EditorToolbar {...baseProps({ mode: 'regions' })} />);
    expect(screen.getByText(/slices/)).toBeTruthy();

    rerender(<EditorToolbar {...baseProps({ mode: 'bpm' })} />);
    expect(screen.queryByRole('spinbutton')).toBeNull();

    rerender(<EditorToolbar {...baseProps({ mode: 'manual' })} />);
    expect(screen.queryByRole('spinbutton')).toBeNull();
    const detect = screen.getByRole('button', { name: /Detect/ }) as HTMLButtonElement;
    expect(detect.disabled).toBe(true);
  });

  it('clamps the sensitivity input to 0-100 and treats junk as 0', () => {
    const onSensitivityChange = vi.fn();
    render(<EditorToolbar {...baseProps({ onSensitivityChange })} />);
    const input = screen.getByRole('spinbutton');
    fireEvent.change(input, { target: { value: '150' } });
    expect(onSensitivityChange).toHaveBeenLastCalledWith(100);
    fireEvent.change(input, { target: { value: '-4' } });
    expect(onSensitivityChange).toHaveBeenLastCalledWith(0);
    fireEvent.change(input, { target: { value: '' } });
    expect(onSensitivityChange).toHaveBeenLastCalledWith(0);
    fireEvent.change(input, { target: { value: 'not a number' } });
    expect(onSensitivityChange).toHaveBeenLastCalledWith(0);
    fireEvent.change(input, { target: { value: '42' } });
    expect(onSensitivityChange).toHaveBeenLastCalledWith(42);
  });

  it('clamps grid divisions and region slice counts', () => {
    const onGridDivisionsChange = vi.fn();
    const { rerender } = render(
      <EditorToolbar {...baseProps({ mode: 'grid', onGridDivisionsChange })} />,
    );
    const grid = screen.getByRole('spinbutton');
    fireEvent.change(grid, { target: { value: '200' } });
    expect(onGridDivisionsChange).toHaveBeenLastCalledWith(128);
    fireEvent.change(grid, { target: { value: '1' } });
    expect(onGridDivisionsChange).toHaveBeenLastCalledWith(2);
    fireEvent.change(grid, { target: { value: '' } });
    expect(onGridDivisionsChange).toHaveBeenLastCalledWith(16);
    fireEvent.change(grid, { target: { value: '32' } });
    expect(onGridDivisionsChange).toHaveBeenLastCalledWith(32);

    const onSlicesChange = vi.fn();
    rerender(<EditorToolbar {...baseProps({ mode: 'regions', onSlicesChange })} />);
    const regions = screen.getByRole('spinbutton');
    fireEvent.change(regions, { target: { value: '200' } });
    expect(onSlicesChange).toHaveBeenLastCalledWith(64);
    fireEvent.change(regions, { target: { value: '1' } });
    expect(onSlicesChange).toHaveBeenLastCalledWith(2);
    fireEvent.change(regions, { target: { value: 'junk' } });
    expect(onSlicesChange).toHaveBeenLastCalledWith(8);
  });

  it('reflects and toggles the zero-crossing magnet', () => {
    const onSnapToZeroChange = vi.fn();
    const { rerender } = render(
      <EditorToolbar {...baseProps({ snapToZero: true, onSnapToZeroChange })} />,
    );
    const zc = screen.getByRole('button', { name: 'ZC' });
    expect(zc.getAttribute('aria-pressed')).toBe('true');
    fireEvent.click(zc);
    expect(onSnapToZeroChange).toHaveBeenCalledWith(false);

    rerender(<EditorToolbar {...baseProps({ snapToZero: false, onSnapToZeroChange })} />);
    expect(screen.getByRole('button', { name: 'ZC' }).getAttribute('aria-pressed')).toBe('false');
    fireEvent.click(screen.getByRole('button', { name: 'ZC' }));
    expect(onSnapToZeroChange).toHaveBeenLastCalledWith(true);
  });

  it('shows the selected slice or drag selection timing', () => {
    const slice = { index: 1, startFrame: 0, endFrame: 22050, confidence: 1 } as Slice;
    const { container, rerender } = render(<EditorToolbar {...baseProps()} />);
    expect(container.textContent).toContain('none selected');

    rerender(<EditorToolbar {...baseProps({ selected: slice })} />);
    expect(container.textContent).toMatch(/SL 02 ·/);
    expect(container.textContent).toContain('→');

    rerender(<EditorToolbar {...baseProps({ selected: slice, selection: { start: 0, end: 44100 } })} />);
    expect(container.textContent).toContain('→');
    expect(container.textContent).not.toMatch(/SL 02 ·/);
  });

  it('summarises stereo/mono, sample rate and memory in the title', () => {
    const { rerender } = render(<EditorToolbar {...baseProps()} />);
    const title = screen.getByTitle(/break.wav/).getAttribute('title') ?? '';
    expect(title).toContain('stereo');
    expect(title).toContain('44.1k');
    expect(title).toMatch(/MB/);

    rerender(
      <EditorToolbar
        {...baseProps({ sample: { ...sample, channels: 1, sampleRate: 48000 } })}
      />,
    );
    const monoTitle = screen.getByTitle(/break.wav/).getAttribute('title') ?? '';
    expect(monoTitle).toContain('mono');
    expect(monoTitle).toContain('48.0k');
  });
});
