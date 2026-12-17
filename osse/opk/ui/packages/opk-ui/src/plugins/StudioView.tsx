// Studio view: the Vocal Prep editor grammar (informative chain cards, one
// large stage screen, a contextual control rail) applied to the plugins that
// still render from a declarative surface. The surface stays the source of
// truth: every widget in the selected group appears exactly once, either in
// the screen (visualizers, meters, performance pads) or in the rail (controls).

import { useMemo, useRef, useState, useSyncExternalStore, type CSSProperties } from 'react';
import {
  beginHistoryGroup,
  canRedo,
  canUndo,
  endHistoryGroup,
  historyVersion,
  redo,
  send,
  subscribeHistory,
  undo,
  type ParamInfo,
} from '../bridge';
import { AutomationPanel } from '../components/AutomationPanel';
import { ButtonAction } from '../components/ButtonAction';
import { CurveEditor } from '../components/CurveEditor';
import { Fader } from '../components/Fader';
import { FileAction } from '../components/FileAction';
import { Keys } from '../components/Keys';
import { Knob } from '../components/Knob';
import { Meter } from '../components/Meter';
import { PresetSelect } from '../components/PresetSelect';
import { Readout } from '../components/Readout';
import { Segmented } from '../components/Segmented';
import { Select } from '../components/Select';
import { Toggle } from '../components/Toggle';
import { XY } from '../components/XY';
import { EchoView } from '../components/visualizers/EchoView';
import { IrView } from '../components/visualizers/IrView';
import { Response } from '../components/visualizers/Response';
import { Scope } from '../components/visualizers/Scope';
import { Spectrum } from '../components/visualizers/Spectrum';
import { Stereo } from '../components/visualizers/Stereo';
import { magnitudeSpectrum } from '../lib/fft';
import { formatValue } from '../lib/format';
import { useMeter, useMeterInfo } from '../meters';
import { usePrograms } from '../pluginState';
import { useResponse } from '../response';
import { useScope } from '../scope';
import type { SurfaceDef, WidgetDef } from '../surface';

type Params = Record<string, ParamInfo>;

interface StudioStage {
  key: string;
  pageTitle: string;
  title: string;
  params: string[];
  widgets: WidgetDef[];
  controls: WidgetDef[];
  visuals: WidgetDef[];
  meters: WidgetDef[];
  /** First real on/off switch, promoted to the screen header. */
  enable?: string;
}

interface StudioPage {
  id: string;
  title: string;
  stages: StudioStage[];
}

const THEMES = ['rack', 'tape', 'pitch'] as const;

// Widgets that belong in the big screen rather than the knob rail. XY and Keys
// are performance surfaces: the screen gives them the room they need.
const SCREEN_KINDS = new Set([
  'scope',
  'spectrum',
  'stereo',
  'response',
  'echo',
  'ir',
  'curve',
  'xy',
  'keys',
]);

function widgetAvailable(widget: WidgetDef, params: Params): boolean {
  if (widget.param && !params[widget.param]) return false;
  if (widget.paramY && !params[widget.paramY]) return false;
  return true;
}

function uniqueIds(widgets: WidgetDef[]): string[] {
  const ids = new Set<string>();
  for (const widget of widgets) {
    if (widget.param) ids.add(widget.param);
    if (widget.paramY) ids.add(widget.paramY);
  }
  return [...ids];
}

function defaultNormalized(param: ParamInfo): number {
  const range = param.max - param.min;
  return range > 0 ? (param.default - param.min) / range : 0;
}

function resetParams(ids: readonly string[], params: Params): void {
  beginHistoryGroup();
  for (const id of ids) {
    const param = params[id];
    if (!param) continue;
    send({ type: 'param.begin', id });
    send({ type: 'param.set', id, value: defaultNormalized(param) });
    send({ type: 'param.end', id });
  }
  endHistoryGroup();
}

/** Flatten the surface into Vocal Prep pages and chain cards. */
function buildPages(surface: SurfaceDef, params: Params): StudioPage[] {
  const seen = new Set<string>();

  const pages = surface.pages
    .map((page) => {
      const stages = page.groups
        .map((group, index): StudioStage | null => {
          const widgets = group.widgets.filter((widget) => widgetAvailable(widget, params));
          if (widgets.length === 0) return null;

          const paramIds = uniqueIds(widgets);
          for (const id of paramIds) seen.add(id);

          const enable = widgets.find(
            (widget) =>
              widget.kind === 'toggle' &&
              widget.param !== undefined &&
              /(^|_)on$|enabled$/.test(widget.param) &&
              !/_dyn_on$/.test(widget.param),
          )?.param;

          return {
            key: `${page.id}:${index}`,
            pageTitle: page.title,
            title: group.title,
            params: paramIds,
            widgets,
            controls: widgets.filter(
              (widget) => widget.kind !== 'meter' && !SCREEN_KINDS.has(widget.kind),
            ),
            visuals: widgets.filter((widget) => SCREEN_KINDS.has(widget.kind)),
            meters: widgets.filter((widget) => widget.kind === 'meter'),
            enable,
          };
        })
        .filter((stage): stage is StudioStage => stage !== null);

      return { id: page.id, title: page.title, stages };
    })
    .filter((page) => page.stages.length > 0);

  // Nothing from the plugin's parameter list should become unreachable just
  // because the surface forgot to place it.
  const missing = Object.keys(params).filter((id) => !seen.has(id));
  if (missing.length > 0) {
    const widgets: WidgetDef[] = missing.map((id) => {
      const param = params[id];
      const isBool = param.min === 0 && param.max === 1;
      return { kind: isBool ? 'toggle' : 'knob', param: id };
    });
    const stage: StudioStage = {
      key: 'other:0',
      pageTitle: 'Other',
      title: 'Unmapped',
      params: missing,
      widgets,
      controls: widgets,
      visuals: [],
      meters: [],
    };
    const last = pages[pages.length - 1];
    if (last) last.stages.push(stage);
    else pages.push({ id: 'other', title: 'Other', stages: [stage] });
  }

  return pages;
}

function shortLabel(title: string): string {
  const cleaned = title.replace(/\s*\/.*$/, '').replace(/\s*&.*$/, '').trim();
  const label = cleaned || title.trim() || 'Stage';
  return label.length > 12 ? `${label.slice(0, 11)}\u2026` : label;
}

function stageLed(stage: StudioStage, params: Params): boolean {
  const switches = stage.widgets.filter((widget) => widget.kind === 'toggle');
  if (switches.length > 0) {
    return switches.some(
      (widget) => widget.param !== undefined && (params[widget.param]?.normalized ?? 0) >= 0.5,
    );
  }
  if (stage.visuals.length > 0 || stage.meters.length > 0) return true;
  return stage.params.some((id) => {
    const param = params[id];
    return param ? Math.abs(param.normalized - defaultNormalized(param)) > 0.001 : false;
  });
}

/* ------------------------------------------------------------- flavours -- */

type ConsoleFlavor =
  | 'eq'
  | 'comp'
  | 'sat'
  | 'delay'
  | 'reverb'
  | 'mod'
  | 'master'
  | 'analysis'
  | 'overview';

type OptionsMap = Map<string, string[]>;

function optionsByParam(surface: SurfaceDef): OptionsMap {
  const map = new Map<string, string[]>();
  for (const page of surface.pages) {
    for (const group of page.groups) {
      for (const widget of group.widgets) {
        if (widget.param && widget.options) map.set(widget.param, widget.options);
      }
    }
  }
  return map;
}

function findParam(
  ids: readonly string[],
  params: Params,
  pattern: RegExp,
): ParamInfo | undefined {
  for (const id of ids) {
    if (pattern.test(id) && params[id]) return params[id];
  }
  return undefined;
}

function eqPrefixFromGainId(id: string, params: Params): string | null {
  const match = id.match(/^(.+?)(?:_)?gain$/i);
  if (!match) return null;
  const prefix = match[1].replace(/[._]$/, '');
  if (/^(sc_|deq|dyn|sidechain)/i.test(prefix)) return null;
  const freq =
    params[`${prefix}_freq`] ?? params[`${prefix}freq`] ?? params[`${prefix}.freq`];
  return freq ? prefix : null;
}

function eqBandPrefixes(params: Params): string[] {
  const prefixes = new Set<string>();
  for (const id of Object.keys(params)) {
    const prefix = eqPrefixFromGainId(id, params);
    if (prefix) prefixes.add(prefix);
  }
  return [...prefixes];
}

function classifyStage(stage: StudioStage, params: Params): ConsoleFlavor {
  const ids = stage.params;
  const has = (pattern: RegExp) => ids.some((id) => pattern.test(id));
  const kinds = new Set(stage.widgets.map((widget) => widget.kind));
  const title = stage.title;
  const bandPrefixes = eqBandPrefixes(params);
  const ownsBand = bandPrefixes.some(
    (prefix) => ids.includes(`${prefix}_gain`) || ids.includes(`${prefix}gain`),
  );

  if (
    ownsBand ||
    (bandPrefixes.length > 0 &&
      (/eq|equalizer|filter/i.test(title) ||
        (has(/hpf_freq|lpf_freq/) && /pre|filter/i.test(title))))
  ) {
    return 'eq';
  }
  if ((has(/threshold/i) && has(/ratio/i)) || has(/limit_ceiling/i)) return 'comp';
  if (
    has(/time_ms|feedback|note_div|tapTempo|rhythm_|sync_(group|source|tempo)/i) ||
    kinds.has('echo')
  ) {
    return 'delay';
  }
  if (has(/ir_length|predelay|decay|damping/i) || kinds.has('ir')) return 'reverb';
  if (
    has(/mod_rate|mod_depth|chorus_|flanger_|phaser_|trem_|rotary_|lfo|ring_freq|fmod_/i)
  ) {
    return 'mod';
  }
  if (has(/distort_|sat_|saturation/i) || (has(/drive/i) && has(/mix/i))) return 'sat';
  if (
    has(/max_|output_trim|mon_|dither_|lufs|true_peak|corr|^master$|_master$|pan$|width$|output$/i) &&
    (stage.meters.length > 0 || /master|max|monitor|dither|output/i.test(title))
  ) {
    return 'master';
  }
  if (stage.visuals.length > 0 || (stage.meters.length > 0 && stage.controls.length === 0)) {
    return 'analysis';
  }
  if (stage.meters.length > 0) return 'master';
  return 'overview';
}

