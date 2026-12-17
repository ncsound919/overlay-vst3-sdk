// Vocal Prep editor: live chain cards, one large stage screen and a
// contextual control rail, following the original VocalPrep DESIGN.md on the
// OPK design system. Smart leads the strip (analyze + auto-set); the audio
// chain follows the natural vocal order: mic -> preamp -> filter -> noise ->
// gain -> resonance -> ride. Every parameter is reachable exactly once.
import {
  useRef,
  useState,
  useSyncExternalStore,
  type CSSProperties,
  type ReactNode,
} from 'react';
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
import { ButtonAction } from '../components/ButtonAction';
import { Knob } from '../components/Knob';
import { Readout } from '../components/Readout';
import { Segmented } from '../components/Segmented';
import { Select } from '../components/Select';
import { Toggle } from '../components/Toggle';
import { Response } from '../components/visualizers/Response';
import { Spectrum } from '../components/visualizers/Spectrum';
import { magnitudeSpectrum } from '../lib/fft';
import { meterValue, useMeter } from '../meters';
import { useResponse } from '../response';
import { useScope } from '../scope';
import { usePrograms } from '../pluginState';
import { PARAMS as VOX_PARAMS } from '../generated/opk-params.vocal-prep.generated';
import { VOCAL_PREP_STAGES, metaFor, type StageDef } from './vocalPrepStages';
import {
  MIC_PALETTES,
  PREAMP_ACCENT_2,
  PREAMP_PALETTES,
  SECTION_PRESETS,
  micFamily,
  type SectionPreset,
} from './vocalPrepPresets';

type Params = Record<string, ParamInfo>;
type ControlSize = 'sm' | 'md' | 'lg';

const finite = (value: number): value is number => Number.isFinite(value);
const clamp01 = (value: number) => Math.max(0, Math.min(1, value));
const clamp = (value: number, lo: number, hi: number) => Math.max(lo, Math.min(hi, value));

function dbText(value: number, digits = 1): string {
  return finite(value) ? `${value.toFixed(digits)} dB` : '-\u221e';
}

function optionsOf(id: string): string[] {
  return [...(metaFor(id, VOX_PARAMS)?.options ?? [])];
}

function VpMark() {
  return (
    <svg className="vp-mark" viewBox="0 0 32 32" aria-hidden="true">
      <defs>
        <linearGradient id="vpMarkFace" x1="0" y1="0" x2="0" y2="1">
          <stop offset="0" stopColor="#2b3038" />
          <stop offset="1" stopColor="#121418" />
        </linearGradient>
      </defs>
      <rect x="1" y="1" width="30" height="30" rx="6" fill="url(#vpMarkFace)" stroke="#4a505a" />
      <rect x="3.5" y="3.5" width="25" height="25" rx="4" fill="none" stroke="rgba(255,255,255,0.08)" />
      <path
        d="M7 20 L10.5 12 L14 20 L17.5 9 L21 20 L24.5 14"
        fill="none"
        stroke="#c69a58"
        strokeWidth="1.8"
        strokeLinecap="round"
        strokeLinejoin="round"
      />
      <circle cx="25" cy="24.5" r="1.6" fill="#c69a58" />
    </svg>
  );
}

/** One schema-driven control: toggle for bools, segmented/select for choices. */
function Control({ id, params, size = 'sm' }: { id: string; params: Params; size?: ControlSize }) {
  const param = params[id];
  const meta = metaFor(id, VOX_PARAMS);
  if (!param) return null;

  if (meta?.kind === 'bool') return <Toggle param={param} />;
  if (meta?.kind === 'choice') {
    const options = optionsOf(id);
    if (options.length === 0) return null;
    return options.length <= 3 && size !== 'sm' ? (
      <Segmented param={param} options={options} />
    ) : (
      <Select param={param} options={options} />
    );
  }
  return <Knob param={param} size={size} />;
}

/** Section starting points (applied on pick) plus a per-section Smart analyze. */
function SectionPresets({ stage, params }: { stage: StageDef; params: Params }) {
  const presets = SECTION_PRESETS[stage.id] ?? [];
  const [choice, setChoice] = useState(0);
  if (presets.length === 0) return null;

  const applyPreset = (index: number) => {
    const preset: SectionPreset | undefined = presets[index];
    if (!preset) return;
    beginHistoryGroup();
    for (const [id, value] of Object.entries(preset.values)) {
      const param = params[id];
      if (!param) continue;
      const range = param.max - param.min;
      const normalized = range > 0 ? (value - param.min) / range : 0;
      send({ type: 'param.begin', id });
      send({ type: 'param.set', id, value: Math.max(0, Math.min(1, normalized)) });
      send({ type: 'param.end', id });
    }
    endHistoryGroup();
  };

  const analyze = () => {
    send({ type: 'action', id: 'smart.analyze', payload: SMART_SECTION[stage.id] ?? '' });
  };

  return (
    <div
      className="vp-section-presets"
      role="group"
      aria-label={`${stage.title} section preset`}
    >
      <span className="vp-section-presets-label">Section</span>
      <span className="vp-select-shell">
        <select
          value={choice}
          aria-label={`${stage.title} section preset`}
          onChange={(event) => {
            const index = Number(event.target.value);
            setChoice(index);
            applyPreset(index);
          }}
        >
          {presets.map((preset, index) => (
            <option key={preset.name} value={index}>
              {preset.name}
            </option>
          ))}
        </select>
        <span className="vp-select-caret" aria-hidden="true" />
      </span>
      <button
        type="button"
        className="vp-apply vp-analyze"
        onClick={analyze}
        title="Analyze this section with Smart"
      >
        <span className="vp-apply-led" aria-hidden="true" />
        Analyze
      </button>
    </div>
  );
}

interface HeaderModel {
  name: string;
  sub: string;
  color: string;
  /** Secondary hardware colour for two-tone tokens (knob cap, jewel lamp). */
  color2?: string;
  /** Optional shorter label used only in the dropdown. */
  menuName?: string;
}

/** Compact hardware labels used on the card and in the browser. */
const MIC_SHORT: Record<string, string> = {
  Neutral: 'N',
  'AKG C414': 'A414',
  'Coles 4038': 'C4038',
  'EV RE20': 'E20',
  'Neumann U47 FET': 'N47',
  'Neumann U87': 'N87',
  'Rode K2': 'RK2',
  'Rode NT2-A': '2-A',
  'Sennheiser MD441': 'S441',
  'Shure SM57': 'S57',
  'Shure SM58': 'S58',
  'Sony C-800G': '800G',
};

const shortMicName = (name: string): string => MIC_SHORT[name] ?? name;

/** Write a choice parameter by index through a host automation gesture. */
function chooseModel(param: ParamInfo | undefined, index: number, count: number) {
  if (!param) return;
  send({ type: 'param.begin', id: param.id });
  send({ type: 'param.set', id: param.id, value: count > 1 ? index / (count - 1) : 0 });
  send({ type: 'param.end', id: param.id });
}

/**
 * Big hardware-style model selector: one card that shows the current model,
 * opens a definitive dropdown, and recolours itself with the selection.
 */
function ModelHeaderCard({
  label,
  selected,
  models,
  onSelect,
  onParam,
  actions,
  up = false,
}: {
  label: string;
  selected: number;
  models: HeaderModel[];
  onSelect: (index: number) => void;
  onParam?: ParamInfo;
  actions?: ReactNode;
  up?: boolean;
}) {
  const [open, setOpen] = useState(false);
  const current = models[selected] ?? models[0];

  return (
    <div className="vp-model-head">
      {open && (
        <span className="vp-model-menu-scrim" onClick={() => setOpen(false)} aria-hidden="true" />
      )}
      <div
        className={`vp-model-card${open ? ' is-open' : ''}`}
        style={
          {
            '--model-accent': current.color,
            '--model-accent-2': current.color2 ?? current.color,
          } as CSSProperties
        }
      >
        <button
          type="button"
          className="vp-model-trigger"
          aria-haspopup="listbox"
          aria-expanded={open}
          onClick={() => setOpen((value) => !value)}
        >
          <span className="vp-model-badge">{label}</span>
          <span className="vp-model-main">
            <span className="vp-model-name">{current.name}</span>
            <span className="vp-model-sub">{current.sub}</span>
          </span>
          <span className="vp-model-chev" aria-hidden="true" />
        </button>

        {open && (
          <div className={`vp-model-menu${up ? ' is-up' : ''}`} role="listbox" aria-label="Model">
            {models.map((model, index) => (
              <button
                key={model.name}
                type="button"
                role="option"
                aria-selected={index === selected}
                className={`vp-model-option${index === selected ? ' is-on' : ''}`}
                style={
                  {
                    '--opt-accent': model.color,
                    '--opt-accent-2': model.color2 ?? model.color,
                  } as CSSProperties
                }
                onClick={() => {
                  onSelect(index);
                  setOpen(false);
                }}
              >
                <span className="vp-model-swatch" aria-hidden="true" />
                <span>{model.menuName ?? model.name}</span>
              </button>
            ))}
            {actions && <div className="vp-model-menu-actions">{actions}</div>}
          </div>
        )}
      </div>
      {onParam && <Toggle param={onParam} />}
    </div>
  );
}

// ------------------------------------------------------------- visualizers --

function MiniLevels() {
  const input = useMeter('in.l');
  const output = useMeter('out.l');
  const norm = (value: number) =>
    finite(value) ? clamp01((value + 60) / 66) : 0;
  return (
    <span className="vp-mini-bars">
      <span className="vp-mini-bar">
        <span style={{ width: `${norm(input) * 100}%` }} />
      </span>
      <span className="vp-mini-bar vp-mini-bar-out">
        <span style={{ width: `${norm(output) * 100}%` }} />
      </span>
    </span>
  );
}

function MiniResonance() {
  const bands = useMeter('res_bands');
  const reduction = useMeter('res_reduction');
  const count = finite(bands) ? Math.max(0, Math.min(12, Math.round(bands))) : 0;
  const depth = finite(reduction) ? clamp01(-reduction / 24) : 0;
  return (
    <span className="vp-mini-res" aria-hidden="true">
      {Array.from({ length: 12 }, (_, index) => (
        <span
          key={index}
          className={`vp-mini-res-bar${index < count ? ' is-on' : ''}`}
          style={index < count ? { opacity: 0.35 + 0.65 * depth } : undefined}
        />
      ))}
    </span>
  );
}

function MiniCompression() {
  const a = useMeter('comp1_gr');
  const b = useMeter('comp2_gr');
  const norm = (value: number) => (finite(value) ? clamp01(value / 24) : 0);
  return (
    <span className="vp-mini-comp" aria-hidden="true">
      <span>
        <i style={{ width: `${norm(a) * 100}%` }} />
      </span>
      <span>
        <i style={{ width: `${norm(b) * 100}%` }} />
      </span>
    </span>
  );
}

function RideTrace({ compact = false }: { compact?: boolean }) {
  const gain = useMeter('ride_gain');
  const history = useRef<number[]>([]);
  if (finite(gain) && history.current[history.current.length - 1] !== gain) {
    history.current = [...history.current.slice(-95), gain];
  }

  const values = history.current;
  const height = compact ? 20 : 110;
  const mid = height / 2;
  const yFor = (value: number) => mid - Math.max(-24, Math.min(24, value)) * (mid / 24) * 0.9;
  const path = values
    .map((value, index) => {
      const x = values.length > 1 ? (index / (values.length - 1)) * 240 : 0;
      return `${index === 0 ? 'M' : 'L'}${x.toFixed(1)},${yFor(value).toFixed(1)}`;
    })
    .join(' ');

  return (
    <svg
      className="viz"
      viewBox={`0 0 240 ${height}`}
      preserveAspectRatio="none"
      role="img"
      aria-label="Ride gain history"
    >
      {[0.25, 0.75].map((fraction) => (
        <line
          key={fraction}
          className="viz-axis"
          x1="0"
          y1={height * fraction}
          x2="240"
          y2={height * fraction}
        />
      ))}
      <line className="viz-axis viz-zero" x1="0" y1={mid} x2="240" y2={mid} />
      <path className="viz-line" d={path || `M0,${mid} L240,${mid}`} />
    </svg>
  );
}

/**
 * Rider screen: input level, the level after the linked ride gain, the target
 * and the range the rider may move inside.
 */
function RideDisplay({ params }: { params: Params }) {
  const gainMeter = useMeter('ride_gain');
  const inL = useMeter('in.l');
  const inR = useMeter('in.r');
  const gain = finite(gainMeter) ? gainMeter : 0;
  const input = Math.max(finite(inL) ? inL : -60, finite(inR) ? inR : -60);
  const history = useRef<Array<{ input: number; gain: number }>>([]);
  const last = history.current[history.current.length - 1];
  if (!last || last.input !== input || last.gain !== gain) {
    history.current = [...history.current.slice(-95), { input, gain }];
  }

  const width = 320;
  const height = 118;
  const target = params['target']?.value ?? -18;
  const range = params['ride_range']?.value ?? 12;
  const mode = clamp(Math.round(params['ride_mode']?.value ?? 0), 0, 2);
  const detector = Math.round(params['ride_detector']?.value ?? 0) === 1 ? 'RMS' : 'PEAK';
  const bandTop = mode === 2 ? target : target + range;
  const bandBottom = mode === 0 ? target : target - range;
  const yFor = (db: number) => height - ((clamp(db, -60, 0) + 60) / 60) * height;
  const step = width / 95;

  const pointsFor = (pick: (entry: { input: number; gain: number }) => number) =>
    history.current.map(
      (entry, index) =>
        [width - (history.current.length - 1 - index) * step, yFor(pick(entry))] as [number, number],
    );
  const inputPoints = pointsFor((entry) => entry.input);
  const outputPoints = pointsFor((entry) => entry.input + entry.gain);
  const inputLine = smoothPath(inputPoints);
  const outputLine = smoothPath(outputPoints);
  const firstX = inputPoints[0]?.[0] ?? 0;
  const lastX = inputPoints[inputPoints.length - 1]?.[0] ?? width;
  const inputArea = inputPoints.length ? `${inputLine}L${lastX},${height}L${firstX},${height}Z` : '';
  const moveArea = outputPoints.length
    ? `${inputLine}${[...outputPoints]
        .reverse()
        .map(([x, y]) => `L${x.toFixed(1)},${y.toFixed(1)}`)
        .join('')}Z`
    : '';
  const outputDb = input + gain;

  const drag = useRef<{ kind: string; startY: number; target: number; range: number } | null>(null);
  const writeParamDb = (id: string, value: number) => {
    const p = params[id];
    if (!p) return;
    const span = p.max - p.min;
    send({ type: 'param.set', id, value: span > 0 ? clamp01((value - p.min) / span) : 0 });
  };
  const startDrag = (kind: string) => (event: React.PointerEvent<SVGRectElement>) => {
    event.preventDefault();
    try {
      event.currentTarget.setPointerCapture(event.pointerId);
    } catch {
      /* synthetic pointers have no capture */
    }
    drag.current = { kind, startY: event.clientY, target, range };
    send({ type: 'param.begin', id: 'target' });
    send({ type: 'param.begin', id: 'ride_range' });
  };
  const moveDrag = (event: React.PointerEvent<SVGRectElement>) => {
    const current = drag.current;
    if (!current) return;
    const rect = (event.currentTarget.ownerSVGElement ?? event.currentTarget).getBoundingClientRect();
    const deltaDb = ((event.clientY - current.startY) / Math.max(1, rect.height)) * 60;
    let nextTarget = current.target;
    let nextRange = current.range;
    if (current.kind === 'target') nextTarget = clamp(current.target - deltaDb, -24, 0);
    else if (current.kind === 'top') nextRange = clamp(current.range - deltaDb, 0, 24);
    else nextRange = clamp(current.range + deltaDb, 0, 24);
    writeParamDb('target', nextTarget);
    writeParamDb('ride_range', nextRange);
  };
  const endDrag = () => {
    if (!drag.current) return;
    drag.current = null;
    send({ type: 'param.end', id: 'target' });
    send({ type: 'param.end', id: 'ride_range' });
  };

  return (
    <div className="vp-ride-display">
      <div className="vp-ride-plot">
        <svg
          className="vp-ride-svg"
          viewBox={`0 0 ${width} ${height}`}
          preserveAspectRatio="none"
          role="img"
          aria-label="Rider input, output and target"
        >
          <defs>
            <linearGradient id="vpRideFill" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0" stopColor="var(--opk-text-low)" stopOpacity="0.22" />
              <stop offset="1" stopColor="var(--opk-text-low)" stopOpacity="0.02" />
            </linearGradient>
            <linearGradient id="vpRideMove" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0" stopColor="var(--opk-accent)" stopOpacity="0.08" />
              <stop offset="1" stopColor="var(--opk-accent)" stopOpacity="0.4" />
            </linearGradient>
          </defs>

          <rect
            className="vp-ride-range"
            x="0"
            y={yFor(bandTop)}
            width={width}
            height={Math.max(1, yFor(bandBottom) - yFor(bandTop))}
          />
          {[0, -12, -24, -36, -48, -60].map((db) => (
            <line key={db} className="vp-ride-grid" x1="0" y1={yFor(db)} x2={width} y2={yFor(db)} />
          ))}
          <line className="vp-ride-target" x1="0" y1={yFor(target)} x2={width} y2={yFor(target)} />

          {inputArea && <path className="vp-ride-input" d={inputArea} />}
          {moveArea && <path className="vp-ride-move" d={moveArea} />}
          <path className="vp-ride-out" d={outputLine || `M0,${height}L${width},${height}`} />
          <circle className="vp-ride-dot" cx={width} cy={yFor(outputDb)} r="3" />

          <rect className="vp-ride-handle" x="0" y={yFor(target) - 6} width={width} height="12" onPointerDown={startDrag('target')} onPointerMove={moveDrag} onPointerUp={endDrag} onPointerCancel={endDrag} />
          <rect className="vp-ride-handle" x="0" y={yFor(bandTop) - 6} width={width} height="12" onPointerDown={startDrag('top')} onPointerMove={moveDrag} onPointerUp={endDrag} onPointerCancel={endDrag} />
          <rect className="vp-ride-handle" x="0" y={yFor(bandBottom) - 6} width={width} height="12" onPointerDown={startDrag('bottom')} onPointerMove={moveDrag} onPointerUp={endDrag} onPointerCancel={endDrag} />
        </svg>

        <div className="vp-ride-scale" aria-hidden="true">
          {[0, -12, -24, -36, -48, -60].map((db) => (
            <span key={db} style={{ top: `${(yFor(db) / height) * 100}%` }}>
              {db}
            </span>
          ))}
        </div>
        <span className="vp-ride-target-label" style={{ top: `${(yFor(target) / height) * 100}%` }}>
          TARGET {target.toFixed(0)}
        </span>
      </div>

      <div className="vp-ride-readout">
        <span>IN {input.toFixed(1)} dBFS</span>
        <span>GAIN {gain >= 0 ? '+' : ''}{gain.toFixed(1)} dB</span>
        <span>OUT {outputDb.toFixed(1)} dBFS</span>
        <span>{['DOWN', 'BOTH', 'UP'][mode]} · {detector}</span>
      </div>
    </div>
  );
}

// Control position p maps to the first-order directivity a = (1 - p) / 2, so
// the bands are placed at the real directivity factors (0.875, 0.69, 0.56).
function patternName(pattern: number): string {
  if (pattern <= -0.75) return 'Figure-8';
  if (pattern <= -0.38) return 'Hypercardioid';
  if (pattern <= -0.12) return 'Supercardioid';
  if (pattern < 0.15) return 'Cardioid';
  if (pattern < 0.6) return 'Subcardioid';
  return 'Omni';
}

function PatternVisual({
  pattern,
  detailed = false,
  profile,
}: {
  pattern: number;
  detailed?: boolean;
  profile?: string;
}) {
  const capsule = profile ? MIC_CAPSULE[profile] : undefined;
  const alpha = 0.5 * (1 - Math.max(-1, Math.min(1, pattern)));
  const steps = 96;
  const points: string[] = [];
  for (let i = 0; i <= steps; i++) {
    const angle = (i / steps) * Math.PI * 2;
    const radius = Math.abs((1 - alpha) + alpha * Math.cos(angle));
    const x = 50 + Math.sin(angle) * radius * 42;
    const y = 50 + Math.cos(angle) * radius * 42;
    points.push(`${i === 0 ? 'M' : 'L'}${x.toFixed(1)},${y.toFixed(1)}`);
  }

  return (
    <svg className="viz" viewBox="0 0 100 100" role="img" aria-label="Polar pattern">
      {[0.25, 0.5, 0.75, 1].map((ring) => (
        <circle key={ring} className="viz-axis" cx="50" cy="50" r={42 * ring} fill="none" />
      ))}
      {Array.from({ length: 12 }, (_, index) => {
        const angle = (index / 12) * Math.PI * 2;
        return (
          <line
            key={index}
            className="viz-axis"
            x1={50 + Math.sin(angle) * 4}
            y1={50 + Math.cos(angle) * 4}
            x2={50 + Math.sin(angle) * 42}
            y2={50 + Math.cos(angle) * 42}
          />
        );
      })}
      <path className="viz-line" d={points.join(' ')} />
      <path className="viz-fill-pattern" d={`${points.join(' ')} Z`} />
      {capsule && (
        <g className="vp-capsule">
          <circle className="vp-capsule-plate" cx="50" cy="50" r="9" />
          {Array.from({ length: 6 }, (_, index) => {
            const angle = (index / 6) * Math.PI * 2;
            return (
              <circle
                key={index}
                className="vp-capsule-hole"
                cx={50 + Math.cos(angle) * 4.5}
                cy={50 + Math.sin(angle) * 4.5}
                r="1"
              />
            );
          })}
          {capsule.kind === 'ribbon' ? (
            <>
              <rect className="vp-capsule-ribbon" x="47.5" y="34" width="5" height="32" rx="2.5" />
              {[38, 42, 46, 50, 54, 58, 62].map((y) => (
                <line key={y} className="vp-capsule-fold" x1="47.5" y1={y} x2="52.5" y2={y} />
              ))}
            </>
          ) : capsule.kind === 'dynamic' ? (
            <>
              <circle className="vp-capsule-coil" cx="50" cy="50" r="10" />
              <circle className="vp-capsule-dome" cx="50" cy="50" r="5" />
            </>
          ) : (
            <>
              <path className={`vp-capsule-dia is-${capsule.material}`} d="M50 26 A24 24 0 0 1 50 74" />
              {capsule.kind === 'dual' && (
                <path className={`vp-capsule-dia is-${capsule.material}`} d="M50 26 A24 24 0 0 0 50 74" opacity="0.55" />
              )}
            </>
          )}
          <text className="vp-capsule-label" x="50" y="90" textAnchor="middle">
            {capsule.label}
          </text>
        </g>
      )}
      {detailed && (
        <>
          <text className="viz-label" x="50" y="8" textAnchor="middle">
            FRONT
          </text>
          <text className="viz-label" x="50" y="98" textAnchor="middle">
            REAR
          </text>
          <text className="viz-label" x="6" y="52">
            0 dB
          </text>
        </>
      )}
    </svg>
  );
}

