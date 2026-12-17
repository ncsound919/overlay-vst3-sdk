// @vitest-environment jsdom
import { cleanup, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { StepGrid } from './StepGrid';

afterEach(() => cleanup());

describe('StepGrid', () => {
  it('renders one row per pad and 16 steps per beat', () => {
    render(
      <StepGrid
        notes={[]}
        pitches={[0, 1]}
        lengthBeats={1}
        rowLabel={(p) => `A0${p + 1}`}
        currentBeat={0}
        playing={false}
        onToggle={() => {}}
      />,
    );
    expect(screen.getByRole('grid', { name: 'Step sequencer' })).toBeTruthy();
    expect(screen.getAllByRole('rowheader')).toHaveLength(2);
    // 2 rows x 4 steps.
    expect(screen.getAllByRole('gridcell')).toHaveLength(8);
  });

  it('marks sounding steps and toggles on click', () => {
    const onToggle = vi.fn();
    render(
      <StepGrid
        notes={[{ id: 'n1', pitch: 0, startBeat: 0.25, velocity: 100 }]}
        pitches={[0]}
        lengthBeats={1}
        rowLabel={() => 'A01'}
        currentBeat={0}
        playing={false}
        onToggle={onToggle}
      />,
    );
    expect(screen.getByLabelText('Step 2 A01, on')).toBeTruthy();
    expect(screen.getByLabelText('Step 1 A01, off')).toBeTruthy();
    fireEvent.click(screen.getByLabelText('Step 1 A01, off'));
    expect(onToggle).toHaveBeenCalledWith(0, 0);
    fireEvent.click(screen.getByLabelText('Step 2 A01, on'));
    expect(onToggle).toHaveBeenCalledWith(0, 0.25);
  });

  it('lights the row of the pad selected on the perform surface', () => {
    render(
      <StepGrid
        notes={[]}
        pitches={[0, 1]}
        lengthBeats={1}
        rowLabel={(p) => `A0${p + 1}`}
        currentBeat={0}
        playing={false}
        onToggle={() => {}}
        activePitch={1}
      />,
    );
    const headers = screen.getAllByRole('rowheader');
    expect(headers[0].getAttribute('aria-current')).toBeNull();
    expect(headers[1].getAttribute('aria-current')).toBe('true');
  });

  it('marks the row whose pad is sounding', () => {
    render(
      <StepGrid
        notes={[]}
        pitches={[0, 1]}
        lengthBeats={1}
        rowLabel={(p) => `A0${p + 1}`}
        currentBeat={0}
        playing={false}
        onToggle={() => {}}
        soundingPitches={new Set([1])}
      />,
    );
    const headers = screen.getAllByRole('rowheader');
    expect(headers[0].getAttribute('data-sounding')).toBeNull();
    expect(headers[1].getAttribute('data-sounding')).toBe('true');
    expect(headers[1].className).toContain('border-[var(--mpc-accent)]');
    expect(headers[0].className).toContain('border-transparent');
  });

  it('distinguishes muted steps', () => {
    render(
      <StepGrid
        notes={[{ id: 'n1', pitch: 0, startBeat: 0, velocity: 100, mute: true }]}
        pitches={[0]}
        lengthBeats={1}
        rowLabel={() => 'A01'}
        currentBeat={0}
        playing={false}
        onToggle={() => {}}
      />,
    );
    expect(screen.getByLabelText('Step 1 A01, muted')).toBeTruthy();
  });

  it('labels bar starts and dots, and wraps borders every fourth step', () => {
    const { container } = render(
      <StepGrid
        notes={[]}
        pitches={[0]}
        lengthBeats={4}
        rowLabel={() => 'A01'}
        currentBeat={0}
        playing={false}
        onToggle={() => {}}
      />,
    );
    expect(screen.getAllByRole('gridcell')).toHaveLength(16);
    expect(screen.getAllByText('·')).toHaveLength(12);
    for (const bar of ['1', '2', '3', '4']) {
      expect(screen.getByText(bar)).toBeTruthy();
    }
    const cells = screen.getAllByRole('gridcell');
    expect(cells[3].className).toContain('mr-1');
    expect(cells[2].className).not.toContain('mr-1');
    // The colgroup header placeholders are aria-hidden, so the grid stays clean.
    expect(container.querySelectorAll('[aria-hidden]').length).toBeGreaterThan(0);
  });

  it('lights the playhead column only while playing', () => {
    const props = {
      notes: [],
      pitches: [0],
      lengthBeats: 4,
      rowLabel: () => 'A01',
      currentBeat: 1.3,
      onToggle: () => {},
    };
    const { rerender } = render(<StepGrid {...props} playing={true} />);
    const cells = screen.getAllByRole('gridcell');
    expect(cells[5].className).toContain('outline');
    expect(cells[4].className).not.toContain('outline');

    rerender(<StepGrid {...props} playing={false} />);
    for (const cell of screen.getAllByRole('gridcell')) {
      expect(cell.className).not.toContain('outline');
    }
  });

  it('toggles the start beat of each column, including custom grids', () => {
    const onToggle = vi.fn();
    render(
      <StepGrid
        notes={[]}
        pitches={[3]}
        lengthBeats={2}
        gridBeats={0.5}
        rowLabel={() => 'Kick'}
        currentBeat={0}
        playing={false}
        onToggle={onToggle}
      />,
    );
    expect(screen.getAllByRole('gridcell')).toHaveLength(4);
    fireEvent.click(screen.getAllByRole('gridcell')[2]);
    expect(onToggle).toHaveBeenCalledWith(3, 1);
  });

  it('renders no cells for an empty pattern', () => {
    render(
      <StepGrid
        notes={[]}
        pitches={[]}
        lengthBeats={0}
        rowLabel={() => 'A01'}
        currentBeat={0}
        playing={false}
        onToggle={() => {}}
      />,
    );
    expect(screen.queryAllByRole('gridcell')).toHaveLength(0);
    expect(screen.queryAllByRole('rowheader')).toHaveLength(0);
  });

  it('opens row options, auditions on double click and erases on alt click', () => {
    const onRowOptions = vi.fn();
    const onRowAudition = vi.fn();
    const onRowErase = vi.fn();
    render(
      <StepGrid
        notes={[]}
        pitches={[4]}
        lengthBeats={1}
        rowLabel={() => 'A05'}
        currentBeat={0}
        playing={false}
        onToggle={() => {}}
        onRowOptions={onRowOptions}
        onRowAudition={onRowAudition}
        onRowErase={onRowErase}
      />,
    );
    const header = screen.getByRole('rowheader');
    fireEvent.click(header);
    expect(onRowOptions).toHaveBeenCalledWith(4);

    // A double click fires two clicks first; the header must ignore them.
    fireEvent.click(header, { detail: 2 });
    expect(onRowOptions).toHaveBeenCalledTimes(1);

    fireEvent.doubleClick(header);
    expect(onRowAudition).toHaveBeenCalledWith(4);

    fireEvent.click(header, { altKey: true });
    expect(onRowErase).toHaveBeenCalledWith(4);
    expect(onRowOptions).toHaveBeenCalledTimes(1);
  });

  it('uses per-row notes, note pitches and titles for song programs', () => {
    const notes = [
      { id: 'n1', pitch: 60, startBeat: 0, velocity: 90 },
      { id: 'n2', pitch: 60, startBeat: 0.5, velocity: 60 },
    ];
    render(
      <StepGrid
        notes={notes}
        pitches={[0]}
        lengthBeats={1}
        rowLabel={() => 'Prog'}
        currentBeat={0}
        playing={false}
        onToggle={() => {}}
        getRowNotes={() => notes}
        notePitchFor={() => 60}
        rowTitleFor={() => 'Song row title'}
      />,
    );
    expect(screen.getByLabelText('Step 1 Prog, on')).toBeTruthy();
    expect(screen.getByLabelText('Step 3 Prog, on')).toBeTruthy();
    expect(screen.getByRole('rowheader').getAttribute('title')).toBe('Song row title');
  });

  it('brightens steps with velocity and renders muted steps flat', () => {
    render(
      <StepGrid
        notes={[
          { id: 'hot', pitch: 0, startBeat: 0, velocity: 127 },
          { id: 'soft', pitch: 0, startBeat: 0.25, velocity: 0 },
          { id: 'muted', pitch: 0, startBeat: 0.5, velocity: 100, mute: true },
        ]}
        pitches={[0]}
        lengthBeats={1}
        rowLabel={() => 'A01'}
        currentBeat={0}
        playing={false}
        onToggle={() => {}}
      />,
    );
    const cells = screen.getAllByRole('gridcell');
    expect(parseFloat((cells[0] as HTMLElement).style.opacity)).toBeCloseTo(1, 2);
    expect(parseFloat((cells[1] as HTMLElement).style.opacity)).toBeCloseTo(0.45, 2);
    expect((cells[2] as HTMLElement).style.opacity).toBe('');
    expect(cells[2].className).toContain('border-[var(--mpc-faint)]/40');
  });
});

describe('StepGrid sample drops', () => {
  function dataTransfer(types: string[], payload: Record<string, string> = {}) {
    return {
      types,
      dropEffect: 'none',
      getData: (type: string) => payload[type] ?? '',
    };
  }

  function renderDropGrid(onRowDrop: (pitch: number, paths: string[]) => void) {
    render(
      <StepGrid
        notes={[]}
        pitches={[0]}
        lengthBeats={1}
        rowLabel={() => 'A01'}
        currentBeat={0}
        playing={false}
        onToggle={() => {}}
        onRowDrop={onRowDrop}
      />,
    );
    return screen.getByRole('rowheader');
  }

  it('accepts drops on the header only for sample payloads', () => {
    const header = renderDropGrid(() => {});
    expect(fireEvent.dragOver(header, { dataTransfer: dataTransfer(['text/plain']) })).toBe(false);
    expect(fireEvent.dragOver(header, { dataTransfer: dataTransfer(['application/x-mpc-sample-path']) })).toBe(false);
    expect(fireEvent.dragOver(header, { dataTransfer: dataTransfer(['application/x-mpc-sample-paths']) })).toBe(false);
    expect(fireEvent.dragOver(header, { dataTransfer: dataTransfer(['Files']) })).toBe(true);
  });

  it('drops a single path from the custom or plain payload', () => {
    const onRowDrop = vi.fn();
    const header = renderDropGrid(onRowDrop);
    fireEvent.drop(header, {
      dataTransfer: dataTransfer(['application/x-mpc-sample-path'], {
        'application/x-mpc-sample-path': '/samples/kick.wav',
      }),
    });
    expect(onRowDrop).toHaveBeenLastCalledWith(0, ['/samples/kick.wav']);

    fireEvent.drop(header, {
      dataTransfer: dataTransfer(['text/plain'], { 'text/plain': '/samples/snare.wav' }),
    });
    expect(onRowDrop).toHaveBeenLastCalledWith(0, ['/samples/snare.wav']);
  });

  it('drops a JSON list of paths in one gesture', () => {
    const onRowDrop = vi.fn();
    const header = renderDropGrid(onRowDrop);
    fireEvent.drop(header, {
      dataTransfer: dataTransfer(['application/x-mpc-sample-paths'], {
        'application/x-mpc-sample-paths': JSON.stringify(['/a.wav', '', 3, '/b.wav']),
      }),
    });
    expect(onRowDrop).toHaveBeenCalledWith(0, ['/a.wav', '/b.wav']);
  });

  it('falls back to the single path when the JSON list is unusable', () => {
    const onRowDrop = vi.fn();
    const header = renderDropGrid(onRowDrop);
    for (const multi of ['{bad', 'null', '[1,2]', '[]']) {
      fireEvent.drop(header, {
        dataTransfer: dataTransfer(['application/x-mpc-sample-paths', 'text/plain'], {
          'application/x-mpc-sample-paths': multi,
          'text/plain': '/fallback.wav',
        }),
      });
      expect(onRowDrop).toHaveBeenLastCalledWith(0, ['/fallback.wav']);
    }
    expect(onRowDrop).toHaveBeenCalledTimes(4);
  });

  it('ignores a drop with no path at all', () => {
    const onRowDrop = vi.fn();
    const header = renderDropGrid(onRowDrop);
    fireEvent.drop(header, { dataTransfer: dataTransfer(['text/plain']) });
    expect(onRowDrop).not.toHaveBeenCalled();
  });

  it('leaves the header inert when no drop handler is wired', () => {
    render(
      <StepGrid
        notes={[]}
        pitches={[0]}
        lengthBeats={1}
        rowLabel={() => 'A01'}
        currentBeat={0}
        playing={false}
        onToggle={() => {}}
      />,
    );
    const header = screen.getByRole('rowheader');
    expect(fireEvent.dragOver(header, { dataTransfer: dataTransfer(['text/plain']) })).toBe(true);
    expect(() =>
      fireEvent.drop(header, {
        dataTransfer: dataTransfer(['text/plain'], { 'text/plain': '/a.wav' }),
      }),
    ).not.toThrow();
  });
});