const STAGE_HINT: Record<ConsoleFlavor, string> = {
  eq: 'Drag a node · wheel for Q · double-click a band to bypass.',
  comp: 'Transfer curve · threshold, ratio, knee and makeup.',
  sat: 'Drive into the curve · harmonics grow with level.',
  delay: 'Tap ladder · time, feedback and tone shape the repeats.',
  reverb: 'Impulse envelope · predelay, decay, damping and width.',
  mod: 'LFO shape · rate and depth move the effect.',
  master: 'Output, loudness, correlation and gain reduction.',
  analysis: 'Live scope, spectrum and stereo field.',
  overview: 'Every control for this module lives in the rail.',
};

function clamp01(value: number): number {
  return Math.max(0, Math.min(1, value));
}

function clamp(value: number, lo: number, hi: number): number {
  return Math.max(lo, Math.min(hi, value));
}

/** Write a real value through a host automation gesture. */
function setParamValue(param: ParamInfo | undefined, value: number): void {
  if (!param) return;
  const span = param.max - param.min;
  send({
    type: 'param.set',
    id: param.id,
    value: span > 0 ? clamp01((value - param.min) / span) : 0,
  });
}

function ParamChip({ param, label }: { param: ParamInfo; label?: string }) {
  return (
    <span className="studio-param-chip">
      <span>{label ?? param.name}</span>
      <strong>{readoutValue(param)}</strong>
    </span>
  );
}

function ParamChips({ params, limit = 6 }: { params: Array<ParamInfo | undefined>; limit?: number }) {
  const items = params.filter((param): param is ParamInfo => param !== undefined).slice(0, limit);
  if (items.length === 0) return null;
  return (
    <div className="studio-param-chips">
      {items.map((param) => (
        <ParamChip key={param.id} param={param} />
      ))}
    </div>
  );
}

/** A control inferred from the parameter itself when no surface widget is at hand. */
function ControlForParam({
  param,
  options,
}: {
  param: ParamInfo | undefined;
  options: OptionsMap;
}) {
  if (!param) return null;
  const list = options.get(param.id);
  if (list && list.length > 0) return <Select param={param} options={list} />;
  if (param.min === 0 && param.max === 1) return <Toggle param={param} />;
  return <Knob param={param} size="sm" />;
}

/* ------------------------------------------------------------- eq console -- */

const EQ_F_MIN = 20;
const EQ_F_MAX = 20000;
const EQ_DB_MIN = -60;
const EQ_DB_MAX = 24;
const EQ_SR = 48000;
const EQ_COLORS = [
  '#f2a65a',
  '#5bc8d8',
  '#e8805f',
  '#8fd06a',
  '#9b8cf0',
  '#e8c24a',
  '#d97fb8',
  '#5f9fe8',
];

interface EqBand {
  prefix: string;
  label: string;
  freq: ParamInfo;
  gain: ParamInfo;
  q?: ParamInfo;
  on?: ParamInfo;
  type?: ParamInfo;
  dynOn?: ParamInfo;
  color: string;
  index: number;
}

interface EqDrag {
  prefix: string;
  x: number;
  y: number;
  freq: number;
  gain: number;
  width: number;
  height: number;
}

const eqFreqPct = (hz: number) =>
  (Math.log(Math.max(EQ_F_MIN, Math.min(EQ_F_MAX, hz)) / EQ_F_MIN) /
    Math.log(EQ_F_MAX / EQ_F_MIN)) *
  100;
const eqPctFreq = (pct: number) =>
  EQ_F_MIN * Math.pow(EQ_F_MAX / EQ_F_MIN, clamp01(pct / 100));
const eqGainPct = (db: number) =>
  ((EQ_DB_MAX - clamp(db, EQ_DB_MIN, EQ_DB_MAX)) / (EQ_DB_MAX - EQ_DB_MIN)) * 100;
const eqPctGain = (pct: number) => EQ_DB_MAX - clamp01(pct / 100) * (EQ_DB_MAX - EQ_DB_MIN);

function freqText(hz: number): string {
  return hz >= 1000 ? `${(hz / 1000).toFixed(hz >= 10000 ? 0 : 1)}k` : `${Math.round(hz)}`;
}

function belongsToPrefix(id: string, prefix: string): boolean {
  if (!id.startsWith(prefix)) return false;
  const rest = id.slice(prefix.length);
  if (rest === '') return true;
  if (rest.startsWith('_') || rest.startsWith('.')) return true;
  return /^(gain|freq|q|on|type|shape|dyn|slope|ch|enabled)/.test(rest);
}

function bandLabel(prefix: string): string {
  const last = prefix.split(/[._]/).filter(Boolean).pop() ?? prefix;
  if (/^eq\d+$/i.test(prefix)) return prefix.toUpperCase().replace(/^EQ/, 'EQ ');
  if (/^b\d+$/i.test(last)) return last.toUpperCase();
  return last.replace(/[_-]/g, ' ').toUpperCase();
}

function detectEqBands(params: Params): EqBand[] {
  const byPrefix = new Map<string, EqBand>();
  for (const id of Object.keys(params)) {
    const prefix = eqPrefixFromGainId(id, params);
    if (!prefix || byPrefix.has(prefix)) continue;
    const gain = params[id];
    const freq =
      params[`${prefix}_freq`] ?? params[`${prefix}freq`] ?? params[`${prefix}.freq`];
    if (!gain || !freq) continue;
    byPrefix.set(prefix, {
      prefix,
      label: bandLabel(prefix),
      freq,
      gain,
      q: params[`${prefix}_q`] ?? params[`${prefix}q`],
      on: params[`${prefix}_on`] ?? params[`${prefix}on`],
      type:
        params[`${prefix}_type`] ??
        params[`${prefix}type`] ??
        params[`${prefix}_shape`] ??
        params[`${prefix}shape`],
      dynOn: params[`${prefix}_dyn_on`] ?? params[`${prefix}dyn_on`],
      color: EQ_COLORS[0],
      index: 0,
    });
  }
  return [...byPrefix.values()]
    .sort((a, b) => a.freq.value - b.freq.value)
    .map((band, index) => ({
      ...band,
      index,
      color: EQ_COLORS[index % EQ_COLORS.length],
    }));
}

function bandTypeName(band: EqBand, options: OptionsMap): string {
  if (!band.type) return 'Band';
  const list = options.get(band.type.id);
  if (list && list.length > 0) {
    const index = Math.round(band.type.normalized * (list.length - 1));
    return list[Math.max(0, Math.min(list.length - 1, index))] ?? list[0];
  }
  return `Type ${Math.round(band.type.value)}`;
}

function peakingDb(freq: number, f0: number, q: number, gainDb: number): number {
  const a = Math.pow(10, gainDb / 40);
  const w0 = (2 * Math.PI * f0) / EQ_SR;
  const alpha = Math.sin(w0) / (2 * Math.max(0.05, q));
  const c = Math.cos(w0);
  const b0 = 1 + alpha * a;
  const b1 = -2 * c;
  const b2 = 1 - alpha * a;
  const a0 = 1 + alpha / a;
  const a1 = -2 * c;
  const a2 = 1 - alpha / a;

  const w = (2 * Math.PI * freq) / EQ_SR;
  const zr = Math.cos(w);
  const zi = -Math.sin(w);
  const z2r = Math.cos(2 * w);
  const z2i = -Math.sin(2 * w);
  const nr = b0 + b1 * zr + b2 * z2r;
  const ni = b1 * zi + b2 * z2i;
  const dr = a0 + a1 * zr + a2 * z2r;
  const di = a1 * zi + a2 * z2i;
  return 20 * Math.log10(Math.hypot(nr, ni) / Math.hypot(dr, di));
}

function butterDb(freq: number, f0: number, slopeIndex: number, highPass: boolean): number {
  const order = (clamp(Math.round(slopeIndex), 0, 3) + 1) * 2;
  const ratio = highPass ? f0 / Math.max(1e-6, freq) : Math.max(1e-6, freq) / f0;
  return -10 * Math.log10(1 + Math.pow(ratio, 2 * order));
}

