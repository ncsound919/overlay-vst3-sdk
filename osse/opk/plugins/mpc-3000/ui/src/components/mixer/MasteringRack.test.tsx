// @vitest-environment jsdom
import { cleanup, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, describe, expect, test, vi } from 'vitest';

afterEach(() => cleanup());

vi.mock('../../hooks/useEngine', () => ({
  engineActions: {
    loadVst3: vi.fn(),
    setVst3Bypass: vi.fn(),
    setVst3Editor: vi.fn(),
    scanVst3: vi.fn(),
  },
  useEngine: () => {},
}));

import { engineActions } from '../../hooks/useEngine';
import { applyEvent } from '../../state/store';
import { MasteringRack } from './MasteringRack';
import type { HostedPluginState, PluginHostState, Vst3PluginInfo } from '../../types/protocol';

const overlay: Vst3PluginInfo = {
  id: 'vst3:overlay:master', name: 'Overlay Master', vendor: 'Overlay', version: '1.0',
  category: 'Fx', path: 'C:/VST/Overlay-Master.vst3', isInstrument: false,
};
const mixology: Vst3PluginInfo = { ...overlay, id: 'vst3:mixology', name: 'Mixology' };

const hostedOverlay: HostedPluginState = {
  instanceId: 'master-overlay-1', pluginId: overlay.id, name: 'Overlay Master', vendor: 'Overlay',
  category: 'Fx', role: 'effect', status: 'loaded', bypassed: false,
  latencySamples: 0, latencyMs: 0, editorOpen: false,
};

function setHost(plugins: Vst3PluginInfo[], hosted: HostedPluginState[] = []) {
  const state: PluginHostState = { scanned: true, scanning: false, scanProgress: 1, plugins, hosted };
  applyEvent({ type: 'PLUGIN_HOST_STATE', state });
}

afterEach(() => {
  setHost([]);
  vi.clearAllMocks();
});

describe('MasteringRack', () => {
  test('offers a scan while the plugins are unknown', () => {
    render(<MasteringRack />);
    expect(screen.getByText('Overlay Master')).toBeTruthy();
    expect(screen.getByText('Mixology')).toBeTruthy();
    expect(screen.getAllByText('SCAN')).toHaveLength(2);

    fireEvent.click(screen.getAllByText('SCAN')[0]);
    expect(engineActions.scanVst3).toHaveBeenCalled();
  });

  test('loads a found plugin onto the master output', () => {
    setHost([overlay, mixology]);
    render(<MasteringRack />);
    fireEvent.click(screen.getByTitle(/Load Overlay Master on the master output/));
    expect(engineActions.loadVst3).toHaveBeenCalledWith(
      expect.any(String), overlay.id, 'effect',
    );
  });

  test('bypasses and edits a hosted master plugin', () => {
    setHost([overlay], [hostedOverlay]);
    render(<MasteringRack />);
    fireEvent.click(screen.getByTitle(/Bypass Overlay Master/));
    expect(engineActions.setVst3Bypass).toHaveBeenCalledWith(hostedOverlay.instanceId, true);
    fireEvent.click(screen.getByTitle(/Open Overlay Master editor/));
    expect(engineActions.setVst3Editor).toHaveBeenCalledWith(hostedOverlay.instanceId, true);
  });

  test('ignores the same plugin when it sits on a channel insert', () => {
    setHost([overlay], [{ ...hostedOverlay, mixerChannel: 2, insertSlot: 0 }]);
    render(<MasteringRack />);
    // Channel inserts are not part of the master chain, so the slot still offers LOAD.
    expect(screen.getByTitle(/Load Overlay Master on the master output/)).toBeTruthy();
    expect(screen.getByTitle(/Overlay Master is not loaded yet/).hasAttribute('disabled')).toBe(true);
  });
});
