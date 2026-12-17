// DrumO front panel: SuperSynth's Linn-9000 drum grammar with one hardware
// identity per kit. Pads and faders are the real DrumO pads, the display and
// seven-segment readouts show the live plugin state, and the step grid edits
// the plugin-owned pattern. All communication goes through the OPK bridge.

import { useEffect, useState, type ComponentProps } from 'react';
import { action, noteOn, paramGesture, useOpkStore, type ParamInfo } from './bridge';
import { DrumOStepGrid } from './DrumOStepGrid';
import { SynthMeter, SynthSection, liftInk } from './Bits';
import { KIT_LABELS } from './mockData';
import markSvg from './assets/drumo-mark.svg?raw';
import { identityFor } from './kitConfigs';
import { Knob } from './supersynth/Knob';
import {
  DrumDisplay,
  DrumFader,
  DrumPad,
  DrumSoftButton,
  DrumTransport,
} from './supersynth/DrumKit';
import './drumo-app.css';

const DRUM_PADS = 16;
type KnobVariant = NonNullable<ComponentProps<typeof Knob>['variant']>;

const PAGES = [
  { id: 'pads', label: 'PADS' },
  { id: 'sequencer', label: 'SEQUENCER' },
  { id: 'edit', label: 'PAD EDIT' },
  { id: 'fx', label: 'DRUM FX' },
  { id: 'analog', label: 'ANALOG' },
] as const;
type PageId = (typeof PAGES)[number]['id'];

interface PadState {
  label: string;
  role: string;
  note: number;
  hz?: number;
  user?: boolean;
  swing?: number;
  nudge?: number;
}

interface DrumState {
  kit?: number;
  kitName?: string;
  kitLabel?: string;
  playing?: boolean;
  length?: number;
  pads?: PadState[];
  pattern?: number[][];
  accents?: number;
  fxPads?: PadState[];
  sampleFolder?: string;
  sampleError?: string;
  userPads?: number;
  fxRoot?: string;
  canUndo?: boolean;
  canRedo?: boolean;
  preset?: number;
  presets?: string[];
  embeddedBytes?: number;
}

const padParamId = (pad: number, key: string) =>
  pad < DRUM_PADS
    ? `pad.${String(pad + 1).padStart(2, '0')}.${key}`
    : `fxpad.${String(pad - DRUM_PADS + 1).padStart(2, '0')}.${key}`;

// The synthesised design layer that runs alongside the ROM sample.
const DESIGN_KEYS = ['synth', 'body', 'noise', 'metal', 'pitch', 'penv', 'filter', 'drive'] as const;
const DESIGN_LABELS: Record<(typeof DESIGN_KEYS)[number], string> = {
  synth: 'SYNTH',
  body: 'BODY',
  noise: 'NOISE',
  metal: 'METAL',
  pitch: 'PITCH',
  penv: 'PENV',
  filter: 'FILTER',
  drive: 'DRIVE',
};

const stepFor = (param: ParamInfo): number => {
  const range = param.max - param.min;
  if (range <= 2) return 0.01;
  if (range <= 20) return 0.1;
  return 1;
};

const formatValue = (param: ParamInfo, value: number): string =>
  `${Number(value.toFixed(2))}${param.unit ? ` ${param.unit}` : ''}`;