function EqConsole({
  stage,
  params,
  options,
}: {
  stage: StudioStage;
  params: Params;
  options: OptionsMap;
}) {
  const allBands = detectEqBands(params);
  const ownBand = allBands.find(
    (band) =>
      stage.params.includes(band.gain.id) || stage.params.includes(band.freq.id),
  );
  const consoleBands = ownBand || /eq|equalizer/i.test(stage.title) ? allBands : [];
  const hpf = findParam(stage.params, params, /hpf_freq/i);
  const hpfOn = findParam(stage.params, params, /hpf_on/i);
  const hpfSlope = findParam(stage.params, params, /hpf_slope/i);
  const lpf = findParam(stage.params, params, /lpf_freq/i);
  const lpfOn = findParam(stage.params, params, /lpf_on/i);
  const lpfSlope = findParam(stage.params, params, /lpf_slope/i);

  const [selected, setSelected] = useState<string | null>(ownBand?.prefix ?? null);
  const drag = useRef<EqDrag | null>(null);
  const { frames, data } = useScope();
  const nativeResponse = useResponse();
  const width = 240;
  const height = 96;

  const selectedBand =
    consoleBands.find((band) => band.prefix === selected) ?? consoleBands[0];
  const xFor = (hz: number) => (eqFreqPct(hz) / 100) * width;
  const yFor = (db: number) => (eqGainPct(db) / 100) * height;

  const curveDb = (hz: number): number => {
    let db = 0;
    for (const band of consoleBands) {
      if (band.on && band.on.normalized < 0.5) continue;
      db += peakingDb(hz, band.freq.value, band.q?.value ?? 1, band.gain.value);
    }
    if (hpf && hpfOn && hpfOn.normalized >= 0.5) {
      db += butterDb(hz, hpf.value, hpfSlope?.value ?? 0, true);
    }
    if (lpf && lpfOn && lpfOn.normalized >= 0.5) {
      db += butterDb(hz, lpf.value, lpfSlope?.value ?? 0, false);
    }
    return db;
  };

  const curve = Array.from({ length: 180 }, (_, index) => {
    const t = index / 179;
    return `${index === 0 ? 'M' : 'L'}${(t * width).toFixed(1)},${yFor(curveDb(eqPctFreq(t * 100))).toFixed(1)}`;
  }).join(' ');
  const zeroY = yFor(0);
  const curveArea = curve ? `${curve}L${width},${zeroY}L0,${zeroY}Z` : '';
  const nativePath = nativeResponse
    .map(
      ([hz, db], index) =>
        `${index === 0 ? 'M' : 'L'}${xFor(hz).toFixed(1)},${yFor(db).toFixed(1)}`,
    )
    .join(' ');

  const left = new Float32Array(frames);
  for (let i = 0; i < frames; i++) left[i] = data[i * 2] ?? 0;
  const bins = magnitudeSpectrum(left, 256);
  const spectrumBars = 48;
  const spectrumPoints: Array<[number, number]> = [];
  for (let bar = 0; bar < spectrumBars; bar++) {
    const from = Math.floor(Math.pow(bins.length, bar / spectrumBars));
    const to = Math.max(from + 1, Math.floor(Math.pow(bins.length, (bar + 1) / spectrumBars)));
    let magnitude = 0;
    for (let i = from; i < to && i < bins.length; i++) magnitude = Math.max(magnitude, bins[i]);
    const db = 20 * Math.log10(Math.max(magnitude, 1e-6));
    const norm = clamp01((db + 80) / 80);
    spectrumPoints.push([((bar + 0.5) / spectrumBars) * width, height - norm * height]);
  }
  const spectrumLine = spectrumPoints
    .map(([x, y], index) => `${index === 0 ? 'M' : 'L'}${x.toFixed(1)},${y.toFixed(1)}`)
    .join(' ');
  const spectrumArea = spectrumLine
    ? `${spectrumLine}L${width},${height}L0,${height}Z`
    : '';

  const activeBands = consoleBands.filter(
    (band) => !band.on || band.on.normalized >= 0.5,
  );
  const maxBoost = Math.max(0, ...activeBands.map((band) => band.gain.value));
  const maxCut = Math.min(0, ...activeBands.map((band) => band.gain.value));
  const selType = selectedBand ? bandTypeName(selectedBand, options) : '';
  const allBandPrefixes = allBands.map((band) => band.prefix);
  const selectedBandIds = selectedBand
    ? Object.keys(params).filter((id) => belongsToPrefix(id, selectedBand.prefix))
    : [];
  const stageSpecific = stage.params.filter(
    (id) => !allBandPrefixes.some((prefix) => belongsToPrefix(id, prefix)),
  );

  const startDrag = (event: React.PointerEvent<HTMLButtonElement>, band: EqBand) => {
    event.preventDefault();
    setSelected(band.prefix);
    try {
      event.currentTarget.setPointerCapture(event.pointerId);
    } catch {
      /* synthetic pointers have no capture */
    }
    const rect = event.currentTarget.parentElement?.getBoundingClientRect();
    if (!rect || rect.width <= 0 || rect.height <= 0) return;
    drag.current = {
      prefix: band.prefix,
      x: event.clientX,
      y: event.clientY,
      freq: band.freq.value,
      gain: band.gain.value,
      width: rect.width,
      height: rect.height,
    };
    send({ type: 'param.begin', id: band.freq.id });
    send({ type: 'param.begin', id: band.gain.id });
  };

  const moveDrag = (event: React.PointerEvent<HTMLButtonElement>, band: EqBand) => {
    const current = drag.current;
    if (!current || current.prefix !== band.prefix) return;
    const freq = eqPctFreq(
      clamp(eqFreqPct(current.freq) + ((event.clientX - current.x) / current.width) * 100, 0, 100),
    );
    const gain = eqPctGain(
      clamp(eqGainPct(current.gain) + ((event.clientY - current.y) / current.height) * 100, 0, 100),
    );
    setParamValue(band.freq, freq);
    setParamValue(band.gain, gain);
  };

  const endDrag = (band: EqBand) => {
    if (!drag.current || drag.current.prefix !== band.prefix) return;
    drag.current = null;
    send({ type: 'param.end', id: band.freq.id });
    send({ type: 'param.end', id: band.gain.id });
  };

  const wheelQ = (event: React.WheelEvent<HTMLButtonElement>, band: EqBand) => {
    const q = band.q;
    if (!q) return;
    event.preventDefault();
    const next = clamp(q.value * (event.deltaY < 0 ? 1.12 : 0.89), q.min, q.max);
    send({ type: 'param.begin', id: q.id });
    setParamValue(q, next);
    send({ type: 'param.end', id: q.id });
  };

  const flip = (param: ParamInfo | undefined) => {
    if (!param) return;
    send({ type: 'param.begin', id: param.id });
    setParamValue(param, param.normalized >= 0.5 ? 0 : 1);
    send({ type: 'param.end', id: param.id });
  };

  return (
    <div className="studio-console studio-eq-console">
      <div className="vp-eq-graph studio-eq-graph">
        <svg
          className="vp-eq-visual"
          viewBox={`0 0 ${width} ${height}`}
          preserveAspectRatio="none"
          aria-hidden="true"
        >
          <defs>
            <linearGradient id="studioEqSpecFill" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0" stopColor="var(--opk-text-low)" stopOpacity="0.22" />
              <stop offset="1" stopColor="var(--opk-text-low)" stopOpacity="0.02" />
            </linearGradient>
            <linearGradient id="studioEqRespFill" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0" stopColor="var(--opk-accent)" stopOpacity="0.3" />
              <stop offset="1" stopColor="var(--opk-accent)" stopOpacity="0.02" />
            </linearGradient>
          </defs>

          {[-48, -36, -24, -12, 0, 12].map((db) => (
            <line
              key={db}
              className={`vp-eq-grid${db === 0 ? ' is-zero' : ''}`}
              x1="0"
              y1={yFor(db)}
              x2={width}
              y2={yFor(db)}
            />
          ))}
          {[50, 100, 200, 500, 1000, 2000, 5000, 10000].map((hz) => (
            <line key={hz} className="vp-eq-grid" x1={xFor(hz)} y1="0" x2={xFor(hz)} y2={height} />
          ))}

          {spectrumArea && (
            <>
              <path
                className="vp-eq-spec-area"
                d={spectrumArea}
                fill="url(#studioEqSpecFill)"
              />
              <path className="vp-eq-spec-line" d={spectrumLine} />
            </>
          )}

          {nativePath && <path className="studio-native-response" d={nativePath} />}

          {consoleBands.map((band) => {
            if (band.on && band.on.normalized < 0.5) return null;
            return (
              <line
                key={band.prefix}
                className={`vp-eq-guide${selectedBand?.prefix === band.prefix ? ' is-selected' : ''}`}
                style={{ stroke: band.color }}
                x1={xFor(band.freq.value)}
                y1={height}
                x2={xFor(band.freq.value)}
                y2={yFor(band.gain.value)}
              />
            );
          })}

          {curveArea && (
            <path className="vp-eq-resp-area" d={curveArea} fill="url(#studioEqRespFill)" />
          )}
          <path
            className="vp-eq-resp-line"
            d={curve || `M0,${zeroY}L${width},${zeroY}`}
          />
        </svg>

        <div className="vp-eq-readout" aria-hidden="true">
          <span>{consoleBands.length || 'Filter'} bands</span>
          <span>{activeBands.length} active</span>
          <span>
            max +{maxBoost.toFixed(1)} / {maxCut.toFixed(1)} dB
          </span>
        </div>

        <div className="vp-eq-db" aria-hidden="true">
          {[24, 12, 0, -12, -24, -36, -48, -60].map((db) => (
            <span key={db} style={{ top: `${eqGainPct(db)}%` }}>
              {db > 0 ? `+${db}` : db}
            </span>
          ))}
        </div>

        {consoleBands.map((band) => (
          <button
            key={band.prefix}
            type="button"
            className={`vp-eq-node${
              selectedBand?.prefix === band.prefix ? ' is-selected' : ''
            }${band.on && band.on.normalized < 0.5 ? ' is-off' : ''}${
              band.dynOn && band.dynOn.normalized >= 0.5 ? ' is-dyn' : ''
            }`}
            style={
              {
                left: `${clamp(eqFreqPct(band.freq.value), 2, 98)}%`,
                top: `${clamp(eqGainPct(band.gain.value), 3, 97)}%`,
                '--band-color': band.color,
              } as CSSProperties
            }
            aria-label={`${band.label}: ${bandTypeName(band, options)} at ${Math.round(band.freq.value)} Hz`}
            title={`${band.label} · ${bandTypeName(band, options)} · ${Math.round(band.freq.value)} Hz · ${band.gain.value.toFixed(1)} dB`}
            onPointerDown={(event) => startDrag(event, band)}
            onPointerMove={(event) => moveDrag(event, band)}
            onPointerUp={() => endDrag(band)}
            onPointerCancel={() => endDrag(band)}
            onWheel={(event) => wheelQ(event, band)}
            onDoubleClick={() => flip(band.on)}
          >
            {band.index + 1}
          </button>
        ))}

        {selectedBand && (
          <span
            className="vp-eq-tag"
            aria-hidden="true"
            style={
              {
                left: `${clamp(eqFreqPct(selectedBand.freq.value), 8, 92)}%`,
                top: `${clamp(eqGainPct(selectedBand.gain.value), 6, 94)}%`,
                '--band-color': selectedBand.color,
              } as CSSProperties
            }
          >
            {selectedBand.index + 1} · {selType} · {freqText(selectedBand.freq.value)} Hz ·{' '}
            {selectedBand.gain.value >= 0 ? '+' : ''}
            {selectedBand.gain.value.toFixed(1)} dB · Q{' '}
            {(selectedBand.q?.value ?? 1).toFixed(1)}
          </span>
        )}

        <div className="vp-eq-axis" aria-hidden="true">
          {[20, 100, 1000, 10000, 20000].map((hz, index) => (
            <span
              key={hz}
              className={index === 0 ? 'is-first' : index === 4 ? 'is-last' : ''}
              style={{ left: `${eqFreqPct(hz)}%` }}
            >
              {hz >= 1000 ? `${hz / 1000}k` : hz}
            </span>
          ))}
        </div>
      </div>

      {consoleBands.length > 0 && (
        <div
          className="vp-eq-bands studio-eq-bands"
          style={{ gridTemplateColumns: `repeat(${consoleBands.length}, minmax(0, 1fr))` }}
        >
          {consoleBands.map((band) => (
            <button
              key={band.prefix}
              type="button"
              aria-pressed={selectedBand?.prefix === band.prefix}
              className={`vp-eq-chip${
                selectedBand?.prefix === band.prefix ? ' is-selected' : ''
              }${!band.on || band.on.normalized >= 0.5 ? ' is-on' : ''}`}
              style={{ '--band-color': band.color } as CSSProperties}
              onClick={() => setSelected(band.prefix)}
              onDoubleClick={() => flip(band.on)}
            >
              <b>{band.index + 1}</b>
              <span>{bandTypeName(band, options)}</span>
              <i>{freqText(band.freq.value)}</i>
            </button>
          ))}
        </div>
      )}

      <div className="vp-eq-panel studio-eq-panel">
        {selectedBand && (
          <div className="vp-eq-group studio-eq-band-panel">
            <div className="studio-eq-group-head">
              <span className="vp-eq-group-title">
                Band {selectedBand.index + 1} {'\u00b7'} {selType}
              </span>
              <button
                type="button"
                className="studio-reset"
                onClick={() => resetParams(selectedBandIds, params)}
                disabled={selectedBandIds.length === 0}
              >
                Reset band
              </button>
            </div>
            <div className="studio-eq-band-controls">
              {selectedBandIds.map((id) => (
                <ControlForParam key={id} param={params[id]} options={options} />
              ))}
            </div>
          </div>
        )}

        {stageSpecific.length > 0 && (
          <div className="vp-eq-group">
            <span className="vp-eq-group-title">Stage</span>
            <div className="studio-eq-band-controls">
              {stageSpecific.map((id) => (
                <ControlForParam key={id} param={params[id]} options={options} />
              ))}
            </div>
          </div>
        )}
      </div>

      {stage.meters.length > 0 && (
        <MasterMeters ids={stage.meters.map((widget) => widget.meter ?? '')} />
      )}
    </div>
  );
}