/** Live preamp spectrum: the scope as heard, and after the preamp curve. */
function PreampSpectrum({ params }: { params: Params }) {
  const { frames, data } = useScope();
  const drive = (params['pre_char']?.value ?? 35) / 100;
  const h2 = (params['pre_h2']?.value ?? 0) / 100;
  const h3 = (params['pre_h3']?.value ?? 0) / 100;
  const trafo = (params['pre_trafo']?.value ?? 0) / 100;

  const shape = (x: number) => {
    const d = 1 + drive * 3;
    const s = Math.tanh(x * d) / Math.max(d, 0.001);
    let y = s + h2 * 0.8 * s * s + h3 * 1.2 * s * s * s;
    if (trafo > 0.01) y = Math.tanh(y * (1 + trafo * 4)) / Math.tanh(1 + trafo * 4);
    return y;
  };

  const dry = new Float32Array(frames);
  const wet = new Float32Array(frames);
  for (let i = 0; i < frames; i++) {
    const x = data[i * 2] ?? 0;
    dry[i] = x;
    wet[i] = shape(x);
  }
  const dryBins = magnitudeSpectrum(dry, 256);
  const wetBins = magnitudeSpectrum(wet, 256);

  const width = 240;
  const height = 22;
  const bands = 56;
  const points = (bins: Float32Array) =>
    Array.from({ length: bands }, (_, band) => {
      const from = Math.floor(Math.pow(bins.length, band / bands));
      const to = Math.max(from + 1, Math.floor(Math.pow(bins.length, (band + 1) / bands)));
      let magnitude = 0;
      for (let i = from; i < to && i < bins.length; i++) magnitude = Math.max(magnitude, bins[i]);
      const db = 20 * Math.log10(Math.max(magnitude, 1e-6));
      const level = Math.max(0, Math.min(1, (db + 72) / 72));
      return `${((band / (bands - 1)) * width).toFixed(1)},${(height - level * height).toFixed(1)}`;
    }).join(' ');

  return (
    <div className="vp-pre-live" aria-label="Preamp spectrum, original and shaped">
      <svg viewBox={`0 0 ${width} ${height}`} preserveAspectRatio="none" aria-hidden="true">
        <polygon className="vp-pre-live-dry" points={`0,${height} ${points(dryBins)} ${width},${height}`} />
        <polygon className="vp-pre-live-wet" points={`0,${height} ${points(wetBins)} ${width},${height}`} />
      </svg>
      <span className="vp-pre-live-legend">
        <i className="is-dry" aria-hidden="true" />IN
        <i className="is-wet" aria-hidden="true" />PREAMP
      </span>
    </div>
  );
}

function PreampWave({ drive, h2, h3, trafo }: { drive: number; h2: number; h3: number; trafo: number }) {
  const width = 120;
  const height = 48;
  const shape = (x: number) => {
    const d = 1 + drive * 3;
    const s = Math.tanh(x * d) / Math.max(d, 0.001);
    let y = s + h2 * 0.8 * s * s + h3 * 1.2 * s * s * s;
    if (trafo > 0.01) y = Math.tanh(y * (1 + trafo * 4)) / Math.tanh(1 + trafo * 4);
    return y;
  };
  const points = (fn: (x: number) => number) =>
    Array.from({ length: 61 }, (_, index) => {
      const x = -1 + (index / 60) * 2;
      return `${(((x + 1) / 2) * width).toFixed(1)},${(height / 2 - fn(x) * (height / 2 - 4)).toFixed(1)}`;
    }).join(' ');

  return (
    <svg
      className="vp-pre-wave"
      viewBox={`0 0 ${width} ${height}`}
      preserveAspectRatio="none"
      role="img"
      aria-label="Original and shaped waveform"
    >
      <line className="vp-pre-wave-axis" x1="0" y1={height / 2} x2={width} y2={height / 2} />
      <polyline className="vp-pre-wave-dry" points={points((x) => x)} />
      <polyline className="vp-pre-wave-wet" points={points(shape)} />
    </svg>
  );
}

function PreampCurve({ drive, h2, h3, trafo }: { drive: number; h2: number; h3: number; trafo: number }) {
  const d = 1 + drive * 3;
  const shape = (x: number) => {
    const s = Math.tanh(x * d) / Math.max(d, 0.001);
    return s + h2 * 0.8 * s * s + h3 * 1.2 * s * s * s;
  };
  const points: string[] = [];
  for (let i = 0; i <= 48; i++) {
    const x = -1 + (i / 48) * 2;
    const y = Math.max(-1.2, Math.min(1.2, shape(x * (1 + trafo * 0.5))));
    points.push(`${i === 0 ? 'M' : 'L'}${((x + 1) / 2) * 100},${50 - y * 38}`);
  }

  return (
    <svg className="viz" viewBox="0 0 100 100" role="img" aria-label="Saturation transfer curve">
      {[0.25, 0.75].map((fraction) => (
        <line
          key={fraction}
          className="viz-axis"
          x1={fraction * 100}
          y1="0"
          x2={fraction * 100}
          y2="100"
        />
      ))}
      <line className="viz-axis" x1="0" y1="50" x2="100" y2="50" />
      <line className="viz-axis" x1="50" y1="0" x2="50" y2="100" />
      <line className="viz-axis viz-axis-faint" x1="0" y1="0" x2="100" y2="100" />
      <path className="viz-line" d={points.join(' ')} />
    </svg>
  );
}

function PreampIllustration({ model }: { model: number }) {
  const is610 = model === 8;
  const is1073 = model === 9;
  const isTube = model === 3 || model === 4;
  const isTape = model === 5;
  const isIron = model === 2 || model === 6;
  const isConsole = model === 7;
  const name = ['CLEAN', 'WARM', 'IRON', 'TUBE', 'TUBE II', 'TAPE', 'TRANSFORMER', 'CONSOLE', '610', '1073'][model] ?? 'WARM';

  const knob = (cx: number, cy: number, r: number, marconi = false, angle = -32) => {
    const rad = (angle * Math.PI) / 180;
    return (
      <g key={`knob-${cx}-${cy}`}>
        {Array.from({ length: 16 }, (_, index) => {
          const a = (index / 16) * Math.PI * 2;
          return (
            <line
              key={index}
              className="vp-pre-art-knurl"
              x1={cx + Math.cos(a) * (r - 0.7)}
              y1={cy + Math.sin(a) * (r - 0.7)}
              x2={cx + Math.cos(a) * r}
              y2={cy + Math.sin(a) * r}
            />
          );
        })}
        <circle className="vp-pre-art-knob-shadow" cx={cx} cy={cy + r * 0.16} r={r} />
        <circle className={`vp-pre-art-knob${marconi ? ' is-marconi' : ''}`} cx={cx} cy={cy} r={r} />
        <circle className="vp-pre-art-knob-shine" cx={cx - r * 0.3} cy={cy - r * 0.32} r={r * 0.4} />
        <circle className="vp-pre-art-knob-hub" cx={cx} cy={cy} r={r * 0.58} />
        <line
          className="vp-pre-art-pointer"
          x1={cx}
          y1={cy}
          x2={cx + Math.sin(rad) * r * 0.78}
          y2={cy - Math.cos(rad) * r * 0.78}
        />
      </g>
    );
  };

  return (
    <svg
      className="vp-preamp-art"
      viewBox="0 0 260 110"
      role="img"
      aria-label={`${name} preamp illustration`}
    >
      <defs>
        <linearGradient id="vpPrePlate" x1="0" y1="0" x2="0" y2="1">
          <stop offset="0" stopColor="rgba(255,255,255,0.09)" />
          <stop offset="0.24" stopColor="rgba(255,255,255,0.01)" />
          <stop offset="1" stopColor="rgba(0,0,0,0.24)" />
        </linearGradient>
        <radialGradient id="vpPreKnob" cx="0.36" cy="0.3" r="0.8">
          <stop offset="0" stopColor="#5a5f68" />
          <stop offset="0.55" stopColor="#2c3037" />
          <stop offset="1" stopColor="#101216" />
        </radialGradient>
        <radialGradient id="vpPreKnobRed" cx="0.36" cy="0.3" r="0.8">
          <stop offset="0" stopColor="#d98a72" />
          <stop offset="0.55" stopColor="#a13f30" />
          <stop offset="1" stopColor="#40140f" />
        </radialGradient>
        <radialGradient id="vpPreVu" cx="0.5" cy="0.25" r="0.85">
          <stop offset="0" stopColor="#f6eccf" />
          <stop offset="0.7" stopColor="#ddcda4" />
          <stop offset="1" stopColor="#b8a271" />
        </radialGradient>
        <linearGradient id="vpPreGlass" x1="0" y1="0" x2="0" y2="1">
          <stop offset="0" stopColor="rgba(190,210,230,0.24)" />
          <stop offset="0.5" stopColor="rgba(120,140,165,0.08)" />
          <stop offset="1" stopColor="rgba(40,50,65,0.22)" />
        </linearGradient>
        <linearGradient id="vpPreCopper" x1="0" y1="0" x2="1" y2="1">
          <stop offset="0" stopColor="#e0a45f" />
          <stop offset="0.45" stopColor="#a75f2c" />
          <stop offset="1" stopColor="#4d2810" />
        </linearGradient>
      </defs>

      {/* chassis + faceplate */}
      <rect className="vp-pre-art-chassis" x="2" y="6" width="256" height="98" rx="7" />
      <rect className="vp-pre-art-plate" x="7" y="11" width="246" height="88" rx="4" />
      <rect x="7" y="11" width="246" height="88" rx="4" fill="url(#vpPrePlate)" />
      {[
        [14, 18],
        [246, 18],
        [14, 92],
        [246, 92],
      ].map(([x, y], index) => (
        <g key={index}>
          <circle className="vp-pre-art-screw" cx={x} cy={y} r="2.6" />
          <line className="vp-pre-art-screw-slot" x1={x - 1.6} y1={y} x2={x + 1.6} y2={y} />
        </g>
      ))}

      <text className="vp-pre-art-brand" x="18" y="26">
        VP-1
      </text>
      <text className="vp-pre-art-name" x="242" y="26" textAnchor="end">
        {name}
      </text>
      <line className="vp-pre-art-rule" x1="18" y1="31" x2="242" y2="31" />

      {is610 && (
        <>
          {knob(50, 62, 19, false, -38)}
          {knob(104, 62, 19, false, 42)}
          <g>
            <circle className="vp-pre-art-vu-face" cx="196" cy="58" r="27" />
            <path className="vp-pre-art-vu-red" d="M212,45 A23,23 0 0 1 216,73" />
            <path className="vp-pre-art-vu-arc" d="M176,73 A23,23 0 0 1 216,73" />
            {[-38, -22, -6, 10, 26, 42].map((deg) => {
              const rad = ((deg - 90) * Math.PI) / 180;
              return (
                <line
                  key={deg}
                  className={`vp-pre-art-vu-tick${deg > 10 ? ' is-hot' : ''}`}
                  x1={196 + Math.cos(rad) * 18}
                  y1={58 + Math.sin(rad) * 18}
                  x2={196 + Math.cos(rad) * 22}
                  y2={58 + Math.sin(rad) * 22}
                />
              );
            })}
            <line className="vp-pre-art-needle-shadow" x1="197.2" y1="58" x2="209.2" y2="40" />
            <line className="vp-pre-art-needle" x1="196" y1="58" x2="208" y2="40" />
            <circle className="vp-pre-art-vu-hub" cx="196" cy="58" r="2.4" />
            <ellipse className="vp-pre-art-vu-glass" cx="190" cy="45" rx="15" ry="8" />
            <text className="vp-pre-art-vu-text" x="196" y="76" textAnchor="middle">
              VU
            </text>
          </g>
          <rect className="vp-pre-art-toggle" x="38" y="86" width="18" height="6" rx="3" />
          <rect className="vp-pre-art-toggle" x="64" y="86" width="18" height="6" rx="3" />
          <rect className="vp-pre-art-toggle is-on" x="92" y="86" width="18" height="6" rx="3" />
        </>
      )}

      {is1073 && (
        <>
          {[42, 82, 122].map((cx) => knob(cx, 51, 11, cx === 42))}
          {[42, 82, 122].map((cx) => knob(cx, 80, 11, cx === 82))}
          <g>
            <rect className="vp-pre-art-vu-face" x="164" y="42" width="70" height="38" rx="2" />
            <path className="vp-pre-art-vu-arc" d="M172,72 A30,26 0 0 1 226,72" />
            {[-40, -20, 0, 20, 40].map((deg) => {
              const rad = ((deg - 90) * Math.PI) / 180;
              return (
                <line
                  key={deg}
                  className={`vp-pre-art-vu-tick${deg > 0 ? ' is-hot' : ''}`}
                  x1={199 + Math.cos(rad) * 22}
                  y1={72 + Math.sin(rad) * 22}
                  x2={199 + Math.cos(rad) * 26}
                  y2={72 + Math.sin(rad) * 26}
                />
              );
            })}
            <line className="vp-pre-art-needle" x1="199" y1="72" x2="211" y2="50" />
            <circle className="vp-pre-art-vu-hub" cx="199" cy="72" r="2.2" />
          </g>
          <rect className="vp-pre-art-toggle is-on" x="168" y="86" width="16" height="5" rx="2.5" />
          <rect className="vp-pre-art-toggle" x="190" y="86" width="16" height="5" rx="2.5" />
          <rect className="vp-pre-art-toggle" x="212" y="86" width="16" height="5" rx="2.5" />
        </>
      )}

      {isTube && (
        <>
          {knob(38, 64, 12)}
          {knob(72, 64, 12)}
          <g>
            <ellipse className="vp-pre-art-tube-glow" cx="128" cy="58" rx="22" ry="30" />
            <path className="vp-pre-art-tube-glass" d="M116 36 q12 -8 24 0 l3 30 q-2 12 -15 12 q-13 0 -15 -12 Z" />
            <rect className="vp-pre-art-tube-plate" x="121" y="42" width="14" height="24" rx="1.5" />
            <path className="vp-pre-art-filament" d="M128 68 v-10 l-4 -5 l8 -6 l-8 -5 l4 5" />
            <rect className="vp-pre-art-tube-base" x="119" y="76" width="18" height="7" rx="1.5" />
          </g>
          <rect className="vp-pre-art-vu-face" x="174" y="46" width="54" height="30" rx="2" />
          <path className="vp-pre-art-vu-arc" d="M181,70 A24,22 0 0 1 221,70" />
          <line className="vp-pre-art-needle" x1="201" y1="70" x2="212" y2="52" />
          <circle className="vp-pre-art-vu-hub" cx="201" cy="70" r="2" />
        </>
      )}

      {isTape && (
        <>
          {[52, 116].map((cx) => (
            <g key={cx}>
              <circle className="vp-pre-art-reel" cx={cx} cy="59" r="25" />
              <circle className="vp-pre-art-hub" cx={cx} cy="59" r="7" />
              {[0, 1, 2].map((spoke) => {
                const angle = (spoke / 3) * Math.PI * 2;
                return (
                  <line
                    key={spoke}
                    className="vp-pre-art-spoke"
                    x1={cx + Math.cos(angle) * 8}
                    y1={59 + Math.sin(angle) * 8}
                    x2={cx + Math.cos(angle) * 22}
                    y2={59 + Math.sin(angle) * 22}
                  />
                );
              })}
            </g>
          ))}
          <path className="vp-pre-art-tape-path" d="M52,34 C 80,22 92,24 116,34 M52,84 C 80,96 92,94 116,84" />
          <rect className="vp-pre-art-head-block" x="76" y="48" width="16" height="22" rx="2" />
          {knob(166, 64, 11)}
          {knob(196, 64, 11)}
          <rect className="vp-pre-art-vu-face" x="214" y="50" width="28" height="22" rx="2" />
          <line className="vp-pre-art-needle" x1="228" y1="70" x2="234" y2="56" />
        </>
      )}

      {isIron && (
        <>
          <g>
            <rect className="vp-pre-art-can" x="34" y="43" width="78" height="48" rx="3" />
            {Array.from({ length: 8 }, (_, line) => (
              <line
                key={line}
                className="vp-pre-art-lamination"
                x1="36"
                y1={46 + line * 5.6}
                x2="110"
                y2={46 + line * 5.6}
              />
            ))}
            <ellipse className="vp-pre-art-coil" cx="73" cy="67" rx="24" ry="17" />
            <ellipse className="vp-pre-art-coil-inner" cx="73" cy="67" rx="13" ry="9" />
            <line className="vp-pre-art-lead" x1="73" y1="43" x2="73" y2="33" />
            <line className="vp-pre-art-lead" x1="56" y1="91" x2="56" y2="100" />
            <line className="vp-pre-art-lead" x1="90" y1="91" x2="90" y2="100" />
          </g>
          {knob(138, 64, 12)}
          {knob(170, 64, 12)}
          <rect className="vp-pre-art-vu-face" x="196" y="46" width="46" height="30" rx="2" />
          <path className="vp-pre-art-vu-arc" d="M202,68 A20,18 0 0 1 236,68" />
          <line className="vp-pre-art-needle" x1="219" y1="68" x2="228" y2="52" />
          <circle className="vp-pre-art-vu-hub" cx="219" cy="68" r="2" />
        </>
      )}

      {isConsole && (
        <>
          {[0, 1, 2, 3, 4, 5].map((index) => (
            <g key={index}>
              <rect className="vp-pre-art-fader-track" x={34 + index * 22} y="42" width="3" height="46" rx="1.5" />
              <rect
                className="vp-pre-art-fader-cap"
                x={27 + index * 22}
                y={52 + index * 4}
                width="17"
                height="7"
                rx="2"
              />
            </g>
          ))}
          <rect className="vp-pre-art-vu-face" x="182" y="46" width="56" height="30" rx="2" />
          <path className="vp-pre-art-vu-arc" d="M189,70 A24,22 0 0 1 229,70" />
          <line className="vp-pre-art-needle" x1="209" y1="70" x2="220" y2="52" />
          <circle className="vp-pre-art-vu-hub" cx="209" cy="70" r="2" />
        </>
      )}

      {!is610 && !is1073 && !isTube && !isTape && !isIron && !isConsole && (
        <>
          {[46, 84, 122].map((cx) => knob(cx, 62, 13))}
          <rect className="vp-pre-art-vu-face" x="170" y="44" width="60" height="34" rx="2" />
          <path className="vp-pre-art-vu-arc" d="M178,72 A26,24 0 0 1 222,72" />
          <line className="vp-pre-art-needle" x1="200" y1="72" x2="212" y2="50" />
          <circle className="vp-pre-art-vu-hub" cx="200" cy="72" r="2.2" />
          <rect className="vp-pre-art-toggle is-on" x="36" y="88" width="18" height="5" rx="2.5" />
        </>
      )}

      <line className="vp-pre-art-accent" x1="18" y1="96" x2="242" y2="96" />
      <circle className="vp-pre-art-jewel-glow" cx="236" cy="90" r="6" />
      <circle className="vp-pre-art-led" cx="236" cy="90" r="2.2" />
    </svg>
  );
}

const MIC_TONES: Record<
  string,
  { hi: string; mid: string; lo: string; edge: string; mesh: string; glow: string }
> = {
  nickel: { hi: '#eae6dc', mid: '#a9a59b', lo: '#56534b', edge: '#201f1b', mesh: '#0e0e0c', glow: '#d8cfb8' },
  black: { hi: '#4a505a', mid: '#262b32', lo: '#101216', edge: '#07080a', mesh: '#050607', glow: '#9fb6cc' },
  gold: { hi: '#f0d89a', mid: '#c9a45e', lo: '#6e5122', edge: '#241a0a', mesh: '#100b05', glow: '#ffd88a' },
  copper: { hi: '#eec59b', mid: '#a96f44', lo: '#4f2f1e', edge: '#1c120c', mesh: '#0e0805', glow: '#ffb277' },
  sage: { hi: '#e5ebdf', mid: '#9aa88e', lo: '#48523f', edge: '#181d15', mesh: '#0a0d08', glow: '#c9e2b3' },
  violet: { hi: '#dcdaf0', mid: '#8f8bb8', lo: '#3f3c66', edge: '#141222', mesh: '#09080f', glow: '#bdb6ff' },
  steel: { hi: '#d3dfea', mid: '#82909e', lo: '#343d47', edge: '#11151a', mesh: '#080a0d', glow: '#a9c9e6' },
};

