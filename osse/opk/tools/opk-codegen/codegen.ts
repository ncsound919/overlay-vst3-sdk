#!/usr/bin/env bun
/**
 * OPK parameter codegen: one schema -> C++ registry, TypeScript descriptors,
 * Markdown docs.
 *
 *   bun tools/opk-codegen/codegen.ts [--config codegen.json] [--check]
 *
 * --check writes nothing and exits 1 when a generated file is missing or stale,
 * so CI (or `opk_codegen_check`) catches drift.
 */
import { createHash } from 'node:crypto';
import { closeSync, existsSync, mkdirSync, openSync, readFileSync, statSync, unlinkSync, writeFileSync } from 'node:fs';
import { dirname, relative, resolve } from 'node:path';

// ------------------------------------------------------------------- model --

type ParamKind = 'continuous' | 'bool' | 'choice' | 'int';
type ParamControl = 'knob' | 'slider' | 'toggle' | 'choice';

interface UiMeta {
  control?: ParamControl;
  group?: string;
}

interface ParamSpec {
  id: string;
  name: string;
  unit?: string;
  kind?: ParamKind;
  min?: number;
  max?: number;
  default: number;
  skew?: number;
  smoothMs?: number;
  automatable?: boolean;
  modulatable?: boolean;
  ui?: UiMeta;
}

interface PluginSpec {
  id: string;
  name: string;
  vendor: string;
  version: string;
  uniqueId?: number;
}

interface MeterSpec {
  id: string;
  name?: string;
  unit?: string;
  min?: number;
  max?: number;
}

interface Schema {
  plugin: PluginSpec;
  params: ParamSpec[];
  meters?: MeterSpec[];
}

type WidgetKind =
  | 'knob'
  | 'fader'
  | 'toggle'
  | 'segmented'
  | 'select'
  | 'meter'
  | 'readout'
  | 'xy'
  | 'keys'
  | 'scope'
  | 'spectrum'
  | 'stereo'
  | 'response'
  | 'file'
  | 'ir'
  | 'curve'
  | 'preset'
  | 'automation'
  | 'button'
  | 'echo';

interface WidgetSpec {
  kind: WidgetKind;
  param?: string;
  paramY?: string;
  meter?: string;
  label?: string;
  action?: string;
  curve?: number;
  options?: string[];
  span?: number;
  size?: 'sm' | 'md' | 'lg';
}

interface GroupSpec {
  title: string;
  span?: number;
  tone?: 'panel' | 'inset';
  widgets: WidgetSpec[];
}

interface PageSpec {
  id: string;
  title: string;
  groups: GroupSpec[];
}

interface EngineStateSpec {
  label: string;
  accent?: string;
  accentHot?: string;
  mod?: string;
  glow?: string;
}

interface EngineSwitchSpec {
  param: string;
  states: EngineStateSpec[];
}

interface SurfaceSpec {
  version: string;
  theme: string;
  columns?: number;
  engineSwitch?: EngineSwitchSpec;
  pages: PageSpec[];
}

interface Target {
  schema: string;
  surface?: string;
  header?: string;
  typescript?: string;
  surfaceTypescript?: string;
  manifest?: string;
  markdown?: string;
}

interface Config {
  registry?: string;
  targets: Target[];
}

interface NormalizedParam extends Required<Omit<ParamSpec, 'ui' | 'options'>> {
  ui: Required<UiMeta>;
  vst3Id: number;
  /** Choice labels for host display, resolved from params.json or surface.json. */
  choices: string[];
}

interface NormalizedMeter extends Required<MeterSpec> {}

interface NormalizedSchema {
  plugin: PluginSpec;
  params: NormalizedParam[];
  meters: NormalizedMeter[];
}

// -------------------------------------------------------------- identities --

/** 32-bit FNV-1a, constrained to a positive int32 VST3 ParamID (0 reserved). */
export function vst3ParamId(id: string): number {
  let hash = 2166136261;
  for (const byte of new TextEncoder().encode(id)) {
    hash ^= byte;
    hash = Math.imul(hash, 16777619) >>> 0;
  }
  hash &= 0x7fffffff;
  return hash === 0 ? 1 : hash;
}