/* ---------------------------------------------------------- meter console -- */

function MasterMeter({ id }: { id: string }) {
  const value = useMeter(id);
  const info = useMeterInfo(id);
  const label = info?.name ?? id;
  const finite = Number.isFinite(value);

  if (/corr/i.test(id)) {
    const min = info?.min ?? -1;
    const max = info?.max ?? 1;
    const norm = finite ? clamp01((value - min) / (max - min || 1)) : 0.5;
    return (
      <div className="studio-corr">
        <span>{label}</span>
        <span className="studio-corr-track">
          <i style={{ left: `${norm * 100}%` }} />
        </span>
        <strong>{finite ? value.toFixed(2) : '--'}</strong>
      </div>
    );
  }

  if (/(^|[._])gr$|gain_reduction|reduction/i.test(id)) {
    const range = Math.max(1, Math.abs((info?.max ?? 24) - (info?.min ?? 0)));
    const norm = finite ? clamp01(Math.abs(value) / range) : 0;
    return (
      <div className="studio-gr">
        <span>{label}</span>
        <span className="studio-gr-track">
          <i style={{ width: `${norm * 100}%` }} />
        </span>
        <strong>{finite ? `${Math.abs(value).toFixed(1)} dB` : '--'}</strong>
      </div>
    );
  }

  if (/lufs|true_peak|centroid|bpm/i.test(id)) {
    return (
      <div className="studio-metric">
        <span>{label}</span>
        <strong>{finite ? value.toFixed(1) : '--'}</strong>
        <em>{info?.unit ?? ''}</em>
      </div>
    );
  }

  return <Meter id={id} />;
}

function MasterMeters({ ids }: { ids: string[] }) {
  const meters = ids.filter(Boolean);
  if (meters.length === 0) return null;
  return (
    <div className="studio-meter-grid">
      {meters.map((id, index) => (
        <MasterMeter key={`${id}-${index}`} id={id} />
      ))}
    </div>
  );
}

/* --------------------------------------------------------- comp console -- */

function CompConsole({ stage, params }: { stage: StudioStage; params: Params }) {
  const ids = stage.params;
  const threshold = findParam(ids, params, /threshold|ceiling/i);
  const ratio = findParam(ids, params, /ratio/i);
  const knee = findParam(ids, params, /knee/i);
  const makeup = findParam(ids, params, /makeup/i);
  const attack = findParam(ids, params, /attack/i);
  const release = findParam(ids, params, /release/i);
  const mix = findParam(ids, params, /mix/i);

  const thresh = threshold?.value ?? -18;
  const ratioValue = ratio?.value ?? (threshold?.id.includes('ceiling') ? 20 : 4);
  const kneeValue = knee?.value ?? 0;
  const makeupValue = makeup?.value ?? 0;
  const width = 240;
  const height = 96;
  const xFor = (db: number) => ((clamp(db, -60, 0) + 60) / 60) * width;
  const yFor = (db: number) => height - ((clamp(db, -60, 0) + 60) / 60) * height;

  const curve = Array.from({ length: 121 }, (_, index) => {
    const input = -60 + index * 0.5;
    let output = input;
    if (input > thresh) output = thresh + (input - thresh) / Math.max(1, ratioValue);
    output = clamp(output + makeupValue, -60, 0);
    return `${index === 0 ? 'M' : 'L'}${xFor(input).toFixed(1)},${yFor(output).toFixed(1)}`;
  }).join(' ');
  const area = `${curve}L${width},${height}L0,${height}Z`;

  return (
    <div className="studio-console studio-comp-console">
      <div className="studio-transfer">
        <svg
          className="viz studio-transfer-svg"
          viewBox={`0 0 ${width} ${height}`}
          preserveAspectRatio="none"
          role="img"
          aria-label="Compressor transfer curve"
        >
          {[0.25, 0.5, 0.75].map((fraction) => (
            <line
              key={fraction}
              className="viz-axis"
              x1="0"
              y1={height * fraction}
              x2={width}
              y2={height * fraction}
            />
          ))}
          {[0.25, 0.5, 0.75].map((fraction) => (
            <line
              key={`v${fraction}`}
              className="viz-axis"
              x1={width * fraction}
              y1="0"
              x2={width * fraction}
              y2={height}
            />
          ))}
          <line className="viz-axis" x1="0" y1={height} x2={width} y2="0" />
          <line
            className="studio-threshold"
            x1={xFor(thresh)}
            y1="0"
            x2={xFor(thresh)}
            y2={height}
          />
          <path className="studio-transfer-area" d={area} />
          <path className="viz-line" d={curve} />
        </svg>
        <div className="studio-transfer-readout">
          <span>IN -60…0 dB</span>
          <span>KNEE {kneeValue.toFixed(1)}</span>
          <span>MAKEUP {makeupValue >= 0 ? '+' : ''}{makeupValue.toFixed(1)} dB</span>
        </div>
      </div>

      <ParamChips
        params={[threshold, ratio, attack, release, knee, makeup, mix]}
        limit={7}
      />
      <MasterMeters ids={stage.meters.map((widget) => widget.meter ?? '')} />
    </div>
  );
}

/* ---------------------------------------------------------- sat console -- */

