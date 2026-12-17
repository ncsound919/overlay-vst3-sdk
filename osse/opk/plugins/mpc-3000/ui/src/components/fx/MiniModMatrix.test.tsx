// @vitest-environment jsdom
import { cleanup, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { MiniModMatrix } from './MiniModMatrix';

afterEach(cleanup);

describe('MiniModMatrix', () => {
  it('renders header with first route and 01/04 counter', () => {
    render(<MiniModMatrix />);
    expect(screen.getByText('mini mod matrix')).toBeTruthy();
    expect(screen.getByText('LFO 1')).toBeTruthy();
    expect(screen.getByText('01/04')).toBeTruthy();
  });

  it('step route cycles to the next route and counter', () => {
    render(<MiniModMatrix />);
    fireEvent.click(screen.getByRole('button', { name: /step route/i }));
    expect(screen.getByText('ENV 2')).toBeTruthy();
    expect(screen.getByText('02/04')).toBeTruthy();
  });

  it('wraps around after the last route', () => {
    render(<MiniModMatrix />);
    const step = screen.getByRole('button', { name: /step route/i });
    fireEvent.click(step);
    fireEvent.click(step);
    fireEvent.click(step);
    fireEvent.click(step);
    expect(screen.getByText('LFO 1')).toBeTruthy();
    expect(screen.getByText('01/04')).toBeTruthy();
  });
});