type MicShape = 'ldc' | 'ldcFlat' | 'sdc' | 'ribbon' | 'shotgun' | 'stick' | 'ball';

interface MicLook {
  shape: MicShape;
  tone: string;
  label: string;
  switches?: number;
  yoke?: boolean;
  slats?: boolean;
  // Proportions: every mic in a shape family still gets its own body.
  headRx?: number;
  headRy?: number;
  headW?: number;
  headH?: number;
  headLen?: number;
  bodyW?: number;
  bodyLen?: number;
  mount?: 'shock' | 'yoke' | 'clip';
  head?: 'ellipse' | 'dome' | 'cylinder' | 'taper';
  capsule?: 'gold' | 'nickel' | 'dual' | 'none';
  grille?: 'mesh' | 'bars' | 'rings';
  collar?: boolean;
}

// One row per real profile: silhouette, finish and the details that tell the
// models apart (switch banks, ribbon slats, shock mount).
const MIC_LOOKS: Record<string, MicLook> = {
  Neutral: { shape: 'ldc', tone: 'nickel', label: 'NEUTRAL', capsule: 'gold', grille: 'mesh' },
  'AKG C414': { shape: 'ldcFlat', tone: 'black', label: 'C414', switches: 4, mount: 'yoke', headRx: 32, headRy: 42, bodyW: 52, bodyLen: 74, capsule: 'gold', grille: 'bars' },
  'Coles 4038': { shape: 'ribbon', tone: 'copper', label: '4038', slats: true, yoke: true, headW: 60, headH: 78, bodyW: 58, bodyLen: 88 },
  'EV RE20': { shape: 'stick', tone: 'black', label: 'RE20', headW: 34, headH: 46, bodyW: 26, bodyLen: 124 },
  'Neumann U47 FET': { shape: 'ldc', tone: 'nickel', label: 'U47', switches: 2, headRx: 35, headRy: 46, bodyW: 64, bodyLen: 58, head: 'dome', capsule: 'dual', collar: true },
  'Neumann U87': { shape: 'ldc', tone: 'nickel', label: 'U87', switches: 3, headRx: 32, headRy: 43, bodyW: 58, bodyLen: 68, head: 'cylinder', capsule: 'gold', collar: true },
  'Rode K2': { shape: 'ldc', tone: 'gold', label: 'K2', switches: 1, headRx: 29, headRy: 40, bodyW: 50, bodyLen: 82, head: 'ellipse', capsule: 'dual', grille: 'rings' },
  'Rode NT2-A': { shape: 'ldc', tone: 'nickel', label: 'NT2-A', switches: 2, headRx: 31, headRy: 41, bodyW: 55, bodyLen: 72, head: 'ellipse', capsule: 'nickel', grille: 'mesh' },
  'Sennheiser MD441': { shape: 'stick', tone: 'black', label: 'MD441', switches: 1, headW: 26, headH: 62, bodyW: 18, bodyLen: 122 },
  'Shure SM57': { shape: 'stick', tone: 'black', label: 'SM57', headW: 30, headH: 34, bodyW: 32, bodyLen: 86 },
  'Shure SM58': { shape: 'ball', tone: 'black', label: 'SM58' },
  'Sony C-800G': { shape: 'ldc', tone: 'gold', label: 'C-800G', switches: 2, headRx: 27, headRy: 38, bodyW: 46, bodyLen: 80, head: 'taper', capsule: 'dual', grille: 'bars', collar: true },
};

/**
 * Symmetric mic body: straight top, optional taper, rounded bottom. Centred on
 * x = 70 so every silhouette stays balanced.
 */
function micBodyPath(top: number, width: number, length: number, taper = 3, round = 14): string {
  const half = width / 2;
  const bottom = top + length;
  const bottomHalf = Math.max(3, half - taper);
  const corner = Math.min(12, Math.max(2, bottomHalf * 0.6));
  const right = 70 + bottomHalf;
  const left = 70 - bottomHalf;
  return `M${70 - half} ${top} H${70 + half} L${right} ${bottom} Q${right} ${bottom + round} ${right - corner} ${bottom + round} H${left + corner} Q${left} ${bottom + round} ${left} ${bottom} Z`;
}

function MicIllustration({ profile }: { profile: string }) {
  const look: MicLook = MIC_LOOKS[profile] ?? MIC_LOOKS.Neutral;
  const finish = MIC_TONES[look.tone] ?? MIC_TONES.nickel;
  const shape = look.shape;
  const plateLabel = String(Math.max(1, Object.keys(MIC_LOOKS).indexOf(profile) + 1)).padStart(2, '0');
  const clipId = `vp-mic-clip-${shape}`;
  const headRx = look.headRx ?? 33;
  const headRy = look.headRy ?? 44;
  const bodyW = look.bodyW ?? 60;
  const bodyLen = look.bodyLen ?? 66;
  const mount = look.mount ?? (shape === 'ldcFlat' ? 'yoke' : 'shock');
  const headStyle = look.head ?? 'ellipse';
  const headOutline = (inset: number): string => {
    const rx = Math.max(4, headRx - inset);
    const ry = Math.max(8, headRy - inset);
    const cy = 62;
    if (headStyle === 'cylinder')
      return `M${70 - rx} ${cy + ry} V${cy} Q${70 - rx} ${cy - ry} 70 ${cy - ry} Q${70 + rx} ${cy - ry} ${70 + rx} ${cy} V${cy + ry} Z`;
    if (headStyle === 'dome')
      return `M${70 - rx} ${cy + ry} V${cy + ry * 0.35} Q${70 - rx} ${cy - ry} 70 ${cy - ry} Q${70 + rx} ${cy - ry} ${70 + rx} ${cy + ry * 0.35} V${cy + ry} Z`;
    if (headStyle === 'taper')
      return `M${70 - rx} ${cy + ry} L${70 - rx * 0.72} ${cy - ry} H${70 + rx * 0.72} L${70 + rx} ${cy + ry} Z`;
    return `M70 ${cy - ry} A${rx} ${ry} 0 0 1 70 ${cy + ry} A${rx} ${ry} 0 0 1 70 ${cy - ry} Z`;
  };
  const meshFill =
    look.grille === 'bars'
      ? 'url(#vpMicBars)'
      : look.grille === 'rings'
        ? 'url(#vpMicRings)'
        : 'url(#vpMicMesh)';
  // Short bodies get a stem down to the XLR tail instead of a floating gap.
  const stemTop =
    shape === 'ldc' || shape === 'ldcFlat'
      ? 102 + bodyLen + 16
      : shape === 'stick'
        ? 62 + (look.bodyLen ?? 118) + 14
        : shape === 'sdc'
          ? 14 + (look.headLen ?? 94) + (look.bodyLen ?? 88)
          : shape === 'shotgun'
            ? 10 + (look.headLen ?? 138) + (look.bodyLen ?? 64)
            : shape === 'ribbon'
              ? 18 + (look.headH ?? 86) + (look.bodyLen ?? 94)
              : shape === 'ball'
                ? 186
                : 198;
  const style = {
    '--mic-hi': finish.hi,
    '--mic-mid': finish.mid,
    '--mic-lo': finish.lo,
    '--mic-edge': finish.edge,
    '--mic-mesh': finish.mesh,
    '--mic-glow': finish.glow,
  } as CSSProperties;
  const switchRow = (y: number) => {
    const count = look.switches ?? 0;
    const start = 70 - (count * 10 - 4) / 2;
    return (
      <g>
        {Array.from({ length: count }, (_, index) => (
          <rect
            key={index}
            className="vp-mic-switch"
            x={start + index * 10}
            y={y}
            width="6"
            height="4"
            rx="1"
          />
        ))}
      </g>
    );
  };

  return (
    <svg
      className={`vp-mic-art is-${shape}`}
      viewBox="0 0 140 240"
      role="img"
      aria-label={`${profile} microphone`}
      style={style}
    >
      <title>{profile}</title>
      <defs>
        <linearGradient id="vpMicMetal" x1="0" y1="0" x2="1" y2="0">
          <stop offset="0" stopColor={finish.edge} />
          <stop offset="0.14" stopColor={finish.lo} />
          <stop offset="0.34" stopColor={finish.mid} />
          <stop offset="0.47" stopColor={finish.hi} />
          <stop offset="0.6" stopColor={finish.mid} />
          <stop offset="0.84" stopColor={finish.lo} />
          <stop offset="1" stopColor={finish.edge} />
        </linearGradient>
        <linearGradient id="vpMicMetalV" x1="0" y1="0" x2="0" y2="1">
          <stop offset="0" stopColor={finish.hi} />
          <stop offset="0.4" stopColor={finish.mid} />
          <stop offset="1" stopColor={finish.lo} />
        </linearGradient>
        <radialGradient id="vpMicCapsule" cx="0.42" cy="0.36" r="0.7">
          <stop offset="0" stopColor="#ffe9ac" />
          <stop offset="0.55" stopColor="#d6ad58" />
          <stop offset="1" stopColor="#71501d" />
        </radialGradient>
        <linearGradient id="vpMicRibbon" x1="0" y1="0" x2="0" y2="1">
          <stop offset="0" stopColor="#f0c8a0" />
          <stop offset="0.5" stopColor="#c28250" />
          <stop offset="1" stopColor="#6d4224" />
        </linearGradient>
        <pattern id="vpMicMesh" width="5" height="5" patternUnits="userSpaceOnUse">
          <circle cx="1.3" cy="1.3" r="0.85" fill={finish.mesh} opacity="0.9" />
          <circle cx="3.8" cy="3.8" r="0.85" fill={finish.mesh} opacity="0.9" />
        </pattern>
        <pattern id="vpMicSlats" width="4" height="7" patternUnits="userSpaceOnUse">
          <rect x="0" y="0" width="4" height="2.2" fill={finish.mesh} opacity="0.85" />
        </pattern>
        <pattern id="vpMicBars" width="4" height="5" patternUnits="userSpaceOnUse">
          <rect y="1" width="4" height="1" fill={finish.mesh} opacity="0.85" />
        </pattern>
        <pattern id="vpMicRings" width="6" height="6" patternUnits="userSpaceOnUse">
          <circle cx="3" cy="3" r="2" fill="none" stroke={finish.mesh} strokeWidth="0.7" opacity="0.85" />
        </pattern>
        <clipPath id={clipId}>
          {shape === 'ball' ? (
            <circle cx="70" cy="60" r="32" />
          ) : shape === 'ribbon' ? (
            <rect
              x={70 - (look.headW ?? 68) / 2 + 2}
              y="20"
              width={(look.headW ?? 68) - 4}
              height={(look.headH ?? 86) - 4}
              rx="9"
            />
          ) : shape === 'shotgun' ? (
            <rect
              x={70 - (look.headW ?? 22) / 2}
              y="12"
              width={look.headW ?? 22}
              height={(look.headLen ?? 138) - 6}
              rx={(look.headW ?? 22) / 2}
            />
          ) : shape === 'sdc' ? (
            <rect
              x={70 - (look.bodyW ?? 24) / 2}
              y="16"
              width={look.bodyW ?? 24}
              height={look.headLen ?? 94}
              rx={(look.bodyW ?? 24) / 2}
            />
          ) : shape === 'stick' ? (
            <rect
              x={70 - (look.headW ?? 36) / 2}
              y="14"
              width={look.headW ?? 36}
              height={look.headH ?? 50}
              rx="12"
            />
          ) : shape === 'ldcFlat' ? (
            <rect
              x={70 - headRx + 1}
              y={62 - headRy + 1}
              width={(headRx - 1) * 2}
              height={(headRy - 1) * 2}
              rx="14"
            />
          ) : (
            <path d={headOutline(1)} />
          )}
        </clipPath>
      </defs>

      {/* stand + cable */}
      <path className="vp-mic-mount" d="M70 6 v10 M48 232 h44 M70 222 v10" />
      <path className="vp-mic-cable" d="M70 236 q 0 8 14 10" />
      <circle className="vp-mic-mount-node" cx="70" cy="16" r="2.6" />

      {(shape === 'ldc' || shape === 'ldcFlat') && (
        <>
          {mount === 'shock' && (
            <>
              <path className="vp-mic-mount" d="M38 104 C 16 116, 14 168, 34 194 M102 104 C 124 116, 126 168, 106 194" />
              <circle className="vp-mic-mount-node" cx="34" cy="192" r="3" />
              <circle className="vp-mic-mount-node" cx="106" cy="192" r="3" />
              <path className="vp-mic-elastic" d="M34 118 C 24 144, 24 170, 34 190" />
              <path className="vp-mic-elastic" d="M106 118 C 116 144, 116 170, 106 190" />
            </>
          )}
          {mount === 'yoke' && (
            <>
              <path
                className="vp-mic-mount"
                d={`M${70 - headRx - 8} 72 v120 M${70 + headRx + 8} 72 v120 M${70 - headRx - 8} 192 h${(headRx + 8) * 2}`}
              />
              <circle className="vp-mic-mount-node" cx={70 - headRx - 8} cy="72" r="3" />
              <circle className="vp-mic-mount-node" cx={70 + headRx + 8} cy="72" r="3" />
            </>
          )}

          {shape === 'ldcFlat' ? (
            <rect
              className="vp-mic-shell"
              x={70 - headRx}
              y={62 - headRy}
              width={headRx * 2}
              height={headRy * 2}
              rx="16"
            />
          ) : (
            <path className="vp-mic-shell" d={headOutline(0)} />
          )}
          {shape === 'ldcFlat' ? (
            <rect
              className="vp-mic-grille"
              x={70 - headRx + 3}
              y={62 - headRy + 3}
              width={(headRx - 3) * 2}
              height={(headRy - 3) * 2}
              rx="14"
            />
          ) : (
            <path className="vp-mic-grille" d={headOutline(3)} />
          )}
          <g clipPath={`url(#${clipId})`}>
            <rect x={70 - headRx} y={62 - headRy} width={headRx * 2} height={headRy * 2} fill={meshFill} />
            {Array.from({ length: 5 }, (_, row) => 62 - headRy + 6 + row * ((headRy * 2 - 12) / 4)).map(
              (y) => (
                <line
                  key={y}
                  className="vp-mic-hoop"
                  x1={70 - headRx - 2}
                  y1={y}
                  x2={70 + headRx + 2}
                  y2={y}
                />
              ),
            )}
          </g>
          {shape === 'ldcFlat' ? (
            <rect
              className="vp-mic-ring"
              x={70 - headRx + 8}
              y={62 - headRy + 8}
              width={(headRx - 8) * 2}
              height={(headRy - 8) * 2}
              rx="12"
              fill="none"
            />
          ) : (
            <>
              <ellipse className="vp-mic-ring" cx="70" cy="62" rx={headRx - 7} ry={headRy - 8} fill="none" />
              <ellipse className="vp-mic-ring faint" cx="70" cy="62" rx={headRx - 12} ry={headRy - 14} fill="none" />
            </>
          )}

          {look.capsule !== 'none' && (
            <>
              {look.capsule === 'dual' ? (
                <>
                  <ellipse className="vp-mic-capsule" cx="65" cy="58" rx={Math.max(4, headRx * 0.26)} ry={Math.max(10, headRy * 0.5)} />
                  <ellipse className="vp-mic-capsule" cx="75" cy="58" rx={Math.max(4, headRx * 0.26)} ry={Math.max(10, headRy * 0.5)} />
                </>
              ) : (
                <ellipse
                  className={`vp-mic-capsule${look.capsule === 'nickel' ? ' is-nickel' : ''}`}
                  cx="70"
                  cy="58"
                  rx={Math.max(6, headRx * 0.36)}
                  ry={Math.max(12, headRy * 0.57)}
                />
              )}
              {[46, 53, 60, 67].map((y) => (
                <line key={y} className="vp-mic-capsule-line" x1={70 - headRx * 0.36} y1={y} x2={70 + headRx * 0.36} y2={y} />
              ))}
              <line className="vp-mic-capsule-line" x1="70" y1={58 - headRy * 0.57} x2="70" y2={58 + headRy * 0.57} />
            </>
          )}

          {look.collar && <rect className="vp-mic-collar" x={70 - bodyW / 2 - 2} y="96" width={bodyW + 4} height="10" rx="3" />}
          <path className="vp-mic-body" d={micBodyPath(102, bodyW, bodyLen, 0, 16)} />
          <rect className="vp-mic-band" x={70 - bodyW / 2} y="108" width={bodyW} height="4" rx="1.5" />
          <rect className="vp-mic-band thin" x={70 - bodyW / 2} y="116" width={bodyW} height="2" rx="1" />
          {switchRow(126)}
          <rect className="vp-mic-plate" x="52" y="140" width="36" height="16" rx="3" />
          <text className="vp-mic-plate-text" x="70" y="151" textAnchor="middle">
            {plateLabel}
          </text>
          <circle className="vp-mic-dot" cx="48" cy="166" r="2" />
          <circle className="vp-mic-dot" cx="92" cy="166" r="2" />
        </>
      )}

      {shape === 'ball' && (
        <>
          <circle className="vp-mic-shell" cx="70" cy="60" r="35" />
          <circle className="vp-mic-grille" cx="70" cy="60" r="32" />
          <g clipPath={`url(#${clipId})`}>
            <rect x="36" y="26" width="68" height="68" fill="url(#vpMicMesh)" />
          </g>
          <circle className="vp-mic-ring" cx="70" cy="60" r="24" fill="none" />
          <circle className="vp-mic-ring faint" cx="70" cy="60" r="15" fill="none" />

          <path className="vp-mic-body" d={micBodyPath(88, 50, 84, 4, 14)} />
          <rect className="vp-mic-band" x="45" y="96" width="50" height="5" rx="2" />
          <rect className="vp-mic-band thin" x="45" y="105" width="50" height="2" rx="1" />
          <rect className="vp-mic-switch" x="62" y="126" width="16" height="7" rx="3.5" />
          <rect className="vp-mic-plate" x="54" y="146" width="32" height="16" rx="3" />
          <text className="vp-mic-plate-text" x="70" y="157" textAnchor="middle">
            {plateLabel}
          </text>
        </>
      )}

      {shape === 'stick' &&
        (() => {
          const headW = look.headW ?? 36;
          const headH = look.headH ?? 50;
          const stickW = look.bodyW ?? 40;
          const stickLen = look.bodyLen ?? 118;
          return (
            <>
              <rect className="vp-mic-shell" x={70 - headW / 2} y="14" width={headW} height={headH} rx="12" />
              <rect className="vp-mic-grille" x={70 - headW / 2 + 3} y="17" width={headW - 6} height={headH - 6} rx="10" />
              <g clipPath={`url(#${clipId})`}>
                <rect x={70 - headW / 2 - 2} y="12" width={headW + 4} height={headH + 4} fill="url(#vpMicMesh)" />
                {Array.from({ length: 5 }, (_, row) => 20 + row * ((headH - 12) / 4)).map((y) => (
                  <line key={y} className="vp-mic-hoop" x1={70 - headW / 2} y1={y} x2={70 + headW / 2} y2={y} />
                ))}
              </g>
              <rect className="vp-mic-ring" x={70 - headW / 2 + 8} y="22" width={headW - 16} height={headH - 16} rx="8" fill="none" />

              <path className="vp-mic-body" d={micBodyPath(62, stickW, stickLen, 3, 14)} />
              <rect className="vp-mic-band" x={70 - stickW / 2} y="68" width={stickW} height="5" rx="2" />
              <rect className="vp-mic-band thin" x={70 - stickW / 2} y="77" width={stickW} height="2" rx="1" />
              {switchRow(136)}
              <rect className="vp-mic-plate" x="54" y="156" width="32" height="16" rx="3" />
              <text className="vp-mic-plate-text" x="70" y="167" textAnchor="middle">
                {plateLabel}
              </text>
            </>
          );
        })()}

      {shape === 'ribbon' &&
        (() => {
          const rbHeadW = look.headW ?? 68;
          const rbHeadH = look.headH ?? 86;
          const rbBodyW = look.bodyW ?? 64;
          const rbBodyLen = look.bodyLen ?? 94;
          const bodyTop = 18 + rbHeadH;
          return (
            <>
              {look.yoke && (
                <>
                  <path className="vp-mic-mount" d={`M${26} 56 v86 M${114} 56 v86 M26 142 h88`} />
                  <circle className="vp-mic-mount-node" cx="26" cy="56" r="3" />
                  <circle className="vp-mic-mount-node" cx="114" cy="56" r="3" />
                </>
              )}

              <rect className="vp-mic-shell" x={70 - rbHeadW / 2} y="18" width={rbHeadW} height={rbHeadH} rx="10" />
              <rect className="vp-mic-grille" x={70 - rbHeadW / 2 + 3} y="21" width={rbHeadW - 6} height={rbHeadH - 6} rx="8" />
              <g clipPath={`url(#${clipId})`}>
                <rect
                  x={70 - rbHeadW / 2}
                  y="20"
                  width={rbHeadW}
                  height={rbHeadH - 4}
                  fill={look.slats ? 'url(#vpMicSlats)' : 'url(#vpMicMesh)'}
                />
                <rect className="vp-mic-ribbon" x="66" y="28" width="8" height={Math.max(24, rbHeadH - 20)} rx="4" />
                {Array.from({ length: 7 }, (_, row) => 34 + row * ((rbHeadH - 24) / 6)).map((y) => (
                  <line key={y} className="vp-mic-ribbon-fold" x1="66" y1={y} x2="74" y2={y} />
                ))}
              </g>
              <rect className="vp-mic-ring" x={70 - rbHeadW / 2 + 9} y="27" width={rbHeadW - 18} height={rbHeadH - 18} rx="5" fill="none" />

              <rect className="vp-mic-body" x={70 - rbBodyW / 2} y={bodyTop} width={rbBodyW} height={rbBodyLen} rx="9" />
              {Array.from({ length: 5 }, (_, row) => bodyTop + 12 + row * 12).map((y) => (
                <rect key={y} className="vp-mic-vent" x={70 - (rbBodyW - 20) / 2} y={y} width={rbBodyW - 20} height="4" rx="2" />
              ))}
              <rect className="vp-mic-band" x={70 - rbBodyW / 2} y={bodyTop + 4} width={rbBodyW} height="4" rx="1.5" />
              <rect className="vp-mic-plate" x="52" y={bodyTop + 72} width="36" height="15" rx="3" />
              <text className="vp-mic-plate-text" x="70" y={bodyTop + 82} textAnchor="middle">
                {plateLabel}
              </text>
            </>
          );
        })()}

      {shape === 'sdc' &&
        (() => {
          const sdcW = look.bodyW ?? 24;
          const headLen = look.headLen ?? 94;
          const sdcBody = look.bodyLen ?? 88;
          const headTop = 14;
          const bodyTop = headTop + headLen;
          return (
            <>
              <rect className="vp-mic-shell" x={70 - (sdcW + 6) / 2} y={headTop} width={sdcW + 6} height={headLen} rx={(sdcW + 6) / 2} />
              <rect className="vp-mic-grille" x={70 - (sdcW + 6) / 2 + 3} y={headTop + 3} width={sdcW} height={headLen - 6} rx={sdcW / 2} />
              <g clipPath={`url(#${clipId})`}>
                {Array.from({ length: Math.max(4, Math.round(headLen / 7)) }, (_, row) => (
                  <line key={row} className="vp-mic-mesh" x1={70 - sdcW / 2} y1={headTop + 8 + row * 7} x2={70 + sdcW / 2} y2={headTop + 8 + row * 7} />
                ))}
              </g>
              <line className="vp-mic-ring" x1="70" y1={headTop + 8} x2="70" y2={bodyTop - 8} />
              <rect className="vp-mic-ring" x={70 - sdcW / 2 + 4} y={headTop + 10} width={sdcW - 8} height={headLen - 20} rx={(sdcW - 8) / 2} fill="none" />

              <rect className="vp-mic-body" x={70 - sdcW / 2} y={bodyTop} width={sdcW} height={sdcBody} rx="8" />
              <rect className="vp-mic-band" x={70 - sdcW / 2} y={bodyTop + 6} width={sdcW} height="4" rx="1.5" />
              <rect className="vp-mic-band thin" x={70 - sdcW / 2} y={bodyTop + 14} width={sdcW} height="2" rx="1" />
              <rect className="vp-mic-plate" x={70 - sdcW / 2} y={bodyTop + 32} width={sdcW} height="14" rx="2" />
              <text className="vp-mic-plate-text" x="70" y={bodyTop + 42} textAnchor="middle">
                {plateLabel}
              </text>
            </>
          );
        })()}

      {shape === 'shotgun' &&
        (() => {
          const tubeW = look.headW ?? 22;
          const tubeLen = look.headLen ?? 138;
          const sgBodyW = look.bodyW ?? 40;
          const sgBodyLen = look.bodyLen ?? 64;
          const bodyTop = 10 + tubeLen;
          return (
            <>
              <rect className="vp-mic-shell" x={70 - tubeW / 2} y="10" width={tubeW} height={tubeLen} rx={tubeW / 2} />
              <rect className="vp-mic-grille" x={70 - tubeW / 2 + 3} y="13" width={tubeW - 6} height={tubeLen - 6} rx={(tubeW - 6) / 2} />
              <g clipPath={`url(#${clipId})`}>
                {Array.from({ length: Math.round(tubeLen / 7) }, (_, row) => (
                  <line key={row} className="vp-mic-slot" x1={70 - tubeW / 2 + 2} y1={18 + row * 7} x2={70 + tubeW / 2 - 2} y2={18 + row * 7} />
                ))}
                {Array.from({ length: 5 }, (_, row) => (
                  <line key={`c${row}`} className="vp-mic-mesh" x1="70" y1={20 + row * 24} x2="70" y2={38 + row * 24} />
                ))}
              </g>
              <line className="vp-mic-ring" x1="70" y1="16" x2="70" y2={bodyTop - 6} />
              <rect className="vp-mic-ring" x={70 - (tubeW - 12) / 2} y="20" width={tubeW - 12} height={tubeLen - 18} rx={(tubeW - 12) / 2} fill="none" />

              <rect className="vp-mic-body" x={70 - sgBodyW / 2} y={bodyTop} width={sgBodyW} height={sgBodyLen} rx="8" />
              <rect className="vp-mic-band" x={70 - sgBodyW / 2} y={bodyTop + 6} width={sgBodyW} height="4" rx="1.5" />
              <rect className="vp-mic-switch" x={62} y={bodyTop + 20} width="16" height="6" rx="3" />
              <rect className="vp-mic-plate" x={54} y={bodyTop + 34} width="32" height="14" rx="2" />
              <text className="vp-mic-plate-text" x="70" y={bodyTop + 44} textAnchor="middle">
                {plateLabel}
              </text>
            </>
          );
        })()}

      {/* Head-base seam and body engraving, common hardware details */}
      {(shape === 'ldc' || shape === 'ldcFlat' || shape === 'stick') && (
        <rect
          className="vp-mic-seam"
          x={70 - (shape === 'stick' ? (look.headW ?? 36) / 2 : headRx)}
          y={shape === 'stick' ? 14 + (look.headH ?? 50) - 2 : 62 + headRy - 2}
          width={shape === 'stick' ? (look.headW ?? 36) : headRx * 2}
          height="3"
          rx="1.5"
        />
      )}
      <line className="vp-mic-engrave" x1="54" y1="190" x2="86" y2="190" />

      {/* XLR tail */}
      <rect className="vp-mic-collar" x="57" y="194" width="26" height="7" rx="2.5" />
      <circle className="vp-mic-dot" cx="70" cy="197.5" r="1.3" />
      {stemTop < 196 && (
        <rect className="vp-mic-stem" x="66.5" y={stemTop} width="7" height={198 - stemTop} rx="3" />
      )}
      <rect className="vp-mic-xlr" x="57" y="202" width="26" height="22" rx="4" />
      <circle className="vp-mic-port" cx="64" cy="213" r="2" />
      <circle className="vp-mic-port" cx="70" cy="213" r="2" />
      <circle className="vp-mic-port" cx="76" cy="213" r="2" />
      <rect className="vp-mic-xlr-collar" x="60" y="198" width="20" height="5" rx="2" />
    </svg>
  );
}