function SatConsole({ stage, params }: { stage: StudioStage; params: Params }) {
  const drive = findParam(stage.params, params, /drive/i);
  const mix = findParam(stage.params, params, /mix/i);
  const type = findParam(stage.params, params, /sat_(mode|type)|distort_mode|mode/i);
  const h2 = findParam(stage.params, params, /h2|second/i);
  const h3 = findParam(stage.params, params, /h3|third/i);

  const amount = 1 + (drive?.normalized ?? 0) * 7;
  const width = 240;
  const height = 96;
  const shape = (x: number) => {
    const base = Math.tanh(x * amount) / Math.tanh(amount);
    return base + (h2?.normalized ?? 0) * 0.25 * base * base + (h3?.normalized ?? 0) * 0.2 * base ** 3;
  };
  const points = Array.from({ length: 97 }, (_, index) => {
    const x = -1 + (index / 96) * 2;
    return `${index === 0 ? 'M' : 'L'}${((x + 1) / 2) * width},${height / 2 - shape(x) * (height / 2 - 5)}`;
  }).join(' ');

  return (
    <div className="studio-console studio-sat-console">
      <div className="studio-transfer">
        <svg
          className="viz studio-transfer-svg"
          viewBox={`0 0 ${width} ${height}`}
          preserveAspectRatio="none"
          role="img"
          aria-label="Saturation transfer curve"
        >
          {[0.25, 0.5, 0.75].map((fraction) => (
            <line
              key={fraction}
              className="viz-axis"
              x1={width * fraction}
              y1="0"
              x2={width * fraction}
              y2={height}
            />
          ))}
          <line className="viz-axis" x1="0" y1={height / 2} x2={width} y2={height / 2} />
          <line className="viz-axis" x1={width / 2} y1="0" x2={width / 2} y2={height} />
          <line className="viz-axis viz-axis-faint" x1="0" y1="0" x2={width} y2={height} />
          <path className="viz-line" d={points} />
        </svg>
        <div className="studio-transfer-readout">
          <span>DRIVE {(drive?.value ?? 0).toFixed(1)}</span>
          <span>MIX {((mix?.value ?? 0) * 100).toFixed(0)}%</span>
          <span>{type ? readoutValue(type) : 'SHAPE'}</span>
        </div>
      </div>
      <ParamChips params={[drive, mix, type, h2, h3]} />
      <MasterMeters ids={stage.meters.map((widget) => widget.meter ?? '')} />
    </div>
  );
}

/* -------------------------------------------------------- delay console -- */

function DelayTaps({ feedback, time }: { feedback: ParamInfo | undefined; time: ParamInfo | undefined }) {
  const width = 240;
  const height = 96;
  const base = height - 12;
  const fb = clamp(feedback?.normalized ?? 0.35, 0.03, 0.95);
  return (
    <svg
      className="viz studio-delay-taps"
      viewBox={`0 0 ${width} ${height}`}
      preserveAspectRatio="none"
      role="img"
      aria-label="Delay tap ladder"
    >
      <line className="viz-axis" x1="0" y1={base} x2={width} y2={base} />
      {Array.from({ length: 10 }, (_, index) => {
        const level = Math.pow(fb, index);
        const x = 10 + (index / 9) * (width - 20);
        const top = base - level * (height - 24);
        return (
          <g key={index} className={index % 2 === 0 ? 'is-left' : 'is-right'}>
            <line className="viz-axis" x1={x} y1={base} x2={x} y2={top} />
            <circle cx={x} cy={top} r={2.2} />
            <text x={x} y={height - 2} textAnchor="middle">
              {index + 1}
            </text>
          </g>
        );
      })}
      <text className="echo-label" x="4" y="10" fill="currentColor">
        {time ? readoutValue(time) : 'TIME'} · FB {(fb * 100).toFixed(0)}%
      </text>
    </svg>
  );
}

function RhythmPattern({ params }: { params: Params }) {
  const width = 240;
  const height = 96;
  const base = height - 12;
  const taps = Array.from({ length: 8 }, (_, index) => {
    const n = index + 1;
    return {
      n,
      pos: params[`rhythm_pos${n}`],
      level: params[`rhythm_lvl${n}`],
    };
  }).filter((tap) => tap.level);
  const grid = params['rhythm_grid'];
  const length = params['rhythm_length'];
  const shape = params['rhythm_shape'];

  return (
    <svg
      className="viz studio-rhythm"
      viewBox={`0 0 ${width} ${height}`}
      preserveAspectRatio="none"
      role="img"
      aria-label="Rhythm tap pattern"
    >
      {Array.from({ length: 17 }, (_, index) => (
        <line
          key={index}
          className={`viz-axis${index % 4 === 0 ? '' : ' viz-axis-faint'}`}
          x1={(index / 16) * width}
          y1="0"
          x2={(index / 16) * width}
          y2={base}
        />
      ))}
      <line className="viz-axis" x1="0" y1={base} x2={width} y2={base} />
      {taps.map((tap) => {
        const x = (tap.pos?.normalized ?? tap.n / 8) * width;
        const level = tap.level?.normalized ?? 0.5;
        const top = base - Math.max(4, level * (base - 14));
        return (
          <g key={tap.n} className={tap.n % 2 === 0 ? 'is-right' : 'is-left'}>
            <line className="viz-axis" x1={x} y1={base} x2={x} y2={top} />
            <rect x={x - 2.5} y={top - 4} width="5" height="5" rx="1" />
            <text x={x} y={top - 7} textAnchor="middle">
              {tap.n}
            </text>
          </g>
        );
      })}
      <text className="echo-label" x="4" y="10" fill="currentColor">
        {length ? readoutValue(length) : 'LEN'} · {grid ? readoutValue(grid) : 'GRID'} ·{' '}
        {shape ? readoutValue(shape) : 'SHAPE'}
      </text>
    </svg>
  );
}

function DelayConsole({ stage, params }: { stage: StudioStage; params: Params }) {
  const echo = stage.visuals.find((widget) => widget.kind === 'echo');
  const time = findParam(stage.params, params, /time|note_div/i);
  const feedback = findParam(stage.params, params, /feedback/i);
  const mix = findParam(stage.params, params, /mix/i);
  const width = findParam(stage.params, params, /width/i);
  const division = findParam(stage.params, params, /division|sync/i);
  const rhythm = stage.params.some((id) => /rhythm_lvl/i.test(id));

  return (
    <div className="studio-console studio-delay-console">
      <div className="studio-delay-view">
        {echo ? (
          <EchoView />
        ) : rhythm ? (
          <RhythmPattern params={params} />
        ) : (
          <DelayTaps feedback={feedback} time={time} />
        )}
      </div>
      <ParamChips
        params={
          rhythm
            ? [
                params['rhythm_length'],
                params['rhythm_grid'],
                params['rhythm_taps'],
                params['rhythm_shape'],
                params['rhythm_pan'],
              ]
            : [time, feedback, mix, width, division]
        }
      />
      <MasterMeters ids={stage.meters.map((widget) => widget.meter ?? '')} />
    </div>
  );
}

/* ------------------------------------------------------- reverb console -- */

function DecayCurve({ decay, predelay }: { decay: number; predelay: number }) {
  const width = 240;
  const height = 96;
  const start = 8 + predelay * 34;
  const tail = (offset: number) => {
    const points: string[] = [];
    for (let i = 0; i < 120; i++) {
      const t = i / 119;
      const x = start + t * (width - start - 4);
      const y = height / 2 - Math.exp(-t * (2 + decay * 8)) * (height / 2 - 8) * (0.72 + offset);
      points.push(`${i === 0 ? 'M' : 'L'}${x.toFixed(1)},${y.toFixed(1)}`);
    }
    return points.join(' ');
  };
  return (
    <svg
      className="viz studio-decay"
      viewBox={`0 0 ${width} ${height}`}
      preserveAspectRatio="none"
      role="img"
      aria-label="Reverb decay envelope"
    >
      <line className="viz-axis" x1="0" y1={height / 2} x2={width} y2={height / 2} />
      <line className="studio-predelay" x1={start} y1="0" x2={start} y2={height} />
      <path className="viz-line viz-line-ghost" d={tail(0.16)} />
      <path className="viz-line" d={tail(-0.16)} />
      {Array.from({ length: 7 }, (_, index) => {
        const x = start + 5 + index * 5;
        const h = (1 - index / 8) * 18;
        return <line key={index} className="viz-axis" x1={x} y1={height / 2 - h} x2={x} y2={height / 2 + h} />;
      })}
    </svg>
  );
}

function ReverbConsole({ stage, params }: { stage: StudioStage; params: Params }) {
  const ir = stage.visuals.find((widget) => widget.kind === 'ir');
  const decay =
    findParam(stage.params, params, /decay|ir_length/i) ??
    findParam(Object.keys(params), params, /decay|ir_length/i);
  const predelay = findParam(stage.params, params, /predelay/i);
  const damping = findParam(stage.params, params, /damping|high_cut/i);
  const width = findParam(stage.params, params, /width/i);
  const mix = findParam(stage.params, params, /mix/i);

  return (
    <div className="studio-console studio-reverb-console">
      <div className="studio-reverb-view">
        {ir ? (
          <IrView />
        ) : (
          <DecayCurve decay={decay?.normalized ?? 0.5} predelay={predelay?.normalized ?? 0} />
        )}
      </div>
      <ParamChips params={[decay, predelay, damping, width, mix]} />
      <MasterMeters ids={stage.meters.map((widget) => widget.meter ?? '')} />
    </div>
  );
}

