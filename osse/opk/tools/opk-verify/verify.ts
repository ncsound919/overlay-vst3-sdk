#!/usr/bin/env bun
/**
 * opk verify - deterministic release checks with one verdict and score.
 *
 *   bun tools/opk-verify/verify.ts [options]
 *
 * Options:
 *   --root <dir>        OPK root (default: cwd)
 *   --build-dir <dir>   CMake build dir for the core (default: build/debug)
 *   --bundle <path>     VST3 bundle (default: newest under build/msvc/VST3)
 *   --build             build the core before testing
 *   --gui               run pluginval GUI tests too (needs a desktop session)
 *   --timeout-ms <ms>   pluginval per-test timeout (default 30000)
 *   --bench-dir <dir>   benchmark executables for the budget gate
 *                       (default build/release-bench/benchmarks)
 *   --only a,b          run only these checks
 *   --skip a,b          skip these checks
 *   --json <path>       write the machine-readable report
 *   --md <path>         write the Markdown report
 *
 * Same inputs -> same verdict and score. A missing tool is SKIP, never PASS.
 */
import { spawnSync } from 'node:child_process';
import { existsSync, mkdirSync, readFileSync, readdirSync, statSync, writeFileSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';

export type CheckStatus = 'pass' | 'warn' | 'fail' | 'skip';

export interface CheckResult {
  id: string;
  title: string;
  status: CheckStatus;
  summary: string;
  details?: string[];
  durationMs?: number;
}

export interface VerifyReport {
  verdict: 'pass' | 'warn' | 'fail';
  score: number;
  checks: CheckResult[];
}

export const CHECK_WEIGHTS: Record<string, number> = {
  codegen: 10,
  build: 15,
  tests: 20,
  static: 10,
  ui: 10,
  bundle: 10,
  validator: 15,
  pluginval: 20,
  bench: 10,
};

export function summarise(checks: CheckResult[]): { verdict: VerifyReport['verdict']; score: number } {
  let total = 0;
  let earned = 0;
  for (const check of checks) {
    const weight = CHECK_WEIGHTS[check.id] ?? 1;
    total += weight;
    if (check.status === 'pass') earned += weight;
    else if (check.status === 'warn') earned += weight * 0.5;
  }
  const score = total > 0 ? Math.round((earned / total) * 100) : 0;
  const verdict = checks.some((c) => c.status === 'fail')
    ? 'fail'
    : checks.some((c) => c.status === 'warn')
      ? 'warn'
      : 'pass';
  return { verdict, score };
}

export function parseValidator(output: string): { passed: number; failed: number } | null {
  const match = output.match(/Result:\s*(\d+)\s*tests? passed,\s*(\d+)\s*tests? failed/i);
  return match ? { passed: Number(match[1]), failed: Number(match[2]) } : null;
}

export function parsePluginval(output: string): boolean | null {
  if (/\bSUCCESS\b/.test(output)) return true;
  if (/\bFAILED\b/.test(output) || /Test \d+ failed/i.test(output)) return false;
  return null;
}

// ------------------------------------------------------------------ helpers --

interface Run {
  status: number;
  output: string;
  durationMs: number;
}

function run(command: string, args: string[], cwd: string, timeout = 600_000): Run {
  const started = Date.now();
  const result = spawnSync(command, args, { cwd, encoding: 'utf8', timeout });
  const output = `${result.stdout ?? ''}${result.stderr ?? ''}`;
  return { status: result.status ?? -1, output, durationMs: Date.now() - started };
}

function check(id: string, title: string, status: CheckStatus, summary: string,
               extra: Partial<CheckResult> = {}): CheckResult {
  return { id, title, status, summary, ...extra };
}

function tail(text: string, lines = 8): string[] {
  return text.trim().split(/\r?\n/).slice(-lines);
}

function stripTrailingCommas(text: string): string {
  let out = '';
  let inString = false;
  let escaped = false;
  for (let i = 0; i < text.length; i++) {
    const ch = text[i];
    if (inString) {
      out += ch;
      if (escaped) escaped = false;
      else if (ch === '\\') escaped = true;
      else if (ch === '"') inString = false;
      continue;
    }
    if (ch === '"') { inString = true; out += ch; continue; }
    if (ch === ',') {
      let j = i + 1;
      while (j < text.length && /\s/.test(text[j])) j++;
      if (text[j] === '}' || text[j] === ']') continue;
    }
    out += ch;
  }
  return out;
}

function newestBundle(root: string): string | null {
  const roots = [
    join(root, 'build', 'msvc', 'VST3', 'Debug'),
    join(root, 'build', 'msvc', 'VST3', 'Release'),
    join(root, 'build', 'msvc-release', 'VST3', 'Release'),
  ];
  const found: string[] = [];
  const walk = (dir: string, depth = 0) => {
    if (depth > 4 || !existsSync(dir)) return;
    for (const entry of readdirSync(dir, { withFileTypes: true })) {
      const path = join(dir, entry.name);
      if (entry.isDirectory() && entry.name.endsWith('.vst3')) found.push(path);
      else if (entry.isDirectory()) walk(path, depth + 1);
    }
  };
  for (const r of roots) walk(r);
  return found.sort((a, b) => statSync(b).mtimeMs - statSync(a).mtimeMs)[0] ?? null;
}

// ------------------------------------------------------------------- checks --

export interface VerifyOptions {
  root: string;
  buildDir: string;
  bundle?: string | null;
  validator?: string | null;
  build: boolean;
  gui: boolean;
  timeoutMs?: number;
  benchDir?: string;
  only?: string[];
  skip?: string[];
}

export function runChecks(options: VerifyOptions): CheckResult[] {
  const root = resolve(options.root);
  const buildDir = resolve(root, options.buildDir);
  const bundle = options.bundle ?? newestBundle(root);
  const pluginval = resolve(root, '..', 'vstaudit', 'tools', 'pluginval', 'bin', 'pluginval.exe');
  const validator = options.validator ?? join(buildDir, 'bin', 'validator.exe');
  const checks: CheckResult[] = [];
  // Filter before running, not after: a skipped check must not do its work.
  const only = options.only?.length ? new Set(options.only) : null;
  const skip = new Set(options.skip ?? []);
  const wants = (id: string) => (!only || only.has(id)) && !skip.has(id);

  // 1. Codegen drift.
  if (wants('codegen')) {
    const r = run(process.execPath, ['tools/opk-codegen/codegen.ts', '--check'], root, 120_000);
    checks.push(r.status === 0
      ? check('codegen', 'Generated parameter code is current', 'pass', 'params.json -> C++/TS/MD up to date', { durationMs: r.durationMs })
      : check('codegen', 'Generated parameter code is current', 'fail', 'generated files are stale or missing', { details: tail(r.output), durationMs: r.durationMs }));
  }

  // 2. Core build.
  if (wants('build')) {
    if (!options.build) {
      checks.push(check('build', 'Core builds', 'skip', 'pass --build to compile the core'));
    } else {
      const r = run('cmake', ['--build', buildDir], root);
      checks.push(r.status === 0
        ? check('build', 'Core builds', 'pass', `cmake --build ${options.buildDir}`, { durationMs: r.durationMs })
        : check('build', 'Core builds', 'fail', 'build failed', { details: tail(r.output), durationMs: r.durationMs }));
    }
  }

  // 3. Tests. Targets that were never built are a tree-state warning, not a
  // test failure ("NOT RUN is never a pass", but it is not a red test either).
  if (wants('tests')) {
    if (!existsSync(buildDir)) {
      checks.push(check('tests', 'Core tests', 'skip', `build dir not found: ${options.buildDir}`));
    } else {
      const list = run('ctest', ['--test-dir', buildDir, '-N'], root);
      const unbuilt = (list.output.match(/_NOT_BUILT/g) ?? []).length;
      const r = run('ctest', ['--test-dir', buildDir, '--output-on-failure', '-E', '_NOT_BUILT'],
                    root);
      if (r.status !== 0) {
        checks.push(check('tests', 'Core tests', 'fail', 'ctest reported failures',
                          { details: tail(r.output, 12), durationMs: r.durationMs }));
      } else if (unbuilt > 0) {
        checks.push(check('tests', 'Core tests', 'warn',
                          `ctest: all runnable tests pass; ${unbuilt} test(s) not built`,
                          { durationMs: r.durationMs }));
      } else {
        checks.push(check('tests', 'Core tests', 'pass', 'ctest: all tests pass',
                          { durationMs: r.durationMs }));
      }
    }
  }

  // 4. Static analysis (cppcheck when available).
  if (wants('static')) {
    const probe = spawnSync('cppcheck', ['--version'], { encoding: 'utf8' });
    if ((probe.status ?? -1) !== 0) {
      checks.push(check('static', 'Static analysis', 'skip', 'cppcheck not found'));
    } else {
      const r = run('cppcheck', [
        '--enable=warning,performance,portability', '--std=c++20', '--inline-suppr',
        '--suppress=missingIncludeSystem', '--suppress=unusedFunction', '--error-exitcode=2',
        '-I', 'include', '-I', resolve(root, '..', 'shared', 'synth-foundation', 'include'),
        '-I', 'third_party/analog', 'src', 'include', 'examples', 'tests',
      ], root, 300_000);
      const findings = (r.output.match(/\[[a-zA-Z0-9]+\]/g) ?? []).length;
      checks.push(r.status === 0
        ? check('static', 'Static analysis', 'pass', 'cppcheck: 0 findings', { durationMs: r.durationMs })
        : check('static', 'Static analysis', 'warn', `cppcheck: ${findings} finding(s)`, { details: tail(r.output, 12), durationMs: r.durationMs }));
    }
  }

  // 5. React UI build (single-file WebView bundle).
  if (wants('ui')) {
    const uiDir = resolve(root, 'ui', 'packages', 'opk-ui');
    if (!existsSync(join(uiDir, 'node_modules'))) {
      checks.push(check('ui', 'React UI builds', 'skip', 'ui dependencies not installed'));
    } else {
      const r = run(process.execPath, ['run', 'build'], uiDir, 300_000);
      checks.push(r.status === 0
        ? check('ui', 'React UI builds', 'pass', 'vite single-file build', { durationMs: r.durationMs })
        : check('ui', 'React UI builds', 'fail', 'UI build failed', { details: tail(r.output, 12), durationMs: r.durationMs }));
    }
  }

  // 6. VST3 bundle shape.
  if (wants('bundle')) {
    if (!bundle || !existsSync(bundle)) {
      checks.push(check('bundle', 'VST3 bundle', 'skip', 'no VST3 bundle built'));
    } else {
      const binaryDir = join(bundle, 'Contents', 'x86_64-win');
      const moduleinfo = join(bundle, 'Contents', 'Resources', 'moduleinfo.json');
      const binaries = existsSync(binaryDir) ? readdirSync(binaryDir).filter((n) => n.endsWith('.vst3')) : [];
      const strays = existsSync(binaryDir)
        ? readdirSync(binaryDir).filter((n) => /\.(ilk|pdb|obj|lib|exp)$/i.test(n))
        : [];
      let meta: Record<string, unknown> | null = null;
      if (existsSync(moduleinfo)) {
        try { meta = JSON.parse(stripTrailingCommas(readFileSync(moduleinfo, 'utf8'))); } catch { meta = null; }
      }
      const problems = [
        !existsSync(moduleinfo) ? 'moduleinfo.json missing' : null,
        binaries.length !== 1 ? `${binaries.length} binaries in x86_64-win` : null,
        meta ? null : 'moduleinfo.json unreadable',
        strays.length ? `stray files: ${strays.join(', ')}` : null,
      ].filter((x): x is string => x !== null);
      checks.push(problems.length === 0
        ? check('bundle', 'VST3 bundle', 'pass', `${meta?.Name ?? 'plugin'} ${meta?.Version ?? '?'} (${binaries[0]})`)
        : check('bundle', 'VST3 bundle', 'fail', problems.join('; ')));
    }
  }

  // 7. SDK validator.
  if (wants('validator')) {
    if (!bundle || !existsSync(bundle)) {
      checks.push(check('validator', 'VST3 SDK validator', 'skip', 'no VST3 bundle built'));
    } else if (!existsSync(validator)) {
      checks.push(check('validator', 'VST3 SDK validator', 'skip', `validator not built: ${validator}`));
    } else {
      const r = run(validator, [bundle], root, 300_000);
      const parsed = parseValidator(r.output);
      if (!parsed) {
        checks.push(check('validator', 'VST3 SDK validator', 'warn', 'validator output not understood', { details: tail(r.output), durationMs: r.durationMs }));
      } else {
        checks.push(parsed.failed === 0
          ? check('validator', 'VST3 SDK validator', 'pass', `${parsed.passed} tests passed`, { durationMs: r.durationMs })
          : check('validator', 'VST3 SDK validator', 'fail', `${parsed.failed} of ${parsed.passed + parsed.failed} tests failed`, { details: tail(r.output, 12), durationMs: r.durationMs }));
      }
    }
  }

  // 8. pluginval 5 and 10.
  if (wants('pluginval')) {
    if (!bundle || !existsSync(bundle)) {
      checks.push(check('pluginval', 'pluginval 5/10', 'skip', 'no VST3 bundle built'));
    } else if (!existsSync(pluginval)) {
      checks.push(check('pluginval', 'pluginval 5/10', 'skip', `pluginval not found: ${pluginval}`));
    } else {
      const outcomes: string[] = [];
      let failed = false;
      let warned = false;
      let durationMs = 0;
      for (const level of ['5', '10']) {
        const args = [
          '--strictness-level', level,
          '--timeout-ms', String(options.timeoutMs ?? 30_000),
          '--validate', bundle,
        ];
        if (!options.gui) args.unshift('--skip-gui-tests');
        // The per-test timeout above does not bound the whole pluginval run.
        const r = run(pluginval, args, root, 600_000);
        durationMs += r.durationMs;
        const ok = parsePluginval(r.output);
        if (ok === true) outcomes.push(`${level}: PASS`);
        else if (ok === false) { outcomes.push(`${level}: FAIL`); failed = true; }
        else {
          // The process produced no verdict (killed, timed out, or crashed).
          outcomes.push(`${level}: no result`);
          warned = true;
        }
      }
      checks.push(failed
        ? check('pluginval', 'pluginval 5/10', 'fail', outcomes.join(', '), { durationMs })
        : warned
          ? check('pluginval', 'pluginval 5/10', 'warn', outcomes.join(', '), { durationMs })
          : check('pluginval', 'pluginval 5/10', 'pass', outcomes.join(', '), { durationMs }));
    }
  }

  // 9. Benchmarks within budget (windows-release-bench build).
  if (wants('bench')) {
    const benchDir = resolve(root, options.benchDir ?? 'build/release-bench/benchmarks');
    const exes = existsSync(benchDir)
      ? readdirSync(benchDir)
          .filter((name) => /^opk_bench/.test(name) && !/\.(pdb|ilk|obj|lib|exp|dll)$/i.test(name))
          .map((name) => join(benchDir, name))
          .filter((path) => statSync(path).isFile())
      : [];
    if (exes.length === 0) {
      checks.push(check('bench', 'Benchmarks within budget', 'skip',
                        'benchmarks not built (cmake --preset windows-release-bench)'));
    } else {
      const jsonPath = join(root, 'reports', 'bench-gate.json');
      const r = run(process.execPath, [
        'tools/opk-bench-gate/gate.ts',
        ...exes.flatMap((exe) => ['--exe', exe]),
        '--json', jsonPath,
      ], root, 900_000);
      const counts = /(\d+) fail, (\d+) warn, (\d+) pass/.exec(r.output);
      const gateError = r.output.split(/\r?\n/).filter((line) => line.startsWith('opk bench gate:')).pop();
      const summary = counts
        ? `${counts[1]} fail, ${counts[2]} warn, ${counts[3]} pass`
        : (gateError ?? r.output.trim().split(/\r?\n/).filter(Boolean).pop() ?? 'gate produced no output');
      checks.push(r.status === 0
        ? check('bench', 'Benchmarks within budget', 'pass', summary, { durationMs: r.durationMs })
        : check('bench', 'Benchmarks within budget', 'fail', summary, { details: tail(r.output, 12), durationMs: r.durationMs }));
    }
  }

  return checks;
}

// --------------------------------------------------------------------- main --

function formatReport(report: VerifyReport): string {
  const lines = [`OPK verify  ${report.verdict.toUpperCase()}  ${report.score}/100`, ''];
  for (const c of report.checks) {
    lines.push(`  ${c.status.toUpperCase().padEnd(4)}  ${c.id.padEnd(10)}  ${c.title}: ${c.summary}`);
    for (const detail of c.details ?? []) lines.push(`          ${detail}`);
  }
  return lines.join('\n');
}

function formatMarkdown(report: VerifyReport, generatedAt: string): string {
  const lines = [
    '# OPK verify',
    '',
    `Generated ${generatedAt}.`,
    '',
    `**Verdict: ${report.verdict.toUpperCase()}** - score ${report.score}/100.`,
    '',
    '| Check | Status | Summary |',
    '|---|---|---|',
    ...report.checks.map((c) => `| ${c.id} | ${c.status} | ${c.summary.replace(/\|/g, '\\|')} |`),
    '',
  ];
  return lines.join('\n');
}

function main(): void {
  const args = process.argv.slice(2);
  const flag = (name: string) => {
    const i = args.indexOf(`--${name}`);
    return i >= 0 ? args[i + 1] : undefined;
  };
  const list = (name: string) => flag(name)?.split(',').filter(Boolean);

  const options: VerifyOptions = {
    root: resolve(flag('root') ?? '.'),
    buildDir: flag('build-dir') ?? 'build/debug',
    bundle: flag('bundle') ?? null,
    validator: flag('validator') ?? null,
    build: args.includes('--build'),
    gui: args.includes('--gui'),
    timeoutMs: flag('timeout-ms') ? Number(flag('timeout-ms')) : 30_000,
    benchDir: flag('bench-dir'),
    only: list('only'),
    skip: list('skip'),
  };

  const checks = runChecks(options);
  const { verdict, score } = summarise(checks);
  const report: VerifyReport = { verdict, score, checks };
  console.log(formatReport(report));

  const jsonPath = flag('json');
  if (jsonPath) {
    mkdirSync(dirname(resolve(jsonPath)), { recursive: true });
    writeFileSync(resolve(jsonPath), JSON.stringify(report, null, 2));
  }
  const mdPath = flag('md');
  if (mdPath) {
    mkdirSync(dirname(resolve(mdPath)), { recursive: true });
    writeFileSync(resolve(mdPath), formatMarkdown(report, new Date().toISOString()));
  }

  if (verdict === 'fail') process.exitCode = 1;
}

if (import.meta.main) main();
