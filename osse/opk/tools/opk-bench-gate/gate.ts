#!/usr/bin/env bun
/**
 * opk bench gate - compare Google Benchmark results against committed budgets
 * and a baseline, so a DSP or core change cannot silently regress performance.
 *
 *   bun tools/opk-bench-gate/gate.ts --exe build/release-bench/benchmarks/opk_benchmarks.exe \
 *     [--exe <another benchmark exe>] \
 *     [--budgets benchmarks/budgets.json] [--baseline benchmarks/baseline.json] \
 *     [--tolerance 2.0] [--reps 5] [--min-time 0.05s] [--filter <regex>] \
 *     [--json out.json] [--md out.md] [--update-baseline]
 *
 * Two independent limits, both optional per benchmark:
 *   - budgetNs:   an absolute ceiling in nanoseconds (machine-class sanity).
 *   - baseline:   the committed reference time; fails above baseline * tolerance
 *                 (same-machine regression detection). The baseline stores the
 *                 best observed run (`min`), which is the most stable estimate
 *                 on a noisy machine.
 * A benchmark with neither is a warning, not a pass. A benchmark that was not
 * measured at all is a warning too. Warnings never fail the run; a breach does.
 */
import { spawnSync } from 'node:child_process';
import { existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { dirname, resolve } from 'node:path';

export interface BenchResult {
  name: string;
  cpuNs: number;
  realNs: number;
}

export interface BudgetEntry {
  budgetNs?: number;
  tolerance?: number;
}

export interface Budgets {
  schema: string;
  tolerance?: number;
  benchmarks: Record<string, BudgetEntry>;
}

export interface Baseline {
  schema: string;
  benchmarks: Record<string, number>;
}

export type FindingStatus = 'pass' | 'fail' | 'warn';

export interface Finding {
  name: string;
  status: FindingStatus;
  measuredNs?: number;
  budgetNs?: number;
  baselineNs?: number;
  limitNs?: number;
  reason: string;
}

export interface Evaluation {
  findings: Finding[];
  pass: number;
  warn: number;
  fail: number;
}

const TIME_TO_NS: Record<string, number> = { ns: 1, us: 1e3, ms: 1e6, s: 1e9 };

interface RawBenchmark {
  name?: string;
  aggregate_name?: string;
  cpu_time?: number;
  real_time?: number;
  time_unit?: string;
}

/** Parse Google Benchmark's JSON output. Aggregates win over raw runs. */
export function parseBenchmarkJson(text: string): BenchResult[] {
  // Tolerate banner/log lines around the JSON object; fail loudly if there is none.
  const start = text.indexOf('{');
  const end = text.lastIndexOf('}');
  if (start < 0 || end <= start) throw new Error('no JSON object in benchmark output');
  // Google Benchmark writes bare Infinity/NaN for degenerate aggregates
  // (e.g. items_per_second when a time rounds to zero); neither is JSON.
  const sanitized = text
    .slice(start, end + 1)
    .replace(/(:\s*)-?Infinity\b/g, '$1null')
    .replace(/(:\s*)NaN\b/g, '$1null');
  const parsed = JSON.parse(sanitized) as { benchmarks?: RawBenchmark[] };
  const rows = parsed.benchmarks ?? [];
  // With repetitions the JSON reporter appends the aggregate to the name
  // (BM_X_median, BM_X_stddev, ...). Collapse every row to its base name and
  // keep the most trustworthy summary. `min` wins: on a noisy machine noise
  // only ever adds time, so the best observed run is the closest estimate of
  // the real cost; median/mean absorb whatever else the machine was doing.
  const aggregateRank: Record<string, number> = { min: 4, median: 3, mean: 2 };
  const byName = new Map<string, { result: BenchResult; rank: number }>();
  for (const row of rows) {
    if (!row.name || typeof row.cpu_time !== 'number' || !Number.isFinite(row.cpu_time)) continue;
    const scale = TIME_TO_NS[row.time_unit ?? 'ns'];
    if (scale === undefined) continue;
    // Only rows Google Benchmark itself marks as aggregates are collapsed:
    // a real benchmark whose name happens to end in _min must stay distinct.
    const aggregate = row.aggregate_name;
    const suffix = aggregate ? new RegExp(`_${aggregate}$`) : null;
    const baseName = suffix ? row.name.replace(suffix, '') : row.name;
    const rank = aggregate === undefined ? 1 : (aggregateRank[aggregate] ?? -1);
    if (rank < 0) continue;
    const result: BenchResult = {
      name: baseName,
      cpuNs: row.cpu_time * scale,
      realNs: (row.real_time ?? row.cpu_time) * scale,
    };
    const existing = byName.get(baseName);
    if (!existing || rank > existing.rank) byName.set(baseName, { result, rank });
  }
  return [...byName.values()].map((entry) => entry.result);
}

/** Merge several executables' results. A duplicate name is an error: budgets key off names. */
export function mergeResults(runs: BenchResult[][]): BenchResult[] {
  const merged = new Map<string, BenchResult>();
  for (const run of runs) {
    for (const result of run) {
      if (merged.has(result.name)) {
        throw new Error(`benchmark "${result.name}" was reported by more than one executable`);
      }
      merged.set(result.name, result);
    }
  }
  return [...merged.values()].sort((a, b) => a.name.localeCompare(b.name));
}

export function evaluate(results: BenchResult[], budgets: Budgets, baseline?: Baseline): Evaluation {
  const findings: Finding[] = [];
  const seen = new Set<string>();

  for (const result of results) {
    seen.add(result.name);
    const budget = budgets.benchmarks[result.name];
    const baselineNs = baseline?.benchmarks[result.name];
    const configured = budget?.tolerance ?? budgets.tolerance;
    // A NaN/negative tolerance would turn every comparison into `x > NaN`,
    // i.e. silently disable the regression detector: fall back to the default.
    const tolerance = typeof configured === 'number' && Number.isFinite(configured) && configured > 0 ? configured : 2.0;
    // A zero baseline is a benchmark the optimiser ate: it cannot detect a
    // regression and must not become a 0 ns limit that fails everything.
    const limitNs = baselineNs !== undefined && baselineNs > 0 ? baselineNs * tolerance : undefined;

    if (budget?.budgetNs !== undefined && result.cpuNs > budget.budgetNs) {
      findings.push({
        name: result.name,
        status: 'fail',
        measuredNs: result.cpuNs,
        budgetNs: budget.budgetNs,
        baselineNs,
        limitNs,
        reason: `over budget (${fmt(result.cpuNs)} > ${fmt(budget.budgetNs)})`,
      });
      continue;
    }
    if (baselineNs === 0) {
      findings.push({
        name: result.name,
        status: 'warn',
        measuredNs: result.cpuNs,
        budgetNs: budget?.budgetNs,
        baselineNs,
        reason: 'zero baseline cannot detect regressions; re-record it',
      });
      continue;
    }
    if (limitNs !== undefined && result.cpuNs > limitNs) {
      findings.push({
        name: result.name,
        status: 'fail',
        measuredNs: result.cpuNs,
        budgetNs: budget?.budgetNs,
        baselineNs,
        limitNs,
        reason: `regressed ${(result.cpuNs / (baselineNs as number)).toFixed(2)}x over baseline (limit ${tolerance.toFixed(2)}x)`,
      });
      continue;
    }
    if (budget?.budgetNs === undefined && baselineNs === undefined) {
      findings.push({
        name: result.name,
        status: 'warn',
        measuredNs: result.cpuNs,
        reason: 'no budget or baseline entry',
      });
      continue;
    }
    findings.push({
      name: result.name,
      status: 'pass',
      measuredNs: result.cpuNs,
      budgetNs: budget?.budgetNs,
      baselineNs,
      limitNs,
      reason: 'within limits',
    });
  }

  // One warning per unmeasured entry, even when a name is in both files.
  const missing = new Set<string>();
  for (const name of Object.keys(budgets.benchmarks)) if (!seen.has(name)) missing.add(name);
  for (const name of Object.keys(baseline?.benchmarks ?? {})) if (!seen.has(name)) missing.add(name);
  for (const name of missing) {
    findings.push({ name, status: 'warn', reason: 'budget/baseline entry was not measured (benchmark removed or filtered?)' });
  }

  findings.sort((a, b) => a.name.localeCompare(b.name));
  return {
    findings,
    pass: findings.filter((f) => f.status === 'pass').length,
    warn: findings.filter((f) => f.status === 'warn').length,
    fail: findings.filter((f) => f.status === 'fail').length,
  };
}

export function formatReport(evaluation: Evaluation, executableCount: number): string {
  const lines = [
    `OPK bench gate  ${evaluation.fail > 0 ? 'FAIL' : 'PASS'}  ${executableCount} executable(s)`,
    '',
  ];
  for (const finding of evaluation.findings) {
    const measured = finding.measuredNs !== undefined ? fmt(finding.measuredNs) : '-';
    const limits = [
      finding.budgetNs !== undefined ? `budget ${fmt(finding.budgetNs)}` : null,
      finding.baselineNs !== undefined
        ? `baseline ${fmt(finding.baselineNs)}${finding.limitNs !== undefined ? ` (limit ${fmt(finding.limitNs)})` : ''}`
        : null,
    ].filter(Boolean).join(', ');
    lines.push(`  ${finding.status.toUpperCase().padEnd(4)}  ${finding.name.padEnd(44)} ${measured.padStart(12)}  ${finding.reason}${limits && finding.status !== 'fail' ? `  [${limits}]` : ''}`);
  }
  lines.push('', `${evaluation.fail} fail, ${evaluation.warn} warn, ${evaluation.pass} pass`);
  return lines.join('\n');
}

export function formatMarkdown(evaluation: Evaluation, generatedAt: string): string {
  return [
    '# OPK bench gate',
    '',
    `Generated ${generatedAt}.`,
    '',
    `**${evaluation.fail > 0 ? 'FAIL' : 'PASS'}** - ${evaluation.fail} fail, ${evaluation.warn} warn, ${evaluation.pass} pass.`,
    '',
    '| Benchmark | Status | Measured | Budget | Baseline | Reason |',
    '|---|---|---|---|---|---|',
    ...evaluation.findings.map((f) =>
      `| ${f.name} | ${f.status} | ${f.measuredNs !== undefined ? fmt(f.measuredNs) : '-'} | ${f.budgetNs !== undefined ? fmt(f.budgetNs) : '-'} | ${f.baselineNs !== undefined ? fmt(f.baselineNs) : '-'} | ${f.reason.replace(/\|/g, '\\|')} |`),
    '',
  ].join('\n');
}

function fmt(ns: number): string {
  if (ns >= 1e6) return `${(ns / 1e6).toFixed(3)} ms`;
  if (ns >= 1e3) return `${(ns / 1e3).toFixed(3)} us`;
  return `${ns.toFixed(1)} ns`;
}

function readJson<T>(path: string, fallback?: T): T {
  if (!existsSync(path)) {
    if (fallback !== undefined) return fallback;
    throw new Error(`file not found: ${path}`);
  }
  return JSON.parse(readFileSync(path, 'utf8')) as T;
}

// --------------------------------------------------------------------- main --

function main(): void {
  const args = process.argv.slice(2);
  const values = (name: string): string[] => {
    const out: string[] = [];
    for (let i = 0; i < args.length; i++) {
      if (args[i] === `--${name}` && args[i + 1] !== undefined) out.push(args[i + 1]);
    }
    return out;
  };
  const flag = (name: string) => values(name)[0];
  const has = (name: string) => args.includes(`--${name}`);

  const exes = values('exe');
  if (exes.length === 0) {
    console.error('opk bench gate: pass at least one --exe <benchmark executable>');
    process.exit(2);
    return;
  }
  for (const exe of exes) {
    if (!existsSync(exe)) {
      console.error(`opk bench gate: benchmark executable not found: ${exe}`);
      process.exit(2);
      return;
    }
  }

  const budgetsFlag = flag('budgets');
  const baselineFlag = flag('baseline');
  const budgetsPath = resolve(budgetsFlag ?? 'benchmarks/budgets.json');
  const baselinePath = resolve(baselineFlag ?? 'benchmarks/baseline.json');
  if (budgetsFlag !== undefined && !existsSync(budgetsPath)) {
    console.error(`opk bench gate: budgets file not found: ${budgetsPath}`);
    process.exit(2);
    return;
  }
  if (baselineFlag !== undefined && !existsSync(baselinePath)) {
    console.error(`opk bench gate: baseline file not found: ${baselinePath}`);
    process.exit(2);
    return;
  }
  const budgets = readJson<Budgets>(budgetsPath, { schema: 'opk.bench-budgets.v1', benchmarks: {} });
  const toleranceOverride = flag('tolerance');
  if (toleranceOverride !== undefined) {
    const tolerance = Number(toleranceOverride);
    if (!Number.isFinite(tolerance) || tolerance <= 0) {
      console.error(`opk bench gate: --tolerance must be a positive number, got "${toleranceOverride}"`);
      process.exit(2);
      return;
    }
    budgets.tolerance = tolerance;
  }
  const baseline = existsSync(baselinePath) ? readJson<Baseline>(baselinePath) : undefined;

  const reps = flag('reps') ?? '5';
  // Google Benchmark wants seconds with an explicit suffix: 50ms parses as 50s.
  const minTime = flag('min-time') ?? '0.05s';
  const filter = flag('filter');

  const runs: BenchResult[][] = [];
  for (const exe of exes) {
    const exeArgs = [
      '--benchmark_format=json',
      `--benchmark_repetitions=${reps}`,
      `--benchmark_min_time=${minTime}`,
    ];
    if (filter) exeArgs.push(`--benchmark_filter=${filter}`);
    const result = spawnSync(exe, exeArgs, { encoding: 'utf8' });
    if (result.status !== 0) {
      console.error(`opk bench gate: ${exe} exited ${result.status ?? 'null'}`);
      console.error(`${result.stdout ?? ''}${result.stderr ?? ''}`.trim().split(/\r?\n/).slice(-8).join('\n'));
      process.exit(2);
      return;
    }
    try {
      runs.push(parseBenchmarkJson(result.stdout ?? ''));
    } catch (error) {
      console.error(`opk bench gate: could not parse ${exe} JSON output: ${(error as Error).message}`);
      console.error((result.stdout ?? '').trim().split(/\r?\n/).slice(-8).join('\n'));
      console.error((result.stderr ?? '').trim().split(/\r?\n/).slice(-8).join('\n'));
      process.exit(2);
      return;
    }
  }

  let results: BenchResult[];
  try {
    results = mergeResults(runs);
  } catch (error) {
    console.error(`opk bench gate: ${(error as Error).message}`);
    process.exit(2);
    return;
  }

  // No results is never a pass: a stale binary, broken registration or a
  // filter that matched nothing must not report green.
  if (results.length === 0) {
    console.error('opk bench gate: the executables reported no benchmarks (stale binary, broken registration, or a filter that matched nothing)');
    process.exit(2);
    return;
  }

  if (has('update-baseline')) {
    // A filtered run merges into the existing baseline; a full run replaces it
    // so removed benchmarks do not linger as permanent warnings.
    const next: Record<string, number> = filter ? { ...(baseline?.benchmarks ?? {}) } : {};
    for (const result of results) next[result.name] = Number(result.cpuNs.toFixed(4));
    const sorted: Record<string, number> = {};
    for (const name of Object.keys(next).sort((a, b) => a.localeCompare(b))) sorted[name] = next[name];
    const merged: Baseline = { schema: 'opk.bench-baseline.v1', benchmarks: sorted };
    mkdirSync(dirname(baselinePath), { recursive: true });
    writeFileSync(baselinePath, `${JSON.stringify(merged, null, 2)}\n`);
    console.log(`opk bench gate: baseline ${filter ? 'merged' : 'replaced'} with ${results.length} benchmark(s): ${baselinePath}`);
    return;
  }

  const evaluation = evaluate(results, budgets, baseline);
  console.log(formatReport(evaluation, exes.length));

  const jsonPath = flag('json');
  if (jsonPath) {
    mkdirSync(dirname(resolve(jsonPath)), { recursive: true });
    writeFileSync(resolve(jsonPath), `${JSON.stringify({ results, evaluation }, null, 2)}\n`);
  }
  const mdPath = flag('md');
  if (mdPath) {
    mkdirSync(dirname(resolve(mdPath)), { recursive: true });
    writeFileSync(resolve(mdPath), formatMarkdown(evaluation, new Date().toISOString()));
  }

  if (evaluation.fail > 0) process.exitCode = 1;
}

if (import.meta.main) main();