/* ---------------------------------------------------------- mod console -- */

function lfoY(phase: number, shape: number): number {
  const p = phase % 1;
  switch (shape) {
    case 1:
      return p < 0.5 ? -1 + p * 4 : 3 - p * 4;
    case 2:
      return p < 0.5 ? 1 : -1;
    case 3:
      return -1 + p * 2;
    default:
      return Math.sin(p * Math.PI * 2);
  }
}

function LfoCurve({ shape, depth }: { shape: number; depth: number }) {
  const width = 240;
  const height = 96;
  const points = Array.from({ length: 160 }, (_, index) => {
    const t = index / 159;
    const x = t * width;
    const y = height / 2 - lfoY(t * 2, shape) * (height / 2 - 10) * (0.3 + depth * 0.7);
    return `${index === 0 ? 'M' : 'L'}${x.toFixed(1)},${y.toFixed(1)}`;
  }).join(' ');
  return (
    <svg
      className="viz studio-lfo"
      viewBox={`0 0 ${width} ${height}`}
      preserveAspectRatio="none"
      role="img"
      aria-label="LFO waveform"
    >
      <line className="viz-axis" x1="0" y1={height / 2} x2={width} y2={height / 2} />
      {[0.25, 0.5, 0.75].map((fraction) => (
        <line
          key={fraction}
          className="viz-axis"
          x1={width * fraction}
          y1="0"
          x2={width * fraction}
          y2={height}
        />
      ))}
      <path className="viz-line" d={points} />
    </svg>
  );
}

function ModConsole({ stage, params }: { stage: StudioStage; params: Params }) {
  const rate = findParam(stage.params, params, /rate/i);
  const depth = findParam(stage.params, params, /depth/i);
  const mix = findParam(stage.params, params, /mix/i);
  const wave = findParam(stage.params, params, /wave|shape/i);
  const shape = Math.round((wave?.normalized ?? 0) * 3);

  return (
    <div className="studio-console studio-mod-console">
      <div className="studio-mod-view">
        <LfoCurve shape={shape} depth={depth?.normalized ?? 0.5} />
      </div>
      <ParamChips params={[rate, depth, mix, wave]} />
      <MasterMeters ids={stage.meters.map((widget) => widget.meter ?? '')} />
    </div>
  );
}

/* ------------------------------------------------------- master console -- */

function MasterConsole({ stage, params }: { stage: StudioStage; params: Params }) {
  const controls = stage.controls
    .filter((widget) => widget.param !== undefined)
    .map((widget) => params[widget.param ?? ''])
    .filter(Boolean);
  return (
    <div className="studio-console studio-master-console">
      {stage.visuals.length > 0 && <VisualGrid widgets={stage.visuals} params={params} />}
      <MasterMeters ids={stage.meters.map((widget) => widget.meter ?? '')} />
      {stage.meters.length === 0 && stage.visuals.length === 0 ? (
        <StageReadouts params={controls} />
      ) : (
        <ParamChips params={controls} limit={8} />
      )}
    </div>
  );
}

/* ----------------------------------------------------- analysis console -- */

const PASSIVE_VIZ = new Set(['scope', 'spectrum', 'stereo', 'response', 'echo', 'ir']);

function VisualGrid({ widgets, params }: { widgets: WidgetDef[]; params: Params }) {
  return (
    <div className="studio-analysis-grid">
      {widgets.map((widget, index) => (
        <div className="studio-analysis-cell" key={`${widget.kind}-${index}`}>
          <span>{VISUAL_LABEL[widget.kind] ?? widget.kind}</span>
          <ScreenWidget widget={widget} params={params} />
        </div>
      ))}
    </div>
  );
}

function AnalysisConsole({ stage, params }: { stage: StudioStage; params: Params }) {
  const [visualIndex, setVisualIndex] = useState(0);
  const passive = stage.visuals.every((widget) => PASSIVE_VIZ.has(widget.kind));
  const visual = stage.visuals[Math.min(visualIndex, stage.visuals.length - 1)];

  return (
    <div className="studio-console studio-analysis-console">
      {stage.visuals.length > 0 && passive ? (
        <VisualGrid widgets={stage.visuals} params={params} />
      ) : visual ? (
        <>
          {stage.visuals.length > 1 && (
            <div className="studio-viz-tabs" role="group" aria-label="Visualizer">
              {stage.visuals.map((widget, index) => (
                <button
                  key={`${widget.kind}-${index}`}
                  type="button"
                  aria-pressed={index === visualIndex}
                  className={`studio-viz-tab${index === visualIndex ? ' is-active' : ''}`}
                  onClick={() => setVisualIndex(index)}
                >
                  {VISUAL_LABEL[widget.kind] ?? widget.kind}
                </button>
              ))}
            </div>
          )}
          <div className="vp-hero studio-hero">
            <ScreenWidget widget={visual} params={params} />
          </div>
        </>
      ) : null}
      <MasterMeters ids={stage.meters.map((widget) => widget.meter ?? '')} />
      <ParamChips
        params={stage.controls
          .filter((widget) => widget.param !== undefined)
          .map((widget) => params[widget.param ?? ''])}
      />
    </div>
  );
}

/* ------------------------------------------------------- overview console -- */

function OverviewConsole({ stage, params }: { stage: StudioStage; params: Params }) {
  const [visualIndex, setVisualIndex] = useState(0);
  const visual = stage.visuals[Math.min(visualIndex, stage.visuals.length - 1)];
  const stageParams = stage.params.map((id) => params[id]).filter(Boolean);

  return (
    <div className="studio-console studio-overview-console">
      {stage.visuals.length > 1 && (
        <div className="studio-viz-tabs" role="group" aria-label="Visualizer">
          {stage.visuals.map((widget, index) => (
            <button
              key={`${widget.kind}-${index}`}
              type="button"
              aria-pressed={index === visualIndex}
              className={`studio-viz-tab${index === visualIndex ? ' is-active' : ''}`}
              onClick={() => setVisualIndex(index)}
            >
              {VISUAL_LABEL[widget.kind] ?? widget.kind}
            </button>
          ))}
        </div>
      )}
      {visual ? (
        <div className="vp-hero studio-hero">
          <ScreenWidget widget={visual} params={params} />
        </div>
      ) : (
        <div className="vp-hero studio-hero is-readout">
          <StageReadouts params={stageParams} />
        </div>
      )}
      <MasterMeters ids={stage.meters.map((widget) => widget.meter ?? '')} />
    </div>
  );
}

function StageConsole({
  stage,
  params,
  options,
}: {
  stage: StudioStage;
  params: Params;
  options: OptionsMap;
}) {
  switch (classifyStage(stage, params)) {
    case 'eq':
      return <EqConsole stage={stage} params={params} options={options} />;
    case 'comp':
      return <CompConsole stage={stage} params={params} />;
    case 'sat':
      return <SatConsole stage={stage} params={params} />;
    case 'delay':
      return <DelayConsole stage={stage} params={params} />;
    case 'reverb':
      return <ReverbConsole stage={stage} params={params} />;
    case 'mod':
      return <ModConsole stage={stage} params={params} />;
    case 'master':
      return <MasterConsole stage={stage} params={params} />;
    case 'analysis':
      return <AnalysisConsole stage={stage} params={params} />;
    default:
      return <OverviewConsole stage={stage} params={params} />;
  }
}

/* ------------------------------------------------------------------ header -- */

function markGlyph(pluginId: string | undefined) {
  switch (pluginId) {
    case 'mixology':
      return (
        <>
          {[9, 16, 23].map((x, index) => (
            <g key={x}>
              <line x1={x} y1="8" x2={x} y2="24" stroke="#5a606a" strokeWidth="1" />
              <circle cx={x} cy={12 + index * 4} r="2.4" fill="#c69a58" />
            </g>
          ))}
        </>
      );
    case 'overlay-channel-strip':
      return (
        <>
          {[10, 16, 22].map((y, index) => (
            <g key={y}>
              <line x1="7" y1={y} x2="25" y2={y} stroke="#5a606a" strokeWidth="1" />
              <circle cx={10 + index * 6} cy={y} r="2.2" fill="#c69a58" />
            </g>
          ))}
        </>
      );
    case 'overlay-master':
      return (
        <>
          <path d="M8 22 A9 9 0 0 1 24 22" fill="none" stroke="#5a606a" strokeWidth="1" />
          <path d="M11 22 A6 6 0 0 1 21 22" fill="none" stroke="#5a606a" strokeWidth="1" />
          <line x1="16" y1="22" x2="21" y2="14" stroke="#c69a58" strokeWidth="1.5" strokeLinecap="round" />
          <circle cx="16" cy="22" r="1.6" fill="#c69a58" />
        </>
      );
    case 'overlay-reverb':
      return (
        <>
          {[5, 8, 11].map((r, index) => (
            <path
              key={r}
              d={`M${12 - r} 21 Q16 ${21 - r * 2} ${20 + r} 21`}
              fill="none"
              stroke="#c69a58"
              strokeWidth="1.1"
              opacity={0.9 - index * 0.22}
            />
          ))}
        </>
      );
    case 'overlay-delay':
      return (
        <>
          {[9, 15, 21].map((x, index) => (
            <circle key={x} cx={x} cy="17" r={2.6 - index * 0.5} fill="#c69a58" opacity={1 - index * 0.28} />
          ))}
          <line x1="6" y1="24" x2="26" y2="24" stroke="#5a606a" strokeWidth="1" />
        </>
      );
    case 'overlay-modulator':
      return (
        <path
          d="M6 16 C9 8, 12 8, 16 16 S23 24, 26 16"
          fill="none"
          stroke="#c69a58"
          strokeWidth="1.6"
          strokeLinecap="round"
        />
      );
    case 'overlay-lo-fi':
      return (
        <path
          d="M6 20 L9 20 L9 14 L12 14 L12 22 L15 22 L15 11 L18 11 L18 18 L21 18 L21 9 L24 9 L24 16 L26 16"
          fill="none"
          stroke="#c69a58"
          strokeWidth="1.4"
          strokeLinejoin="round"
        />
      );
    case 'overlay-80':
      return (
        <>
          {[8, 13, 18, 23].map((x, index) => (
            <rect
              key={x}
              x={x}
              y={index % 2 === 0 ? 12 : 9}
              width="4"
              height={index % 2 === 0 ? 14 : 9}
              rx="1"
              fill={index % 2 === 0 ? '#c69a58' : '#5a606a'}
            />
          ))}
        </>
      );
    default:
      return (
        <>
          <path
            d="M6.5 20.5 L9.5 12 L12.5 20.5 L15.5 9 L18.5 20.5 L21.5 14 L25.5 18.5"
            fill="none"
            stroke="#c69a58"
            strokeWidth="1.7"
            strokeLinecap="round"
            strokeLinejoin="round"
          />
          <circle cx="25.5" cy="24.5" r="1.5" fill="#c69a58" />
        </>
      );
  }
}