const ID_PATTERN = /^[a-z][a-z0-9_.-]*$/;

// --------------------------------------------------------------- validation --

function normalise(raw: Schema): NormalizedSchema {
  const errors: string[] = [];

  if (!raw?.plugin) errors.push('plugin is required');
  if (!raw?.params?.length) errors.push('at least one parameter is required');

  const plugin = raw.plugin ?? ({ id: '', name: '', vendor: '', version: '' } as PluginSpec);
  for (const key of ['id', 'name', 'vendor', 'version'] as const) {
    if (!String(plugin[key] ?? '').trim()) errors.push(`plugin.${key} is required`);
  }
  if (plugin.id && !ID_PATTERN.test(plugin.id)) {
    errors.push(`plugin.id "${plugin.id}" must match ${ID_PATTERN}`);
  }
  if (plugin.uniqueId != null && (plugin.uniqueId < 1 || plugin.uniqueId > 0x7fffffff)) {
    errors.push('plugin.uniqueId must be a positive int32');
  }

  const seen = new Set<string>();
  const seenVst3 = new Map<number, string>();
  const params: NormalizedParam[] = [];

  for (const [index, p] of (raw.params ?? []).entries()) {
    const where = `params[${index}]`;
    if (!p.id) {
      errors.push(`${where}.id is required`);
      continue;
    }
    if (!ID_PATTERN.test(p.id)) errors.push(`${where}.id "${p.id}" must match ${ID_PATTERN}`);
    if (seen.has(p.id)) errors.push(`${where}.id "${p.id}" is duplicated`);
    seen.add(p.id);

    const kind: ParamKind = p.kind ?? 'continuous';
    if (!['continuous', 'bool', 'choice', 'int'].includes(kind)) {
      errors.push(`${where}.kind "${kind}" is invalid`);
    }
    const min = p.min ?? 0;
    const max = p.max ?? 1;
    if (!(min < max)) errors.push(`${where}: min (${min}) must be < max (${max})`);
    if (p.default == null || Number.isNaN(p.default)) errors.push(`${where}.default is required`);
    else if (p.default < min || p.default > max) {
      errors.push(`${where}.default (${p.default}) must be within [${min}, ${max}]`);
    }

    const skew = p.skew ?? 1;
    if (!(skew > 0)) errors.push(`${where}.skew must be > 0`);
    const smoothMs = p.smoothMs ?? 20;
    if (smoothMs < 0) errors.push(`${where}.smoothMs must be >= 0`);

    const options = p.options ?? [];
    if (options.some((o) => String(o).includes('|'))) {
      errors.push(`${where}.options entries must not contain '|' (the choice separator)`);
    }
    if (options.length && kind !== 'choice') {
      errors.push(`${where}.options is only valid for kind "choice"`);
    }
    if (options.length && options.length !== Math.round(max - min) + 1) {
      errors.push(`${where}.options needs ${Math.round(max - min) + 1} entries for [${min}, ${max}], got ${options.length}`);
    }

    const control: ParamControl = p.ui?.control ?? (kind === 'bool' ? 'toggle' : 'knob');
    if (!['knob', 'slider', 'toggle', 'choice'].includes(control)) {
      errors.push(`${where}.ui.control "${control}" is invalid`);
    }

    const vst3Id = vst3ParamId(p.id);
    const clash = seenVst3.get(vst3Id);
    if (clash) errors.push(`${where}: VST3 id collision between "${clash}" and "${p.id}"`);
    seenVst3.set(vst3Id, p.id);

    params.push({
      id: p.id,
      name: p.name || p.id,
      unit: p.unit ?? '',
      kind,
      min,
      max,
      default: p.default,
      skew,
      smoothMs,
      automatable: p.automatable ?? true,
      modulatable: p.modulatable ?? true,
      ui: { control, group: p.ui?.group ?? 'Main' },
      vst3Id,
      choices: options.map(String),
    });
  }

  const meters: NormalizedMeter[] = [];
  const seenMeters = new Set<string>();
  for (const [index, m] of (raw.meters ?? []).entries()) {
    const where = `meters[${index}]`;
    if (!m.id) {
      errors.push(`${where}.id is required`);
      continue;
    }
    if (!ID_PATTERN.test(m.id)) errors.push(`${where}.id "${m.id}" must match ${ID_PATTERN}`);
    if (seenMeters.has(m.id)) errors.push(`${where}.id "${m.id}" is duplicated`);
    seenMeters.add(m.id);

    const min = m.min ?? -60;
    const max = m.max ?? 0;
    if (!(min < max)) errors.push(`${where}: min (${min}) must be < max (${max})`);

    meters.push({ id: m.id, name: m.name ?? m.id, unit: m.unit ?? 'dB', min, max });
  }

  if (errors.length) {
    throw new Error(`OPK schema errors:\n  - ${errors.join('\n  - ')}`);
  }
  return { plugin, params, meters };
}