const RES_W = 320;
const RES_H = 150;
const RES_F_MIN = 20;
const RES_F_MAX = 20000;
const RES_DB_MIN = -84;
const RES_DB_MAX = 6;
const RES_LOG_SPAN = Math.log10(RES_F_MAX / RES_F_MIN);
const RES_SPECTRUM_BANDS = 96;

function resX(hz: number): number {
  const t = Math.log10(Math.max(RES_F_MIN, Math.min(RES_F_MAX, hz)) / RES_F_MIN) / RES_LOG_SPAN;
  return t * RES_W;
}

function resY(db: number): number {
  const t =
    (Math.max(RES_DB_MIN, Math.min(RES_DB_MAX, db)) - RES_DB_MIN) / (RES_DB_MAX - RES_DB_MIN);
  return RES_H - t * RES_H;
}

function resBandHz(index: number): number {
  return RES_F_MIN * Math.pow(RES_F_MAX / RES_F_MIN, (index + 0.5) / RES_SPECTRUM_BANDS);
}

/** Smoothed log-spaced spectrum of the output scope (fast attack, slow release). */
function useSpectrumBands(): number[] {
  const { frames, data } = useScope();
  const smoothed = useRef<number[]>(Array(RES_SPECTRUM_BANDS).fill(RES_DB_MIN));

  const left = new Float32Array(frames);
  for (let i = 0; i < frames; i++) left[i] = data[i * 2] ?? 0;
  const bins = magnitudeSpectrum(left, 256);

  const next = smoothed.current.slice();
  for (let band = 0; band < RES_SPECTRUM_BANDS; band++) {
    const from = Math.floor(Math.pow(bins.length, band / RES_SPECTRUM_BANDS));
    const to = Math.max(from + 1, Math.floor(Math.pow(bins.length, (band + 1) / RES_SPECTRUM_BANDS)));
    let magnitude = 0;
    for (let i = from; i < to && i < bins.length; i++) magnitude = Math.max(magnitude, bins[i]);
    const db = 20 * Math.log10(Math.max(magnitude, 1e-6));
    const previous = next[band];
    next[band] = db > previous ? previous + (db - previous) * 0.62 : previous + (db - previous) * 0.14;
  }
  smoothed.current = next;
  return next;
}

function spectrumDbAt(spectrum: number[], hz: number): number {
  if (spectrum.length === 0) return RES_DB_MIN;
  const t = Math.log10(Math.max(RES_F_MIN, Math.min(RES_F_MAX, hz)) / RES_F_MIN) / RES_LOG_SPAN;
  const position = t * (spectrum.length - 1);
  const index = Math.max(0, Math.min(spectrum.length - 2, Math.floor(position)));
  const fraction = position - index;
  return spectrum[index] * (1 - fraction) + spectrum[index + 1] * fraction;
}

/** Quadratic midpoint smoothing keeps the 96-point curves soft at any width. */
function smoothPath(points: Array<[number, number]>): string {
  if (points.length === 0) return '';
  const fmt = (value: number) => value.toFixed(1);
  if (points.length === 1) return `M${fmt(points[0][0])},${fmt(points[0][1])}`;
  let path = `M${fmt(points[0][0])},${fmt(points[0][1])}`;
  for (let index = 1; index < points.length - 1; index++) {
    const [x, y] = points[index];
    const [nx, ny] = points[index + 1];
    path += `Q${fmt(x)},${fmt(y)} ${fmt((x + nx) / 2)},${fmt((y + ny) / 2)}`;
  }
  const [lx, ly] = points[points.length - 1];
  return `${path}L${fmt(lx)},${fmt(ly)}`;
}

/**
 * The tracked resonances, read in one place. Subscribing to the band count
 * keeps the graph fresh even when no scope frame arrives.
 */
function useResonanceBands(): Array<{ hz: number; cut: number }> {
  useMeter('res_bands');
  const bands: Array<{ hz: number; cut: number }> = [];
  for (let index = 0; index < 12; index++) {
    const hz = meterValue(`res_f${index + 1}`);
    const cut = -meterValue(`res_c${index + 1}`);
    if (Number.isFinite(hz) && hz > 0 && Number.isFinite(cut) && cut > 0.05) {
      bands.push({ hz, cut: Math.min(24, cut) });
    }
  }
  return bands;
}

function ResonanceDisplay({
  params,
  bandCount,
  maxCut,
  mix,
}: {
  params: Params;
  bandCount: number;
  maxCut: number;
  mix: number;
}) {
  const spectrum = useSpectrumBands();
  const bands = useResonanceBands();
  const sharp = params['res_sharp']?.value ?? 6;
  const loParam = params['res_lo'];
  const hiParam = params['res_hi'];
  const lo = loParam?.value ?? 200;
  const hi = hiParam?.value ?? 12000;
  const drag = useRef<{ id: string; startX: number; startValue: number; param: ParamInfo } | null>(null);

  // The scope is the stage output, so the input is reconstructed by adding
  // the suppressor's bell-shaped attenuation back on top of it.
  const sigma = Math.max(0.05, 0.34 / Math.sqrt(Math.max(1, sharp)));
  // Do not lift a silent spectrum with the suppressor's bell shape: the graph
  // must stay at the floor when there is nothing to suppress.
  const signalPresent = spectrum.length > 0 && Math.max(...spectrum) > -72;
  const attenuation = spectrum.map((_, index) => {
    if (!signalPresent) return 0;
    const hz = resBandHz(index);
    let sum = 0;
    for (const band of bands) {
      const octaves = Math.log2(hz / band.hz);
      sum += band.cut * Math.exp(-0.5 * Math.pow(octaves / sigma, 2));
    }
    return Math.min(30, sum);
  });
  const inputEstimate = spectrum.map((db, index) => Math.min(RES_DB_MAX, db + attenuation[index]));
  const toPoints = (values: number[]) =>
    values.map((db, index) => [resX(resBandHz(index)), resY(db)] as [number, number]);
  const inputLine = smoothPath(toPoints(inputEstimate));
  const inputArea = `${inputLine}L${RES_W},${RES_H}L0,${RES_H}Z`;
  const outputLine = smoothPath(toPoints(spectrum));
  const removedArea = `${inputLine}${toPoints(spectrum)
    .reverse()
    .map(([x, y]) => `L${x.toFixed(1)},${y.toFixed(1)}`)
    .join('')}Z`;
  const axisLabels = [20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000];

  const rangeHandlers = (id: string, param: ParamInfo | undefined, value: number) => ({
    onPointerDown: (event: React.PointerEvent<SVGGElement>) => {
      if (!param) return;
      event.preventDefault();
      try {
        event.currentTarget.setPointerCapture?.(event.pointerId);
      } catch {
        /* synthetic pointers have no capture */
      }
      drag.current = { id, startX: event.clientX, startValue: value, param };
      send({ type: 'param.begin', id });
    },
    onPointerMove: (event: React.PointerEvent<SVGGElement>) => {
      const current = drag.current;
      if (!current || current.id !== id) return;
      const width = event.currentTarget.ownerSVGElement?.getBoundingClientRect().width ?? 1;
      const hz =
        current.startValue *
        Math.pow(RES_F_MAX / RES_F_MIN, (event.clientX - current.startX) / Math.max(1, width));
      const clamped = Math.max(current.param.min, Math.min(current.param.max, hz));
      const span = current.param.max - current.param.min;
      const normalized = span > 0 ? (clamped - current.param.min) / span : 0;
      send({ type: 'param.set', id, value: Math.max(0, Math.min(1, normalized)) });
    },
    onPointerUp: () => {
      if (!drag.current || drag.current.id !== id) return;
      drag.current = null;
      send({ type: 'param.end', id });
    },
    onPointerCancel: () => {
      if (!drag.current || drag.current.id !== id) return;
      drag.current = null;
      send({ type: 'param.end', id });
    },
  });

  return (
    <div className="vp-soothe">
      <div className="vp-soothe-plot">
        <svg
          className="vp-soothe-svg"
          viewBox={`0 0 ${RES_W} ${RES_H}`}
          preserveAspectRatio="none"
          role="img"
          aria-label="Resonance suppression against the full spectrum"
        >
          <defs>
            <linearGradient id="vpSootheFill" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0" stopColor="var(--opk-accent)" stopOpacity="0.34" />
              <stop offset="1" stopColor="var(--opk-accent)" stopOpacity="0.02" />
            </linearGradient>
            <linearGradient id="vpSootheCut" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0" stopColor="var(--opk-warn)" stopOpacity="0.16" />
              <stop offset="1" stopColor="var(--opk-warn)" stopOpacity="0.62" />
            </linearGradient>
          </defs>

          <rect
            className="vp-soothe-range"
            x={resX(lo)}
            y="0"
            width={Math.max(0, resX(hi) - resX(lo))}
            height={RES_H}
          />

          {[-60, -40, -20, 0].map((db) => (
            <line key={db} className="vp-soothe-grid" x1="0" y1={resY(db)} x2={RES_W} y2={resY(db)} />
          ))}
          {[100, 1000, 10000].map((hz) => (
            <line key={hz} className="vp-soothe-grid" x1={resX(hz)} y1="0" x2={resX(hz)} y2={RES_H} />
          ))}

          <path className="vp-soothe-area" d={inputArea} />
          <path className="vp-soothe-removed" d={removedArea} />
          <path className="vp-soothe-ghost" d={inputLine} />
          <path className="vp-soothe-line" d={outputLine || `M0,${RES_H}L${RES_W},${RES_H}`} />

          {signalPresent &&
            bands.map((band, index) => (
              <circle
                key={index}
                className="vp-soothe-band-node"
                cx={resX(band.hz)}
                cy={resY(spectrumDbAt(spectrum, band.hz))}
                r="1.9"
              />
            ))}

          {[
            { id: 'res_lo', param: loParam, value: lo, x: resX(lo), side: 'lo' },
            { id: 'res_hi', param: hiParam, value: hi, x: resX(hi), side: 'hi' },
          ].map((handle) => (
            <g
              key={handle.id}
              className={`vp-soothe-handle is-${handle.side}`}
              {...rangeHandlers(handle.id, handle.param, handle.value)}
            >
              <title>{`${handle.side === 'lo' ? 'Low' : 'High'} range edge - drag to move`}</title>
              <rect x={handle.x - 9} y="0" width="18" height={RES_H} fill="transparent" />
              <line className="vp-soothe-handle-line" x1={handle.x} y1="0" x2={handle.x} y2={RES_H} />
              <path className="vp-soothe-handle-cap" d={`M${handle.x - 6} 0h12l-6 8z`} />
            </g>
          ))}
        </svg>

        <div className="vp-soothe-db" aria-hidden="true">
          {[0, -20, -40, -60].map((db) => (
            <span key={db} style={{ top: `${(resY(db) / RES_H) * 100}%` }}>
              {db}
            </span>
          ))}
          <span className="vp-soothe-db-unit">dBFS</span>
        </div>
      </div>

      <div className="vp-soothe-axis" aria-hidden="true">
        {axisLabels.map((hz, index) => (
          <span
            key={hz}
            className={index === 0 ? 'is-first' : index === axisLabels.length - 1 ? 'is-last' : ''}
            style={{ left: `${(resX(hz) / RES_W) * 100}%` }}
          >
            {hz >= 1000 ? `${hz / 1000}k` : hz}
          </span>
        ))}
      </div>

      <div className="vp-soothe-legend">
        <span className="vp-soothe-key is-spectrum">Spectrum</span>
        <span className="vp-soothe-key is-cut">Suppression</span>
        <span className="vp-soothe-key is-output">Output</span>
        <span className="vp-soothe-stat">{bandCount} bands</span>
        <span className="vp-soothe-stat">max {maxCut.toFixed(1)} dB</span>
        <span className="vp-soothe-stat">mix {Math.round(mix)}%</span>
        <span className="vp-soothe-range-readout">
          range {Math.round(lo)}-{Math.round(hi)} Hz
        </span>
      </div>
    </div>
  );
}

/** Slow-rise, fast-fall minimum tracker: the visual noise floor. */
function useNoiseFloor(spectrum: number[]): number[] {
  const tracked = useRef<number[]>([]);
  if (tracked.current.length !== spectrum.length) tracked.current = spectrum.slice();
  const next = tracked.current.slice();
  for (let index = 0; index < spectrum.length; index++) {
    const target = spectrum[index];
    const current = next[index];
    next[index] =
      target < current ? current + (target - current) * 0.3 : current + (target - current) * 0.006;
  }
  tracked.current = next;
  return next;
}