function StudioMark({ pluginId }: { pluginId?: string }) {
  return (
    <svg className="vp-mark" viewBox="0 0 32 32" aria-hidden="true">
      <rect x="1" y="1" width="30" height="30" rx="6" fill="#1a1d22" stroke="#4a505a" />
      <rect
        x="3.5"
        y="3.5"
        width="25"
        height="25"
        rx="4"
        fill="none"
        stroke="rgba(255,255,255,0.08)"
      />
      {markGlyph(pluginId)}
    </svg>
  );
}

function StudioPreset() {
  const { programs, program } = usePrograms();
  const count = programs.length;
  const current = count > 0 ? Math.max(0, Math.min(count - 1, program)) : 0;
  const choose = (index: number) => {
    if (count === 0) return;
    send({ type: 'action', id: 'program.set', payload: String(index) });
  };
  const step = (delta: number) => {
    if (count > 0) choose((current + delta + count) % count);
  };

  return (
    <div className="vp-preset">
      <button
        type="button"
        className="vp-preset-step"
        aria-label="Previous preset"
        disabled={count === 0}
        onClick={() => step(-1)}
      >
        {'\u2039'}
      </button>
      <label className="vp-preset-name">
        <span>Preset</span>
        <select
          value={current}
          aria-label="Preset"
          disabled={count === 0}
          onChange={(event) => choose(Number(event.target.value))}
        >
          {count > 0 ? (
            programs.map((name, index) => (
              <option key={index} value={index}>
                {name || `Program ${index + 1}`}
              </option>
            ))
          ) : (
            <option value={0}>Init</option>
          )}
        </select>
      </label>
      <button
        type="button"
        className="vp-preset-step"
        aria-label="Next preset"
        disabled={count === 0}
        onClick={() => step(1)}
      >
        {'\u203a'}
      </button>
      <button
        type="button"
        className="vp-preset-file"
        onClick={() => send({ type: 'action', id: 'preset.load', file: true })}
      >
        Load
      </button>
      <button
        type="button"
        className="vp-preset-file"
        onClick={() => send({ type: 'action', id: 'preset.save', file: true })}
      >
        Save
      </button>
    </div>
  );
}

function StudioHeader({
  name,
  pluginId,
  theme,
  onThemeChange,
}: {
  name: string;
  pluginId?: string;
  theme?: string;
  onThemeChange?: (theme: string) => void;
}) {
  useSyncExternalStore(subscribeHistory, historyVersion);

  return (
    <header className="vp-header studio-header">
      <StudioMark pluginId={pluginId} />
      <span className="vp-header-title">{name}</span>
      <StudioPreset />
      <button
        type="button"
        className="vp-history-btn"
        aria-label="Undo"
        title="Undo"
        disabled={!canUndo()}
        onClick={undo}
      >
        {'\u21b6'}
      </button>
      <button
        type="button"
        className="vp-history-btn"
        aria-label="Redo"
        title="Redo"
        disabled={!canRedo()}
        onClick={redo}
      >
        {'\u21b7'}
      </button>
      {onThemeChange && (
        <label className="theme-picker vp-theme">
          <span>Theme</span>
          <select value={theme} onChange={(event) => onThemeChange(event.target.value)}>
            {THEMES.map((option) => (
              <option key={option} value={option}>
                {option}
              </option>
            ))}
          </select>
        </label>
      )}
    </header>
  );
}

/* ------------------------------------------------------------------- cards -- */

function MiniMeterBar({ id }: { id: string }) {
  const value = useMeter(id);
  const info = useMeterInfo(id);
  const min = info?.min ?? -60;
  const max = info?.max ?? 0;
  const normalised = Number.isFinite(value)
    ? Math.max(0, Math.min(1, (value - min) / (max - min || 1)))
    : 0;
  return (
    <span className="studio-mini-meter">
      <i style={{ width: `${normalised * 100}%` }} />
    </span>
  );
}

function MiniParamBars({ params }: { params: ParamInfo[] }) {
  return (
    <span className="studio-mini-params">
      {params.slice(0, 4).map((param) => (
        <span className="studio-mini-param" key={param.id}>
          <i style={{ width: `${Math.max(2, param.normalized * 100)}%` }} />
        </span>
      ))}
    </span>
  );
}

function sparkPoints(fn: (t: number) => number, count = 40): string {
  return Array.from({ length: count }, (_, index) => {
    const t = index / (count - 1);
    return `${index === 0 ? 'M' : 'L'}${(t * 100).toFixed(1)},${clamp(fn(t), 0, 24).toFixed(1)}`;
  }).join(' ');
}

function MiniSpark({ points, fill = true }: { points: string; fill?: boolean }) {
  return (
    <svg
      className="studio-mini-spark"
      viewBox="0 0 100 24"
      preserveAspectRatio="none"
      aria-hidden="true"
    >
      {fill && <path className="studio-mini-spark-fill" d={`${points}L100,24L0,24Z`} />}
      <path className="studio-mini-spark-line" d={points} />
    </svg>
  );
}

function MiniTaps({ feedback }: { feedback: ParamInfo | undefined }) {
  const fb = clamp(feedback?.normalized ?? 0.35, 0.04, 0.96);
  return (
    <span className="studio-mini-taps" aria-hidden="true">
      {Array.from({ length: 9 }, (_, index) => (
        <i key={index} style={{ height: `${Math.max(8, Math.pow(fb, index) * 100)}%` }} />
      ))}
    </span>
  );
}

function MiniStage({ stage, params }: { stage: StudioStage; params: Params }) {
  const flavor = classifyStage(stage, params);

  if (flavor === 'eq') {
    const own = detectEqBands(params).filter(
      (band) => stage.params.includes(band.gain.id) || stage.params.includes(band.freq.id),
    );
    const bands = own.length > 0 ? own : /eq|equalizer/i.test(stage.title) ? detectEqBands(params) : [];
    const hpf = findParam(stage.params, params, /hpf_freq/i);
    const lpf = findParam(stage.params, params, /lpf_freq/i);
    const points = sparkPoints((t) => {
      const hz = eqPctFreq(t * 100);
      let db = 0;
      for (const band of bands) {
        if (band.on && band.on.normalized < 0.5) continue;
        db += peakingDb(hz, band.freq.value, band.q?.value ?? 1, band.gain.value);
      }
      if (hpf) db += butterDb(hz, hpf.value, 0, true);
      if (lpf) db += butterDb(hz, lpf.value, 0, false);
      return 12 - (clamp(db, -24, 24) / 24) * 10;
    });
    return <MiniSpark points={points} />;
  }

  if (flavor === 'comp') {
    const threshold = findParam(stage.params, params, /threshold|ceiling/i);
    const ratio = findParam(stage.params, params, /ratio/i);
    const thresh = threshold?.value ?? -18;
    const ratioValue = ratio?.value ?? (threshold?.id.includes('ceiling') ? 20 : 4);
    const points = sparkPoints((t) => {
      const input = -60 + t * 60;
      const output = input > thresh ? thresh + (input - thresh) / Math.max(1, ratioValue) : input;
      return 24 - ((clamp(output, -60, 0) + 60) / 60) * 24;
    });
    return <MiniSpark points={points} fill={false} />;
  }

  if (flavor === 'sat') {
    const drive = findParam(stage.params, params, /drive/i);
    const amount = 1 + (drive?.normalized ?? 0) * 7;
    const points = sparkPoints((t) => {
      const x = -1 + t * 2;
      const y = Math.tanh(x * amount) / Math.tanh(amount);
      return 12 - y * 10;
    });
    return <MiniSpark points={points} fill={false} />;
  }

  if (flavor === 'delay') {
    return <MiniTaps feedback={findParam(stage.params, params, /feedback/i)} />;
  }

  if (flavor === 'reverb') {
    const decay = findParam(stage.params, params, /decay|ir_length/i);
    const points = sparkPoints((t) => {
      const y = Math.exp(-t * (2 + (decay?.normalized ?? 0.5) * 8));
      return 22 - y * 18;
    });
    return <MiniSpark points={points} />;
  }

  if (flavor === 'mod') {
    const depth = findParam(stage.params, params, /depth/i);
    const wave = findParam(stage.params, params, /wave|shape/i);
    const shape = Math.round((wave?.normalized ?? 0) * 3);
    const points = sparkPoints((t) => {
      return 12 - lfoY(t * 2, shape) * 9 * (0.3 + (depth?.normalized ?? 0.5) * 0.7);
    }, 48);
    return <MiniSpark points={points} fill={false} />;
  }

  const visual = stage.visuals[0];
  if (visual) {
    switch (visual.kind) {
      case 'response':
        return <Response />;
      case 'scope':
        return <Scope />;
      case 'spectrum':
        return <Spectrum />;
      default:
        break;
    }
  }
  if (stage.meters.length > 0) {
    return (
      <span className="studio-mini-meters">
        {stage.meters
          .filter((widget) => widget.meter)
          .slice(0, 3)
          .map((widget, index) => (
            <MiniMeterBar key={`${widget.meter}-${index}`} id={widget.meter ?? ''} />
          ))}
      </span>
    );
  }
  if (stage.params.length > 0) {
    return <MiniParamBars params={stage.params.map((id) => params[id]).filter(Boolean)} />;
  }
  return (
    <span className="studio-mini-glyph" aria-hidden="true">
      <i />
      <i />
      <i />
    </span>
  );
}

