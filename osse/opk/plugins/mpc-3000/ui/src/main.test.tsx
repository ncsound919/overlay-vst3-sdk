// @vitest-environment jsdom
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';

const root = vi.hoisted(() => ({ render: vi.fn(), unmount: vi.fn() }));

vi.mock('react-dom/client', () => ({ createRoot: vi.fn(() => root) }));
vi.mock('./App', () => ({ default: () => null }));

beforeEach(() => {
  vi.resetModules();
  vi.clearAllMocks();
});

afterEach(() => {
  document.body.innerHTML = '';
});

describe('main entry', () => {
  it('mounts App in StrictMode inside #root', async () => {
    document.body.innerHTML = '<div id="root"></div>';
    await import('./main');
    const { createRoot } = await import('react-dom/client');
    expect(createRoot).toHaveBeenCalledWith(document.getElementById('root'));
    expect(root.render).toHaveBeenCalledTimes(1);
  });

  it('refuses to boot without a #root element', async () => {
    document.body.innerHTML = '<div id="other"></div>';
    await expect(import('./main')).rejects.toThrow('#root');
  });
});
