import { describe, expect, it } from 'vitest';
import {
  PARAMETER_CATALOG,
  PARAM_BY_ID,
  defaultParameterValues,
  denormalise,
  formatParam,
  mixerParamId,
  normalise,
  padParamId,
  type ParamSpec,
} from './protocol';

describe('parameter catalogue', () => {
  it('has unique ids', () => {
    const ids = PARAMETER_CATALOG.map((p) => p.id);
    expect(new Set(ids).size).toBe(ids.length);
  });

  it('indexes every spec by id', () => {
    for (const spec of PARAMETER_CATALOG) {
      expect(PARAM_BY_ID[spec.id]).toBe(spec);
    }
  });

  it('has sane ranges, defaults and steps', () => {
    for (const spec of PARAMETER_CATALOG) {
      expect(Number.isFinite(spec.min), spec.id).toBe(true);
      expect(Number.isFinite(spec.max), spec.id).toBe(true);
      expect(spec.max, spec.id).toBeGreaterThan(spec.min);
      expect(spec.def, spec.id).toBeGreaterThanOrEqual(spec.min);
      expect(spec.def, spec.id).toBeLessThanOrEqual(spec.max);
      expect(spec.step, spec.id).toBeGreaterThan(0);
      expect(spec.decimals, spec.id).toBeGreaterThanOrEqual(0);
      if (spec.log) expect(spec.min, spec.id).toBeGreaterThanOrEqual(0);
    }
  });

  it('builds normalised defaults inside 0..1', () => {
    const defaults = defaultParameterValues();
    for (const spec of PARAMETER_CATALOG) {
      const value = defaults[spec.id];
      expect(value, spec.id).toBeGreaterThanOrEqual(0);
      expect(value, spec.id).toBeLessThanOrEqual(1);
    }
  });
});

describe('normalise / denormalise', () => {
  const linear: ParamSpec = {
    id: 'test.linear',
    label: 'Linear',
    group: 'test',
    unit: '',
    min: -12,
    max: 12,
    def: 0,
    step: 0.1,
    decimals: 1,
  };
  const logarithmic: ParamSpec = {
    id: 'test.log',
    label: 'Log',
    group: 'test',
    unit: 'Hz',
    min: 20,
    max: 20000,
    def: 1000,
    step: 1,
    decimals: 0,
    log: true,
  };

  it('round-trips linear specs', () => {
    for (const value of [-12, -3.5, 0, 7.25, 12]) {
      expect(denormalise(linear, normalise(linear, value))).toBeCloseTo(value, 9);
    }
    expect(normalise(linear, 0)).toBeCloseTo(0.5, 9);
  });

  it('round-trips logarithmic specs', () => {
    for (const value of [20, 100, 1000, 12345, 20000]) {
      expect(denormalise(logarithmic, normalise(logarithmic, value))).toBeCloseTo(value, 6);
    }
    expect(denormalise(logarithmic, 0)).toBeCloseTo(20, 9);
    expect(denormalise(logarithmic, 1)).toBeCloseTo(20000, 6);
  });

  it('clamps out-of-range input', () => {
    expect(normalise(linear, -100)).toBe(0);
    expect(normalise(linear, 100)).toBe(1);
    expect(denormalise(linear, -1)).toBe(-12);
    expect(denormalise(linear, 2)).toBe(12);
    expect(normalise(logarithmic, 1)).toBe(0);
  });

  it('treats zero-span specs as 0', () => {
    const fixed: ParamSpec = { ...linear, min: 1, max: 1, def: 1 };
    expect(normalise(fixed, 1)).toBe(0);
  });
});

describe('formatParam', () => {
  it('uses the declared decimals and unit', () => {
    expect(formatParam({ ...PARAM_BY_ID['master.gain'], decimals: 1, unit: 'dB' }, -6)).toBe('-6.0 dB');
    expect(formatParam({ ...PARAM_BY_ID['master.gain'], decimals: 0, unit: '' }, 3.6)).toBe('4');
  });
});

describe('param ids', () => {
  it('builds pad and mixer ids that exist in the catalogue', () => {
    expect(padParamId(3, 'level')).toBe('pad.3.level');
    expect(PARAM_BY_ID['pad.3.level']).toBeDefined();
    expect(mixerParamId('ch-1', 'gain')).toBe('mix.ch-1.gain');
    expect(PARAM_BY_ID['mix.ch-1.gain']).toBeDefined();
    expect(mixerParamId('master', 'gain')).toBe('mix.master.gain');
    expect(PARAM_BY_ID['mix.master.gain']).toBeDefined();
  });
});