// ------------------------------------------------------- canonical identity --

/** Stable JSON: object keys sorted at every level, so hashes never depend on order. */
export function canonicalJson(value: unknown): string {
  if (Array.isArray(value)) return `[${value.map(canonicalJson).join(',')}]`;
  if (value && typeof value === 'object') {
    const record = value as Record<string, unknown>;
    return `{${Object.keys(record)
      .sort()
      .map((key) => `${JSON.stringify(key)}:${canonicalJson(record[key])}`)
      .join(',')}}`;
  }
  return JSON.stringify(value);
}

export function sha256(text: string): string {
  return `sha256:${createHash('sha256').update(text).digest('hex')}`;
}

export const WIDGET_KINDS: WidgetKind[] = [
  'knob', 'fader', 'toggle', 'segmented', 'select', 'meter', 'readout', 'xy', 'keys',
  'scope', 'spectrum', 'stereo', 'response', 'file', 'ir', 'curve', 'preset',
  'automation', 'button', 'echo',
];

/** Every surface binding must resolve to a real parameter or meter. */
export function validateSurface(
  surface: SurfaceSpec,
  params: { id: string }[],
  meters: { id: string }[],
): string[] {
  const errors: string[] = [];

  if (surface.version !== 'opk.ui/2') errors.push('surface.version must be "opk.ui/2"');
  if (!['rack', 'tape', 'pitch'].includes(surface.theme)) {
    errors.push(`surface.theme "${surface.theme}" must be rack, tape or pitch`);
  }
  const columns = surface.columns ?? 12;
  if (!Number.isInteger(columns) || columns < 4 || columns > 24) {
    errors.push('surface.columns must be an integer between 4 and 24');
  }
  if (!surface.pages?.length) errors.push('surface needs at least one page');

  const paramIds = new Set(params.map((p) => p.id));
  if (surface.engineSwitch) {
    const { param, states } = surface.engineSwitch;
    if (!param || !paramIds.has(param)) {
      errors.push(`engineSwitch.param "${param}" is not a parameter`);
    }
    if (!states || states.length < 2) {
      errors.push('engineSwitch needs at least two states');
    }
    for (const [index, state] of (states ?? []).entries()) {
      if (!state.label) errors.push(`engineSwitch.states[${index}].label is required`);
    }
  }
  const meterIds = new Set(meters.map((m) => m.id));
  const pageIds = new Set<string>();

  for (const [pageIndex, page] of (surface.pages ?? []).entries()) {
    const pageWhere = `pages[${pageIndex}]`;
    if (!page.id) errors.push(`${pageWhere}.id is required`);
    else if (pageIds.has(page.id)) errors.push(`${pageWhere}.id "${page.id}" is duplicated`);
    pageIds.add(page.id);
    if (!page.title) errors.push(`${pageWhere}.title is required`);

    for (const [groupIndex, group] of (page.groups ?? []).entries()) {
      const groupWhere = `${pageWhere}.groups[${groupIndex}]`;
      if (!group.title) errors.push(`${groupWhere}.title is required`);
      if (!group.widgets?.length) errors.push(`${groupWhere} needs at least one widget`);
      if (
        group.span != null &&
        (!Number.isInteger(group.span) || group.span < 1 || group.span > columns)
      ) {
        errors.push(`${groupWhere}.span must be an integer between 1 and ${columns}`);
      }
      if (group.tone && !['panel', 'inset'].includes(group.tone)) {
        errors.push(`${groupWhere}.tone "${group.tone}" must be panel or inset`);
      }

      for (const [widgetIndex, widget] of (group.widgets ?? []).entries()) {
        const where = `${groupWhere}.widgets[${widgetIndex}]`;
        if (
          widget.span != null &&
          (!Number.isInteger(widget.span) || widget.span < 1 || widget.span > columns)
        ) {
          errors.push(`${where}.span must be an integer between 1 and ${columns}`);
        }
        if (widget.size && !['sm', 'md', 'lg'].includes(widget.size)) {
          errors.push(`${where}.size "${widget.size}" must be sm, md or lg`);
        }
        if (!WIDGET_KINDS.includes(widget.kind)) {
          errors.push(`${where}.kind "${widget.kind}" is invalid`);
        }
        const needsParam = ['knob', 'fader', 'toggle', 'segmented', 'select', 'readout'].includes(
          widget.kind,
        );
        if (needsParam && !widget.param) errors.push(`${where}.param is required for ${widget.kind}`);
        if (widget.param && !paramIds.has(widget.param)) {
          errors.push(`${where}.param "${widget.param}" is not a parameter`);
        }
        if (widget.kind === 'xy') {
          if (!widget.param) errors.push(`${where}.param is required for xy`);
          if (!widget.paramY) errors.push(`${where}.paramY is required for xy`);
        }
        if (widget.paramY) {
          if (!paramIds.has(widget.paramY)) {
            errors.push(`${where}.paramY "${widget.paramY}" is not a parameter`);
          }
          if (widget.kind !== 'xy') errors.push(`${where}.paramY is only valid for xy`);
        }
        if (widget.kind === 'meter' && !widget.meter) errors.push(`${where}.meter is required`);
        if (widget.meter && !meterIds.has(widget.meter)) {
          errors.push(`${where}.meter "${widget.meter}" is not a meter`);
        }
        if (
          (widget.kind === 'segmented' || widget.kind === 'select') &&
          (!widget.options || widget.options.length < 2)
        ) {
          errors.push(`${where}.options needs at least two entries for ${widget.kind}`);
        }
        if ((widget.kind === 'file' || widget.kind === 'button') && !widget.action) {
          errors.push(`${where}.action is required for ${widget.kind}`);
        }
        if (
          widget.kind === 'curve' &&
          (widget.curve == null || !Number.isInteger(widget.curve) || widget.curve < 0)
        ) {
          errors.push(`${where}.curve must be a non-negative integer for curve`);
        }
      }
    }
  }
  return errors;
}

