// @vitest-environment jsdom
import { cleanup, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { SliceStrip } from './SliceStrip';
import type { SampleInfo, Slice } from '../../types/protocol';

afterEach(cleanup);

const sample: SampleInfo = {
  id: 's1',
  name: 'break.wav',
  frames: 44100,
  channels: 1,
  sampleRate: 44100,
};

const slices: Slice[] = [
  { index: 0, startFrame: 0, endFrame: 11025, confidence: 1 },
  { index: 1, startFrame: 11025, endFrame: 22050, confidence: 0.5 },
  { index: 2, startFrame: 22050, endFrame: 44100, confidence: 0.95 },
];

describe('SliceStrip', () => {
  it('renders empty state when there are no slices', () => {
    const onSelect = vi.fn();
    render(<SliceStrip sample={sample} slices={[]} selected={null} onSelect={onSelect} />);
    expect(screen.getByText('no slices')).toBeTruthy();
  });

  it('renders one button per slice plus rotate controls', () => {
    const onSelect = vi.fn();
    render(<SliceStrip sample={sample} slices={slices} selected={null} onSelect={onSelect} />);
    expect(screen.getByRole('button', { name: 'Previous slice' })).toBeTruthy();
    expect(screen.getByRole('button', { name: 'Next slice' })).toBeTruthy();
    // Slice buttons carry a "Slice N" title.
    expect(screen.getByTitle(/Slice 1 -/)).toBeTruthy();
    expect(screen.getByTitle(/Slice 2 -/)).toBeTruthy();
    expect(screen.getByTitle(/Slice 3 -/)).toBeTruthy();
  });

  it('selects and auditions a slice on click', () => {
    const onSelect = vi.fn();
    const onAudition = vi.fn();
    render(
      <SliceStrip sample={sample} slices={slices} selected={null} onSelect={onSelect} onAudition={onAudition} />,
    );
    fireEvent.click(screen.getByTitle(/Slice 2 -/));
    expect(onSelect).toHaveBeenCalledWith(1);
    expect(onAudition).toHaveBeenCalledWith(1);
  });

  it('rotates the root slice with the arrow buttons', () => {
    const onSelect = vi.fn();
    const onRotate = vi.fn();
    render(<SliceStrip sample={sample} slices={slices} selected={0} onSelect={onSelect} onRotate={onRotate} />);
    fireEvent.click(screen.getByRole('button', { name: 'Previous slice' }));
    expect(onRotate).toHaveBeenCalledWith(-1);
    fireEvent.click(screen.getByRole('button', { name: 'Next slice' }));
    expect(onRotate).toHaveBeenCalledWith(1);
  });
});
