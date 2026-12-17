// @vitest-environment jsdom
import { cleanup, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, describe, expect, test, vi } from 'vitest';
import { mixerBanks } from '../../lib/stripAccent';
import { ChannelBankBar } from './ChannelBankBar';

afterEach(() => cleanup());

describe('ChannelBankBar', () => {
  test('marks the current bank and reports live channels', () => {
    const onSelect = vi.fn();
    render(<ChannelBankBar banks={mixerBanks(8)} current={1} liveCount={8} onSelect={onSelect} />);
    expect(screen.getByRole('button', { name: '9–16' }).getAttribute('aria-pressed')).toBe('true');
    expect(screen.getByRole('button', { name: '1–8' }).getAttribute('aria-pressed')).toBe('false');
    expect(screen.getByText(/8 per bank · 8 channels live/)).toBeTruthy();

    fireEvent.click(screen.getByRole('button', { name: '17–24' }));
    expect(onSelect).toHaveBeenCalledWith(2);
  });

  test('dims banks the engine cannot fill', () => {
    render(<ChannelBankBar banks={mixerBanks(8)} current={0} liveCount={8} onSelect={() => {}} />);
    expect(screen.getByTitle('Channels 9–16 — engine has no channels here')).toBeTruthy();
    expect(screen.getByRole('button', { name: '9–16' }).className).toContain('opacity-55');
    expect(screen.getByRole('button', { name: '1–8' }).className).not.toContain('opacity-55');
  });
});