/** Choice labels declared by select/segmented widgets in a surface, by param id. */
export function surfaceChoices(surface: SurfaceSpec): Map<string, string[]> {
  const map = new Map<string, string[]>();
  for (const page of surface.pages ?? []) {
    for (const group of page.groups ?? []) {
      for (const widget of group.widgets ?? []) {
        if (
          (widget.kind === 'select' || widget.kind === 'segmented') &&
          widget.param &&
          widget.options?.length
        ) {
          map.set(widget.param, widget.options.map(String));
        }
      }
    }
  }
  return map;
}

// --------------------------------------------------------------- formatting --

function pascal(text: string): string {
  return text
    .split(/[^a-zA-Z0-9]+/)
    .filter(Boolean)
    .map((part) => part[0].toUpperCase() + part.slice(1))
    .join('');
}

function cppFloat(value: number): string {
  if (!Number.isFinite(value)) throw new Error(`not a finite number: ${value}`);
  const text = String(value);
  return text.includes('.') || text.includes('e') ? `${text}f` : `${text}.0f`;
}

function cppString(value: string): string {
  return `"${value.replace(/\\/g, '\\\\').replace(/"/g, '\\"')}"`;
}

function cppKind(kind: ParamKind): string {
  return `synth_foundation::ParamKind::${
    { continuous: 'Continuous', bool: 'Bool', choice: 'Choice', int: 'Int' }[kind]
  }`;
}

// ---------------------------------------------------------------- emitters --

