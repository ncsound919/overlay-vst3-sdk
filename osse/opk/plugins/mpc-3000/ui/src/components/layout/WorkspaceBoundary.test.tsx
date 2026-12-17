// @vitest-environment jsdom
import { afterEach, describe, expect, it, vi } from 'vitest';
import { cleanup, fireEvent, render, screen } from '@testing-library/react';
import { WorkspaceBoundary } from './WorkspaceBoundary';

afterEach(() => {
  cleanup();
  vi.restoreAllMocks();
});

describe('WorkspaceBoundary', () => {
  it('passes healthy children through untouched', () => {
    render(
      <WorkspaceBoundary workspace="editor">
        <span>healthy workspace</span>
      </WorkspaceBoundary>,
    );
    expect(screen.getByText('healthy workspace')).toBeTruthy();
    expect(screen.queryByRole('alert')).toBeNull();
  });

  it('shows the fallback with the workspace name when a child throws, and Retry restores', () => {
    vi.spyOn(console, 'error').mockImplementation(() => {});
    let shouldThrow = true;
    const Flaky = () => {
      if (shouldThrow) throw new Error('boom-render');
      return <span>recovered workspace</span>;
    };
    render(
      <WorkspaceBoundary workspace="mixer">
        <Flaky />
      </WorkspaceBoundary>,
    );
    expect(screen.getByRole('alert')).toBeTruthy();
    expect(screen.getByText('mixer')).toBeTruthy();
    expect(screen.getByText('boom-render')).toBeTruthy();

    shouldThrow = false;
    fireEvent.click(screen.getByText('Retry'));
    expect(screen.getByText('recovered workspace')).toBeTruthy();
  });

  it('falls back to a generic message when the error carries none', () => {
    vi.spyOn(console, 'error').mockImplementation(() => {});
    const Silent = () => {
      throw new Error('');
    };
    render(
      <WorkspaceBoundary workspace="editor">
        <Silent />
      </WorkspaceBoundary>,
    );
    expect(screen.getByRole('alert')).toBeTruthy();
    expect(screen.getByText('Unknown error')).toBeTruthy();
  });

  it('reloads the whole editor from the fallback', () => {
    vi.spyOn(console, 'error').mockImplementation(() => {});
    const Broken = () => {
      throw new Error('always broken');
    };
    // A lazy chunk whose import promise already rejected can never be retried,
    // so this is the only way out of that failure.
    const originalLocation = window.location;
    const reload = vi.fn();
    Object.defineProperty(window, 'location', {
      configurable: true,
      value: { ...originalLocation, reload },
    });
    try {
      render(
        <WorkspaceBoundary workspace="fx">
          <Broken />
        </WorkspaceBoundary>,
      );
      fireEvent.click(screen.getByText('Reload UI'));
      expect(reload).toHaveBeenCalledTimes(1);
    } finally {
      Object.defineProperty(window, 'location', { configurable: true, value: originalLocation });
    }
  });
});
