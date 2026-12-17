#!/usr/bin/env bun
/**
 * opk fleet gate - run the release checks over every built VST3 bundle.
 *
 *   bun tools/opk-fleet-gate/gate.ts [options]
 *
 * Options:
 *   --build-dir <dir>   Build tree to scan (default: build/msvc-release)
 *   --validator <exe>   VST3 SDK validator (default: newest build/<cfg>/bin/validator.exe)
 *   --timeout-ms <ms>   pluginval per-test timeout (default 120000)
 *   --gui               run pluginval GUI tests too (needs a desktop session)
 *   --filter <text>     only bundles whose path contains <text>
 *   --retries <n>       retry a bundle whose only failing check is pluginval
 *                       (default 1; the first attempt stays in the report)
 *   --json <path>       write the machine-readable report
 *   --md <path>         write the Markdown report
 *
 * Reuses the per-plugin checks from tools/opk-verify (bundle shape, SDK
 * validator, pluginval 5/10) so the fleet gate and the single-plugin gate can
 * never disagree. A missing validator is SKIP, never PASS; the exit code is 1
 * only when a bundle actually fails.
 */
import { existsSync, mkdirSync, readdirSync, statSync, writeFileSync } from 'node:fs';
import { dirname, join, resolve, basename } from 'node:path';
import { runChecks, type CheckResult } from '../opk-verify/verify.ts';

interface BundleReport {
  name: string;
  bundle: string;
  verdict: 'pass' | 'warn' | 'fail';
  /** Verdict of the first attempt when a retry changed it. */
  initialVerdict?: 'pass' | 'warn' | 'fail';
  attempts: number;
  checks: CheckResult[];
}

function findBundles(root: string): string[] {
  const found: string[] = [];
  const walk = (dir: string, depth = 0) => {
    if (depth > 5 || !existsSync(dir)) return;
    for (const entry of readdirSync(dir, { withFileTypes: true })) {
      const path = join(dir, entry.name);
      if (entry.isDirectory() && entry.name.endsWith('.vst3')) found.push(path);
      else if (entry.isDirectory()) walk(path, depth + 1);
    }
  };
  walk(root);
  return found.sort();
}

/** Newest validator across build dirs: the SDK builds it per configuration. */
function findValidator(opkRoot: string): string | null {
  const candidates: string[] = [];
  const buildDir = join(opkRoot, 'build');
  if (existsSync(buildDir)) {
    for (const entry of readdirSync(buildDir, { withFileTypes: true })) {
      if (!entry.isDirectory()) continue;
      const exe = join(buildDir, entry.name, 'bin', 'validator.exe');
      if (existsSync(exe)) candidates.push(exe);
    }
  }
  return candidates.sort((a, b) => statSync(b).mtimeMs - statSync(a).mtimeMs)[0] ?? null;
}

function bundleVerdict(checks: CheckResult[]): BundleReport['verdict'] {
  if (checks.some((c) => c.status === 'fail')) return 'fail';
  if (checks.some((c) => c.status === 'warn' || c.status === 'skip')) return 'warn';
  return 'pass';
}

