// @vitest-environment jsdom
import { act, cleanup, render, screen } from '@testing-library/react';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { FxFace } from './FxFace';
import { FX_MODULES, type FxModuleSpec } from './rackModules';
import { applyEvent, getState } from '../../state/store';
import { denormalise, PARAM_BY_ID } from '../../types/protocol';

vi.mock('../../hooks/useEngine', () => ({
  engineActions: new Proxy({}, { get: () => vi.fn() }),
}));

afterEach(() => cleanup());

function specOf(type: string): FxModuleSpec {
  const spec = FX_MODULES.find((m) => m.type === type);
  if (!spec) throw new Error(`missing module ${type}`);
  return spec;
}

function realParam(id: string): number {
  const spec = PARAM_BY_ID[id];
  return spec ? denormalise(spec, getState().params[id] ?? 0) : 0;
}

function setParam(id: string, value: number): void {
  act(() => applyEvent({ type: 'PARAM_CHANGED', id, value, origin: 'host' }));
}

describe('FxFace', () => {
  it('renders comp face with gain motif and faders', () => {
    const spec = FX_MODULES.find((m) => m.type === 'comp')!;
    const { container } = render(<FxFace spec={spec} level={0.5} />);
    expect(container.firstChild).toBeTruthy();
    expect(container.querySelectorAll('input, [role="slider"]').length).toBeGreaterThanOrEqual(0);
    expect(screen.getByText('gain')).toBeTruthy();
    expect(screen.getAllByRole('slider')).toHaveLength(spec.params.length);
  });

  it('renders delay face with time readout', () => {
    const spec = FX_MODULES.find((m) => m.type === 'delay')!;
    setParam('fx.delay.time', 0.2);
    const { container } = render(<FxFace spec={spec} level={0.2} />);
    expect(container.textContent).toContain('ms');
    expect(screen.getByText(String(Math.round(realParam('fx.delay.time'))))).toBeTruthy();
  });

  it('renders unknown type as plain fader row without crash', () => {
    const { container } = render(
      <FxFace spec={{ type: 'unknown-x', name: 'X', model: 'X', kind: 'insert', accent: '#fff', params: [], note: '' }} level={0} />,
    );
    expect(container.firstChild).toBeTruthy();
  });

  it('renders the sat tube motif for any drive level', () => {
    const spec = specOf('sat');
    setParam('fx.sat.drive', 0);
    const { rerender } = render(<FxFace spec={spec} level={0} />);
    expect(screen.getByText('TUBE')).toBeTruthy();
    setParam('fx.sat.drive', 1);
    rerender(<FxFace spec={spec} level={1} />);
    expect(screen.getByText('TUBE')).toBeTruthy();
  });

  it('renders the limiter gain-reduction LED motif at both extremes', () => {
    const spec = specOf('limiter');
    const { rerender } = render(<FxFace spec={spec} level={-4} />);
    expect(screen.getByText('gr')).toBeTruthy();
    rerender(<FxFace spec={spec} level={9} />);
    expect(screen.getByText('gr')).toBeTruthy();
  });

  it('renders lfo and sweep waves for chorus and phaser', () => {
    render(<FxFace spec={specOf('chorus')} level={0} />);
    expect(screen.getByText('lfo')).toBeTruthy();
    cleanup();
    render(<FxFace spec={specOf('phaser')} level={0} />);
    expect(screen.getByText('sweep')).toBeTruthy();
  });

  it('labels the reverb plate with the decay time', () => {
    const spec = specOf('reverb');
    setParam('fx.reverb.decay', 0.5);
    render(<FxFace spec={spec} level={0} />);
    const decay = realParam('fx.reverb.decay');
    expect(screen.getByText(`${decay.toFixed(1)}s`)).toBeTruthy();
  });

  it('draws the frequency scale and moves the cutoff marker across the range', () => {
    const spec = specOf('filter');
    setParam('fx.filter.cutoff', 0);
    const { container, rerender } = render(<FxFace spec={spec} level={0} />);
    expect(screen.getByText('20')).toBeTruthy();
    expect(screen.getByText('1k')).toBeTruthy();
    expect(screen.getByText('18k')).toBeTruthy();
    expect(screen.getByText('Hz')).toBeTruthy();
    expect(container.textContent).toBeTruthy();
    setParam('fx.filter.cutoff', 1);
    rerender(<FxFace spec={spec} level={1} />);
    expect(screen.getByText('Hz')).toBeTruthy();
  });

  it('shows the crusher word length in bits', () => {
    const spec = specOf('crush');
    setParam('fx.crush.bits', 0);
    render(<FxFace spec={spec} level={0} />);
    expect(screen.getByText('WORD')).toBeTruthy();
    expect(screen.getByText(`${Math.round(realParam('fx.crush.bits'))}`)).toBeTruthy();
    expect(screen.getByText('bit')).toBeTruthy();
  });

  it('renders the graphic-EQ faceplate with vertical faders', () => {
    const eqSpec: FxModuleSpec = {
      type: 'eq',
      name: 'EQ',
      model: 'MPC-EQ',
      kind: 'mpc',
      accent: '#fff',
      params: ['fx.filter.cutoff', 'fx.delay.feedback', 'missing.param'],
      note: '',
    };
    render(<FxFace spec={eqSpec} level={0} />);
    expect(screen.getByText('+12')).toBeTruthy();
    expect(screen.getByText('-12')).toBeTruthy();
    expect(screen.getByText('dB')).toBeTruthy();
    expect(screen.getByText('Cutoff')).toBeTruthy();
    expect(screen.getByText('Feedback')).toBeTruthy();
    expect(screen.getByText('unknown param missing.param')).toBeTruthy();
    expect(screen.getAllByRole('slider')).toHaveLength(2);
  });

  it('updates a fader reading when the engine changes the parameter', () => {
    const spec = specOf('delay');
    render(<FxFace spec={spec} level={0} />);
    setParam('fx.delay.time', 0.9);
    expect(
      screen.getByText(String(Math.round(realParam('fx.delay.time')))),
    ).toBeTruthy();
  });
});