function emitHeader(schema: NormalizedSchema, source: string): string {
  const name = pascal(schema.plugin.id);
  const lines: string[] = [
    '#pragma once',
    '',
    `// Generated by opk-codegen from ${source}. Do not edit.`,
    '',
    '#include <array>',
    '#include <cstdint>',
    '#include <string_view>',
    '',
    '#include "opk/meters.h"',
    '#include "opk/params.h"',
    '',
    'namespace opk::generated {',
    '',
    `inline constexpr std::string_view kPluginName = ${cppString(schema.plugin.name)};`,
    `inline constexpr std::string_view kPluginVendor = ${cppString(schema.plugin.vendor)};`,
    `inline constexpr std::string_view kPluginVersion = ${cppString(schema.plugin.version)};`,
    `inline constexpr std::uint32_t kPluginUniqueId = ${schema.plugin.uniqueId ?? 0}u;`,
    '',
    `inline constexpr std::array<ParamInfo, ${schema.params.length}> k${name}Params = {{`,
  ];
  for (const p of schema.params) {
    lines.push(
      '    ParamInfo{',
      `        .id = ${cppString(p.id)},`,
      `        .name = ${cppString(p.name)},`,
      `        .unit = ${cppString(p.unit)},`,
      `        .choices = ${cppString(p.choices.join('|'))},`,
      `        .kind = ${cppKind(p.kind)},`,
      `        .min = ${cppFloat(p.min)},`,
      `        .max = ${cppFloat(p.max)},`,
      `        .defaultValue = ${cppFloat(p.default)},`,
      `        .skew = ${cppFloat(p.skew)},`,
      `        .smoothMs = ${cppFloat(p.smoothMs)},`,
      `        .automatable = ${p.automatable},`,
      `        .modulatable = ${p.modulatable},`,
      '    },',
    );
  }
  lines.push(
    '}};',
    '',
    `inline constexpr std::array<std::uint32_t, ${schema.params.length}> k${name}Vst3Ids = {{`,
    `    ${schema.params.map((p) => `0x${p.vst3Id.toString(16)}u`).join(', ')},`,
    '}};',
    '',
    `inline void register${name}Params(ParamRegistry& registry) noexcept {`,
    `    for (const ParamInfo& param : k${name}Params) {`,
    '        (void)registry.add(param);',
    '    }',
    '}',
    '',
    `inline constexpr std::array<MeterInfo, ${schema.meters.length}> k${name}Meters = {{`,
  );
  for (const m of schema.meters) {
    lines.push(
      '    MeterInfo{',
      `        .id = ${cppString(m.id)},`,
      `        .name = ${cppString(m.name)},`,
      `        .unit = ${cppString(m.unit)},`,
      `        .min = ${cppFloat(m.min)},`,
      `        .max = ${cppFloat(m.max)},`,
      '    },',
    );
  }
  lines.push(
    '}};',
    '',
    `inline void register${name}Meters(MeterRegistry& registry) noexcept {`,
    `    for (const MeterInfo& meter : k${name}Meters) {`,
    '        (void)registry.add(meter);',
    '    }',
    '}',
    '',
    '} // namespace opk::generated',
    '',
  );
  return lines.join('\n');
}