function NoiseDisplay({ amount, floorPercent }: { amount: number; floorPercent: number }) {
  const spectrum = useSpectrumBands();
  const floor = useNoiseFloor(spectrum);
  // With no signal there is nothing to gate: keep the residual on the spectrum
  // and never let the tracked floor sit above it.
  const signalPresent = spectrum.length > 0 && Math.max(...spectrum) > -72;
  const keep = signalPresent ? 1 - clamp01(amount / 100) : 1;
  const shownFloor = floor.map((fl, index) => Math.min(fl, spectrum[index]));
  const residual = spectrum.map((db, index) => {
    const fl = Math.min(shownFloor[index], db);
    return fl + (db - fl) * keep;
  });
  const toPoints = (values: number[]) =>
    values.map((db, index) => [resX(resBandHz(index)), resY(db)] as [number, number]);
  const spectrumLine = smoothPath(toPoints(spectrum));
  const spectrumArea = `${spectrumLine}L${RES_W},${RES_H}L0,${RES_H}Z`;
  const floorLine = smoothPath(toPoints(shownFloor));
  const residualLine = smoothPath(toPoints(residual));
  const reductionArea = `${spectrumLine}${toPoints(residual)
    .reverse()
    .map(([x, y]) => `L${x.toFixed(1)},${y.toFixed(1)}`)
    .join('')}Z`;
  const loudest = spectrum.reduce((best, db, index) => (db > spectrum[best] ? index : best), 0);
  const floorDb = Math.max(RES_DB_MIN, shownFloor[loudest] ?? RES_DB_MIN);
  const floorText = floorDb <= RES_DB_MIN + 1 ? '-inf' : `${floorDb.toFixed(1)} dB`;
  const axisLabels = [20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000];

  return (
    <div className="vp-soothe vp-noise-graph">
      <div className="vp-soothe-plot">
        <svg
          className="vp-soothe-svg"
          viewBox={`0 0 ${RES_W} ${RES_H}`}
          preserveAspectRatio="none"
          role="img"
          aria-label="Noise reduction against the live spectrum"
        >
          <defs>
            <linearGradient id="vpNoiseFill" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0" stopColor="var(--opk-accent)" stopOpacity="0.26" />
              <stop offset="1" stopColor="var(--opk-accent)" stopOpacity="0.02" />
            </linearGradient>
            <linearGradient id="vpNoiseCut" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0" stopColor="var(--opk-mod)" stopOpacity="0.08" />
              <stop offset="1" stopColor="var(--opk-mod)" stopOpacity="0.5" />
            </linearGradient>
          </defs>

          {[-60, -40, -20, 0].map((db) => (
            <line key={db} className="vp-soothe-grid" x1="0" y1={resY(db)} x2={RES_W} y2={resY(db)} />
          ))}
          {[100, 1000, 10000].map((hz) => (
            <line key={hz} className="vp-soothe-grid" x1={resX(hz)} y1="0" x2={resX(hz)} y2={RES_H} />
          ))}

          <path className="vp-noise-area" d={spectrumArea} />
          <path className="vp-noise-reduction" d={reductionArea} />
          <path className="vp-noise-floor" d={floorLine} />
          <path className="vp-noise-residual" d={residualLine} />
        </svg>

        <div className="vp-soothe-db" aria-hidden="true">
          {[0, -20, -40, -60].map((db) => (
            <span key={db} style={{ top: `${(resY(db) / RES_H) * 100}%` }}>
              {db}
            </span>
          ))}
          <span className="vp-soothe-db-unit">dBFS</span>
        </div>
      </div>

      <div className="vp-soothe-axis" aria-hidden="true">
        {axisLabels.map((hz, index) => (
          <span
            key={hz}
            className={index === 0 ? 'is-first' : index === axisLabels.length - 1 ? 'is-last' : ''}
            style={{ left: `${(resX(hz) / RES_W) * 100}%` }}
          >
            {hz >= 1000 ? `${hz / 1000}k` : hz}
          </span>
        ))}
      </div>

      <div className="vp-soothe-legend">
        <span className="vp-soothe-key is-spectrum">Spectrum</span>
        <span className="vp-soothe-key is-floor">Noise floor</span>
        <span className="vp-soothe-key is-reduction">Reduction</span>
        <span className="vp-soothe-stat">amount {Math.round(amount)}%</span>
        <span className="vp-soothe-stat">residual {Math.round(floorPercent)}%</span>
        <span className="vp-soothe-range-readout">est. floor {floorText}</span>
      </div>
    </div>
  );
}

function MiniVisual({ stage, params }: { stage: StageDef; params: Params }) {  switch (stage.hero) {
    case 'response':
      return <Response />;
    case 'spectrum':
      return <Spectrum />;
    case 'sphere':
      return <PatternVisual pattern={params['mic_pattern']?.value ?? 0} />;
    case 'hardware':
      return (
        <PreampCurve
          drive={(params['pre_char']?.value ?? 35) / 100}
          h2={(params['pre_h2']?.value ?? 0) / 100}
          h3={(params['pre_h3']?.value ?? 0) / 100}
          trafo={(params['pre_trafo']?.value ?? 0) / 100}
        />
      );
    case 'resonance':
      return <MiniResonance />;
    case 'trace':
      return <RideTrace compact />;
    case 'compress':
      return <MiniCompression />;
    case 'meters':
    default:
      return <MiniLevels />;
  }
}

// ------------------------------------------------------------------ chain --

const stageIcon = (paths: ReactNode) => (
  <svg className="vp-stage-icon" viewBox="0 0 16 16" aria-hidden="true">
    <g fill="none" stroke="currentColor" strokeWidth="1.2" strokeLinecap="round" strokeLinejoin="round">
      {paths}
    </g>
  </svg>
);

const STAGE_GLYPH: Record<string, ReactNode> = {
  mic: stageIcon(
    <>
      <rect x="5.5" y="1.5" width="5" height="8" rx="2.5" />
      <path d="M3.5 8.5a4.5 4.5 0 0 0 9 0M8 13v2M5.5 15h5" />
    </>,
  ),
  preamp: stageIcon(
    <>
      <circle cx="8" cy="6.5" r="4" />
      <path d="M6 3.5v6M10 3.5v6M8 10.5V14M5 14h6" />
    </>,
  ),
  filter: stageIcon(
    <>
      <path d="M4 2.5v11M8 2.5v11M12 2.5v11" />
      <circle cx="4" cy="6" r="1.4" />
      <circle cx="8" cy="10" r="1.4" />
      <circle cx="12" cy="5" r="1.4" />
    </>,
  ),
  noise: stageIcon(
    <>
      <path d="M1 8h2l1.4-4.5 2 9 2-11 2 8.5L12 8h3" />
      <path d="M1 12.5h14" strokeDasharray="2 2" opacity=".6" />
    </>,
  ),
  gain: stageIcon(
    <>
      <path d="M2 13 8 3l6 10" />
      <path d="M4.5 13h7" />
    </>,
  ),
  resonance: stageIcon(
    <>
      <path d="M1 13c3 0 3-10 7-10s4 10 7 10" />
      <path d="M1 13h14" opacity=".5" />
    </>,
  ),
  ride: stageIcon(
    <>
      <path d="M1 11c3 0 3-6 7-6s4 6 7 6" />
      <path d="M1 7h14" strokeDasharray="2 2" opacity=".6" />
    </>,
  ),
  comp: stageIcon(
    <>
      <path d="M2 8h3.5M10.5 8H14" />
      <path d="M5.5 4.5 9 8l-3.5 3.5M10.5 4.5 7 8l3.5 3.5" />
    </>,
  ),
};

function stageLed(stage: StageDef, params: Params): boolean {
  const on = (id: string) => (params[id]?.normalized ?? 0) >= 0.5;
  switch (stage.id) {
    case 'gain':
      return on('in_auto') || on('pad');
    case 'filter':
      return Array.from({ length: 8 }, (_, index) => on(`eq${index + 1}_on`)).some(Boolean);
    case 'noise':
      return on('nr');
    case 'mic':
      return on('mic_on');
    case 'preamp':
      return (params['pre_char']?.value ?? 0) > 0.5;
    case 'resonance':
      return on('res_on');
    case 'ride':
      return on('ride');
    case 'comp':
      return on('comp1_on') || on('comp2_on');
    default:
      return false;
  }
}

function ChainCard({
  stage,
  index,
  active,
  params,
  onSelect,
}: {
  stage: StageDef;
  index: number;
  active: boolean;
  params: Params;
  onSelect: () => void;
}) {
  const led = stageLed(stage, params);
  return (
    <button
      type="button"
      className={`vp-card${active ? ' is-active' : ''}`}
      aria-pressed={active}
      onClick={onSelect}
    >
      <span className="vp-card-head">
        {STAGE_GLYPH[stage.id]}
        <span className="vp-card-number">{String(index + 1).padStart(2, '0')}</span>
        <span className="vp-card-label">{stage.label}</span>
        <span className={`vp-led${led ? ' is-on' : ''}`} />
      </span>
      <span className="vp-card-mini">
        <MiniVisual stage={stage} params={params} />
      </span>
    </button>
  );
}

// ----------------------------------------------------------------- screens --

const GAIN_W = 320;
const GAIN_H = 116;
const GAIN_DB_MIN = -60;

/**
 * Input level against the optimal staging line: a rolling trace, the target
 * line and a ±3 dB corridor where the stage is already sitting well.
 */
function GainDisplay({
  target,
  auto,
  gainDb,
}: {
  target: number;
  auto: boolean;
  gainDb: number;
}) {
  const level = useMeter('stage_level');
  const current = finite(level) ? clamp(level, GAIN_DB_MIN, 0) : GAIN_DB_MIN;
  const history = useRef<number[]>([]);
  if (history.current[history.current.length - 1] !== current) {
    history.current = [...history.current.slice(-95), current];
  }

  const y = (db: number) => GAIN_H - ((clamp(db, GAIN_DB_MIN, 0) - GAIN_DB_MIN) / -GAIN_DB_MIN) * GAIN_H;
  const step = GAIN_W / 95;
  const points = history.current.map(
    (db, index) => [GAIN_W - (history.current.length - 1 - index) * step, y(db)] as [number, number],
  );
  const line = smoothPath(points);
  const area =
    points.length > 0
      ? `${line}L${points[points.length - 1][0].toFixed(1)},${GAIN_H}L${points[0][0].toFixed(1)},${GAIN_H}Z`
      : '';
  const targetY = y(target);
  const error = current - target;
  const optimal = Math.abs(error) <= 3;

  return (
    <div className="vp-gain-display">
      <div className="vp-gain-plot">
        <svg
          className="vp-gain-svg"
          viewBox={`0 0 ${GAIN_W} ${GAIN_H}`}
          preserveAspectRatio="none"
          role="img"
          aria-label="Input level against the optimal staging line"
        >
          <defs>
            <linearGradient id="vpGainFill" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0" stopColor="var(--opk-accent)" stopOpacity="0.3" />
              <stop offset="1" stopColor="var(--opk-accent)" stopOpacity="0.02" />
            </linearGradient>
            <linearGradient id="vpGainOk" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0" stopColor="var(--opk-ok)" stopOpacity="0.16" />
              <stop offset="1" stopColor="var(--opk-ok)" stopOpacity="0.03" />
            </linearGradient>
          </defs>

          {[0, -12, -24, -36, -48, -60].map((db) => (
            <line key={db} className="vp-gain-grid" x1="0" y1={y(db)} x2={GAIN_W} y2={y(db)} />
          ))}

          <rect
            className="vp-gain-corridor"
            x="0"
            y={y(target + 3)}
            width={GAIN_W}
            height={Math.max(1, y(target - 3) - y(target + 3))}
          />
          <line className="vp-gain-target" x1="0" y1={targetY} x2={GAIN_W} y2={targetY} />

          {area && <path className="vp-gain-area" d={area} />}
          <path
            className="vp-gain-line"
            d={line || `M0,${GAIN_H}L${GAIN_W},${GAIN_H}`}
          />
          <circle
            className={`vp-gain-dot${optimal ? ' is-ok' : ' is-off'}`}
            cx={GAIN_W}
            cy={y(current)}
            r="3"
          />
        </svg>

        <div className="vp-gain-scale" aria-hidden="true">
          {[0, -12, -24, -36, -48, -60].map((db) => (
            <span key={db} style={{ top: `${(y(db) / GAIN_H) * 100}%` }}>
              {db}
            </span>
          ))}
        </div>
        <span
          className="vp-gain-target-label"
          style={{ top: `${(targetY / GAIN_H) * 100}%` }}
        >
          OPTIMAL {target.toFixed(0)}
        </span>
      </div>

      <div className="vp-gain-readout">
        <span>LEVEL {current.toFixed(1)} dBFS</span>
        <span className={optimal ? 'is-ok' : 'is-off'}>
          {error >= 0 ? '+' : ''}
          {error.toFixed(1)} dB {error >= 0 ? 'over' : 'under'}
        </span>
        <span>{auto ? 'AUTO STAGE' : `TRIM ${gainDb >= 0 ? '+' : ''}${gainDb.toFixed(1)} dB`}</span>
      </div>
    </div>
  );
}

function HLevel({ id, label }: { id: string; label: string }) {
  const value = useMeter(id);
  const db = finite(value) ? clamp(value, -60, 6) : -60;
  const pct = ((db + 60) / 66) * 100;
  return (
    <span className="vp-hlevel" role="img" aria-label={`${label} ${db.toFixed(1)} dB`}>
      <span className="vp-hlevel-label">{label}</span>
      <span className="vp-hlevel-track">
        <span className="vp-hlevel-fill" style={{ width: `${pct}%` }} />
      </span>
      <span className="vp-hlevel-value">{db <= -59.5 ? '-inf' : db.toFixed(1)}</span>
    </span>
  );
}

function GainScreen({ stage, params }: { stage: StageDef; params: Params }) {
  return (
    <section className="vp-screen" aria-label="Gain staging">
      <header className="vp-screen-head">
        <h2>Gain staging</h2>
        <span>Stage the level into the back half of the chain.</span>
        <div className="vp-screen-head-right">
          <SectionPresets stage={stage} params={params} />
        </div>
      </header>
      <div className="vp-screen-body">
        <div className="vp-hero vp-hero-graph">
          <GainDisplay
            target={params['stage_target']?.value ?? -18}
            auto={(params['in_auto']?.normalized ?? 0) >= 0.5}
            gainDb={(params['gain']?.value ?? 0) + ((params['pad']?.normalized ?? 0) >= 0.5 ? 20 : 0)}
          />
        </div>
        <div className="vp-primary">
          <Knob param={params['gain']} size="lg" />
        </div>
      </div>
      <div className="vp-gain-controls">
        {params['pad'] && <Toggle param={params['pad']} />}
        {params['in_auto'] && <Toggle param={params['in_auto']} />}
        {params['stage_target'] && <Knob param={params['stage_target']} size="sm" />}
        {params['out_trim'] && <Knob param={params['out_trim']} size="sm" />}
        <div className="vp-gain-meters">
          <HLevel id="in.l" label="IN" />
          <HLevel id="out.l" label="OUT" />
        </div>
      </div>
    </section>
  );
}

const COMP_MODELS = ['1176', '2A', '3A', '1B', '670', 'Mu', 'SGB', '160', '2500', '33609'];
const COMP_FAMILY = ['FET', 'OPTO', 'OPTO', 'OPTO', 'VARI-MU', 'VARI-MU', 'VCA', 'VCA', 'VCA', 'DIODE'];
// Hardware-style names and panel order for each model's control set.
const COMP_CONTROLS: Record<number, { order: string[]; labels: Record<string, string> }> = {
  0: { order: ['threshold', 'attack', 'release', 'ratio', 'makeup', 'knee', 'mix'], labels: { threshold: 'Input', ratio: 'Ratio', makeup: 'Output' } },
  1: { order: ['threshold', 'makeup', 'ratio', 'attack', 'release', 'knee', 'mix'], labels: { threshold: 'Peak Red', makeup: 'Gain' } },
  2: { order: ['threshold', 'makeup', 'ratio', 'attack', 'release', 'knee', 'mix'], labels: { threshold: 'Peak Red', makeup: 'Gain' } },
  3: { order: ['threshold', 'ratio', 'attack', 'release', 'makeup', 'knee', 'mix'], labels: { makeup: 'Gain' } },
  4: { order: ['threshold', 'ratio', 'attack', 'release', 'makeup', 'knee', 'mix'], labels: { makeup: 'Output' } },
  5: { order: ['threshold', 'ratio', 'attack', 'release', 'makeup', 'knee', 'mix'], labels: { makeup: 'Output' } },
  6: { order: ['threshold', 'ratio', 'attack', 'release', 'makeup', 'knee', 'mix'], labels: { makeup: 'Makeup' } },
  7: { order: ['threshold', 'ratio', 'makeup', 'attack', 'release', 'knee', 'mix'], labels: { ratio: 'Comp', makeup: 'Output' } },
  8: { order: ['threshold', 'ratio', 'attack', 'release', 'knee', 'makeup', 'mix'], labels: { knee: 'Thrust', makeup: 'Output' } },
  9: { order: ['threshold', 'ratio', 'attack', 'release', 'makeup', 'knee', 'mix'], labels: { makeup: 'Makeup' } },
};
// How many of the ordered controls sit on the front panel by default; the
// rest stay reachable under the "+N" disclosure.
const COMP_VISIBLE: Record<number, number> = {
  0: 5, // 1176: input, attack, release, ratio, output
  1: 2, // LA-2A: peak reduction, gain
  2: 2, // LA-3A
  3: 5, // CL-1B
  4: 4, // 670
  5: 5, // Vari-Mu
  6: 5, // SSL G
  7: 3, // dbx 160
  8: 6, // API 2500
  9: 5, // Neve 33609
};
const PREAMP_FAMILY = ['FET', 'CLASS A', 'IRON', 'TUBE', 'TUBE', 'TAPE', 'XFMR', 'CONSOLE', '610', '1073'];

// Full front-panel colorways for the hardware-modelled preamps. Other
// models keep the default rack finish.
const PREAMP_SKIN_BY_MODEL: Record<number, string> = {
  0: 'avalon', // Clean -> brushed aluminum
  1: 'warm', // Warm -> burgundy and cream
  2: 'iron', // Iron -> dark brushed steel
  3: 'tube-grey', // Tube -> grey
  4: 'tube-black', // Tube2 -> black
  5: 'tape', // Tape -> wood cabinet
  6: 'transformer', // Transformer -> deep green
  8: '610', // UA 610 grey/purple jewel
  9: 'neve', // Neve 1073 vintage blue/red
};
const MIC_FAMILY_LABEL: Record<string, string> = {
  condenser: 'CONDENSER',
  dynamic: 'DYNAMIC',
  ribbon: 'RIBBON',
  pencil: 'SDC',
  shotgun: 'SHOTGUN',
};

// Capsule type behind each modeled mic, shown inside the polar plot.
const MIC_CAPSULE: Record<string, { label: string; kind: 'dual' | 'single' | 'ribbon' | 'dynamic'; material: 'gold' | 'nickel' | 'mylar' }> = {
  Neutral: { label: 'K67', kind: 'dual', material: 'gold' },
  'AKG C414': { label: 'CK12', kind: 'dual', material: 'gold' },
  'Coles 4038': { label: 'RIBBON', kind: 'ribbon', material: 'mylar' },
  'EV RE20': { label: 'VAR-D', kind: 'dynamic', material: 'mylar' },
  'Neumann U47 FET': { label: 'K47', kind: 'dual', material: 'nickel' },
  'Neumann U87': { label: 'K67', kind: 'dual', material: 'gold' },
  'Rode K2': { label: 'K2', kind: 'dual', material: 'gold' },
  'Rode NT2-A': { label: 'NT2', kind: 'dual', material: 'nickel' },
  'Sennheiser MD441': { label: 'MD', kind: 'dynamic', material: 'mylar' },
  'Shure SM57': { label: 'UNIDYNE', kind: 'dynamic', material: 'mylar' },
  'Shure SM58': { label: 'UNIDYNE', kind: 'dynamic', material: 'mylar' },
  'Sony C-800G': { label: 'K67', kind: 'dual', material: 'gold' },
};

// Section -> Smart stage target for the per-section Analyze button.
const SMART_SECTION: Record<string, string> = {
  gain: 'gain',
  noise: 'nr',
  resonance: 'resonance',
  ride: 'rider',
  preamp: 'preamp',
};

const EQ_TYPES = [
  'Bell',
  'Low Shelf',
  'High Shelf',
  'Low Cut 12',
  'Low Cut 24',
  'High Cut 12',
  'High Cut 24',
  'Notch',
];
const EQ_COLORS = [
  '#f2a65a', // amber
  '#5bc8d8', // cyan
  '#e8805f', // coral
  '#8fd06a', // lime
  '#9b8cf0', // violet
  '#e8c24a', // yellow
  '#d97fb8', // pink
  '#5f9fe8', // sky
];

// Hardware flavours. The order matches the eq_hw_mode parameter options.
// Colors follow each unit's front panel; the DSP laws live in EqHardware.h.
const EQ_HW_MODES = [
  {
    id: 'modern',
    label: 'Modern parametric',
    short: 'M',
    sub: 'Parametric',
    accent: '#f2a65a',
    blurb: 'Full 8-band parametric with continuous controls.',
    colors: EQ_COLORS,
  },
  {
    id: 'pultec',
    label: 'Pultec EQP-1A',
    short: 'P',
    sub: 'EQP-1A',
    accent: '#d8b874',
    blurb: 'Passive program EQ: broad lows, peaky highs, stepped 20 Hz–20 kHz points.',
    colors: ['#e8cf9a', '#b5654a', '#d8a24a', '#8c3b32', '#c98f5a', '#e0c07a', '#a05a44', '#caa76a'],
  },
  {
    id: 'neve',
    label: 'Neve 1073',
    short: 'N',
    sub: 'Neve',
    accent: '#5a7ab8',
    blurb: 'Inductor EQ: 35–220 Hz low shelf, fixed-Q mid, 12 kHz high shelf.',
    colors: ['#6a8ac0', '#d0d4da', '#b23a3a', '#8a9ab8', '#4a6fa5', '#e0e4ea', '#c95a5a', '#5a7ab8'],
  },
  {
    id: 'ssl',
    label: 'SSL 4000 E',
    short: 'S',
    sub: '4000 E',
    accent: '#e04a3a',
    blurb: 'Console 4-band: continuous 30 Hz–16 kHz, proportional Q on the mids.',
    // SSL 4000 E knob caps: LF black, LMF blue, HMF green, HF red.
    colors: ['#3a3b3b', '#2f6fd0', '#3fa45b', '#c0392b', '#3a3b3b', '#2f6fd0', '#3fa45b', '#c0392b'],
  },
  {
    id: 'api',
    label: 'API 550A',
    short: 'A',
    sub: '550A',
    accent: '#6ab0e0',
    blurb: 'Discrete 3-band: 21 detents, ±12 dB in 2/4/6/9/12 steps, proportional Q.',
    colors: ['#4a7ae0', '#d04a4a', '#e0e0e0', '#6ab0e0', '#c8a04a', '#8a5ae0', '#4ad09a', '#e08a5a'],
  },
];

