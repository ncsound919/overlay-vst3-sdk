// @vitest-environment jsdom
import { cleanup, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { Vst3RackUnit } from './Vst3RackUnit';
import type { HostedPluginState } from '../../types/protocol';

afterEach(() => {
  cleanup();
});

const baseHosted: HostedPluginState = {
  instanceId: 'inst-1',
  pluginId: 'vst3:fabfilter:pro-q-3',
  name: 'Pro-Q 3',
  vendor: 'FabFilter',
  category: 'EQ',
  role: 'effect',
  status: 'loaded',
  bypassed: false,
  latencySamples: 64,
  latencyMs: 1.5,
  editorOpen: false,
};

function renderUnit(hosted: HostedPluginState | undefined, overrides = {}) {
  const props = {
    hosted,
    position: 1,
    total: 2,
    onToggle: vi.fn(),
    onOpenEditor: vi.fn(),
    onMoveUp: vi.fn(),
    onMoveDown: vi.fn(),
    onRemove: vi.fn(),
    ...overrides,
  };
  render(<Vst3RackUnit {...props} />);
  return props;
}

describe('Vst3RackUnit', () => {
  it('renders loading state with disabled controls', () => {
    renderUnit(undefined);
    expect(screen.getByText('Loading plugin…')).toBeTruthy();
    expect(screen.getByText('VST3 HOST')).toBeTruthy();
    expect(screen.getByText('loading')).toBeTruthy();
    // Toggle + editor buttons disabled while loading
    expect(screen.getByRole('button', { name: /Enable plugin/ })).toHaveProperty('disabled', true);
  });

  it('renders loaded effect and fires toggle/remove/move callbacks', () => {
    const props = renderUnit(baseHosted);
    expect(screen.getByText('Pro-Q 3')).toBeTruthy();
    expect(screen.getByText('FabFilter')).toBeTruthy();
    expect(screen.getByText('ready')).toBeTruthy();
    fireEvent.click(screen.getByRole('button', { name: 'Bypass Pro-Q 3' }));
    expect(props.onToggle).toHaveBeenCalledTimes(1);
    fireEvent.click(screen.getByRole('button', { name: 'Open Pro-Q 3 editor' }));
    expect(props.onOpenEditor).toHaveBeenCalledTimes(1);
    fireEvent.click(screen.getByRole('button', { name: 'Move Pro-Q 3 down' }));
    expect(props.onMoveDown).toHaveBeenCalledTimes(1);
    fireEvent.click(screen.getByRole('button', { name: 'Remove Pro-Q 3' }));
    expect(props.onRemove).toHaveBeenCalledTimes(1);
    // First position disables move-up
    expect(screen.getByRole('button', { name: 'Move Pro-Q 3 up' })).toHaveProperty('disabled', true);
  });

  it('renders failed state with the error message', () => {
    renderUnit({ ...baseHosted, status: 'failed', error: 'scan crashed' });
    expect(screen.getByText('failed')).toBeTruthy();
    expect(screen.getByText('scan crashed')).toBeTruthy();
  });

  it('shows MIDI routing controls for the active instrument', () => {
    const onRoutingChange = vi.fn();
    renderUnit(
      {
        ...baseHosted,
        role: 'instrument',
        active: true,
        receivesMidi: false,
        midiChannel: 0,
      },
      { onRoutingChange },
    );
    expect(screen.getByText('VST3 ACTIVE')).toBeTruthy();
    fireEvent.click(screen.getByRole('checkbox'));
    expect(onRoutingChange).toHaveBeenCalledWith(0, true);
    fireEvent.change(screen.getByRole('combobox', { name: 'MIDI channel' }), { target: { value: '3' } });
    expect(onRoutingChange).toHaveBeenCalledWith(3, false);
  });
});