function emitTypescript(schema: NormalizedSchema, source: string): string {
  const lines: string[] = [
    '// Generated by opk-codegen from ' + source + '. Do not edit.',
    '',
    "export type ParamKind = 'continuous' | 'bool' | 'choice' | 'int';",
    "export type ParamControl = 'knob' | 'slider' | 'toggle' | 'choice';",
    '',
    'export interface ParamDescriptor {',
    '  id: string;',
    '  name: string;',
    '  unit: string;',
    '  kind: ParamKind;',
    '  min: number;',
    '  max: number;',
    '  default: number;',
    '  skew: number;',
    '  smoothMs: number;',
    '  vst3Id: number;',
    '  options: readonly string[];',
    '  ui: { control: ParamControl; group: string };',
    '}',
    '',
    `export const PLUGIN = ${JSON.stringify(
      {
        id: schema.plugin.id,
        name: schema.plugin.name,
        vendor: schema.plugin.vendor,
        version: schema.plugin.version,
        uniqueId: schema.plugin.uniqueId ?? 0,
      },
      null,
      2,
    )} as const;`,
    '',
    'export const PARAMS: readonly ParamDescriptor[] = [',
  ];
  for (const p of schema.params) {
    lines.push(
      '  {',
      `    id: ${JSON.stringify(p.id)},`,
      `    name: ${JSON.stringify(p.name)},`,
      `    unit: ${JSON.stringify(p.unit)},`,
      `    kind: ${JSON.stringify(p.kind)},`,
      `    min: ${p.min},`,
      `    max: ${p.max},`,
      `    default: ${p.default},`,
      `    skew: ${p.skew},`,
      `    smoothMs: ${p.smoothMs},`,
      `    vst3Id: 0x${p.vst3Id.toString(16)},`,
      `    options: ${JSON.stringify(p.choices)},`,
      `    ui: { control: ${JSON.stringify(p.ui.control)}, group: ${JSON.stringify(p.ui.group)} },`,
      '  },',
    );
  }
  lines.push(
    '] as const;',
    '',
    `export const PARAM_IDS = [${schema.params.map((p) => JSON.stringify(p.id)).join(', ')}] as const;`,
    'export type ParamId = (typeof PARAM_IDS)[number];',
    '',
    'export const PARAM_BY_ID: Readonly<Record<string, ParamDescriptor>> = Object.fromEntries(',
    '  PARAMS.map((param) => [param.id, param]),',
    ');',
    '',
    'export interface MeterDescriptor {',
    '  id: string;',
    '  name: string;',
    '  unit: string;',
    '  min: number;',
    '  max: number;',
    '}',
    '',
    'export const METERS: readonly MeterDescriptor[] = [',
  );
  for (const m of schema.meters) {
    lines.push(
      '  {',
      `    id: ${JSON.stringify(m.id)},`,
      `    name: ${JSON.stringify(m.name)},`,
      `    unit: ${JSON.stringify(m.unit)},`,
      `    min: ${m.min},`,
      `    max: ${m.max},`,
      '  },',
    );
  }
  lines.push(
    '] as const;',
    '',
    `export const METER_IDS = [${schema.meters.map((m) => JSON.stringify(m.id)).join(', ')}] as const;`,
    'export type MeterId = (typeof METER_IDS)[number];',
    '',
    'export const METER_BY_ID: Readonly<Record<string, MeterDescriptor>> = Object.fromEntries(',
    '  METERS.map((meter) => [meter.id, meter]),',
    ');',
    '',
  );
  return lines.join('\n');
}

function emitMarkdown(schema: NormalizedSchema, source: string): string {
  const lines: string[] = [
    `# ${schema.plugin.name} parameters`,
    '',
    `Generated by opk-codegen from \`${source}\`. Do not edit.`,
    '',
    `- Plugin id: \`${schema.plugin.id}\``,
    `- Vendor: ${schema.plugin.vendor}`,
    `- Version: ${schema.plugin.version}`,
    `- Parameters: ${schema.params.length}`,
    '',
  ];
  const hasChoices = schema.params.some((p) => p.choices.length > 0);
  lines.push(
    hasChoices
      ? '| ID | Name | Unit | Range | Default | VST3 ID | UI | Choices |'
      : '| ID | Name | Unit | Range | Default | VST3 ID | UI |',
    hasChoices ? '|---|---|---|---|---|---|---|---|' : '|---|---|---|---|---|---|---|',
  );
  for (const p of schema.params) {
    const choices = hasChoices ? ` ${p.choices.join(', ') || '-'} |` : '';
    lines.push(
      `| \`${p.id}\` | ${p.name} | ${p.unit || '-'} | ${p.min}..${p.max} | ${p.default} | \`0x${p.vst3Id.toString(16)}\` | ${p.ui.control} (${p.ui.group}) |${choices}`,
    );
  }
  lines.push(
    '',
    '`id` is the permanent preset key and the source of the 64-bit stable parameter ID',
    '(`opk::stableParamId`). The VST3 ID is the 31-bit FNV-1a hash of the same string.',
    '',
    '## Meters',
    '',
  );
  if (schema.meters.length === 0) {
    lines.push('None.', '');
  } else {
    lines.push('| ID | Name | Unit | Range |', '|---|---|---|---|');
    for (const m of schema.meters) {
      lines.push(`| \`${m.id}\` | ${m.name} | ${m.unit} | ${m.min}..${m.max} |`);
    }
    lines.push('');
  }
  return lines.join('\n');
}