const NOTE_NAMES = ['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'A#', 'B'];

// Detected fundamental of a pad sample, as note + cents. '--' when the sound
// has no clear pitch (hats, snares, claps).
const pitchLabel = (hz: number | undefined): string => {
  if (!hz || !(hz > 0)) return '--';
  const midi = 69 + 12 * Math.log2(hz / 440);
  const nearest = Math.round(midi);
  const cents = Math.round((midi - nearest) * 100);
  return `${NOTE_NAMES[((nearest % 12) + 12) % 12]}${Math.floor(nearest / 12) - 1}${
    cents >= 0 ? '+' : ''
  }${cents}c`;
};

function ParamKnob({
  params,
  id,
  label,
  variant = 'aluminum',
  size = 'sm',
}: {
  params: Record<string, ParamInfo>;
  id: string;
  label?: string;
  variant?: KnobVariant;
  size?: 'sm' | 'md' | 'lg';
}) {
  const param = params[id];
  if (!param) return null;
  return (
    <Knob
      label={label ?? param.name}
      value={param.value}
      min={param.min}
      max={param.max}
      step={stepFor(param)}
      size={size}
      variant={variant}
      onChange={(value) =>
        paramGesture(id, (value - param.min) / (param.max - param.min || 1))
      }
      displayFormatter={(value) => formatValue(param, value)}
    />
  );
}

function ParamSelect({
  params,
  id,
  options,
  label,
}: {
  params: Record<string, ParamInfo>;
  id: string;
  options: string[];
  label?: string;
}) {
  const param = params[id];
  if (!param || options.length === 0) return null;
  const index = Math.round(param.normalized * (options.length - 1));
  return (
    <label className="flex flex-col items-center gap-1">
      <span className="font-plate text-[12px] uppercase tracking-wider text-[#a9b3bc]">
        {label ?? param.name}
      </span>
      <select
        className="hw-select font-tech text-[12px] uppercase tracking-[0.04em] text-[#dbe4eb]"
        value={index}
        onChange={(event) =>
          paramGesture(id, options.length > 1 ? Number(event.target.value) / (options.length - 1) : 0)
        }
      >
        {options.map((option, optionIndex) => (
          <option key={option} value={optionIndex}>
            {option}
          </option>
        ))}
      </select>
    </label>
  );
}

function ParamToggleButton({
  params,
  id,
  label,
  accent,
}: {
  params: Record<string, ParamInfo>;
  id: string;
  label?: string;
  accent: string;
}) {
  const param = params[id];
  if (!param) return null;
  const on = param.normalized >= 0.5;
  return (
    <DrumSoftButton
      label={`${label ?? param.name}: ${on ? 'ON' : 'OFF'}`}
      accent={accent}
      active={on}
      onClick={() => paramGesture(id, on ? 0 : 1)}
    />
  );
}

function HeaderMeter({ label, value, accent }: { label: string; value: number; accent: string }) {
  return (
    <div className="flex min-w-0 items-center gap-1">
      <span className="w-[42px] shrink-0 font-tech text-[11px] uppercase leading-none text-[#9aa7b3]">{label}</span>
      <div className="flex h-2 min-w-0 flex-1 gap-[2px]">
        {Array.from({ length: 10 }, (_, i) => (
          <span
            key={i}
            className="flex-1 rounded-[1px]"
            style={{ background: i / 10 < value ? accent : '#1c242c' }}
          />
        ))}
      </div>
    </div>
  );
}

function MasterSlider({ params, accent }: { params: Record<string, ParamInfo>; accent: string }) {
  const param = params['master'];
  if (!param) return null;
  const value = param.value;
  return (
    <label
      className="flex items-center gap-1.5 rounded-[3px] border border-[#34383e] bg-black/35 px-2 py-1"
      title="Master level (dB)"
    >
      <span className="font-tech text-[11px] uppercase tracking-[0.14em] text-[#a4b0bb]">MASTER</span>
      <input
        type="range"
        min={param.min}
        max={param.max}
        step={1}
        value={Math.round(value)}
        onChange={(event) =>
          paramGesture(param.id, (Number(event.target.value) - param.min) / (param.max - param.min || 1))
        }
        className="h-[4px] w-20"
        style={{ accentColor: accent }}
        aria-label="Master level"
      />
      <span className="w-[44px] text-right font-tech text-[11px] tabular-nums text-[#dbe4eb]">
        {Number(value.toFixed(1))} dB
      </span>
    </label>
  );
}

function PadFader({
  params,
  pad,
  label,
  index,
  accent,
}: {
  params: Record<string, ParamInfo>;
  pad: number;
  label: string;
  index: number;
  accent: string;
}) {
  const level = params[padParamId(pad, 'level')];
  const mute = params[padParamId(pad, 'mute')];
  if (!level) return null;
  const muted = (mute?.value ?? 0) > 0.5;
  return (
    <DrumFader
      label={label}
      value={level.normalized}
      onChange={(value) => paramGesture(level.id, value)}
      accent={accent}
      height={44}
      output={index + 1}
      muted={muted}
      onMute={mute ? () => paramGesture(mute.id, muted ? 0 : 1) : undefined}
    />
  );
}

export function DrumOPanel() {
  const { params, plugin, meterInfo, meterValues, presetMessage } = useOpkStore();
  const state = (plugin ?? {}) as DrumState;

  const kitParam = params['kit'];
  const kitIndex = kitParam ? Math.round(kitParam.normalized * (KIT_LABELS.length - 1)) : 0;
  const kitLabel = KIT_LABELS[kitIndex] ?? state.kitLabel;
  const identity = identityFor(kitLabel);
  const accent = identity.accent;
  const accentInk = liftInk(accent);

  const pads = state.pads ?? [];
  const fxPads = state.fxPads ?? [];
  const sampleFolder = state.sampleFolder ?? '';
  const sampleError = state.sampleError ?? '';
  const fxRoot = state.fxRoot ?? '';
  const pattern = state.pattern ?? Array.from({ length: 16 }, () => new Array(16).fill(0));
  const accents = state.accents ?? 0;
  const length = state.length ?? 16;
  const running = (meterValues['seq.clock'] ?? 0) > 0.5;
  const rawStep = meterValues['seq.step'];
  const playhead = running && Number.isFinite(rawStep) ? Math.round(rawStep) : -1;

  const [selected, setSelected] = useState(0);
  const [page, setPage] = useState<PageId>('pads');
  const [euclidPulses, setEuclidPulses] = useState(4);
  const [keyRoot, setKeyRoot] = useState(0);

  const padInfo = (pad: number): PadState | undefined =>
    pad < DRUM_PADS ? pads[pad] : fxPads[pad - DRUM_PADS];
  const padLabel = (pad: number) =>
    (pad < DRUM_PADS ? pads[pad]?.label : fxPads[pad - DRUM_PADS]?.label) ?? `PAD ${pad + 1}`;
  const padNote = (pad: number) =>
    (pad < DRUM_PADS ? pads[pad]?.note : fxPads[pad - DRUM_PADS]?.note) ??
    (pad < DRUM_PADS ? 36 + pad : 71 + pad - DRUM_PADS);
  const padRole = (pad: number) =>
    (pad < DRUM_PADS ? pads[pad]?.role : fxPads[pad - DRUM_PADS]?.role) ?? 'voice';

  const meterNorm = (id: string) => {
    const info = meterInfo[id];
    const value = meterValues[id];
    if (!info || !Number.isFinite(value)) return 0;
    return Math.max(0, Math.min(1, (value - info.min) / (info.max - info.min || 1)));
  };

  const selectKit = (index: number) => {
    paramGesture('kit', KIT_LABELS.length > 1 ? index / (KIT_LABELS.length - 1) : 0);
    // Pad labels live in uiStateJson, not in the parameters: ask for them.
    action('ui.refresh');
  };

  const hitPad = (pad: number, velocity = 0.9) => noteOn(padNote(pad), velocity);
  const muted = (params[padParamId(selected, 'mute')]?.value ?? 0) > 0.5;
  const toggleMute = (pad: number) => {
    const param = params[padParamId(pad, 'mute')];
    if (param) paramGesture(param.id, param.normalized >= 0.5 ? 0 : 1);
  };
  const unmuteAll = () => {
    for (let pad = 0; pad < DRUM_PADS + fxPads.length; pad += 1) {
      const param = params[padParamId(pad, 'mute')];
      if (param && param.normalized >= 0.5) paramGesture(param.id, 0);
    }
  };
  const toggleBypass = () => {
    const param = params['fx.bypass'];
    if (param) paramGesture(param.id, param.normalized >= 0.5 ? 0 : 1);
  };
  const randomizeDesign = () => {
    if (selected >= DRUM_PADS) return;
    for (const key of DESIGN_KEYS) {
      const param = params[padParamId(selected, key)];
      if (!param) continue;
      const value = key === 'synth' ? 0.5 + Math.random() * 0.5 : Math.random();
      paramGesture(param.id, value);
    }
  };

  const hitBySeq = (pad: number) =>
    running && playhead >= 0 && (pattern[playhead]?.[pad] ?? 0) > 0;

  const presets = state.presets ?? [];
  const preset = state.preset ?? -1;

  // Computer keyboard: 4x4 pad grid (1234 / QWER / ASDF / ZXCV) plays pads;
  // Ctrl+Z / Ctrl+Shift+Z / Ctrl+Y drive the plugin's pattern undo/redo.
  useEffect(() => {
    const keys: Record<string, number> = {
      '1': 0, '2': 1, '3': 2, '4': 3,
      q: 4, w: 5, e: 6, r: 7,
      a: 8, s: 9, d: 10, f: 11,
      z: 12, x: 13, c: 14, v: 15,
    };
    const isField = (target: EventTarget | null) =>
      target instanceof HTMLElement &&
      (target.tagName === 'INPUT' ||
        target.tagName === 'SELECT' ||
        target.tagName === 'TEXTAREA' ||
        target.isContentEditable);
    const onKeyDown = (event: KeyboardEvent) => {
      if (event.ctrlKey || event.metaKey) {
        const key = event.key.toLowerCase();
        if (key === 'z') {
          event.preventDefault();
          action(event.shiftKey ? 'redo' : 'undo');
        } else if (key === 'y') {
          event.preventDefault();
          action('redo');
        }
        return;
      }
      if (event.altKey || event.repeat || isField(event.target)) return;
      const pad = keys[event.key.toLowerCase()];
      if (pad === undefined) return;
      event.preventDefault();
      setSelected(pad);
      noteOn(padNote(pad), 0.9);
    };
    window.addEventListener('keydown', onKeyDown);
    return () => window.removeEventListener('keydown', onKeyDown);
    // padNote closes over pads/fxPads, so rebind when the kit's pad map changes.
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [pads, fxPads]);

  const tempo = params['bpm']?.value ?? 120;
  const voices = Math.round(meterValues['voices'] ?? 0);
  const fxUserCount = fxPads.filter((pad) => pad.user).length;
  const drumUserCount = pads.filter((pad) => pad.user).length;
  const embedMb = ((state.embeddedBytes ?? 0) / (1024 * 1024)).toFixed(2);
  const statusLine = `${kitLabel?.toUpperCase() ?? 'DRUMO'} · ${Math.round(tempo)} BPM · ${running ? 'PLAY' : 'STOP'}${playhead >= 0 ? ` · STEP ${String(playhead + 1).padStart(2, '0')}` : ''}`;
  const infoLine = `${padLabel(selected).toUpperCase()} · ${voices} VOICES · SMP ${String(drumUserCount).padStart(2, '0')}/16 · FX ${String(fxUserCount).padStart(2, '0')}/08${embedMb !== '0.00' ? ` · EMB ${embedMb}MB` : ''}`;

  return (
    <div className="min-h-screen bg-[#08090b] p-2 text-[#e5e5dd] sm:p-3">
      <div
        className="drumo-chassis mx-auto w-full max-w-[1680px] overflow-hidden rounded-[8px] border"
        style={{ borderColor: `${accent}33` }}
      >
        {/* Chassis header */}
        <header className="drumo-header flex flex-col gap-1.5 border-b-2 border-black px-2.5 py-1">
          {/* Slim top row: mark, logo, kit / sample / master */}
          <div className="flex flex-wrap items-center gap-1.5">
            <span className="drumo-mark" aria-hidden="true" dangerouslySetInnerHTML={{ __html: markSvg }} />
            <div
              className="rounded-[2px] border px-2 py-[1px] font-plate text-[16px] font-black leading-tight tracking-[0.16em]"
              style={{ color: accentInk, borderColor: `${accent}66`, background: `${accent}14` }}
            >
              DRUMO
            </div>
            <div className="ml-auto flex flex-wrap items-center gap-1.5">
              <label className="flex items-center gap-1 rounded-[3px] border border-[#34383e] bg-black/35 px-2 py-0.5">
                <span className="font-tech text-[11px] uppercase tracking-[0.14em] text-[#a4b0bb]">KIT</span>
                <select
                  value={kitIndex}
                  onChange={(event) => selectKit(Number(event.target.value))}
                  className="drumo-select font-tech text-[12px] uppercase tracking-[0.04em] text-[#dbe4eb]"
                >
                  {KIT_LABELS.map((label, index) => (
                    <option key={label} value={index}>
                      {label}
                    </option>
                  ))}
                </select>
              </label>
              <label className="flex items-center gap-1 rounded-[3px] border border-[#34383e] bg-black/35 px-2 py-0.5">
                <span className="font-tech text-[11px] uppercase tracking-[0.14em] text-[#a4b0bb]">SMP</span>
                <button
                  type="button"
                  onClick={() => action('samples.folder', 'folder', true)}
                  className="drumo-select font-tech text-[12px] uppercase tracking-[0.04em] text-[#dbe4eb]"
                  title={
                    sampleError
                      ? `Sample folder error: ${sampleError}`
                      : sampleFolder || 'Load one-shots from a folder (pad N = Nth WAV by name)'
                  }
                >
                  {sampleFolder ? sampleFolder.split(/[\\/]/).filter(Boolean).pop() : 'DIR'}
                </button>
                {sampleFolder ? (
                  <button
                    type="button"
                    onClick={() => action('samples.clear')}
                    className="font-tech text-[12px] text-[#a4b0bb] hover:text-[#dbe4eb]"
                    title="Clear the sample folder"
                  >
                    ×
                  </button>
                ) : null}
              </label>
              <MasterSlider params={params} accent={accent} />
            </div>
          </div>

          {/* LCD + transport; meters sit under the transport controls */}
          <div className="flex flex-wrap items-stretch gap-1.5">
            <DrumDisplay
              accent={accent}
              tint={identity.displayTint}
              lines={[statusLine, infoLine]}
              className="min-w-[220px] flex-1"
            />
            <div className="flex min-w-[280px] flex-1 flex-col justify-between gap-1 sm:flex-initial sm:basis-[300px]">
              <DrumTransport
                compact
                accent={accent}
                playing={running}
                recording={false}
                onPlay={() => action('transport.toggle')}
                onStop={() => action('transport.stop')}
                onRecord={() => action('pattern.demo')}
                labels={['', 'PLAY', 'STOP', 'DEMO']}
                className="w-full"
              />
              <div className="grid grid-cols-2 gap-x-2 gap-y-[2px]">
                <HeaderMeter label="OUT L" value={meterNorm('out.l')} accent={accent} />
                <HeaderMeter label="OUT R" value={meterNorm('out.r')} accent={accent} />
                <HeaderMeter label="VOICES" value={meterNorm('voices')} accent={accent} />
                <HeaderMeter label="STEP" value={meterNorm('seq.step')} accent={accent} />
              </div>
            </div>
          </div>

          {/* Page menu */}
          <nav className="flex flex-wrap items-center gap-1 border-t border-black/60 pt-1" aria-label="Pages">
            {PAGES.map((entry, index) => {
              const active = page === entry.id;
              return (
                <button
                  key={entry.id}
                  type="button"
                  onClick={() => setPage(entry.id)}
                  aria-current={active ? 'page' : undefined}
                  className="rounded-[2px] border px-2.5 py-[2px] font-tech text-[11px] uppercase tracking-[0.14em] transition-colors"
                  style={
                    active
                      ? {
                          borderColor: `${accent}aa`,
                          color: accentInk,
                          background: `${accent}1a`,
                        }
                      : { borderColor: '#2a3037', color: '#9dabb8' }
                  }
                >
                  {index + 1}·{entry.label}
                </button>
              );
            })}
          </nav>
        </header>

        {/* Control deck */}
        <div className="grid grid-cols-1 items-stretch gap-2 p-2 lg:grid-cols-2 2xl:grid-cols-3">
          {page === 'pads' && (
            <>
          {/* Pad bank */}
          <SynthSection
            title="PAD BANK"
            accent={accent}
            className="lg:col-span-2 2xl:col-span-3"
          >
            <div className="flex min-w-0 flex-col gap-2">
              <div className="flex min-w-0 flex-col gap-1.5">
                <div className="grid grid-cols-8 gap-1.5">
                  {pads.map((pad, index) => (
                    <DrumPad
                      key={`${pad.label}-${index}`}
                      variant={identity.padVariant}
                      label={pad.label}
                      sub={pad.user ? 'USER' : undefined}
                      note={pad.note}
                      index={index + 1}
                      accent={accent}
                      active={selected === index || hitBySeq(index)}
                      size="sm"
                      className={pad.label === '-' ? 'opacity-40' : ''}
                      onTrigger={(velocity) => {
                        setSelected(index);
                        hitPad(index, velocity);
                      }}
                    />
                  ))}
                </div>
                <div className="mt-1 flex items-center justify-between gap-2 border-t border-[#1c2329] pt-1.5">
                  <span className="font-tech text-[11px] uppercase tracking-[0.2em]" style={{ color: accentInk }}>
                    FX BANK
                    {fxRoot ? (
                      <span className="ml-2 tracking-[0.12em] text-[#9aa7b3]">
                        {fxRoot.split(/[\\/]/).filter(Boolean).pop()?.toUpperCase()}
                      </span>
                    ) : null}
                  </span>
                  <div className="flex items-center gap-2">
                    {sampleError ? (
                      <span className="font-tech text-[11px] uppercase tracking-[0.12em] text-[#f87171]">
                        {sampleError}
                      </span>
                    ) : null}
                    <button
                      type="button"
                      onClick={() => action('fx.folder', 'folder', true)}
                      className="font-tech text-[11px] uppercase tracking-[0.14em] text-[#a4b0bb] hover:text-[#dbe4eb]"
                      title="Load the first 8 WAVs of a folder into the FX slots"
                    >
                      FX DIR
                    </button>
                    <button
                      type="button"
                      onClick={() => action('fx.clear')}
                      className="font-tech text-[11px] uppercase tracking-[0.14em] text-[#a4b0bb] hover:text-[#dbe4eb]"
                      title="Clear all FX slots"
                    >
                      CLEAR
                    </button>
                  </div>
                </div>
                <div className="grid grid-cols-8 gap-1.5">
                  {fxPads.map((pad, index) => {
                    const padIndex = DRUM_PADS + index;
                    return (
                      <div key={`${pad.label}-${index}`} className="flex flex-col gap-0.5">
                        <DrumPad
                          variant="rz1"
                          label={pad.label}
                          sub={pad.user ? 'USER' : undefined}
                          note={pad.note}
                          index={padIndex + 1}
                          accent={accent}
                          active={selected === padIndex}
                          size="sm"
                          onTrigger={(velocity) => {
                            setSelected(padIndex);
                            hitPad(padIndex, velocity);
                          }}
                        />
                        <div className="flex justify-center gap-2 font-tech text-[11px] uppercase tracking-[0.1em]">
                          <button
                            type="button"
                            className="text-[#8b98a3] hover:text-[#dbe4eb]"
                            title={`Load a WAV into FX slot ${index + 1}`}
                            onClick={() => action(`fx.pick.${index}`, fxRoot, true)}
                          >
                            LOAD
                          </button>
                          {pad.user ? (
                            <button
                              type="button"
                              className="text-[#8b98a3] hover:text-[#dbe4eb]"
                              title="Clear this FX slot"
                              onClick={() => action(`fx.clear.${index}`)}
                            >
                              CLR
                            </button>
                          ) : null}
                        </div>
                      </div>
                    );
                  })}
                </div>
              </div>
            </div>
          </SynthSection>
            </>
          )}

          {page === 'edit' && (
            <>
          {/* Selected pad edit */}
          <SynthSection
            title="PAD EDIT"
            accent={accent}
            className="lg:col-span-2 2xl:col-span-3"
            right={
              <span className="font-tech text-[11px] uppercase tracking-[0.1em] text-[#a4b0bb]">
                {selected < DRUM_PADS ? 'DRUM' : 'FX'}{' '}
                {String(selected < DRUM_PADS ? selected + 1 : selected - DRUM_PADS + 1).padStart(2, '0')}
                {' · '}
                {padLabel(selected).toUpperCase()}
                {' · PITCH '}
                {pitchLabel(padInfo(selected)?.hz)}
              </span>
            }
          >
            <div className="grid gap-2 md:grid-cols-2">
              <div className="rounded-[3px] border border-[#1c2329] bg-black/25 p-2">
                <div className="mb-1 font-tech text-[11px] uppercase tracking-[0.16em]" style={{ color: accentInk }}>
                  VOICE
                </div>
                <div className="grid grid-cols-4 justify-items-center gap-1">
                  <ParamKnob size="md" params={params} id={padParamId(selected, 'level')} label="LEVEL" />
                  <ParamKnob size="md" params={params} id={padParamId(selected, 'tune')} label="TUNE" />
                  <ParamKnob size="md" params={params} id={padParamId(selected, 'decay')} label="DECAY" />
                  <ParamKnob size="md" params={params} id={padParamId(selected, 'pan')} label="PAN" />
                </div>
                <div className="mt-2 grid grid-cols-2 gap-1">
                  <DrumSoftButton label="TRIGGER" accent={accent} onClick={() => hitPad(selected, 0.95)} />
                  <DrumSoftButton
                    label={muted ? 'MUTED' : 'MUTE'}
                    accent={accent}
                    active={muted}
                    onClick={() => toggleMute(selected)}
                  />
                </div>
              </div>
              <div className="rounded-[3px] border border-[#1c2329] bg-black/25 p-2">
                <div className="mb-1 flex items-center justify-between gap-2">
                  <span className="font-tech text-[11px] uppercase tracking-[0.16em]" style={{ color: accentInk }}>
                    SYNTH LAYER
                  </span>
                  {selected < DRUM_PADS ? (
                    <DrumSoftButton label="RANDOMIZE" accent={accent} onClick={randomizeDesign} />
                  ) : null}
                </div>
                {selected < DRUM_PADS ? (
                  <div className="grid grid-cols-4 justify-items-center gap-x-1 gap-y-2">
                    {DESIGN_KEYS.map((key) => (
                      <ParamKnob
                        key={key}
                        size="md"
                        params={params}
                        id={padParamId(selected, key)}
                        label={DESIGN_LABELS[key]}
                      />
                    ))}
                  </div>
                ) : (
                  <div className="font-tech text-[11px] uppercase tracking-[0.12em] text-[#9aa7b3]">
                    SAMPLE PAD
                  </div>
                )}
              </div>
            </div>
            <div className="flex flex-wrap items-center gap-2 border-t border-[#232b33] pt-1.5">
              <span className="font-tech text-[11px] uppercase tracking-[0.14em] text-[#93a0ad]">
                KEY TUNE
              </span>
              <select
                className="hw-select font-tech text-[12px] uppercase tracking-[0.06em] text-[#dbe4eb]"
                value={keyRoot}
                onChange={(event) => setKeyRoot(Number(event.target.value))}
                aria-label="Key root"
              >
                {NOTE_NAMES.map((name, index) => (
                  <option key={name} value={index}>
                    {name}
                  </option>
                ))}
              </select>
              <DrumSoftButton
                label="TUNE ALL"
                accent={accent}
                onClick={() => action('tune.toKey', String(keyRoot))}
              />
              <span className="font-tech text-[11px] uppercase tracking-[0.12em] text-[#9aa7b3]">
                SNAPS EVERY PITCHED PAD TO THE KEY
              </span>
            </div>
          </SynthSection>

          {/* Voice mixer (moved off the PADS page) */}
          <SynthSection
            title="VOICE MIXER"
            accent={accent}
            kicker="16 DRUM PADS · 8 FX PADS · LEVEL · MUTE"
            className="lg:col-span-2 2xl:col-span-3"
            right={<DrumSoftButton label="UNMUTE ALL" accent={accent} onClick={unmuteAll} />}
          >
            <div className="flex flex-wrap items-end gap-x-1 gap-y-2">
              {pads.map((pad, index) => (
                <PadFader
                  key={`f-${pad.label}-${index}`}
                  params={params}
                  pad={index}
                  label={pad.label}
                  index={index}
                  accent={accent}
                />
              ))}
              {fxPads.map((pad, index) => (
                <PadFader
                  key={`ffx-${pad.label}-${index}`}
                  params={params}
                  pad={DRUM_PADS + index}
                  label={pad.label}
                  index={DRUM_PADS + index}
                  accent={accent}
                />
              ))}
            </div>
          </SynthSection>
            </>
          )}

          {page === 'sequencer' && (
            <>
          {/* Sequencer */}
          <SynthSection
            title="SEQUENCER / PATTERN"
            accent={accent}
            kicker="16 TRACKS · 16 STEPS · HOST SYNC · SWING"
            className="lg:col-span-2 2xl:col-span-3"
          >
            <div className="mb-2 flex flex-wrap items-center gap-x-2 gap-y-1 rounded-[2px] border border-[#232b33] bg-[#05080b] px-2 py-0.5">
              <ParamKnob params={params} id="bpm" />
              <ParamKnob params={params} id="swing" />
              <ParamKnob params={params} id="length" />
              <ParamKnob params={params} id="humanize" />
              <span className="mx-1 hidden h-12 w-px bg-[#232b33] sm:inline-block" />
              <span className="font-tech text-[11px] uppercase tracking-[0.14em] text-[#9aa7b3]">
                PRESET
              </span>
              <select
                value={preset}
                onChange={(event) => action('preset.factory', event.target.value)}
                className="drumo-select font-tech text-[11px] uppercase tracking-[0.06em] text-[#dbe4eb]"
                title="Factory preset"
              >
                {preset < 0 || preset >= presets.length ? <option value={-1}>CUSTOM</option> : null}
                {presets.map((name, index) => (
                  <option key={name} value={index}>
                    {name}
                  </option>
                ))}
              </select>
              <DrumSoftButton label="SAVE" accent={accent} onClick={() => action('preset.save', '', true)} />
              <DrumSoftButton label="LOAD" accent={accent} onClick={() => action('preset.load', '', true)} />
              <DrumSoftButton
                label="UNDO"
                accent={accent}
                active={state.canUndo === true}
                onClick={() => action('undo')}
              />
              <DrumSoftButton
                label="REDO"
                accent={accent}
                active={state.canRedo === true}
                onClick={() => action('redo')}
              />
              {presetMessage ? (
                <span className="font-tech text-[11px] uppercase tracking-[0.1em] text-[#9aa7b3]">
                  {presetMessage}
                </span>
              ) : null}
              <div className="ml-auto flex flex-col items-end gap-[1px] pb-1">
                <span className="font-tech text-[11px] uppercase tracking-[0.12em] text-[#93a0ad]">
                  RESOLUTION 1/16 · 4/4
                </span>
                <span className="font-tech text-[11px] tabular-nums" style={{ color: accentInk }}>
                  ACCENTS {accents.toString(2).padStart(16, '0').replace(/0/g, '·')}
                </span>
              </div>
            </div>
            <DrumOStepGrid
              accent={accent}
              rows={pads.map((pad, index) => ({
                label: pad.label,
                note: pad.note ?? 36 + index,
                swing: pad.swing ?? 0,
                nudge: pad.nudge ?? 0,
              }))}
              velocities={pattern}
              accents={accents}
              playhead={playhead}
              running={running}
              length={length}
              onToggle={(pad, step) => action('pattern.toggle', `${pad},${step}`)}
              onCycle={(pad, step) => action('pattern.cycle', `${pad},${step}`)}
              onAccent={(step) => action('pattern.accent', String(step))}
              onTrigger={(note) => noteOn(note, 0.9)}
              onSwing={(pad, value) => action('pad.swing', `${pad},${value}`)}
              onNudge={(pad, value) => action('pad.nudge', `${pad},${value}`)}
              onBreak={(style, intensity, seed) =>
                action('pattern.break', `${style},${intensity.toFixed(2)},${seed}`)
              }
            />
            <div className="flex flex-wrap items-center gap-1">
              <DrumSoftButton label="◀ SHIFT" accent={accent} onClick={() => action('pattern.shift.left')} />
              <DrumSoftButton label="SHIFT ▶" accent={accent} onClick={() => action('pattern.shift.right')} />
              <DrumSoftButton label="REVERSE" accent={accent} onClick={() => action('pattern.reverse')} />
              <span className="mx-1 flex items-center gap-1 rounded-[2px] border border-[#232b33] bg-[#05080b] px-1.5 py-0.5">
                <Knob
                  label="EUCLID"
                  value={euclidPulses}
                  min={1}
                  max={16}
                  step={1}
                  size="sm"
                  variant="aluminum"
                  onChange={setEuclidPulses}
                  displayFormatter={(value) => `${value} HITS`}
                />
                <DrumSoftButton
                  label="GEN"
                  accent={accent}
                  onClick={() =>
                    action('pattern.euclid', `${Math.min(selected, DRUM_PADS - 1)},${euclidPulses}`)
                  }
                />
              </span>
            </div>
          </SynthSection>
            </>
          )}

          {page === 'fx' && (
            <>
          {/* Drum bus FX */}
          <SynthSection
            title="DRUM BUS FX"
            accent={accent}
            kicker="SATURATE · CRUSH · DOWNSAMPLE · TONE · COMPRESSOR"
            className="lg:col-span-2 2xl:col-span-3"
            right={
              <DrumSoftButton
                label={(params['fx.bypass']?.value ?? 0) > 0.5 ? 'BYPASS' : 'ACTIVE'}
                accent={accent}
                active={(params['fx.bypass']?.value ?? 0) < 0.5}
                onClick={toggleBypass}
              />
            }
          >
            <div className="grid grid-cols-3 justify-items-center gap-x-2 gap-y-3 sm:grid-cols-5">
              <ParamKnob size="md" params={params} id="fx.drive" label="DRIVE" variant="brass" />
              <ParamSelect
                params={params}
                id="fx.drive.mode"
                label="MODEL"
                options={['TAPE', 'TUBE', 'FOLD', 'CLIP', 'FUZZ', 'DIODE', 'PREAMP', 'CASSETTE']}
              />
              <ParamKnob size="md" params={params} id="fx.crush" label="CRUSH" />
              <ParamKnob size="md" params={params} id="fx.downsample" label="DOWNSAMPLE" />
              <ParamKnob size="md" params={params} id="fx.tone" label="TONE" />
              <ParamKnob size="md" params={params} id="fx.lowcut" label="LOW CUT" />
              <ParamKnob size="md" params={params} id="fx.wobble" label="WOBBLE" />
              <ParamKnob size="md" params={params} id="fx.wobble.rate" label="WOB RATE" />
              <ParamKnob size="md" params={params} id="fx.noise" label="VINYL" />
              <ParamKnob size="md" params={params} id="fx.comp" label="COMP" />
            </div>
            <SynthMeter label="GAIN REDUCTION" accent={accent} value={meterNorm('fx.gr')} segments={24} />
          </SynthSection>
            </>
          )}

          {page === 'analog' && (
            <>
          {/* Output / system */}
          <SynthSection
            title="ANALOG STAGE"
            accent={accent}
            kicker="MIC PREAMP · SUMMING TRANSFORMER"
            className="lg:col-span-2 2xl:col-span-3"
          >
            <div className="grid gap-2 md:grid-cols-2">
              <div className="rounded-[3px] border border-[#1c2329] bg-black/25 p-2">
                <div className="mb-1 font-tech text-[11px] uppercase tracking-[0.16em]" style={{ color: accentInk }}>
                  MIC PREAMP · 10 MODELS
                </div>
                <div className="grid grid-cols-4 items-start justify-items-center gap-1">
                  <ParamKnob size="md" params={params} id="pre.drive" label="DRIVE" variant="brass" />
                  <ParamKnob size="md" params={params} id="pre.out" label="OUT" />
                  <ParamSelect
                    params={params}
                    id="pre.model"
                    label="MODEL"
                    options={['CLEAN', 'WARM', 'IRON', 'TUBE', 'TUBE 2', 'TAPE', 'TRAFO', 'CONSOLE', '610', '1073']}
                  />
                  <div className="flex h-full min-h-[80px] items-center justify-center">
                    <ParamToggleButton params={params} id="pre.on" label="PRE" accent={accent} />
                  </div>
                </div>
              </div>
              <div className="rounded-[3px] border border-[#1c2329] bg-black/25 p-2">
                <div className="mb-1 font-tech text-[11px] uppercase tracking-[0.16em]" style={{ color: accentInk }}>
                  SUMMING TRANSFORMER
                </div>
                <div className="grid grid-cols-3 items-start justify-items-center gap-1">
                  <ParamKnob size="md" params={params} id="sum.drive" label="DRIVE" />
                  <ParamKnob size="md" params={params} id="sum.noise" label="NOISE" />
                  <div className="flex h-full min-h-[80px] items-center justify-center">
                    <ParamToggleButton params={params} id="sum.on" label="SUM" accent={accent} />
                  </div>
                </div>
              </div>
            </div>
          </SynthSection>
            </>
          )}
        </div>

        {/* Footer bevel */}
        <footer className="flex items-center justify-between gap-3 border-t-2 border-black bg-gradient-to-b from-[#262a30] via-[#191c20] to-[#101215] px-4 py-1.5">
          <div className="flex items-center gap-2">
            <HardwareScrew />
            <HardwareScrew />
          </div>
          <span className="font-tech text-[11px] uppercase tracking-[0.18em] text-[#a4b0bb]">
            DRUMO · 16 PAD ROM MACHINE · OVERLAY INSTRUMENTS
          </span>
          <div className="flex items-center gap-2">
            <HardwareVent className="hidden sm:inline-block" />
            <HardwareScrew />
            <HardwareScrew />
          </div>
        </footer>
      </div>
    </div>
  );
}
                                                         