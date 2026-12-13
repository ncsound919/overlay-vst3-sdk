import { describe, expect, test } from 'bun:test';
import {
  CHECK_WEIGHTS,
  parsePluginval,
  parseValidator,
  summarise,
  type CheckResult,
} from './verify';

const result = (id: string, status: CheckResult['status']): CheckResult => ({
  id,
  title: id,
  status,
  summary: '',
});

describe('opk verify scoring', () => {
  test('all pass is a perfect verdict', () => {
    const report = summarise([result('codegen', 'pass'), result('tests', 'pass')]);
    expect(report.verdict).toBe('pass');
    expect(report.score).toBe(100);
  });

  test('a failure fails the verdict and costs its weight', () => {
    const report = summarise([result('codegen', 'pass'), result('tests', 'fail')]);
    expect(report.verdict).toBe('fail');
    expect(report.score).toBe(
      Math.round((CHECK_WEIGHTS.codegen / (CHECK_WEIGHTS.codegen + CHECK_WEIGHTS.tests)) * 100),
    );
  });

  test('skips earn nothing but do not fail', () => {
    const report = summarise([result('codegen', 'pass'), result('pluginval', 'skip')]);
    expect(report.verdict).toBe('pass');
    expect(report.score).toBeLessThan(100);
  });

  test('a warning yields a warn verdict with half credit', () => {
    const report = summarise([result('static', 'warn')]);
    expect(report.verdict).toBe('warn');
    expect(report.score).toBe(50);
  });
});

describe('opk verify parsers', () => {
  test('validator result line', () => {
    expect(parseValidator('Result: 47 tests passed, 0 tests failed')).toEqual({
      passed: 47,
      failed: 0,
    });
    expect(parseValidator('garbage')).toBeNull();
  });

  test('pluginval verdict', () => {
    expect(parsePluginval('all good\nSUCCESS\n')).toBe(true);
    expect(parsePluginval('FAILED!! 1 test failed')).toBe(false);
    expect(parsePluginval('nothing to see')).toBeNull();
  });
});