function emitSurface(surface: SurfaceSpec, hash: string, source: string): string {
  return [
    `// Generated by opk-codegen from ${source}. Do not edit.`,
    `import type { SurfaceDef } from '../surface';`,
    '',
    `export const SURFACE: SurfaceDef = ${JSON.stringify(surface, null, 2)} as SurfaceDef;`,
    '',
    `export const SURFACE_HASH = ${JSON.stringify(hash)};`,
    '',
  ].join('\n');
}

/** Gearbase/Rack identity: canonical hashes of every declarative layer. */
interface RegistryEntry {
  id: string;
  uniqueId: number;
  typescript: string;
  surfaceTypescript?: string;
}

function importPath(from: string, to: string): string {
  let rel = relative(dirname(from), to).replace(/\\/g, '/');
  if (!rel.startsWith('.')) rel = `./${rel}`;
  return rel.replace(/\.ts$/, '');
}

/** One shared UI bundle can render every plugin: the registry maps the live
 *  plugin id (from the bridge init) to its generated descriptors and surface. */
function emitRegistry(entries: RegistryEntry[], registryPath: string): string {
  const seen = new Set<number>();
  const lines = ['// Generated by opk-codegen. Do not edit.', ''];

  entries.forEach((entry, index) => {
    if (seen.has(entry.uniqueId)) {
      throw new Error(`duplicate plugin uniqueId ${entry.uniqueId} (${entry.id})`);
    }
    seen.add(entry.uniqueId);
    lines.push(
      `import { METERS as meters${index}, PLUGIN as meta${index}, PARAMS as params${index} } from '${importPath(registryPath, entry.typescript)}';`,
    );
    if (entry.surfaceTypescript) {
      lines.push(
        `import { SURFACE as surface${index} } from '${importPath(registryPath, entry.surfaceTypescript)}';`,
      );
    }
  });

  lines.push('', 'export const PLUGINS = {');
  entries.forEach((entry, index) => {
    lines.push(
      `  ${JSON.stringify(String(entry.uniqueId))}: { id: ${JSON.stringify(entry.id)}, meta: meta${index}, params: params${index}, meters: meters${index}${entry.surfaceTypescript ? `, surface: surface${index}` : ''} },`,
    );
  });
  lines.push(
    '} as const;',
    '',
    '// Numeric-string keys reorder in JS objects; this keeps the schema order.',
    `export const PLUGIN_IDS = [${entries.map((entry) => JSON.stringify(String(entry.uniqueId))).join(', ')}] as const;`,
    '',
    'export type PluginId = (typeof PLUGIN_IDS)[number];',
    '',
  );
  return lines.join('\n');
}

function emitManifest(schema: NormalizedSchema, surfaceHash: string | null): string {
  const parameters = schema.params.map((p) => ({
    id: p.id,
    vst3Id: p.vst3Id,
    min: p.min,
    max: p.max,
    default: p.default,
  }));
  const meters = schema.meters.map((m) => ({ id: m.id, min: m.min, max: m.max }));

  const manifest = {
    id: schema.plugin.id,
    name: schema.plugin.name,
    vendor: schema.plugin.vendor,
    version: schema.plugin.version,
    uniqueId: schema.plugin.uniqueId ?? 0,
    parameters,
    meters,
  };
  const hashes: Record<string, string> = {
    parameters: sha256(canonicalJson(parameters)),
    meters: sha256(canonicalJson(meters)),
    plugin: sha256(canonicalJson(manifest)),
  };
  if (surfaceHash) hashes.surface = surfaceHash;

  return `${JSON.stringify({ ...manifest, hashes }, null, 2)}\n`;
}

// --------------------------------------------------------------------- main --

function readJson<T>(path: string): T {
  return JSON.parse(readFileSync(path, 'utf8')) as T;
}

