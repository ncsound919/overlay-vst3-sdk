// @vitest-environment jsdom
import { cleanup, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { FxRackUnit } from './FxRackUnit';
import { FX_MODULES } from './rackModules';

vi.mock('../../hooks/useEngine', () => ({
  engineActions: {
    setParamNormalised: vi.fn(),
    selectPad: vi.fn(),
  },
}));

afterEach(() => {
  cleanup();
  vi.clearAllMocks();
});

const spec = FX_MODULES[0];

function renderUnit(overrides = {}) {
  const props = {
    spec,
    position: 1,
    total: 2,
    bypassed: false,
    level: 0.5,
    onToggle: vi.fn(),
    onMoveUp: vi.fn(),
    onMoveDown: vi.fn(),
    onRemove: vi.fn(),
    ...overrides,
  };
  render(<FxRackUnit {...props} />);
  return props;
}

describe('FxRackUnit', () => {
  it('renders spec name, position and active toggle', () => {
    renderUnit();
    expect(screen.getByRole('heading', { name: 'Compressor' })).toBeTruthy();
    expect(screen.getByRole('button', { name: 'Bypass Compressor' })).toBeTruthy();
  });

  it('toggle and remove call their callbacks', () => {
    const props = renderUnit();
    fireEvent.click(screen.getByRole('button', { name: 'Bypass Compressor' }));
    expect(props.onToggle).toHaveBeenCalledTimes(1);
    fireEvent.click(screen.getByRole('button', { name: 'Remove Compressor' }));
    expect(props.onRemove).toHaveBeenCalledTimes(1);
  });

  it('disables move-up on first position and shows bypassed state', () => {
    renderUnit({ bypassed: true });
    expect(
      (screen.getByRole('button', { name: 'Move Compressor up' }) as HTMLButtonElement).disabled,
    ).toBe(true);
    expect(screen.getByRole('button', { name: 'Enable Compressor' })).toBeTruthy();
  });
});
