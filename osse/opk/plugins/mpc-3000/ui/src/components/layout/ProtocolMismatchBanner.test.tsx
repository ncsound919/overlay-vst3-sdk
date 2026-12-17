// @vitest-environment jsdom
import { afterEach, describe, expect, it } from 'vitest';
import { cleanup, render, screen } from '@testing-library/react';
import { PROTOCOL_VERSION } from '../../types/protocol';
import { applyEvent, getState } from '../../state/store';
import { ProtocolMismatchBanner } from './ProtocolMismatchBanner';

afterEach(() => {
  cleanup();
});

function mismatchedSnapshot() {
  const base = getState();
  applyEvent({
    type: 'SNAPSHOT',
    params: {},
    transport: base.transport,
    project: base.project,
    sample: null,
    slices: [],
    pads: base.pads,
    memory: base.memory,
    sequencer: base.sequencer,
    mixer: base.mixer,
    protocolVersion: '0.9.0-test',
  });
}

describe('ProtocolMismatchBanner', () => {
  it('renders nothing when versions agree', () => {
    render(<ProtocolMismatchBanner />);
    expect(screen.queryByRole('alert')).toBeNull();
  });

  it('shows both versions once a skewed host event arrives', () => {
    mismatchedSnapshot();
    render(<ProtocolMismatchBanner />);
    expect(screen.getByRole('alert')).toBeTruthy();
    expect(screen.getByText('protocol mismatch')).toBeTruthy();
    expect(
      screen.getByText(`ui ${PROTOCOL_VERSION} · engine 0.9.0-test`),
    ).toBeTruthy();
  });
});