function ChainCard({
  stage,
  index,
  active,
  params,
  onSelect,
}: {
  stage: StudioStage;
  index: number;
  active: boolean;
  params: Params;
  onSelect: () => void;
}) {
  return (
    <button
      type="button"
      className={`vp-card${active ? ' is-active' : ''}`}
      aria-pressed={active}
      title={stage.title}
      onClick={onSelect}
    >
      <span className="vp-card-head">
        <span className="vp-card-number">{String(index + 1).padStart(2, '0')}</span>
        <span className="vp-card-label">{shortLabel(stage.title)}</span>
        <span className={`vp-led${stageLed(stage, params) ? ' is-on' : ''}`} />
      </span>
      <span className="vp-card-mini">
        <MiniStage stage={stage} params={params} />
      </span>
    </button>
  );
}

/* ------------------------------------------------------------------ screen -- */

function readoutValue(param: ParamInfo): string {
  if (param.min === 0 && param.max === 1 && (param.value === 0 || param.value === 1)) {
    return param.value > 0.5 ? 'On' : 'Off';
  }
  return formatValue(param);
}

function StageReadouts({ params }: { params: ParamInfo[] }) {
  const [primary, ...rest] = params;
  if (!primary) {
    return <p className="studio-empty">Performance controls on screen.</p>;
  }
  return (
    <div className="studio-readout-hero">
      <div className="studio-readout-primary">
        <span>{primary.name}</span>
        <strong>{readoutValue(primary)}</strong>
        <span className="studio-readout-bar">
          <i style={{ width: `${Math.max(1, primary.normalized * 100)}%` }} />
        </span>
      </div>
      {rest.length > 0 && (
        <div className="studio-param-chips">
          {rest.slice(0, 10).map((param) => (
            <ParamChip key={param.id} param={param} />
          ))}
        </div>
      )}
    </div>
  );
}

function ScreenWidget({ widget, params }: { widget: WidgetDef; params: Params }) {
  switch (widget.kind) {
    case 'scope':
      return <Scope detailed />;
    case 'spectrum':
      return <Spectrum detailed />;
    case 'stereo':
      return (
        <div className="studio-stereo">
          <Stereo />
        </div>
      );
    case 'response':
      return <Response detailed />;
    case 'echo':
      return <EchoView />;
    case 'ir':
      return <IrView />;
    case 'curve':
      return <CurveEditor shaper={widget.curve ?? 0} />;
    case 'xy': {
      const x = widget.param ? params[widget.param] : undefined;
      const y = widget.paramY ? params[widget.paramY] : undefined;
      return x && y ? <XY x={x} y={y} /> : null;
    }
    case 'keys':
      return <Keys />;
    default:
      return null;
  }
}

const VISUAL_LABEL: Record<string, string> = {
  scope: 'Scope',
  spectrum: 'Spectrum',
  stereo: 'Stereo',
  response: 'Response',
  echo: 'Echoes',
  ir: 'IR',
  curve: 'Curve',
  xy: 'XY',
  keys: 'Keys',
};

function StageScreen({
  stage,
  params,
  options,
}: {
  stage: StudioStage;
  params: Params;
  options: OptionsMap;
}) {
  const flavor = classifyStage(stage, params);
  const enable = flavor !== 'eq' && stage.enable ? params[stage.enable] : undefined;

  const resetStage = () => resetParams(stage.params, params);

  return (
    <section className="vp-screen studio-screen" aria-label={stage.title}>
      <header className="vp-screen-head">
        <h2>{stage.title}</h2>
        <span>{STAGE_HINT[flavor]}</span>
        <div className="vp-screen-head-right">
          <span className="studio-stage-count">
            {stage.pageTitle} {'\u00b7'} {stage.params.length}
          </span>
          <button
            type="button"
            className="studio-reset"
            onClick={resetStage}
            disabled={stage.params.length === 0}
            title="Reset this section to its defaults"
          >
            Reset section
          </button>
          {enable && <Toggle param={enable} />}
        </div>
      </header>

      <div className="vp-screen-body studio-screen-body">
        <StageConsole stage={stage} params={params} options={options} />
      </div>
    </section>
  );
}

/* -------------------------------------------------------------------- rail -- */

function Control({ widget, params }: { widget: WidgetDef; params: Params }) {
  const param = widget.param ? params[widget.param] : undefined;

  switch (widget.kind) {
    case 'knob':
      return param ? <Knob param={param} size={widget.size} /> : null;
    case 'fader':
      return param ? <Fader param={param} size={widget.size} /> : null;
    case 'toggle':
      return param ? <Toggle param={param} /> : null;
    case 'segmented':
      return param && widget.options ? (
        <Segmented param={param} options={widget.options} />
      ) : param ? (
        <Knob param={param} />
      ) : null;
    case 'select':
      return param && widget.options ? (
        <Select param={param} options={widget.options} />
      ) : param ? (
        <Knob param={param} />
      ) : null;
    case 'readout':
      return param ? <Readout label={widget.label ?? param.name} value={formatValue(param)} /> : null;
    case 'file':
      return <FileAction action={widget.action ?? ''} label={widget.label ?? 'Load file'} />;
    case 'button':
      return <ButtonAction action={widget.action ?? ''} label={widget.label ?? 'Action'} />;
    case 'preset':
      return <PresetSelect />;
    case 'automation':
      return <AutomationPanel params={params} />;
    default:
      return null;
  }
}

/* -------------------------------------------------------------------- view -- */

export function StudioView({
  surface,
  params,
  name,
  pluginId,
  theme,
  onThemeChange,
}: {
  surface: SurfaceDef;
  params: Params;
  name: string;
  pluginId?: string;
  theme?: string;
  onThemeChange?: (theme: string) => void;
}) {
  const pages = useMemo(() => buildPages(surface, params), [surface, params]);
  const options = useMemo(() => optionsByParam(surface), [surface]);
  const [pageId, setPageId] = useState(pages[0]?.id ?? '');
  const [stageKey, setStageKey] = useState<string | null>(null);

  const page = pages.find((candidate) => candidate.id === pageId) ?? pages[0];
  if (!page) return null;
  const stage = page.stages.find((candidate) => candidate.key === stageKey) ?? page.stages[0];
  if (!stage) return null;

  const flavor = classifyStage(stage, params);
  const railControls = stage.controls.filter(
    (widget) =>
      widget.param !== stage.enable &&
      (flavor !== 'eq' || ['file', 'button', 'preset', 'automation'].includes(widget.kind)),
  );

  const pickPage = (id: string) => {
    setPageId(id);
    setStageKey(null);
  };

  return (
    <div className="vp studio">
      <StudioHeader
        name={name}
        pluginId={pluginId}
        theme={theme}
        onThemeChange={onThemeChange}
      />

      {pages.length > 1 && (
        <nav className="studio-pages" aria-label="Pages">
          {pages.map((candidate) => (
            <button
              key={candidate.id}
              type="button"
              className={`vp-head-btn studio-page${candidate.id === page.id ? ' is-on' : ''}`}
              aria-current={candidate.id === page.id ? 'page' : undefined}
              onClick={() => pickPage(candidate.id)}
            >
              {candidate.title}
            </button>
          ))}
        </nav>
      )}

      <div className="vp-chain studio-chain" role="group" aria-label={`${name} modules`}>
        {page.stages.map((candidate, index) => (
          <ChainCard
            key={candidate.key}
            stage={candidate}
            index={index}
            active={candidate.key === stage.key}
            params={params}
            onSelect={() => setStageKey(candidate.key)}
          />
        ))}
      </div>

      <StageScreen key={stage.key} stage={stage} params={params} options={options} />

      {railControls.length > 0 && (
        <section className="vp-rail studio-rail" aria-label={`${stage.title} controls`}>
          <header className="vp-rail-head">
            <h3>Controls</h3>
            <span>{railControls.length} controls</span>
          </header>
          <div className="vp-rail-controls">
            {railControls.map((widget, index) => (
              <div
                className="vp-rail-item"
                key={`${widget.kind}-${widget.param ?? widget.action ?? 'widget'}-${index}`}
              >
                <Control widget={widget} params={params} />
              </div>
            ))}
          </div>
        </section>
      )}
    </div>
  );
}
