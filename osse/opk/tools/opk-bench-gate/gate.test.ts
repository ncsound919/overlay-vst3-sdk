import { describe, expect, test } from 'bun:test';
import {
  evaluate,
  mergeResults,
  parseBenchmarkJson,
  type Baseline,
  type Budgets,
} from './gate';

const budgets: Budgets = {
  schema: 'opk.bench-budgets.v1',
  tolerance: 1.25,
  benchmarks: {
    'BM_Fast/512': { budgetNs: 100 },
    'BM_Slow/512': { budgetNs: 1000 },
  },
};

const baseline: Baseline = {
  schema: 'opk.bench-baseline.v1',
  benchmarks: {
    'BM_Fast/512': 80,
    'BM_Slow/512': 900,
  },
};

describe('opk bench gate parsing', () => {
  test('converts time units to nanoseconds', () => {
    const json = JSON.stringify({
      benchmarks: [
        { name: 'BM_A', cpu_time: 1.5, real_time: 2, time_unit: 'us' },
        { name: 'BM_B', cpu_time: 2, real_time: 2, time_unit: 'ms' },
      ],
    });
    const results = parseBenchmarkJson(json);
    expect(results.find((r) => r.name === 'BM_A')?.cpuNs).toBe(1500);
    expect(results.find((r) => r.name === 'BM_B')?.cpuNs).toBe(2e6);
  });

  test('prefers the median aggregate over raw repetitions', () => {
    const json = JSON.stringify({
      benchmarks: [
        { name: 'BM_A', cpu_time: 30, time_unit: 'ns', run_type: 'repetition' },
        { name: 'BM_A_mean', cpu_time: 10, time_unit: 'ns', run_type: 'aggregate', aggregate_name: 'mean' },
        { name: 'BM_A_median', cpu_time: 12, time_unit: 'ns', run_type: 'aggregate', aggregate_name: 'median' },
        { name: 'BM_A_stddev', cpu_time: 2, time_unit: 'ns', run_type: 'aggregate', aggregate_name: 'stddev' },
        { name: 'BM_A_cv', cpu_time: 0.2, time_unit: 'ns', run_type: 'aggregate', aggregate_name: 'cv' },
      ],
    });
    expect(parseBenchmarkJson(json)).toEqual([{ name: 'BM_A', cpuNs: 12, realNs: 12 }]);
  });

  test('the best observed run (min) wins when repetitions provide it', () => {
    const json = JSON.stringify({
      benchmarks: [
        { name: 'BM_A_median', cpu_time: 12, time_unit: 'ns', aggregate_name: 'median' },
        { name: 'BM_A_min', cpu_time: 9, time_unit: 'ns', aggregate_name: 'min' },
      ],
    });
    expect(parseBenchmarkJson(json)).toEqual([{ name: 'BM_A', cpuNs: 9, realNs: 9 }]);
  });

  test('tolerates log lines around the JSON object', () => {
    const json = `LOG: noise before\n${JSON.stringify({
      benchmarks: [{ name: 'BM_A', cpu_time: 2, time_unit: 'ns' }],
    })}\n`;
    expect(parseBenchmarkJson(json)).toEqual([{ name: 'BM_A', cpuNs: 2, realNs: 2 }]);
  });

  test('skips non-finite values that Google Benchmark writes as Infinity', () => {
    const json =
      '{"benchmarks":[' +
      '{"name":"BM_A","cpu_time":5,"time_unit":"ns","items_per_second":Infinity},' +
      '{"name":"BM_B","cpu_time":Infinity,"time_unit":"ns"}]}';
    expect(parseBenchmarkJson(json)).toEqual([{ name: 'BM_A', cpuNs: 5, realNs: 5 }]);
  });

  test('duplicate benchmark names across executables are an error', () => {
    expect(() => mergeResults([[{ name: 'BM_A', cpuNs: 1, realNs: 1 }], [{ name: 'BM_A', cpuNs: 2, realNs: 2 }]])).toThrow();
  });
});

describe('opk bench gate evaluation', () => {
  test('within budget and baseline passes', () => {
    const evaluation = evaluate([{ name: 'BM_Fast/512', cpuNs: 90, realNs: 90 }], budgets, baseline);
    expect(evaluation.fail).toBe(0);
    expect(evaluation.findings.find((f) => f.name === 'BM_Fast/512')?.status).toBe('pass');
  });

  test('over the absolute budget fails', () => {
    const evaluation = evaluate([{ name: 'BM_Fast/512', cpuNs: 150, realNs: 150 }], budgets, baseline);
    expect(evaluation.fail).toBe(1);
    expect(evaluation.findings[0].reason).toContain('over budget');
  });

  test('over baseline times tolerance fails', () => {
    const evaluation = evaluate([{ name: 'BM_Base/512', cpuNs: 140, realNs: 140 }], budgets, {
      ...baseline,
      benchmarks: { 'BM_Base/512': 100 },
    });
    expect(evaluation.fail).toBe(1);
    const finding = evaluation.findings.find((f) => f.name === 'BM_Base/512');
    expect(finding?.reason).toContain('regressed');
  });

  test('a benchmark with no budget or baseline warns', () => {
    const evaluation = evaluate([{ name: 'BM_New', cpuNs: 1, realNs: 1 }], budgets, baseline);
    expect(evaluation.fail).toBe(0);
    expect(evaluation.warn).toBeGreaterThan(0);
    expect(evaluation.findings.find((f) => f.name === 'BM_New')?.status).toBe('warn');
  });

  test('a zero baseline warns instead of passing', () => {
    const evaluation = evaluate([{ name: 'BM_Zero', cpuNs: 5, realNs: 5 }], { ...budgets, benchmarks: {} }, {
      schema: 'opk.bench-baseline.v1',
      benchmarks: { 'BM_Zero': 0 },
    });
    expect(evaluation.fail).toBe(0);
    expect(evaluation.findings.find((f) => f.name === 'BM_Zero')?.status).toBe('warn');
  });

  test('a NaN tolerance falls back to the default instead of disabling the check', () => {
    const evaluation = evaluate([{ name: 'BM_Fast/512', cpuNs: 800, realNs: 800 }], {
      ...budgets,
      tolerance: Number.NaN,
      benchmarks: {},
    }, baseline);
    // 800 ns vs baseline 80 ns is 10x: the default 2.0 tolerance must fail it.
    expect(evaluation.fail).toBe(1);
  });

  test('a benchmark whose name ends in _min is not treated as an aggregate', () => {
    const json = JSON.stringify({
      benchmarks: [
        { name: 'BM_Thing_min', cpu_time: 7, time_unit: 'ns' },
        { name: 'BM_Thing', cpu_time: 9, time_unit: 'ns' },
      ],
    });
    const names = parseBenchmarkJson(json).map((r) => r.name).sort();
    expect(names).toEqual(['BM_Thing', 'BM_Thing_min']);
  });

  test('budget entries that were not measured warn once each', () => {
    const evaluation = evaluate([], budgets, baseline);
    expect(evaluation.fail).toBe(0);
    expect(evaluation.findings.filter((f) => f.status === 'warn').length).toBe(2);
  });
});