function main(): void {
  const args = process.argv.slice(2);
  const flag = (name: string) => {
    const i = args.indexOf(`--${name}`);
    return i >= 0 ? args[i + 1] : undefined;
  };

  const opkRoot = resolve('.');
  const buildDir = resolve(flag('build-dir') ?? join('build', 'msvc-release'));
  const timeoutMs = flag('timeout-ms') ? Number(flag('timeout-ms')) : 120_000;
  const filter = flag('filter');
  const retries = flag('retries') !== undefined ? Number(flag('retries')) : 1;
  const gui = args.includes('--gui');
  const validator = flag('validator') ?? findValidator(opkRoot);

  if (!existsSync(buildDir)) {
    console.error(`opk fleet gate: build dir not found: ${buildDir}`);
    process.exitCode = 2;
    return;
  }
  let bundles = findBundles(buildDir);
  if (filter) bundles = bundles.filter((b) => b.toLowerCase().includes(filter.toLowerCase()));
  if (!bundles.length) {
    console.error(`opk fleet gate: no VST3 bundles under ${buildDir}`);
    process.exitCode = 2;
    return;
  }

  console.log(`opk fleet gate: ${bundles.length} bundle(s) under ${buildDir}`);
  console.log(`validator: ${validator ?? 'NOT FOUND (validator check will skip)'}`);
  console.log(`pluginval: strictness 5 and 10${gui ? ' with GUI' : ' (headless)'}, timeout ${timeoutMs} ms\n`);

  const reports: BundleReport[] = [];
  for (const bundle of bundles) {
    const name = basename(bundle, '.vst3');
    const runOnce = () =>
      runChecks({
        root: opkRoot,
        buildDir,
        bundle,
        validator,
        build: false,
        gui,
        timeoutMs,
        only: ['bundle', 'validator', 'pluginval'],
      });
    let checks = runOnce();
    let verdict = bundleVerdict(checks);
    let attempts = 1;
    let initialVerdict: BundleReport['initialVerdict'];
    // The pluginval/validator child occasionally fail-fasts in long sequential
    // sweeps on a loaded machine and passes in isolation. Retry only that
    // external-tool failure, and keep the first attempt in the report.
    while (
      verdict === 'fail' &&
      attempts <= retries &&
      checks.every((c) => c.status !== 'fail' || c.id === 'pluginval')
    ) {
      if (!initialVerdict) initialVerdict = verdict;
      checks = runOnce();
      verdict = bundleVerdict(checks);
      attempts += 1;
    }
    reports.push({ name, bundle, verdict, initialVerdict, attempts, checks });
    const detail = checks.map((c) => `${c.id}: ${c.status} (${c.summary})`).join('; ');
    const retry = attempts > 1 ? ` [retried: first attempt ${initialVerdict}]` : '';
    console.log(`${verdict.toUpperCase().padEnd(4)}  ${name}: ${detail}${retry}`);
  }

  const count = (v: BundleReport['verdict']) => reports.filter((r) => r.verdict === v).length;
  const summary = `${reports.length} bundles: ${count('pass')} pass, ${count('warn')} warn, ${count('fail')} fail`;
  console.log(`\n${summary}`);

  const jsonPath = flag('json');
  if (jsonPath) {
    mkdirSync(dirname(resolve(jsonPath)), { recursive: true });
    writeFileSync(
      resolve(jsonPath),
      JSON.stringify({ generated_at: new Date().toISOString(), build_dir: buildDir, validator, gui, summary, bundles: reports }, null, 2),
    );
  }
  const mdPath = flag('md');
  if (mdPath) {
    const lines = [
      '# OPK fleet gate',
      '',
      `- Generated: ${new Date().toISOString()}`,
      `- Build dir: \`${buildDir}\``,
      `- Validator: ${validator ? `\`${validator}\`` : '**NOT FOUND**'}`,
      `- pluginval: strictness 5 and 10, ${gui ? 'GUI tests on' : 'headless'}, timeout ${timeoutMs} ms`,
      `- Result: **${summary}**`,
      '',
      '| Bundle | Verdict | Checks |',
      '|---|---|---|',
      ...reports.map(
        (r) =>
          `| ${r.name} | ${r.verdict}${r.attempts > 1 ? ` (${r.attempts} attempts; first: ${r.initialVerdict})` : ''} | ${r.checks.map((c) => `${c.id}: ${c.status}`).join(', ')} |`,
      ),
      '',
      'A skipped check is not a pass. Strictness 10 is mandatory for a release sign-off.',
      '',
    ];
    mkdirSync(dirname(resolve(mdPath)), { recursive: true });
    writeFileSync(resolve(mdPath), lines.join('\n'));
  }

  if (count('fail') > 0) process.exitCode = 1;
}

if (import.meta.main) main();
