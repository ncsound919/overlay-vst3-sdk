// @vitest-environment jsdom
import { cleanup, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { Vst3EditorWindow } from './Vst3EditorWindow';
import type { HostedPluginState } from '../../types/protocol';

afterEach(() => {
  cleanup();
});

const hosted: HostedPluginState = {
  instanceId: 'inst-2',
  pluginId: 'vst3:valhalla:vintageverb',
  name: 'VintageVerb',
  vendor: 'Valhalla DSP',
  category: 'Reverb',
  role: 'effect',
  status: 'loaded',
  bypassed: false,
  latencySamples: 128,
  latencyMs: 2.9,
  editorOpen: true,
};

describe('Vst3EditorWindow', () => {
  it('renders dialog with plugin name, vendor and status', () => {
    render(<Vst3EditorWindow hosted={hosted} onClose={() => {}} />);
    expect(screen.getByRole('dialog', { name: 'VintageVerb editor' })).toBeTruthy();
    expect(screen.getByText('VST3 EDITOR')).toBeTruthy();
    expect(screen.getByText('VintageVerb')).toBeTruthy();
    expect(screen.getByText('Valhalla DSP · Reverb · 2.9 ms')).toBeTruthy();
    expect(screen.getByText('loaded')).toBeTruthy();
  });

  it('close button calls onClose', () => {
    const onClose = vi.fn();
    render(<Vst3EditorWindow hosted={hosted} onClose={onClose} />);
    fireEvent.click(screen.getByRole('button', { name: 'Close plugin editor' }));
    expect(onClose).toHaveBeenCalledTimes(1);
  });

  it('Escape key calls onClose', () => {
    const onClose = vi.fn();
    render(<Vst3EditorWindow hosted={hosted} onClose={onClose} />);
    fireEvent.keyDown(window, { key: 'Escape' });
    expect(onClose).toHaveBeenCalledTimes(1);
  });

  it('backdrop pointer down closes, panel pointer down does not', () => {
    const onClose = vi.fn();
    const { container } = render(<Vst3EditorWindow hosted={hosted} onClose={onClose} />);
    const backdrop = screen.getByRole('dialog', { name: 'VintageVerb editor' });
    // target === currentTarget on the backdrop itself
    fireEvent.pointerDown(backdrop, { target: backdrop, currentTarget: backdrop });
    expect(onClose).toHaveBeenCalledTimes(1);
    // Clicks inside the panel bubble with target !== currentTarget
    const panel = container.querySelector('.instrument-panel') as HTMLElement;
    fireEvent.pointerDown(backdrop, { target: panel, currentTarget: backdrop });
    expect(onClose).toHaveBeenCalledTimes(1);
  });
});