const HW_MODE_FOR_TYPE = (index: number) =>
  EQ_HW_MODES[Math.max(0, Math.min(EQ_HW_MODES.length - 1, Math.round(index)))];

// Knob cap colors taken from the hardware. SSL repeats its four-band scheme
// across the eight bands; the others use one cap color for every band.
const HW_KNOB_CAPS: Record<string, string[]> = {
  pultec: ['#2b2b29'], // black Bakelite
  neve: ['#3a5a86'], // blue-capped black plastic
  ssl: ['#1a1a1a', '#2f6fd0', '#3fa45b', '#c0392b'], // LF/LMF/HMF/HF
  api: ['#2f6fd0'], // blue pot
};
const EQ_F_MIN = 20;
const EQ_F_MAX = 20000;
const EQ_DB_MIN = -60; // matches the shared Response visualizer
const EQ_DB_MAX = 24;

const eqFreqPct = (hz: number) =>
  (Math.log(Math.max(EQ_F_MIN, Math.min(EQ_F_MAX, hz)) / EQ_F_MIN) / Math.log(EQ_F_MAX / EQ_F_MIN)) *
  100;
const eqPctFreq = (pct: number) =>
  EQ_F_MIN * Math.pow(EQ_F_MAX / EQ_F_MIN, clamp01(pct / 100));
const eqGainPct = (db: number) =>
  ((EQ_DB_MAX - clamp(db, EQ_DB_MIN, EQ_DB_MAX)) / (EQ_DB_MAX - EQ_DB_MIN)) * 100;
const eqPctGain = (pct: number) => EQ_DB_MAX - clamp01(pct / 100) * (EQ_DB_MAX - EQ_DB_MIN);

const writeParam = (param: ParamInfo | undefined, value: number) => {
  if (!param) return;
  const span = param.max - param.min;
  send({ type: 'param.set', id: param.id, value: span > 0 ? clamp01((value - param.min) / span) : 0 });
};

function EqGraph({
  params,
  selected,
  colors,
}: {
  params: Params;
  selected: number;
  colors: string[];
}) {
  const spectrum = useSpectrumBands();
  const response = useResponse();
  const width = 240;
  const height = 96;
  const xFor = (hz: number) =>
    (Math.log10(Math.max(EQ_F_MIN, Math.min(EQ_F_MAX, hz)) / EQ_F_MIN) /
      Math.log(EQ_F_MAX / EQ_F_MIN)) *
    width;
  const yFor = (db: number) =>
    height - ((Math.max(EQ_DB_MIN, Math.min(EQ_DB_MAX, db)) - EQ_DB_MIN) / (EQ_DB_MAX - EQ_DB_MIN)) * height;

  const spectrumPoints = spectrum.map(
    (db, index) => [xFor(resBandHz(index)), yFor(db)] as [number, number],
  );
  const spectrumLine = smoothPath(spectrumPoints);
  const spectrumArea = `${spectrumLine}L${width},${height}L0,${height}Z`;
  const responsePoints = response.map(([hz, db]) => [xFor(hz), yFor(db)] as [number, number]);
  const responseLine = smoothPath(responsePoints);
  const zeroY = yFor(0);

  return (
    <svg
      className="vp-eq-visual"
      viewBox={`0 0 ${width} ${height}`}
      preserveAspectRatio="none"
      aria-hidden="true"
    >
      <defs>
        <linearGradient id="vpEqSpecFill" x1="0" y1="0" x2="0" y2="1">
          <stop offset="0" stopColor="var(--opk-text-low)" stopOpacity="0.22" />
          <stop offset="1" stopColor="var(--opk-text-low)" stopOpacity="0.02" />
        </linearGradient>
        <linearGradient id="vpEqRespFill" x1="0" y1="0" x2="0" y2="1">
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

      <path className="vp-eq-spec-area" d={spectrumArea} />
      <path className="vp-eq-spec-line" d={spectrumLine} />

      {Array.from({ length: 8 }, (_, index) => {
        const band = index + 1;
        if ((params[`eq${band}_on`]?.normalized ?? 0) < 0.5) return null;
        const freq = params[`eq${band}_freq`]?.value ?? 1000;
        const gain = params[`eq${band}_gain`]?.value ?? 0;
        return (
          <line
            key={band}
            className={`vp-eq-guide${selected === band ? ' is-selected' : ''}`}
            style={{ stroke: colors[index % colors.length] }}
            x1={xFor(freq)}
            y1={height}
            x2={xFor(freq)}
            y2={yFor(gain)}
          />
        );
      })}

      {responseLine && (
        <path
          className="vp-eq-resp-area"
          d={`${responseLine}L${width},${zeroY}L0,${zeroY}Z`}
        />
      )}
      <path className="vp-eq-resp-line" d={responseLine || `M0,${zeroY}L${width},${zeroY}`} />
    </svg>
  );
}

function FilterScreen({ stage, params }: { stage: StageDef; params: Params }) {
  const [selected, setSelected] = useState(1);
  const drag = useRef<{ band: number; x: number; y: number; freq: number; gain: number } | null>(null);
  const hwMode = HW_MODE_FOR_TYPE(params['eq_hw_mode']?.value ?? 0);
  const hwColors = hwMode.colors;
  const hwIndex = EQ_HW_MODES.findIndex((mode) => mode.id === hwMode.id);
  const hwCaps = HW_KNOB_CAPS[hwMode.id];
  const bandCap = hwCaps?.[(selected - 1) % hwCaps.length];
  const bandKnobStyle = bandCap ? ({ '--knob-face-hi': bandCap } as CSSProperties) : undefined;

  const startDrag = (event: React.PointerEvent<HTMLButtonElement>, band: number) => {
    event.preventDefault();
    setSelected(band);
    try {
      event.currentTarget.setPointerCapture(event.pointerId);
    } catch {
      /* synthetic pointers have no capture */
    }
    drag.current = {
      band,
      x: event.clientX,
      y: event.clientY,
      freq: params[`eq${band}_freq`]?.value ?? 1000,
      gain: params[`eq${band}_gain`]?.value ?? 0,
    };
    send({ type: 'param.begin', id: `eq${band}_freq` });
    send({ type: 'param.begin', id: `eq${band}_gain` });
  };

  const moveDrag = (event: React.PointerEvent<HTMLButtonElement>, band: number) => {
    const current = drag.current;
    if (!current || current.band !== band) return;
    const rect = event.currentTarget.parentElement?.getBoundingClientRect();
    if (!rect || rect.width <= 0 || rect.height <= 0) return;
    const freq = eqPctFreq(eqFreqPct(current.freq) + ((event.clientX - current.x) / rect.width) * 100);
    const gain = eqPctGain(eqGainPct(current.gain) + ((event.clientY - current.y) / rect.height) * 100);
    writeParam(params[`eq${band}_freq`], freq);
    writeParam(params[`eq${band}_gain`], gain);
  };

  const endDrag = (band: number) => {
    if (!drag.current || drag.current.band !== band) return;
    drag.current = null;
    send({ type: 'param.end', id: `eq${band}_freq` });
    send({ type: 'param.end', id: `eq${band}_gain` });
  };

  const wheelQ = (event: React.WheelEvent<HTMLButtonElement>, band: number) => {
    const q = params[`eq${band}_q`];
    if (!q) return;
    const next = clamp(q.value * (event.deltaY < 0 ? 1.12 : 0.89), q.min, q.max);
    send({ type: 'param.begin', id: q.id });
    writeParam(q, next);
    send({ type: 'param.end', id: q.id });
  };

  const flipParam = (param: ParamInfo | undefined) => {
    if (!param) return;
    send({ type: 'param.begin', id: param.id });
    writeParam(param, param.normalized >= 0.5 ? 0 : 1);
    send({ type: 'param.end', id: param.id });
  };
  const flipBand = (band: number) => flipParam(params[`eq${band}_on`]);

  const selectHwMode = (index: number) => {
    const param = params['eq_hw_mode'];
    if (!param || index === hwIndex) return;
    send({ type: 'param.begin', id: param.id });
    writeParam(param, index);
    send({ type: 'param.end', id: param.id });
  };

  const activeBands = Array.from({ length: 8 }, (_, index) => {
    const band = index + 1;
    return {
      on: (params[`eq${band}_on`]?.normalized ?? 0) >= 0.5,
      gain: params[`eq${band}_gain`]?.value ?? 0,
    };
  }).filter((band) => band.on);
  const maxBoost = Math.max(0, ...activeBands.map((band) => band.gain));
  const maxCut = Math.min(0, ...activeBands.map((band) => band.gain));
  const selFreq = params[`eq${selected}_freq`]?.value ?? 1000;
  const selGain = params[`eq${selected}_gain`]?.value ?? 0;
  const selQ = params[`eq${selected}_q`]?.value ?? 1;
  const selType = EQ_TYPES[Math.round(params[`eq${selected}_type`]?.value ?? 0)] ?? 'Bell';

  return (
    <section className="vp-screen vp-screen-eq" aria-label="Eight-band EQ" data-hw={hwMode.id}>
      <header className="vp-screen-head">
        <h2>Eight-band EQ</h2>
        <span>Drag a node · wheel for Q · double-click to bypass.</span>
        <div className="vp-screen-head-right">
          <SectionPresets stage={stage} params={params} />
        </div>
      </header>

      <div className="vp-eq-hw" role="group" aria-label="EQ hardware mode">
        {EQ_HW_MODES.map((mode, index) => (
          <button
            key={mode.id}
            type="button"
            className={`vp-eq-hw-btn${index === hwIndex ? ' is-selected' : ''}`}
            style={{ '--hw-accent': mode.accent } as CSSProperties}
            aria-pressed={index === hwIndex}
            aria-label={mode.label}
            title={`${mode.label} — ${mode.blurb}`}
            onClick={() => selectHwMode(index)}
          >
            <b>{mode.short}</b>
          </button>
        ))}
        <em className="vp-eq-hw-blurb">{hwMode.blurb}</em>
      </div>

      <div className="vp-eq-graph">
        <EqGraph params={params} selected={selected} colors={hwColors} />

        <div className="vp-eq-readout" aria-hidden="true">
          <span>8 band</span>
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

        {Array.from({ length: 8 }, (_, index) => {
          const band = index + 1;
          const on = (params[`eq${band}_on`]?.normalized ?? 0) >= 0.5;
          const freq = params[`eq${band}_freq`]?.value ?? 1000;
          const gain = params[`eq${band}_gain`]?.value ?? 0;
          const type = EQ_TYPES[Math.round(params[`eq${band}_type`]?.value ?? 0)] ?? 'Bell';
          const dyn = (params[`eq${band}_dyn_on`]?.normalized ?? 0) >= 0.5;
          return (
            <button
              key={band}
              type="button"
              className={`vp-eq-node${selected === band ? ' is-selected' : ''}${on ? '' : ' is-off'}${dyn ? ' is-dyn' : ''}`}
              style={
                {
                  // Keep the handle fully inside the plot; the values stay exact.
                  left: `${clamp(eqFreqPct(freq), 2, 98)}%`,
                  top: `${clamp(eqGainPct(gain), 3, 97)}%`,
                  '--band-color': hwColors[index % hwColors.length],
                } as CSSProperties
              }
              aria-label={`Band ${band}: ${type} at ${Math.round(freq)} Hz`}
              title={`Band ${band} · ${type} · ${Math.round(freq)} Hz · ${gain.toFixed(1)} dB`}
              onPointerDown={(event) => startDrag(event, band)}
              onPointerMove={(event) => moveDrag(event, band)}
              onPointerUp={() => endDrag(band)}
              onPointerCancel={() => endDrag(band)}
              onWheel={(event) => wheelQ(event, band)}
              onDoubleClick={() => flipBand(band)}
            >
              {band}
            </button>
          );
        })}

        <span
          className="vp-eq-tag"
          aria-hidden="true"
          style={
            {
              left: `${clamp(eqFreqPct(selFreq), 8, 92)}%`,
              top: `${clamp(eqGainPct(selGain), 6, 94)}%`,
              '--band-color': hwColors[(selected - 1) % hwColors.length],
            } as CSSProperties
          }
        >
          {selected} · {selType} · {selFreq >= 1000 ? `${(selFreq / 1000).toFixed(1)}k` : Math.round(selFreq)} Hz
          {!/Cut|Notch/.test(selType) && (
            <>
              {' '}· {selGain >= 0 ? '+' : ''}
              {selGain.toFixed(1)} dB
            </>
          )}{' '}
          · Q {selQ.toFixed(1)}
        </span>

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

      <div className="vp-eq-bands" role="tablist" aria-label="EQ bands">
        {Array.from({ length: 8 }, (_, index) => {
          const band = index + 1;
          const on = (params[`eq${band}_on`]?.normalized ?? 0) >= 0.5;
          const freq = params[`eq${band}_freq`]?.value ?? 1000;
          const type = EQ_TYPES[Math.round(params[`eq${band}_type`]?.value ?? 0)] ?? 'Bell';
          const dyn = (params[`eq${band}_dyn_on`]?.normalized ?? 0) >= 0.5;
          return (
            <button
              key={band}
              type="button"
              role="tab"
              aria-selected={selected === band}
              className={`vp-eq-chip${selected === band ? ' is-selected' : ''}${on ? ' is-on' : ''}${dyn ? ' is-dyn' : ''}`}
              style={{ '--band-color': hwColors[index % hwColors.length] } as CSSProperties}
              onClick={() => setSelected(band)}
              onDoubleClick={() => flipBand(band)}
            >
              <b>{band}</b>
              <span>{type.replace(' 12', '').replace(' 24', '')}</span>
              <i>{freq >= 1000 ? `${(freq / 1000).toFixed(1)}k` : Math.round(freq)}</i>
            </button>
          );
        })}
      </div>

      <div className="vp-eq-panel">
        <div className="vp-eq-group">
          <span className="vp-eq-group-title">
            Band {selected} · {selType}
          </span>
          <div className="vp-eq-band-controls" style={bandKnobStyle}>
            <button
              type="button"
              className={`vp-eq-power${
                (params[`eq${selected}_on`]?.normalized ?? 0) >= 0.5 ? ' is-on' : ''
              }`}
              aria-pressed={(params[`eq${selected}_on`]?.normalized ?? 0) >= 0.5}
              title="Band on/off"
              onClick={() => flipBand(selected)}
            >
              ON
            </button>
            {params[`eq${selected}_type`] && (
              <Select param={params[`eq${selected}_type`]} options={EQ_TYPES} />
            )}
            <Knob param={params[`eq${selected}_freq`]} size="sm" />
            <Knob param={params[`eq${selected}_gain`]} size="sm" />
            <Knob param={params[`eq${selected}_q`]} size="sm" />
          </div>
        </div>

        <div className="vp-eq-group vp-eq-dyn" aria-label={`Band ${selected} dynamics`}>
          <span className="vp-eq-group-title">Dynamics</span>
          <div className="vp-eq-dyn-controls">
            <button
              type="button"
              className={`vp-eq-power${
                (params[`eq${selected}_dyn_on`]?.normalized ?? 0) >= 0.5 ? ' is-on' : ''
              }`}
              aria-pressed={(params[`eq${selected}_dyn_on`]?.normalized ?? 0) >= 0.5}
              title="Band dynamics on/off"
              onClick={() => flipParam(params[`eq${selected}_dyn_on`])}
            >
              DYN
            </button>
            {params[`eq${selected}_dyn_thresh`] && (
              <Knob param={params[`eq${selected}_dyn_thresh`]} size="sm" />
            )}
            {params[`eq${selected}_dyn_ratio`] && (
              <Knob param={params[`eq${selected}_dyn_ratio`]} size="sm" />
            )}
            {params[`eq${selected}_dyn_range`] && (
              <Knob param={params[`eq${selected}_dyn_range`]} size="sm" />
            )}
          </div>
        </div>
      </div>
    </section>
  );
}

function NoiseScreen({ stage, params }: { stage: StageDef; params: Params }) {
  return (
    <section className="vp-screen vp-screen-noise" aria-label="Noise reduction">
      <header className="vp-screen-head">
        <h2>Noise reduction</h2>
        <span>Spectral denoiser with an adaptive floor.</span>
        <div className="vp-screen-head-right">
          {params['nr'] && <Toggle param={params['nr']} />}
          {params['nr_auto'] && <Toggle param={params['nr_auto']} />}
        </div>
      </header>
      <div className="vp-screen-body vp-noise-body">
        <div className="vp-hero vp-hero-graph">
          <NoiseDisplay
            amount={params['amount']?.value ?? 0}
            floorPercent={params['floor']?.value ?? 0}
          />
        </div>
        <div className="vp-primary">
          <Knob param={params['amount']} size="lg" />
          <Knob param={params['floor']} size="md" />
        </div>
      </div>
      <SectionPresets stage={stage} params={params} />
    </section>
  );
}

function DeEsserDisplay({ params }: { params: Params }) {
  const freq = params['mic_deess_freq']?.value ?? 7000;
  const amount = params['mic_deess_amt']?.value ?? 0;
  const q = params['mic_deess_q']?.value ?? 1.2;

  const width = 240;
  const height = 52;
  const minHz = 1000;
  const maxHz = 20000;
  const xFor = (hz: number) =>
    (Math.log(Math.max(minHz, Math.min(maxHz, hz)) / minHz) / Math.log(maxHz / minHz)) * width;

  const w0 = (2 * Math.PI * Math.min(freq, 23000)) / 48000;
  const alpha = Math.sin(w0) / (2 * Math.max(0.1, q));
  const c = Math.cos(w0);
  const b0 = alpha;
  const b2 = -alpha;
  const a0 = 1 + alpha;
  const a1 = -2 * c;
  const a2 = 1 - alpha;
  const magAt = (hz: number) => {
    const w = (2 * Math.PI * Math.min(hz, 23000)) / 48000;
    const zr = Math.cos(w);
    const zi = -Math.sin(w);
    const z2r = Math.cos(2 * w);
    const z2i = -Math.sin(2 * w);
    const nr = b0 + b2 * z2r;
    const ni = b2 * z2i;
    const dr = a0 + a1 * zr + a2 * z2r;
    const di = a1 * zi + a2 * z2i;
    return Math.hypot(nr, ni) / Math.max(1e-9, Math.hypot(dr, di));
  };

  const points = Array.from({ length: 80 }, (_, index) => {
    const hz = minHz * Math.pow(maxHz / minHz, index / 79);
    const magnitude = Math.min(1, magAt(hz));
    return [xFor(hz), height - 6 - magnitude * (height - 16)] as [number, number];
  });
  const curve = smoothPath(points);
  const area = `${curve}L${width},${height - 6}L0,${height - 6}Z`;

  const reduction = Math.min(1, amount / 100) * 12;
  const attenuation = smoothPath(
    Array.from({ length: 80 }, (_, index) => {
      const hz = minHz * Math.pow(maxHz / minHz, index / 79);
      const magnitude = Math.min(1, magAt(hz));
      return [xFor(hz), height - 6 - (magnitude * reduction * (height - 16)) / 12] as [number, number];
    }),
  );

  return (
    <div className="vp-deess-display" aria-label="De-esser response">
      <svg viewBox={`0 0 ${width} ${height}`} preserveAspectRatio="none" aria-hidden="true">
        {[2000, 5000, 10000, 20000].map((hz) => (
          <line key={hz} className="vp-deess-grid" x1={xFor(hz)} y1="0" x2={xFor(hz)} y2={height - 6} />
        ))}
        <path className="vp-deess-band" d={area} />
        <path className="vp-deess-curve" d={curve} />
        <path className="vp-deess-atten" d={`${attenuation}L${width},${height - 6}L0,${height - 6}Z`} />
        <line className="vp-deess-zero" x1="0" y1={height - 6} x2={width} y2={height - 6} />
      </svg>
      <div className="vp-deess-labels">
        <span>DE-ESS {Math.round(freq)} Hz · Q {q.toFixed(1)}</span>
        <span>{amount <= 0.5 ? 'BYPASS' : `-${reduction.toFixed(1)} dB max`}</span>
      </div>
    </div>
  );
}

const MIC_PATTERN_RANGE: Record<string, [number, number]> = {
  Neutral: [-1, 1],
  'AKG C414': [-1, 1],
  'Coles 4038': [-1, -1],
  'EV RE20': [0, 0],
  'Neumann U47 FET': [0, 0],
  'Neumann U87': [-1, 1],
  'Rode K2': [-1, 1],
  'Rode NT2-A': [-1, 1],
  'Sennheiser MD441': [-0.268, -0.268],
  'Shure SM57': [0, 0],
  'Shure SM58': [0, 0],
  'Sony C-800G': [0, 1],
};

const MIC_PATTERN_NOTE: Record<string, string> = {
  'Coles 4038': 'Figure-8 only',
  'EV RE20': 'Cardioid only',
  'Neumann U47 FET': 'Cardioid only',
  'Sennheiser MD441': 'Supercardioid only',
  'Shure SM57': 'Cardioid only',
  'Shure SM58': 'Cardioid only',
  'Sony C-800G': 'Cardioid to omni',
};

const PATTERN_SHORT: Record<string, string> = {
  'Figure-8': 'FIG-8',
  Hypercardioid: 'HYPER',
  Supercardioid: 'SUPER',
  Cardioid: 'CARD',
  Subcardioid: 'SUB',
  Omni: 'OMNI',
};

/** Model-card subtitle: capsule family plus the pattern coverage it can reach. */
function micSubLabel(name: string): string {
  const family = micFamily(name);
  const [lo, hi] = MIC_PATTERN_RANGE[name] ?? [-1, 1];
  const coverage = lo === hi ? PATTERN_SHORT[patternName(lo)] ?? 'CARD' : 'MULTI';
  return `${MIC_FAMILY_LABEL[family] ?? 'MIC'} · ${coverage}`;
}