function main(): void {
  const args = process.argv.slice(2);
  const check = args.includes('--check');
  const configIndex = args.indexOf('--config');
  const configPath = resolve(configIndex >= 0 ? args[configIndex + 1] : 'codegen.json');

  if (!existsSync(configPath)) throw new Error(`config not found: ${configPath}`);
  const config = readJson<Config>(configPath);
  const root = dirname(configPath);

  // Serialize concurrent runs (parallel ports in a shared workspace): two
  // codegen processes writing the registry and per-plugin files interleave.
  // --check writes nothing and needs no lock. A lock older than 15 minutes is
  // treated as stale (a killed process).
  const releaseLock = check ? () => {} : acquireLock(resolve(root, '.opk-codegen.lock'));
  try {
    generate(config, root, check);
  } finally {
    releaseLock();
  }
}

function acquireLock(lockPath: string): () => void {
  const deadline = Date.now() + 10 * 60 * 1000;
  for (;;) {
    try {
      const fd = openSync(lockPath, 'wx');
      writeFileSync(fd, String(process.pid));
      closeSync(fd);
      break;
    } catch {
      try {
        if (Date.now() - statSync(lockPath).mtimeMs > 15 * 60 * 1000) {
          unlinkSync(lockPath);
          continue;
        }
      } catch {
        // Lock vanished between checks: retry immediately.
      }
      if (Date.now() > deadline) throw new Error(`timed out waiting for ${lockPath}`);
      Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, 250);
    }
  }
  const release = () => {
    try {
      unlinkSync(lockPath);
    } catch {
      // Already released.
    }
  };
  process.on('exit', release);
  return release;
}

function generate(config: Config, root: string, check: boolean): void {
  let failures = 0;
  const emit = (path: string | undefined, content: string) => {
    if (!path) return;
    const absolute = resolve(root, path);
    const current = existsSync(absolute) ? readFileSync(absolute, 'utf8') : null;
    if (current === content) return;

    if (check) {
      console.error(`STALE ${path}${current === null ? ' (missing)' : ''}`);
      failures++;
      return;
    }
    mkdirSync(dirname(absolute), { recursive: true });
    writeFileSync(absolute, content);
    console.log(`wrote ${path}`);
  };

  const registry: RegistryEntry[] = [];

  for (const target of config.targets) {
    const schemaPath = resolve(root, target.schema);
    const schema = normalise(readJson<Schema>(schemaPath));
    const source = target.schema.replace(/\\/g, '/');

    let surfaceHash: string | null = null;
    let surface: SurfaceSpec | null = null;
    if (target.surface) {
      surface = readJson<SurfaceSpec>(resolve(root, target.surface));
      const errors = validateSurface(surface, schema.params, schema.meters);
      if (errors.length) {
        throw new Error(`OPK surface errors (${target.surface}):\n  - ${errors.join('\n  - ')}`);
      }
      // Many choice parameters declare their labels only on the surface
      // widget. Fill them in when the value range maps 1:1 to the labels.
      const fromSurface = surfaceChoices(surface);
      for (const p of schema.params) {
        if (p.kind !== 'choice' || p.choices.length) continue;
        const options = fromSurface.get(p.id);
        if (!options) continue;
        if (options.length !== Math.round(p.max - p.min) + 1) continue;
        p.choices = options;
      }
      surfaceHash = sha256(canonicalJson(surface));
    }

    const outputs: [string | undefined, string][] = [
      [target.header, emitHeader(schema, source)],
      [target.typescript, emitTypescript(schema, source)],
      [target.markdown, emitMarkdown(schema, source)],
    ];

    if (surface && target.surfaceTypescript) {
      outputs.push([
        target.surfaceTypescript,
        emitSurface(surface, surfaceHash as string, target.surface.replace(/\\/g, '/')),
      ]);
    }
    if (target.manifest) {
      outputs.push([target.manifest, emitManifest(schema, surfaceHash)]);
    }

    for (const [path, content] of outputs) emit(path, content);

    if (target.typescript) {
      registry.push({
        id: schema.plugin.id,
        uniqueId: schema.plugin.uniqueId ?? 0,
        typescript: target.typescript,
        surfaceTypescript: target.surfaceTypescript,
      });
    }
  }

  if (config.registry) emit(config.registry, emitRegistry(registry, config.registry));

  if (failures) process.exit(1);
  if (check) console.log('opk-codegen: up to date');
}

if (import.meta.main) main();
