// @vitest-environment jsdom
import { cleanup, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { SongRowActions } from './SongRowActions';

afterEach(() => cleanup());

function renderActions(overrides: Partial<Parameters<typeof SongRowActions>[0]> = {}) {
  const props = {
    isActive: false,
    noteCount: 12,
    onSelect: vi.fn(),
    onOpenPianoRoll: vi.fn(),
    onDuplicate: vi.fn(),
    onQuantize: vi.fn(),
    sourceId: 'pat-1',
    onSession: vi.fn(),
    sessionSummary: null as string | null,
    promote: null as { n: number; onPromote: () => void } | null,
    ...overrides,
  };
  render(<SongRowActions {...props} />);
  return props;
}

describe('SongRowActions', () => {
  it('shows the program header and quick actions', () => {
    const props = renderActions();
    expect(screen.getByText('program')).toBeTruthy();
    expect(screen.getByText('12 notes')).toBeTruthy();
    expect(screen.queryByText('● active')).toBeNull();

    fireEvent.click(screen.getByTitle('Make this the active pattern without leaving Perform'));
    expect(props.onSelect).toHaveBeenCalledTimes(1);
    fireEvent.click(screen.getByTitle('Edit this program in the piano roll'));
    expect(props.onOpenPianoRoll).toHaveBeenCalledTimes(1);
    fireEvent.click(screen.getByTitle('Duplicate this program into a new pattern'));
    expect(props.onDuplicate).toHaveBeenCalledTimes(1);
    fireEvent.click(screen.getByTitle('Quantize this whole program to 16ths at full strength'));
    expect(props.onQuantize).toHaveBeenCalledTimes(1);
  });

  it('marks the active program and hides select', () => {
    renderActions({ isActive: true });
    expect(screen.getByText('● active')).toBeTruthy();
    expect(screen.queryByTitle('Make this the active pattern without leaving Perform')).toBeNull();
  });

  it('sends the chosen session style, role, seed and take flag', () => {
    const props = renderActions();
    fireEvent.change(screen.getByLabelText('Session style'), { target: { value: 'classic-bass' } });
    fireEvent.change(screen.getByLabelText('Session role'), { target: { value: 'bass' } });
    fireEvent.change(screen.getByLabelText('Session seed'), { target: { value: '42' } });
    fireEvent.click(screen.getByTitle('Generate session-player accompaniment from pat-1'));
    expect(props.onSession).toHaveBeenCalledWith({
      styleId: 'classic-bass',
      role: 'bass',
      seed: 42,
      take: false,
    });

    fireEvent.click(screen.getByTitle('Generate another take as a separate lane'));
    expect(props.onSession).toHaveBeenLastCalledWith({
      styleId: 'classic-bass',
      role: 'bass',
      seed: 42,
      take: true,
    });
  });

  it('defaults the seed to 7 and clamps junk input to 0', () => {
    const props = renderActions();
    fireEvent.click(screen.getByTitle('Generate session-player accompaniment from pat-1'));
    expect(props.onSession).toHaveBeenLastCalledWith({
      styleId: 'classic-melody',
      role: 'melody',
      seed: 7,
      take: false,
    });
    fireEvent.change(screen.getByLabelText('Session seed'), { target: { value: 'abc' } });
    expect((screen.getByLabelText('Session seed') as HTMLInputElement).value).toBe('0');
  });

  it('renders the session summary and promotes the latest take', () => {
    const onPromote = vi.fn();
    renderActions({
      sessionSummary: 'take 2 · producer 88',
      promote: { n: 2, onPromote },
    });
    expect(screen.getByText('take 2 · producer 88')).toBeTruthy();
    fireEvent.click(screen.getByTitle('Copy the latest take into the generated lane and select it'));
    expect(onPromote).toHaveBeenCalledTimes(1);
  });
});