function MicScreen({ stage, params }: { stage: StageDef; params: Params }) {
  const pattern = params['mic_pattern']?.value ?? 0;
  const distance = params['mic_dist']?.value ?? 15;
  const profileIndex = Math.round(params['mic_profile']?.value ?? 0);
  const profileName = optionsOf('mic_profile')[profileIndex] ?? 'Neutral';
  const family = micFamily(profileName);
  // Per-mic finish colour (gold K2, nickel U87, copper ribbon ...), falling
  // back to the family palette.
  const look = MIC_LOOKS[profileName];
  const accent = (look && MIC_TONES[look.tone]?.glow) || MIC_PALETTES[family];
  const [patternMin, patternMax] = MIC_PATTERN_RANGE[profileName] ?? [-1, 1];
  const patternFixed = patternMin === patternMax;
  const effectivePattern = Math.max(patternMin, Math.min(patternMax, pattern));
  const patternNote = MIC_PATTERN_NOTE[profileName];
  const gradient = 0.5 * (1 - effectivePattern);
  // Physical first-order proximity at 100 Hz, relative to the 50 cm reference.
  const r = Math.max(1, Math.min(100, distance)) / 100;
  const k100 = (2 * Math.PI * 100) / 343;
  const proxDb = 20 * Math.log10(Math.hypot(1 / r, k100) / Math.hypot(1 / 0.5, k100));
  const proximityDb = proxDb * gradient;

  // Selecting a fixed-pattern mic snaps the pattern control to its only real
  // value, so neither the panel nor the host automation stream can hold a
  // request the capsule cannot make. Variable-pattern mics keep the user's
  // current pattern.
  const selectProfile = (index: number) => {
    const names = optionsOf('mic_profile');
    chooseModel(params['mic_profile'], index, names.length);
    const target = params['mic_pattern'];
    if (!target) return;
    const [nextMin, nextMax] = MIC_PATTERN_RANGE[names[index] ?? 'Neutral'] ?? [-1, 1];
    if (nextMin !== nextMax) return;
    const range = target.max - target.min;
    const norm = range > 0 ? (nextMin - target.min) / range : 0;
    send({ type: 'param.begin', id: target.id });
    send({ type: 'param.set', id: target.id, value: Math.max(0, Math.min(1, norm)) });
    send({ type: 'param.end', id: target.id });
  };

  return (
    <section
      className="vp-screen vp-screen-mic"
      aria-label="Mic model"
      style={{ '--vp-accent': accent } as CSSProperties}
    >
      <header className="vp-screen-head">
        <h2>Mic model</h2>
        <span>Measured voicing, polar pattern and proximity.</span>
        <div className="vp-screen-head-right">
          <SectionPresets stage={stage} params={params} />
        </div>
      </header>
      <div className="vp-mic-layout">
        <div className="vp-mic-pattern">
          <PatternVisual pattern={effectivePattern} detailed profile={profileName} />
          <span className="vp-mic-caption">
            {patternName(effectivePattern)}
            {patternNote ? ` · ${patternNote}` : ''}
          </span>
        </div>
        <div className="vp-mic-controls">
          <ModelHeaderCard
            label="MIC"
            selected={profileIndex}
            models={optionsOf('mic_profile').map((name) => {
              const familyOfModel = micFamily(name);
              return {
                name: shortMicName(name),
                sub: micSubLabel(name),
                color: MIC_PALETTES[familyOfModel],
              };
            })}
            onSelect={selectProfile}
            onParam={params['mic_on']}
          />
          <div className="vp-mic-knobs">
            <Knob param={params['mic_pattern']} size="sm" disabled={patternFixed} />
            <Knob param={params['mic_dist']} size="sm" />
            <span className="vp-mic-knob-sep" aria-hidden="true" />
            <Knob param={params['mic_deess_freq']} size="sm" />
            <Knob param={params['mic_deess_amt']} size="sm" />
            <Knob param={params['mic_deess_q']} size="sm" />
          </div>
          <DeEsserDisplay params={params} />
        </div>
        <div className="vp-mic-art-wrap">
          <MicIllustration profile={profileName} />
        </div>
      </div>

      <div className="vp-mic-footer" aria-label="Mic readouts">
        <Readout label="Pattern" value={patternName(effectivePattern)} />
        <Readout label="Capsule" value={`${Math.round(gradient * 100)}% gradient`} />
        <Readout label="Distance" value={`${distance.toFixed(0)} cm`} />
        <Readout
          label="Proximity"
          value={`${proximityDb >= 0 ? '+' : ''}${proximityDb.toFixed(1)} dB`}
        />
      </div>
    </section>
  );
}

/** Decorative circuit board filling the lower half of the tone page. */
function PreampDecor() {
  return (
    <div className="vp-face-section vp-pre-decor" aria-hidden="true">
      <svg viewBox="0 0 320 54" preserveAspectRatio="none">
        <path
          className="vp-decor-trace"
          d="M8 40 H60 V18 H120 M8 30 H40 V46 H96 M150 46 H200 V26 H250 M270 12 V42 M200 12 V20 H260"
        />
        {[70, 84].map((x) => (
          <g key={x}>
            <circle className="vp-decor-cap" cx={x} cy="46" r="5" />
            <line className="vp-decor-cap-stripe" x1={x - 2.6} y1="43" x2={x - 2.6} y2="49" />
          </g>
        ))}
        {[140, 156, 172].map((x) => (
          <g key={x}>
            <rect className="vp-decor-res" x={x} y="18" width="12" height="4" rx="2" />
            <line className="vp-decor-res-band" x1={x + 3.4} y1="18" x2={x + 3.4} y2="22" />
            <line className="vp-decor-res-band" x1={x + 7.6} y1="18" x2={x + 7.6} y2="22" />
          </g>
        ))}
        <rect className="vp-decor-can" x="222" y="30" width="34" height="20" rx="2" />
        {[0, 1, 2, 3].map((index) => (
          <line key={index} className="vp-decor-lam" x1={226 + index * 8} y1="32" x2={226 + index * 8} y2="48" />
        ))}
        <ellipse className="vp-decor-coil" cx="239" cy="40" rx="9" ry="6" />
        <circle className="vp-decor-socket" cx="290" cy="28" r="12" />
        {Array.from({ length: 8 }, (_, index) => {
          const angle = (index / 8) * Math.PI * 2;
          return (
            <circle
              key={index}
              className="vp-decor-pin"
              cx={290 + Math.cos(angle) * 8}
              cy={28 + Math.sin(angle) * 8}
              r="1.2"
            />
          );
        })}
        <circle className="vp-decor-socket-inner" cx="290" cy="28" r="5" />
        {[10, 310].map((x) => (
          <circle key={x} className="vp-decor-hole" cx={x} cy="46" r="3" />
        ))}
      </svg>
    </div>
  );
}

function PreampScreen({ stage, params }: { stage: StageDef; params: Params }) {
  const model = Math.round(params['pre_model']?.value ?? 1);
  const models = optionsOf('pre_model');
  const hasTone = model === 8 || model === 9;
  const preSkin = PREAMP_SKIN_BY_MODEL[model];
  const [page, setPage] = useState<'circuit' | 'tone'>('circuit');
  const showTone = hasTone && page === 'tone';

  return (
    <section
      className="vp-screen vp-screen-preamp"
      aria-label="Mic preamp"
      data-pre-skin={preSkin}
      style={{ '--vp-accent': PREAMP_PALETTES[model] } as CSSProperties}
    >
      <div className="vp-face">
        <div className="vp-face-top">
          <ModelHeaderCard
            label="PRE"
            selected={model}
            models={models.map((name, index) => ({
              name,
              sub: PREAMP_FAMILY[index] ?? 'CIRCUIT',
              color: PREAMP_PALETTES[index],
              color2: PREAMP_ACCENT_2[index],
            }))}
            onSelect={(index) => chooseModel(params['pre_model'], index, models.length)}
          />
          <PreampIllustration model={model} />
        </div>

        <div className="vp-pre-tools">
          {hasTone && (
            <div className="vp-pre-tabs" role="tablist" aria-label="Preamp page">
              <button
                type="button"
                role="tab"
                aria-selected={!showTone}
                className={!showTone ? 'is-on' : ''}
                onClick={() => setPage('circuit')}
              >
                Circuit
              </button>
              <button
                type="button"
                role="tab"
                aria-selected={showTone}
                className={showTone ? 'is-on' : ''}
                onClick={() => setPage('tone')}
              >
                {model === 8 ? '610 Tone' : '1073 EQ'}
              </button>
            </div>
          )}
          <SectionPresets stage={stage} params={params} />
        </div>

        {!showTone && (
          <div className="vp-face-grid">
            <div className="vp-face-section vp-face-input">
              <h4>Input</h4>
              <div className="vp-face-knobs">
                <Knob param={params['pre_gain']} size="sm" />
                <Knob param={params['pre_char']} size="sm" />
              </div>
              <div className="vp-face-switches">
                {params['pre_pad'] && <Toggle param={params['pre_pad']} />}
                {params['pre_phase'] && <Toggle param={params['pre_phase']} />}
                {params['pre_auto'] && <Toggle param={params['pre_auto']} />}
              </div>
            </div>

            <div className="vp-face-section vp-face-colour">
              <h4>Colour</h4>
              <div className="vp-face-knobs">
                <Knob param={params['pre_h2']} size="sm" />
                <Knob param={params['pre_h3']} size="sm" />
                <Knob param={params['pre_trafo']} size="sm" />
                <Knob param={params['pre_hyst']} size="sm" />
              </div>
            </div>

            <div className="vp-face-section vp-face-output">
              <h4>Output</h4>
              <div className="vp-face-knobs">
                <Knob param={params['pre_out']} size="sm" />
                <Knob param={params['pre_low_freq']} size="sm" />
                <Knob param={params['pre_low_gain']} size="sm" />
              </div>
            </div>
          </div>
        )}

        {showTone && (
          <div className="vp-face-grid vp-pre-tone-page">
            {model === 8 && (
              <div className="vp-face-section vp-face-tone is-active">
                <h4>610 Tone Stack</h4>
                <div className="vp-face-knobs">
                  <Select param={params['pre_tone_lo_f']} options={optionsOf('pre_tone_lo_f')} />
                  <Knob param={params['pre_tone_lo_g']} size="sm" />
                  <Select param={params['pre_tone_hi_f']} options={optionsOf('pre_tone_hi_f')} />
                  <Knob param={params['pre_tone_hi_g']} size="sm" />
                </div>
              </div>
            )}

            {model === 9 && (
              <div className="vp-face-section vp-face-eq is-active">
                <h4>1073 EQ</h4>
                <div className="vp-face-knobs">
                  <Knob param={params['pre_eq_lo_g']} size="sm" />
                  <Select param={params['pre_eq_mid_f']} options={optionsOf('pre_eq_mid_f')} />
                  <Knob param={params['pre_eq_mid_g']} size="sm" />
                  <Knob param={params['pre_eq_hi_g']} size="sm" />
                </div>
              </div>
            )}

            <div className="vp-face-section vp-face-curve">
              <h4>Transfer</h4>
              <PreampCurve
                drive={(params['pre_char']?.value ?? 35) / 100}
                h2={(params['pre_h2']?.value ?? 0) / 100}
                h3={(params['pre_h3']?.value ?? 0) / 100}
                trafo={(params['pre_trafo']?.value ?? 0) / 100}
              />
              <PreampWave
                drive={(params['pre_char']?.value ?? 35) / 100}
                h2={(params['pre_h2']?.value ?? 0) / 100}
                h3={(params['pre_h3']?.value ?? 0) / 100}
                trafo={(params['pre_trafo']?.value ?? 0) / 100}
              />
            </div>

            <PreampDecor />
          </div>
        )}
      </div>
      <PreampSpectrum params={params} />
    </section>
  );
}

function ResonanceScreen({ stage, params }: { stage: StageDef; params: Params }) {
  const bands = useMeter('res_bands');
  const reduction = useMeter('res_reduction');
  const count = finite(bands) ? Math.max(0, Math.min(12, Math.round(bands))) : 0;
  const mix = params['res_mix']?.value ?? 100;
  const maxCut = finite(reduction) ? reduction : 0;

  return (
    <section className="vp-screen vp-screen-res" aria-label="Resonance">
      <header className="vp-screen-head">
        <h2>Supress</h2>
        <span>Drag LO / HI on the graph.</span>
        <div className="vp-screen-head-right">
          {params['res_on'] && <Toggle param={params['res_on']} />}
          {params['res_mode'] && (
            <Segmented param={params['res_mode']} options={['Adaptive', 'Static']} />
          )}
          <SectionPresets stage={stage} params={params} />
        </div>
      </header>

      <ResonanceDisplay params={params} bandCount={count} maxCut={maxCut} mix={mix} />

      <div className="vp-res-foot">
        <div className="vp-res-knobs">
          <Knob param={params['res_depth']} size="sm" />
          <Knob param={params['res_sens']} size="sm" />
          <Knob param={params['res_sharp']} size="sm" />
          <Knob param={params['res_speed']} size="sm" />
          <Knob param={params['res_mix']} size="sm" />
        </div>
        <div className="vp-actions">
          <ButtonAction action="resonance.analyze" label="Analyze" />
          <ButtonAction action="resonance.apply" label="Apply" />
          <ButtonAction action="resonance.clear" label="Clear" />
        </div>
      </div>
    </section>
  );
}

function RideScreen({ stage, params }: { stage: StageDef; params: Params }) {
  return (
    <section className="vp-screen" aria-label="Vocal rider">
      <header className="vp-screen-head">
        <h2>V-Ride</h2>
        <span>One linked gain holds the chain at the target.</span>
        <div className="vp-screen-head-right">
          {params['ride'] && <Toggle param={params['ride']} />}
          {params['ride_mode'] && (
            <Segmented param={params['ride_mode']} options={['Down', 'Both', 'Up']} />
          )}
          {params['ride_detector'] && (
            <Segmented param={params['ride_detector']} options={['Peak', 'RMS']} />
          )}
          <SectionPresets stage={stage} params={params} />
        </div>
      </header>
      <div className="vp-hero vp-hero-graph">
        <RideDisplay params={params} />
      </div>
      <div className="vp-ride-controls">
        {params['target'] && <Knob param={params['target']} size="sm" />}
        {params['attack'] && <Knob param={params['attack']} size="sm" />}
        {params['release'] && <Knob param={params['release']} size="sm" />}
        {params['ride_amount'] && <Knob param={params['ride_amount']} size="sm" />}
        {params['ride_range'] && <Knob param={params['ride_range']} size="sm" />}
        {params['ride_auto'] && <Toggle param={params['ride_auto']} />}
      </div>
    </section>
  );
}

type CompKnobStyle = 'dark' | 'silver' | 'red' | 'blue' | 'gold';

interface CompLook {
  model: string;
  badge: string;
  plate: string;
  accent: string;
  knobStyle: CompKnobStyle;
  meter: 'round' | 'rect' | 'led' | 'dual';
  meterLabel: string;
  buttons?: number;
  valve?: boolean;
  transformer?: boolean;
  stripe?: boolean;
  faders?: boolean;
  ledBank?: boolean;
}

const COMP_KNOB_COLORS: Record<CompKnobStyle, string> = {
  dark: '#2c3037',
  silver: '#b9c0c7',
  red: '#a13f30',
  blue: '#3f6f9a',
  gold: '#b08a4a',
};

const COMP_LOOKS: CompLook[] = [
  { model: '1176', badge: 'LIMITING AMPLIFIER', plate: '#2b2e33', accent: '#7fa9c4', knobStyle: 'silver', meter: 'round', meterLabel: 'GR', buttons: 4, stripe: true },
  { model: '2A', badge: 'OPTICAL LEVELING AMPLIFIER', plate: '#626568', accent: '#d6cdb9', knobStyle: 'dark', meter: 'round', meterLabel: 'VU', valve: true },
  { model: '3A', badge: 'OPTICAL LEVELING AMPLIFIER', plate: '#6d7073', accent: '#d6cdb9', knobStyle: 'dark', meter: 'round', meterLabel: 'VU' },
  { model: '1B', badge: 'OPTICAL COMPRESSOR', plate: '#1b1d22', accent: '#6f9bc4', knobStyle: 'dark', meter: 'round', meterLabel: 'VU', valve: true },
  { model: '670', badge: 'STEREO LIMITER', plate: '#3a2325', accent: '#c9a45e', knobStyle: 'gold', meter: 'dual', meterLabel: 'DC', valve: true },
  { model: 'MU', badge: 'VARIABLE-MU LIMITER', plate: '#16161a', accent: '#c9a45e', knobStyle: 'gold', meter: 'round', meterLabel: 'VU', valve: true },
  { model: 'SGB', badge: 'BUS COMPRESSOR', plate: '#26292d', accent: '#8fae8a', knobStyle: 'dark', meter: 'rect', meterLabel: 'GR', faders: true },
  { model: '160', badge: 'OVER EASY', plate: '#111317', accent: '#6f9bc4', knobStyle: 'dark', meter: 'led', meterLabel: 'GR', ledBank: true },
  { model: '2500', badge: 'STEREO COMPRESSOR', plate: '#7e8082', accent: '#4f7ea8', knobStyle: 'blue', meter: 'round', meterLabel: 'VU', transformer: true },
  { model: '33609', badge: 'COMPRESSOR LIMITER', plate: '#232b3a', accent: '#c85a4a', knobStyle: 'red', meter: 'round', meterLabel: 'VU', transformer: true },
];

const isLightColor = (hex: string): boolean => {
  const value = Number.parseInt(hex.replace('#', ''), 16);
  if (!Number.isFinite(value)) return false;
  const r = (value >> 16) & 255;
  const g = (value >> 8) & 255;
  const b = value & 255;
  return 0.2126 * r + 0.7152 * g + 0.0722 * b > 140;
};

function CompIllustration({ look, stage }: { look: CompLook; stage: number }) {
  const faceFill = `vpCompFace${stage}`;

  const meter = (() => {
    if (look.meter === 'round') {
      const cx = 206;
      const cy = 44;
      const r = 24;
      return (
        <g>
          <circle className="vp-comp-vu-bezel" cx={cx} cy={cy} r={r + 2.4} />
          <circle className="vp-comp-vu-face" cx={cx} cy={cy} r={r} fill={`url(#${faceFill})`} />
          <path
            className="vp-comp-vu-red"
            d={`M${cx + r * 0.42},${cy - r * 0.34} A${r * 0.7},${r * 0.7} 0 0 1 ${cx + r * 0.62},${cy + r * 0.38}`}
          />
          <path className="vp-comp-vu-arc" d={`M${cx - r * 0.62},${cy + r * 0.38} A${r * 0.7},${r * 0.7} 0 0 1 ${cx + r * 0.62},${cy + r * 0.38}`} />
          {[-42, -21, 0, 21, 42].map((deg) => {
            const rad = ((deg - 90) * Math.PI) / 180;
            return <line key={deg} className="vp-comp-vu-tick" x1={cx + Math.cos(rad) * r * 0.56} y1={cy + 10 + Math.sin(rad) * r * 0.56} x2={cx + Math.cos(rad) * r * 0.7} y2={cy + 10 + Math.sin(rad) * r * 0.7} />;
          })}
          <line className="vp-comp-needle-shadow" x1={cx + 1.2} y1={cy + 10} x2={cx + 14.2} y2={cy - 9} />
          <line className="vp-comp-needle" x1={cx} y1={cy + 10} x2={cx + 13} y2={cy - 10} />
          <circle className="vp-comp-vu-hub" cx={cx} cy={cy + 10} r="2" />
          <circle className="vp-comp-vu-pivot" cx={cx} cy={cy + 10} r="0.8" />
          <ellipse className="vp-comp-vu-glass" cx={cx - r * 0.2} cy={cy - r * 0.26} rx={r * 0.6} ry={r * 0.3} />
          <text className="vp-comp-meter-label" x={cx} y={cy + r + 5} textAnchor="middle">
            {look.meterLabel}
          </text>
        </g>
      );
    }
    if (look.meter === 'dual') {
      return (
        <g>
          {[188, 228].map((cx) => (
            <g key={cx}>
              <circle className="vp-comp-vu-face" cx={cx} cy="44" r="16" fill={`url(#${faceFill})`} />
              <path className="vp-comp-vu-arc" d={`M${cx - 10},${52} A11,11 0 0 1 ${cx + 10},${52}`} />
              <line className="vp-comp-needle" x1={cx} y1="52" x2={cx + 8} y2="36" />
            </g>
          ))}
          <text className="vp-comp-meter-label" x="208" y="66" textAnchor="middle">
            {look.meterLabel}
          </text>
        </g>
      );
    }
    if (look.meter === 'led') {
      return (
        <g>
          {Array.from({ length: 10 }, (_, index) => (
            <rect
              key={index}
              className={`vp-comp-led-bar${index < 6 ? ' is-on' : ''}${index > 7 ? ' is-hot' : ''}`}
              x={178 + index * 7}
              y="32"
              width="4"
              height="26"
              rx="1"
            />
          ))}
          <text className="vp-comp-meter-label" x="208" y="64" textAnchor="middle">
            {look.meterLabel}
          </text>
        </g>
      );
    }
    return (
      <g>
        <rect className="vp-comp-vu-bezel" x="176" y="26" width="64" height="38" rx="3" />
        <rect className="vp-comp-vu-face" x="178" y="28" width="60" height="34" rx="2" fill={`url(#${faceFill})`} />
        <path className="vp-comp-vu-red" d="M220,50 A22,20 0 0 1 230,54" />
        <path className="vp-comp-vu-arc" d="M186,54 A22,20 0 0 1 230,54" />
        <line className="vp-comp-needle-shadow" x1="209.2" y1="54" x2="219.2" y2="34" />
        <line className="vp-comp-needle" x1="208" y1="54" x2="218" y2="34" />
        <circle className="vp-comp-vu-hub" cx="208" cy="54" r="2" />
        <circle className="vp-comp-vu-pivot" cx="208" cy="54" r="0.8" />
        <ellipse className="vp-comp-vu-glass" cx="202" cy="38" rx="20" ry="7" />
        <text className="vp-comp-meter-label" x="208" y="68" textAnchor="middle">
          {look.meterLabel}
        </text>
      </g>
    );
  })();

  return (
    <svg
      className="vp-comp-art"
      viewBox="0 0 260 86"
      role="img"
      aria-label={`${look.model} compressor illustration`}
    >
      <defs>
        <radialGradient id={faceFill} cx="0.5" cy="0.25" r="0.85">
          <stop offset="0" stopColor="#f6eccf" />
          <stop offset="0.7" stopColor="#ddcda4" />
          <stop offset="1" stopColor="#b8a271" />
        </radialGradient>
        <pattern id={`vpCompBrush${stage}`} width="4" height="3" patternUnits="userSpaceOnUse">
          <line x1="0" y1="0.5" x2="4" y2="0.5" stroke="rgba(255,255,255,0.035)" strokeWidth="0.5" />
        </pattern>
      </defs>

      <rect
        className="vp-comp-brush"
        x="5"
        y="8"
        width="250"
        height="70"
        rx="4"
        fill={`url(#vpCompBrush${stage})`}
      />

      <rect className="vp-comp-chassis" x="1" y="4" width="258" height="78" rx="6" />
      <rect className="vp-comp-plate" x="5" y="8" width="250" height="70" rx="4" />
      <rect className="vp-comp-sheen" x="5" y="8" width="250" height="70" rx="4" />
      {[
        [12, 15],
        [248, 15],
        [12, 71],
        [248, 71],
      ].map(([x, y], index) => (
        <g key={index}>
          <circle className="vp-comp-screw" cx={x} cy={y} r="2.4" />
          <line className="vp-comp-screw-slot" x1={x - 1.5} y1={y} x2={x + 1.5} y2={y} />
        </g>
      ))}

      <text className="vp-comp-brand" x="16" y="22">
        {look.badge}
      </text>
      <text className="vp-comp-model-text" x="244" y="22" textAnchor="end">
        {look.meterLabel}
      </text>
      <line className="vp-comp-rule" x1="16" y1="26" x2="244" y2="26" />
      {look.stripe && <rect className="vp-comp-stripe" x="5" y="30" width="250" height="3" />}

      <g>
        <rect className="vp-comp-logo-plate" x="18" y="38" width="104" height="16" rx="2" />
        <text
          className="vp-comp-logo-text"
          x="70"
          y="49"
          textAnchor="middle"
          fill={COMP_KNOB_COLORS[look.knobStyle]}
        >
          {look.model}
        </text>
      </g>

      {!look.buttons && !look.faders && (
        <g>
          {Array.from({ length: 7 }, (_, index) => (
            <rect
              key={index}
              className="vp-comp-vent"
              x={20 + index * 13}
              y="62"
              width="8"
              height="3"
              rx="1.5"
            />
          ))}
        </g>
      )}

      {look.buttons
        ? Array.from({ length: look.buttons }, (_, index) => (
            <rect key={index} className={`vp-comp-button${index === 0 ? ' is-on' : ''}`} x={22 + index * 26} y="58" width="20" height="6" rx="1.5" />
          ))
        : null}

      {look.faders &&
        [0, 1, 2, 3].map((index) => (
          <g key={index}>
            <rect className="vp-comp-fader-track" x={24 + index * 24} y="58" width="3" height="14" rx="1.5" />
            <rect className="vp-comp-fader-cap" x={19 + index * 24} y={62 + index * 2} width="13" height="5" rx="1.5" />
          </g>
        ))}

      {look.ledBank &&
        [0, 1, 2, 3].map((index) => (
          <circle
            key={index}
            className={`vp-comp-round-led${index < 2 ? ' is-on' : ''}`}
            cx={30 + index * 16}
            cy="70"
            r="2.2"
          />
        ))}

      {/* panel hardware: edge jack, component row, fuse and socket */}
      <circle className="vp-comp-jack" cx="10" cy="42" r="4" />
      <circle className="vp-comp-jack-port" cx="10" cy="40.4" r="0.8" />
      <circle className="vp-comp-jack-port" cx="8.7" cy="43.3" r="0.8" />
      <circle className="vp-comp-jack-port" cx="11.3" cy="43.3" r="0.8" />

      <g>
        <path
          className="vp-comp-trace"
          d="M14 32.4 H26 M34 32.4 H40 M48 32.4 H54 M62 32.4 H67 M83 32.4 H94 M100 32.4 H108"
        />
        {[26, 40, 54].map((x) => (
          <g key={x}>
            <rect className="vp-comp-resistor" x={x} y="31" width="8" height="2.6" rx="1.2" />
            <line className="vp-comp-resistor-band" x1={x + 2.4} y1="31" x2={x + 2.4} y2="33.6" />
            <line className="vp-comp-resistor-band" x1={x + 5.2} y1="31" x2={x + 5.2} y2="33.6" />
          </g>
        ))}
        {[70, 80].map((x) => (
          <g key={x}>
            <circle className="vp-comp-cap" cx={x} cy="32.4" r="2.6" />
            <line className="vp-comp-cap-stripe" x1={x - 1.4} y1="30.4" x2={x - 1.4} y2="34.4" />
          </g>
        ))}
        <path className="vp-comp-diode" d="M94 30.4 l5 2.5 l-5 2.5 Z" />
        <line className="vp-comp-diode-bar" x1="99" y1="30.4" x2="99" y2="35.4" />
        <circle className="vp-comp-can-small" cx="112" cy="32.4" r="3.4" />
      </g>

      <rect className="vp-comp-fuse" x="128" y="69" width="18" height="5" rx="2.5" />
      <line className="vp-comp-fuse-band" x1="134" y1="69" x2="134" y2="74" />
      <line className="vp-comp-fuse-band" x1="140" y1="69" x2="140" y2="74" />

      {look.valve && <ellipse className="vp-comp-socket" cx="160" cy="64" rx="9" ry="2.6" />}
      {look.transformer && <circle className="vp-comp-can-small" cx="140" cy="64" r="3" />}

      {look.valve && (
        <g>
          <ellipse className="vp-comp-valve-glow" cx="160" cy="44" rx="12" ry="18" />
          <path className="vp-comp-valve" d="M154 30 q6 -4 12 0 l2 22 q-1 8 -8 8 q-7 0 -8 -8 Z" />
          <path className="vp-comp-filament" d="M160 56 v-8 l-3 -4 l6 -4 l-6 -4 l3 4" />
        </g>
      )}

      {look.transformer && (
        <g>
          <rect className="vp-comp-transformer" x="146" y="30" width="28" height="28" rx="2" />
          {[0, 1, 2, 3].map((line) => (
            <line key={line} className="vp-comp-lamination" x1={150 + line * 6} y1="32" x2={150 + line * 6} y2="56" />
          ))}
        </g>
      )}

      {meter}

      <line className="vp-comp-accent" x1="16" y1="76" x2="244" y2="76" />
      <circle className="vp-comp-jewel-glow" cx="238" cy="71" r="5.5" />
      <circle className="vp-comp-led" cx="238" cy="71" r="2" />
    </svg>
  );
}

function compTransfer(db: number, threshold: number, ratio: number, knee: number): number {
  const over = db - threshold;
  if (knee > 0 && Math.abs(over) <= knee / 2) {
    const t = over + knee / 2;
    return db + ((1 / ratio - 1) * t * t) / (2 * knee);
  }
  return over <= 0 ? db : threshold + over / ratio;
}

/** Transfer curve under the GR meter, with the live operating point. */
function CompCurve({ stage, params }: { stage: number; params: Params }) {
  const prefix = `comp${stage}_`;
  const grMeter = useMeter(`comp${stage}_gr`);
  const gr = finite(grMeter) ? clamp(grMeter, 0, 30) : 0;
  const threshold = params[`${prefix}threshold`]?.value ?? -18;
  const ratio = Math.max(1, params[`${prefix}ratio`]?.value ?? 4);
  const knee = params[`${prefix}knee`]?.value ?? 6;
  const makeup = params[`${prefix}makeup`]?.value ?? 0;

  const width = 120;
  const height = 40;
  const xFor = (db: number) => ((clamp(db, -60, 0) + 60) / 60) * width;
  const yFor = (db: number) => height - ((clamp(db, -60, 12) + 60) / 72) * height;

  const inputDbs = Array.from({ length: 49 }, (_, index) => -60 + (index / 48) * 60);
  const curve = inputDbs.map(
    (db) => [xFor(db), yFor(compTransfer(db, threshold, ratio, knee) + makeup)] as [number, number],
  );
  const unity = inputDbs.map((db) => [xFor(db), yFor(db)] as [number, number]);
  const line = smoothPath(curve);
  const fill = `${line}${[...unity]
    .reverse()
    .map(([x, y]) => `L${x.toFixed(1)},${y.toFixed(1)}`)
    .join('')}Z`;

  let opIn = -60;
  for (let db = -60; db <= 0; db += 0.5) {
    if (db - compTransfer(db, threshold, ratio, knee) > gr) break;
    opIn = db;
  }
  const opOut = compTransfer(opIn, threshold, ratio, knee) + makeup;
  const opX = xFor(opIn);

  return (
    <div className="vp-comp-curve">
      <svg
        viewBox={`0 0 ${width} ${height}`}
        preserveAspectRatio="none"
        role="img"
        aria-label={`Stage ${stage} compressor transfer curve`}
      >
        <defs>
          <linearGradient id={`vpCompCurveFill${stage}`} x1="0" y1="0" x2="1" y2="1">
            <stop offset="0" stopColor="var(--comp-accent)" stopOpacity="0.24" />
            <stop offset="1" stopColor="var(--comp-accent)" stopOpacity="0.03" />
          </linearGradient>
        </defs>

        {[-48, -36, -24, -12, 0].map((db) => (
          <line key={db} className="vp-comp-curve-grid" x1={xFor(db)} y1="0" x2={xFor(db)} y2={height} />
        ))}
        {[-48, -36, -24, -12, 0].map((db) => (
          <line key={`h${db}`} className="vp-comp-curve-grid" x1="0" y1={yFor(db)} x2={width} y2={yFor(db)} />
        ))}
        {Array.from({ length: 11 }, (_, index) => {
          const db = -60 + index * 6;
          return (
            <g key={`t${db}`}>
              <line className="vp-comp-curve-tick" x1={xFor(db)} y1={height} x2={xFor(db)} y2={height - 2.5} />
              <line className="vp-comp-curve-tick" x1="0" y1={yFor(db)} x2="2.5" y2={yFor(db)} />
            </g>
          );
        })}

        <path className="vp-comp-curve-fill" d={fill} fill={`url(#vpCompCurveFill${stage})`} />
        <line className="vp-comp-curve-unity" x1={xFor(-60)} y1={yFor(-60)} x2={xFor(0)} y2={yFor(0)} />
        <line className="vp-comp-curve-threshold" x1={xFor(threshold)} y1="0" x2={xFor(threshold)} y2={height} />
        <path className="vp-comp-curve-line" d={line} />

        <line className="vp-comp-curve-gr" x1={opX} y1={yFor(opIn)} x2={opX} y2={yFor(opOut)} />
        <circle className="vp-comp-curve-unity-dot" cx={opX} cy={yFor(opIn)} r="1.6" />
        <circle className="vp-comp-curve-dot" cx={opX} cy={yFor(opOut)} r="2.4" />
        <rect className="vp-comp-curve-glass" x="0" y="0" width={width} height={height} />
      </svg>
      <span className="vp-comp-curve-label">TRANSFER · {ratio.toFixed(1)}:1</span>
      <span className="vp-comp-curve-axis is-in">IN</span>
      <span className="vp-comp-curve-axis is-out">OUT</span>
    </div>
  );
}

function GrMeter({ id }: { id: string }) {
  const value = useMeter(id);
  const db = finite(value) ? clamp(value, 0, 30) : 0;
  return (
    <div className="vp-gr" role="img" aria-label={`Gain reduction ${db.toFixed(1)} dB`}>
      <span className="vp-gr-track">
        <span className="vp-gr-fill" style={{ width: `${(db / 30) * 100}%` }} />
        {[6, 12, 18, 24].map((tick) => (
          <i key={tick} className="vp-gr-tick" style={{ left: `${(tick / 30) * 100}%` }} />
        ))}
      </span>
      <span className="vp-gr-value">-{db.toFixed(1)} dB</span>
    </div>
  );
}

function CompStrip({ stage, params }: { stage: number; params: Params }) {
  const prefix = `comp${stage}_`;
  const model = Math.max(0, Math.min(COMP_LOOKS.length - 1, Math.round(params[`${prefix}model`]?.value ?? 0)));
  const look = COMP_LOOKS[model];
  const controls = COMP_CONTROLS[model] ?? {
    order: ['threshold', 'ratio', 'attack', 'release', 'knee', 'makeup', 'mix'],
    labels: {},
  };
  const [showAll, setShowAll] = useState(false);
  const visibleCount = COMP_VISIBLE[model] ?? controls.order.length;
  const primary = controls.order.slice(0, visibleCount);
  const extra = controls.order.slice(visibleCount);
  const shown = showAll ? controls.order : primary;

  return (
    <section
      className="vp-comp-strip"
      aria-label={`Compressor stage ${stage}`}
      style={
        {
          '--comp-plate': look.plate,
          '--comp-accent': look.accent,
          '--comp-ink': isLightColor(look.plate) ? '#101214' : '#e8e8e1',
        } as CSSProperties
      }
    >
      <ModelHeaderCard
        label={stage === 1 ? 'A' : 'B'}
        selected={model}
        models={COMP_MODELS.map((name, index) => ({
          name,
          sub: COMP_FAMILY[index] ?? 'VCA',
          color: COMP_LOOKS[index].accent,
        }))}
        onSelect={(index) => chooseModel(params[`${prefix}model`], index, COMP_MODELS.length)}
        onParam={params[`${prefix}on`]}
        up
      />
      <CompIllustration look={look} stage={stage} />
      <GrMeter id={`comp${stage}_gr`} />
      <CompCurve stage={stage} params={params} />
      <div className="vp-comp-bay">
        <div className="vp-comp-knobs">
          {shown.map((id) =>
            params[`${prefix}${id}`] ? (
              <Knob
                key={id}
                param={params[`${prefix}${id}`]}
                size="sm"
                label={controls.labels[id]}
              />
            ) : null,
          )}
          {extra.length > 0 && (
            <button
              type="button"
              className={`vp-comp-more${showAll ? ' is-open' : ''}`}
              aria-expanded={showAll}
              onClick={() => setShowAll((value) => !value)}
            >
              {showAll ? 'LESS' : `+${extra.length}`}
            </button>
          )}
        </div>
      </div>
    </section>
  );
}

function CompScreen({ stage, params }: { stage: StageDef; params: Params }) {
  return (
    <section className="vp-screen vp-screen-comp" aria-label="Dual compressor">
      <header className="vp-screen-head">
        <h2>Dual compressor</h2>
        <span>Two serial SuperComp stages - A feeds B.</span>
        <div className="vp-screen-head-right">
          <SectionPresets stage={stage} params={params} />
        </div>
      </header>
      <div className="vp-comp-split">
        <CompStrip stage={1} params={params} />
        <CompStrip stage={2} params={params} />
      </div>
    </section>
  );
}

function StageScreen({ stage, params }: { stage: StageDef; params: Params }) {
  switch (stage.hero) {
    case 'meters':
      return <GainScreen stage={stage} params={params} />;
    case 'response':
      return <FilterScreen stage={stage} params={params} />;
    case 'spectrum':
      return <NoiseScreen stage={stage} params={params} />;
    case 'sphere':
      return <MicScreen stage={stage} params={params} />;
    case 'hardware':
      return <PreampScreen stage={stage} params={params} />;
    case 'resonance':
      return <ResonanceScreen stage={stage} params={params} />;
    case 'trace':
      return <RideScreen stage={stage} params={params} />;
    case 'compress':
      return <CompScreen stage={stage} params={params} />;
    default:
      return null;
  }
}

// ------------------------------------------------------------------ header --

/** Smart lives in the header: the switch plus its two engine actions. */
function SmartControls({ params }: { params: Params }) {
  const smart = params['smart'];
  const on = (smart?.normalized ?? 0) >= 0.5;
  const flip = () => {
    if (!smart) return;
    send({ type: 'param.begin', id: smart.id });
    send({ type: 'param.set', id: smart.id, value: on ? 0 : 1 });
    send({ type: 'param.end', id: smart.id });
  };

  return (
    <div className="vp-smart-head">
      <button
        type="button"
        className={`vp-head-btn${on ? ' is-on' : ''}`}
        aria-pressed={on}
        onClick={flip}
        title="Smart: analyze the take and arm the automatic stages"
      >
        <span className="vp-head-btn-dot" aria-hidden="true" />
        Smart
      </button>
      <button
        type="button"
        className="vp-head-btn"
        onClick={() => send({ type: 'action', id: 'smart.analyze' })}
        title="Re-run the engine on the latest audio snapshot"
      >
        Analyze
      </button>
      <button
        type="button"
        className="vp-head-btn"
        onClick={() => send({ type: 'action', id: 'smart.resmart' })}
        title="Clear the latches and decide again"
      >
        Re-smart
      </button>
    </div>
  );
}

function PresetBrowser() {
  const { programs, program } = usePrograms();
  const count = programs.length;
  const choose = (index: number) =>
    send({ type: 'action', id: 'program.set', payload: String(index) });
  const step = (delta: number) => {
    if (count > 0) choose((program + delta + count) % count);
  };

  const models: HeaderModel[] = programs.map((name, index) => ({
    name: name || `Program ${index + 1}`,
    sub: `PROGRAM ${String(index + 1).padStart(3, '0')}`,
    color: 'var(--opk-accent)',
  }));

  return (
    <div className="vp-preset">
      <button
        type="button"
        className="vp-preset-step"
        aria-label="Previous preset"
        onClick={() => step(-1)}
      >
        {'\u2039'}
      </button>
      <ModelHeaderCard
        label={String(program + 1).padStart(3, '0')}
        selected={program}
        models={
          models.length > 0
            ? models
            : [{ name: 'Init', sub: 'PROGRAM 001', color: 'var(--opk-accent)' }]
        }
        onSelect={choose}
        actions={
          <>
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
          </>
        }
      />
      <button
        type="button"
        className="vp-preset-step"
        aria-label="Next preset"
        onClick={() => step(1)}
      >
        {'\u203a'}
      </button>
    </div>
  );
}

// -------------------------------------------------------------------- view --

const THEMES = ['rack', 'tape', 'pitch'] as const;

export function VocalPrepView({
  params,
  theme,
  onThemeChange,
}: {
  params: Params;
  theme?: string;
  onThemeChange?: (theme: string) => void;
}) {
  const [stageId, setStageId] = useState(VOCAL_PREP_STAGES[0].id);
  const stage =
    VOCAL_PREP_STAGES.find((candidate) => candidate.id === stageId) ?? VOCAL_PREP_STAGES[0];
  const rest = stage.params.filter((id) => !stage.primary.includes(id));
  useSyncExternalStore(subscribeHistory, historyVersion);
  const smartActive = useMeter('smart_active');
  const smartOn = (params['smart']?.normalized ?? 0) >= 0.5;
  const analyzing = smartOn && finite(smartActive) && smartActive > 0.05;

  return (
    <div className={`vp${analyzing ? ' is-analyzing' : ''}`}>
      {analyzing && <span className="vp-analyze-glow" aria-hidden="true" />}
      <header className="vp-header">
        <VpMark />
        <span className="vp-header-title">Vocal Prep</span>
        <SmartControls params={params} />
        <PresetBrowser />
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
              {THEMES.map((name) => (
                <option key={name} value={name}>
                  {name}
                </option>
              ))}
            </select>
          </label>
        )}
      </header>

      <div className="vp-chain" role="tablist" aria-label="Vocal chain stages">
        {VOCAL_PREP_STAGES.map((candidate, index) => (
          <ChainCard
            key={candidate.id}
            stage={candidate}
            index={index}
            active={candidate.id === stage.id}
            params={params}
            onSelect={() => setStageId(candidate.id)}
          />
        ))}
      </div>

      <StageScreen stage={stage} params={params} />

      {!stage.standalone && (
      <section className="vp-rail" aria-label={`${stage.title} controls`}>
        <header className="vp-rail-head">
          <h3>Controls</h3>
          <span>{stage.params.length} parameters</span>
        </header>
        <SectionPresets stage={stage} params={params} />
        <div className="vp-rail-controls">
            {rest.map((id) => (
              <div className="vp-rail-item" key={id}>
                <Control id={id} params={params} />
              </div>
            ))}
          </div>
        </section>
      )}
    </div>
  );
}
