// SmokinMelody editor: a Pro Tools-style five-track mixer console with three
// insert slots per strip, a master strip and a docked insert editor. The
// Rack tab keeps the declarative surface for generation, reharm, players and
// the rest of the Under-the-Hood controls.

import {
  useCallback,
  useEffect,
  useRef,
  useState,
  type CSSProperties,
  type KeyboardEvent,
  type PointerEvent as ReactPointerEvent,
} from 'react';
import { send, type ParamInfo } from '../bridge';
import { Surface } from '../components/Surface';
import { useMeter } from '../meters';
import { usePluginState } from '../pluginState';
import type { SurfaceDef } from '../surface';
import {
  catalogFor,
  channelColour,
  defaultsFor,
  formatFxValue,
  mixerFromState,
  slotCommand,
  type MixerChannelState,
  type MixerFxDef,
  type MixerFxParamDef,
  type MixerSlotState,
  type MixerState,
} from './smokinmelodyMixer';

type Params = Record<string, ParamInfo>;

const DB_MIN = -60;
const DB_MAX = 6;
const SLOT_LABELS = ['A', 'B', 'C', 'D', 'E'];
const MODE_TABS = ['mixer', 'rack'] as const;
type ModeTab = (typeof MODE_TABS)[number];

const clamp = (value: number, lo: number, hi: number) => Math.max(lo, Math.min(hi, value));

function toggleParam(param: ParamInfo | undefined): void {
  if (!param) return;
  send({ type: 'param.begin', id: param.id });
  send({ type: 'param.set', id: param.id, value: param.normalized >= 0.5 ? 0 : 1 });
  send({ type: 'param.end', id: param.id });
}

function isOn(param: ParamInfo | undefined): boolean {
  return param ? param.normalized >= 0.5 : false;
}

/* ------------------------------------------------------------- meters -- */

function meterFill(db: number): number {
  if (!Number.isFinite(db)) return 0;
  return clamp((db - DB_MIN) / (DB_MAX - DB_MIN), 0, 1);
}

function MeterLane({ id }: { id: string }) {
  const db = useMeter(id);
  const peakRef = useRef(0);
  const linear = meterFill(db);
  peakRef.current = Math.max(linear, peakRef.current - 0.012);
  const peak = peakRef.current;
  return (
    <span className="smv-meter-lane">
      <span className="smv-meter-fill" style={{ height: `${linear * 100}%` }} />
      {peak > 0.001 && <span className="smv-meter-peak" style={{ bottom: `${peak * 100}%` }} />}
    </span>
  );
}

function StripMeter({
  ids,
  height = 150,
  labels = false,
}: {
  ids: string[];
  height?: number;
  labels?: boolean;
}) {
  // Fixed number of hook calls regardless of whether the strip is mono or
  // stereo; the lanes themselves subscribe through MeterLane.
  const first = useMeter(ids[0] ?? '');
  const second = useMeter(ids[1] ?? '');
  const loudest = ids.length > 1 ? Math.max(first, second) : first;
  const stereo = ids.length > 1;

  return (
    <div className="smv-meter-wrap" style={{ height }}>
      <div className={`smv-meter smv-meter--${stereo ? 'stereo' : 'mono'}`}>
        {ids.map((id) => (
          <MeterLane key={id} id={id} />
        ))}
        {[-30, -12, -6, 0].map((db) => (
          <span
            key={db}
            className="smv-meter-mark"
            style={{ bottom: `${meterFill(db) * 100}%` }}
            aria-hidden="true"
          />
        ))}
      </div>
      {labels && (
        <span className="smv-meter-read smv-mono" title="Live peak level (dBFS)">
          {Number.isFinite(loudest) ? `${loudest > -0.05 ? '+' : ''}${loudest.toFixed(1)}` : '-inf'}
        </span>
      )}
    </div>
  );
}

/* -------------------------------------------------------------- fader -- */

// Console fader taper (dB -> travel 0..1). Like a large-format console, the
// travel is stretched around unity so fine level rides stay controllable:
// 0 dB sits at 82%, -12 dB at half throw, and the bottom is -infinity.
const FADER_TAPER: ReadonlyArray<readonly [number, number]> = [
  [DB_MIN, 0],
  [-40, 0.12],
  [-24, 0.28],
  [-12, 0.5],
  [-6, 0.66],
  [0, 0.82],
  [DB_MAX, 1],
];

function dbToPos(db: number): number {
  const value = clamp(db, DB_MIN, DB_MAX);
  for (let i = 1; i < FADER_TAPER.length; i++) {
    const [db0, pos0] = FADER_TAPER[i - 1]!;
    const [db1, pos1] = FADER_TAPER[i]!;
    if (value <= db1) return pos0 + ((value - db0) / (db1 - db0)) * (pos1 - pos0);
  }
  return 1;
}

function posToDb(pos: number): number {
  const value = clamp(pos, 0, 1);
  for (let i = 1; i < FADER_TAPER.length; i++) {
    const [db0, pos0] = FADER_TAPER[i - 1]!;
    const [db1, pos1] = FADER_TAPER[i]!;
    if (value <= pos1) return db0 + ((value - pos0) / (pos1 - pos0)) * (db1 - db0);
  }
  return DB_MAX;
}

const SCALE_MAJOR = [DB_MAX, 0, -6, -12, -24, -36, DB_MIN];
const SCALE_MINOR = [3, -3, -9, -18, -30, -48];
const SCALE_MIN_DB = [DB_MAX, 0, -12, -24, -36, DB_MIN];

function FaderScale({ scale }: { scale: 'dB' | 'pan' }) {
  if (scale === 'pan') {
    const marks = [1, 0.5, 0, -0.5, -1];
    return (
      <div className="smv-scale smv-scale--pan" aria-hidden="true">
        {marks.map((mark) => (
          <span
            key={mark}
            className={`smv-scale-mark smv-scale-mark--pan${mark === 0 ? ' is-zero' : ''}`}
            style={{ bottom: `${((mark + 1) / 2) * 100}%` }}
          >
            <i />
            <em>{mark === 0 ? 'C' : mark > 0 ? `R${Math.round(mark * 100)}` : `L${Math.round(-mark * 100)}`}</em>
          </span>
        ))}
      </div>
    );
  }
  return (
    <div className="smv-scale" aria-hidden="true">
      {SCALE_MINOR.map((db) => (
        <span
          key={`minor${db}`}
          className="smv-scale-mark smv-scale-mark--minor"
          style={{ bottom: `${dbToPos(db) * 100}%` }}
        >
          <i />
        </span>
      ))}
      {SCALE_MAJOR.map((db) => (
        <span
          key={db}
          className={`smv-scale-mark${db === 0 ? ' is-zero' : ''}${db === DB_MIN ? ' is-floor' : ''}`}
          style={{ bottom: `${dbToPos(db) * 100}%` }}
        >
          <i />
          <em>{db === DB_MIN ? '-Γê₧' : db > 0 ? `+${db}` : db}</em>
        </span>
      ))}
    </div>
  );
}

function MixerFader({
  param,
  colour,
  height = 176,
  ariaLabel,
}: {
  param: ParamInfo | undefined;
  colour: string;
  height?: number;
  ariaLabel: string;
}) {
  const drag = useRef<{ y: number; pos: number } | null>(null);
  const [dragging, setDragging] = useState(false);
  const [editing, setEditing] = useState(false);
  const [draft, setDraft] = useState('');
  const cancelEdit = useRef(false);
  if (!param) return <div className="smv-fader-missing" style={{ height }} />;

  const range = param.max - param.min;
  const db = param.value;
  const pos = dbToPos(db);
  const begin = () => send({ type: 'param.begin', id: param.id });
  const end = () => send({ type: 'param.end', id: param.id });
  const writeDb = (nextDb: number) => {
    const clampedDb = clamp(nextDb, param.min, param.max);
    const normalized = range > 0 ? (clampedDb - param.min) / range : 0;
    send({ type: 'param.set', id: param.id, value: clamp(normalized, 0, 1) });
  };
  const setDb = (nextDb: number) => {
    begin();
    writeDb(nextDb);
    end();
  };

  const onPointerDown = (event: ReactPointerEvent<HTMLDivElement>) => {
    if (event.button !== 0) return;
    event.currentTarget.setPointerCapture(event.pointerId);
    drag.current = { y: event.clientY, pos };
    setDragging(true);
    begin();
  };
  const onPointerMove = (event: ReactPointerEvent<HTMLDivElement>) => {
    const current = drag.current;
    if (!current) return;
    const sensitivity = event.shiftKey ? 0.15 : 1;
    const nextPos = clamp(current.pos + ((current.y - event.clientY) / height) * sensitivity, 0, 1);
    let nextDb = posToDb(nextPos);
    // Soft detent at unity unless Shift is held for fine riding.
    if (!event.shiftKey && Math.abs(nextDb) < 0.3) nextDb = 0;
    writeDb(nextDb);
  };
  const onPointerUp = () => {
    if (!drag.current) return;
    drag.current = null;
    setDragging(false);
    end();
  };
  const stepDb = (delta: number) => {
    const next = clamp(db + delta, param.min, param.max);
    setDb(next);
  };
  const onKeyDown = (event: KeyboardEvent<HTMLDivElement>) => {
    let delta = 0;
    const fine = event.shiftKey ? 0.1 : 0.5;
    if (event.key === 'ArrowUp' || event.key === 'ArrowRight') delta = fine;
    else if (event.key === 'ArrowDown' || event.key === 'ArrowLeft') delta = -fine;
    else if (event.key === 'PageUp') delta = 3;
    else if (event.key === 'PageDown') delta = -3;
    else if (event.key === 'Home') delta = param.min - db;
    else if (event.key === 'End') delta = param.max - db;
    else return;
    event.preventDefault();
    stepDb(delta);
  };
  const commitDraft = () => {
    const text = draft.trim().toLowerCase();
    setEditing(false);
    if (cancelEdit.current) {
      cancelEdit.current = false;
      return;
    }
    if (!text) return;
    if (text === '-inf' || text === '-Γê₧' || text === 'inf') {
      setDb(param.min);
      return;
    }
    const value = Number.parseFloat(text.replace(/db|,/g, ''));
    if (Number.isFinite(value)) setDb(clamp(value, param.min, param.max));
  };
  const floor = db <= param.min + 0.05;
  const isUnity = Math.abs(db) < 0.05;
  const valueText = floor ? '-Γê₧' : `${db > 0 ? '+' : ''}${db.toFixed(1)}`;

  return (
    <div className="smv-fader-zone" style={{ height }}>
      <FaderScale scale="dB" />
      <div
        className={`smv-fader${dragging ? ' is-dragging' : ''}${isUnity ? ' is-unity' : ''}${
          floor ? ' is-floor' : ''
        }`}
        style={{ '--fader-colour': colour } as CSSProperties}
        role="slider"
        tabIndex={0}
        aria-label={ariaLabel}
        aria-valuemin={param.min}
        aria-valuemax={param.max}
        aria-valuenow={Number(db.toFixed(2))}
        aria-valuetext={`${floor ? 'minus infinity' : db.toFixed(1)} dB`}
        title={`${ariaLabel}: ${floor ? '-Γê₧' : `${db.toFixed(2)} dB`} ┬╖ drag to ride, Shift = fine, double-click = 0 dB`}
        onPointerDown={onPointerDown}
        onPointerMove={onPointerMove}
        onPointerUp={onPointerUp}
        onPointerCancel={onPointerUp}
        onKeyDown={onKeyDown}
        onDoubleClick={() => setDb(0)}
        onWheel={(event) => stepDb(event.deltaY < 0 ? 0.5 : -0.5)}
      >
        <span className="smv-fader-rail" aria-hidden="true" />
        <span className="smv-fader-glow" style={{ height: `${pos * 100}%` }} aria-hidden="true" />
        <span className="smv-fader-unity" aria-hidden="true" />
        <span className="smv-fader-cap" style={{ bottom: `calc(${pos * 100}% - 11px)` }}>
          <i className="smv-fader-cap-grip" aria-hidden="true" />
          <b aria-hidden="true" />
        </span>
      </div>
      {editing ? (
        <input
          className="smv-fader-input smv-mono"
          aria-label={`${ariaLabel} dB value`}
          value={draft}
          autoFocus
          onFocus={(event) => event.currentTarget.select()}
          onChange={(event) => setDraft(event.target.value)}
          onBlur={commitDraft}
          onKeyDown={(event) => {
            if (event.key === 'Enter') {
              event.preventDefault();
              commitDraft();
            } else if (event.key === 'Escape') {
              event.preventDefault();
              cancelEdit.current = true;
              setEditing(false);
            }
          }}
        />
      ) : (
        <button
          type="button"
          className="smv-fader-value smv-mono"
          title="Click to type a level in dB"
          onClick={() => {
            cancelEdit.current = false;
            setDraft(floor ? '-inf' : db.toFixed(2));
            setEditing(true);
          }}
        >
          {valueText}
          <small>dB</small>
        </button>
      )}
    </div>
  );
}

/* ---------------------------------------------------------------- pan -- */

function formatPan(value: number): string {
  if (Math.abs(value) < 0.005) return 'C';
  const amount = Math.round(Math.abs(value) * 100);
  return `${value < 0 ? 'L' : 'R'}${amount}`;
}

function PanDial({
  param,
  colour,
  name,
}: {
  param: ParamInfo | undefined;
  colour: string;
  name: string;
}) {
  const drag = useRef<{ y: number; value: number } | null>(null);
  const [dragging, setDragging] = useState(false);
  if (!param) return <div className="smv-pan-empty" />;
  const value = clamp(param.value, -1, 1);
  const begin = () => send({ type: 'param.begin', id: param.id });
  const end = () => send({ type: 'param.end', id: param.id });
  const write = (next: number) => {
    const snapped = Math.abs(next) < 0.04 ? 0 : clamp(next, -1, 1);
    send({ type: 'param.set', id: param.id, value: snapped * 0.5 + 0.5 });
  };
  const set = (next: number) => {
    begin();
    write(next);
    end();
  };
  const angle = value * 135;
  const rad = (angle * Math.PI) / 180;
  const arcFrom = value >= 0 ? 0 : angle;
  const arcTo = value >= 0 ? angle : 0;
  const polar = (deg: number, radius: number): [number, number] => [
    32 + radius * Math.sin((deg * Math.PI) / 180),
    32 - radius * Math.cos((deg * Math.PI) / 180),
  ];
  const arcPath = (from: number, to: number, radius: number) => {
    const [x0, y0] = polar(from, radius);
    const [x1, y1] = polar(to, radius);
    const large = Math.abs(to - from) > 180 ? 1 : 0;
    return `M ${x0.toFixed(2)} ${y0.toFixed(2)} A ${radius} ${radius} 0 ${large} ${
      to >= from ? 1 : 0
    } ${x1.toFixed(2)} ${y1.toFixed(2)}`;
  };
  const radius = 24;
  const sweep = 2 * Math.PI * radius * 0.75;
  const [px, py] = polar(angle, radius - 11);

  return (
    <div className="smv-pan" style={{ '--pan-colour': colour } as CSSProperties}>
      <div
        className={`smv-pan-dial${dragging ? ' is-dragging' : ''}${Math.abs(value) < 0.005 ? ' is-center' : ''}`}
        role="slider"
        tabIndex={0}
        aria-label={`${name} pan`}
        aria-valuemin={-1}
        aria-valuemax={1}
        aria-valuenow={Number(value.toFixed(2))}
        aria-valuetext={formatPan(value)}
        title={`${name} pan: ${formatPan(value)} (double-click to center)`}
        onPointerDown={(event) => {
          event.currentTarget.setPointerCapture(event.pointerId);
          drag.current = { y: event.clientY, value };
          setDragging(true);
          begin();
        }}
        onPointerMove={(event) => {
          const current = drag.current;
          if (!current) return;
          const sensitivity = event.shiftKey ? 0.25 : 1;
          write(clamp(current.value + ((current.y - event.clientY) / 110) * sensitivity, -1, 1));
        }}
        onPointerUp={() => {
          if (!drag.current) return;
          drag.current = null;
          setDragging(false);
          end();
        }}
        onPointerCancel={() => {
          if (!drag.current) return;
          drag.current = null;
          setDragging(false);
          end();
        }}
        onDoubleClick={() => set(0)}
        onWheel={(event) => set(value + (event.deltaY < 0 ? 0.05 : -0.05))}
        onKeyDown={(event) => {
          const step = event.shiftKey ? 0.01 : 0.05;
          let delta = 0;
          if (event.key === 'ArrowUp' || event.key === 'ArrowRight') delta = step;
          else if (event.key === 'ArrowDown' || event.key === 'ArrowLeft') delta = -step;
          else if (event.key === 'Home') delta = -value;
          else return;
          event.preventDefault();
          set(value + delta);
        }}
      >
        <svg viewBox="0 0 64 64" aria-hidden="true">
          <circle
            className="smv-pan-track"
            cx="32"
            cy="32"
            r={radius}
            strokeDasharray={`${sweep} ${2 * Math.PI * radius}`}
            transform="rotate(135 32 32)"
          />
          <path className="smv-pan-arc" d={arcPath(arcFrom, arcTo, radius)} />
          <line className="smv-pan-top" x1="32" y1="4" x2="32" y2="9" />
          <circle className="smv-pan-cap" cx="32" cy="32" r="16" />
          <line
            className="smv-pan-pointer"
            x1={32 - Math.sin(rad) * 5}
            y1={32 + Math.cos(rad) * 5}
            x2={px}
            y2={py}
          />
        </svg>
      </div>
      <span className="smv-pan-name smv-mono">Pan</span>
      <button
        type="button"
        className="smv-pan-value smv-mono"
        title="Click to center"
        onClick={() => set(0)}
      >
        {formatPan(value)}
      </button>
    </div>
  );
}

/* -------------------------------------------------------------- slots -- */

function slotSummary(slot: MixerSlotState, def: MixerFxDef | undefined): string {
  if (!def) return slot.type;
  const changed = def.params.filter((param) => {
    const value = slot.params[param.id] ?? param.default;
    return Math.abs(value - param.default) > Math.max(1e-4, (param.max - param.min) * 0.002);
  });
  if (changed.length === 0) return `${def.name} ┬╖ factory default`;
  const parts = changed
    .slice(0, 3)
    .map((param) => `${param.name} ${formatFxValue(param, slot.params[param.id] ?? param.default)}`);
  const rest = changed.length > 3 ? ` +${changed.length - 3}` : '';
  return `${def.name} ┬╖ ${parts.join(', ')}${rest}`;
}

function SlotButton({
  channel,
  index,
  slot,
  mixer,
  selected,
  onSelect,
  onAssign,
}: {
  channel: MixerChannelState;
  index: number;
  slot: MixerSlotState;
  mixer: MixerState;
  selected: boolean;
  onSelect: () => void;
  onAssign: (type: string) => void;
}) {
  const colour = channelColour(channel.id);
  const def = catalogFor(mixer, slot.type);
  const letter = SLOT_LABELS[index] ?? String(index + 1);
  const filled = slot.type !== 'empty';

  if (!filled) {
    return (
      <div className={`smv-slot smv-slot--empty${selected ? ' is-selected' : ''}`}>
        <button
          type="button"
          className="smv-slot-empty-btn"
          onClick={onSelect}
          title={`Insert ${letter} - choose a processor`}
        >
          <span className="smv-slot-letter">{letter}</span>
          <span className="smv-slot-insert">insert</span>
        </button>
        <select
          className="smv-slot-picker"
          aria-label={`Insert ${letter} processor`}
          value="empty"
          onChange={(event) => {
            if (event.target.value !== 'empty') onAssign(event.target.value);
          }}
        >
          <option value="empty">+ FX</option>
          {mixer.catalog
            .filter((entry) => entry.id !== 'empty')
            .map((entry) => (
              <option key={entry.id} value={entry.id}>
                {entry.name}
              </option>
            ))}
        </select>
        <span className="smv-slot-led" aria-hidden="true" />
      </div>
    );
  }

  return (
    <div
      className={`smv-slot smv-slot--filled${slot.enabled ? ' is-on' : ' is-bypassed'}${
        selected ? ' is-selected' : ''
      }`}
      style={{ '--slot-colour': colour } as CSSProperties}
    >
      <button
        type="button"
        className="smv-slot-btn"
        onClick={onSelect}
        aria-pressed={selected}
        title={`${slotSummary(slot, def)} - click to edit${slot.enabled ? '' : ' (bypassed)'}`}
      >
        <span className="smv-slot-letter">{letter}</span>
        <span className="smv-slot-tag">{def?.tag ?? 'FX'}</span>
        <span className="smv-slot-name">{def?.name ?? slot.type}</span>
      </button>
      <button
        type="button"
        className="smv-slot-led"
        aria-label={`${def?.name ?? slot.type} ${slot.enabled ? 'bypass' : 'enable'}`}
        title={slot.enabled ? 'Active - click to bypass' : 'Bypassed - click to enable'}
        onClick={() => onAssign(slot.enabled ? 'bypass' : 'enable')}
      />
    </div>
  );
}

/* ------------------------------------------------------- insert editor -- */

function FxKnob({
  def,
  value,
  colour,
  onChange,
}: {
  def: MixerFxParamDef;
  value: number;
  colour: string;
  onChange: (value: number) => void;
}) {
  const drag = useRef<{ y: number; value: number } | null>(null);
  const [dragging, setDragging] = useState(false);
  const range = def.max - def.min;
  const norm = range > 0 ? clamp((value - def.min) / range, 0, 1) : 0;
  const angle = (-135 + 270 * norm) * (Math.PI / 180);
  const r = 22;
  const arc = 2 * Math.PI * r;
  const sweep = arc * 0.75;
  const tipX = 32 + Math.cos(angle) * 13;
  const tipY = 32 + Math.sin(angle) * 13;
  const tailX = 32 - Math.cos(angle) * 6;
  const tailY = 32 - Math.sin(angle) * 6;

  return (
    <div
      className={`smv-fx-knob${dragging ? ' is-dragging' : ''}`}
      style={{ '--fx-colour': colour } as CSSProperties}
    >
      <div
        className="smv-fx-dial"
        role="slider"
        tabIndex={0}
        aria-label={def.name}
        aria-valuemin={def.min}
        aria-valuemax={def.max}
        aria-valuenow={Number(value.toFixed(3))}
        aria-valuetext={formatFxValue(def, value)}
        title={`${def.name}: ${formatFxValue(def, value)} (double-click to reset)`}
        onPointerDown={(event) => {
          event.currentTarget.setPointerCapture(event.pointerId);
          drag.current = { y: event.clientY, value };
          setDragging(true);
        }}
        onPointerMove={(event) => {
          const current = drag.current;
          if (!current) return;
          const sensitivity = event.shiftKey ? 0.2 : 1;
          const delta = ((current.y - event.clientY) / 160) * range * sensitivity;
          onChange(clamp(current.value + delta, def.min, def.max));
        }}
        onPointerUp={() => {
          drag.current = null;
          setDragging(false);
        }}
        onPointerCancel={() => {
          drag.current = null;
          setDragging(false);
        }}
        onDoubleClick={() => onChange(def.default)}
        onKeyDown={(event) => {
          const step = event.shiftKey ? range / 200 : range / 50;
          let delta = 0;
          if (event.key === 'ArrowUp' || event.key === 'ArrowRight') delta = step;
          else if (event.key === 'ArrowDown' || event.key === 'ArrowLeft') delta = -step;
          else if (event.key === 'Home') delta = def.min - value;
          else if (event.key === 'End') delta = def.max - value;
          else return;
          event.preventDefault();
          onChange(clamp(value + delta, def.min, def.max));
        }}
      >
        <svg viewBox="0 0 64 64" aria-hidden="true">
          <circle
            className="smv-fx-track"
            cx="32"
            cy="32"
            r={r}
            strokeDasharray={`${sweep} ${arc}`}
            transform="rotate(135 32 32)"
          />
          <circle
            className="smv-fx-arc"
            cx="32"
            cy="32"
            r={r}
            strokeDasharray={`${sweep * norm} ${arc}`}
            transform="rotate(135 32 32)"
          />
          <circle className="smv-fx-cap" cx="32" cy="32" r="16" />
          <line className="smv-fx-pointer" x1={tailX} y1={tailY} x2={tipX} y2={tipY} />
        </svg>
      </div>
      <span className="smv-fx-name">{def.name}</span>
      <span className="smv-fx-value smv-mono">{formatFxValue(def, value)}</span>
    </div>
  );
}

function FxEditor({
  mixer,
  channel,
  slotIndex,
  slot,
  onSend,
  onSelectSlot,
  onClose,
}: {
  mixer: MixerState;
  channel: MixerChannelState;
  slotIndex: number;
  slot: MixerSlotState;
  onSend: (
    payload: string,
    immediate?: boolean,
    context?: { channelId: string; slotIndex: number; params: Record<string, number> },
  ) => void;
  onSelectSlot: (channelId: string, slotIndex: number) => void;
  onClose: () => void;
}) {
  const colour = channelColour(channel.id);
  const def = catalogFor(mixer, slot.type);
  const filled = slot.type !== 'empty';
  const [draft, setDraft] = useState<Record<string, number> | null>(null);
  const values: Record<string, number> = { ...(def ? defaultsFor(def) : {}), ...slot.params, ...(draft ?? {}) };
  const letter = SLOT_LABELS[slotIndex] ?? String(slotIndex + 1);

  // The plugin state catches up after each action; the local draft keeps the
  // knob following the pointer in the meantime.
  useEffect(() => {
    setDraft(null);
  }, [slot.type, slot.enabled, slotIndex, channel.id]);

  const commit = (next: Record<string, number>, immediate: boolean) => {
    if (!def || !filled) return;
    onSend(
      slotCommand(channel.id, slotIndex, slot.type, slot.enabled, mixer.catalog, next),
      immediate,
      { channelId: channel.id, slotIndex, params: next },
    );
  };
  const setValue = (id: string, value: number) => {
    if (!def) return;
    const next = { ...values, [id]: value };
    setDraft(next);
    commit(next, false);
  };
  const assign = (type: string) => {
    const nextDef = catalogFor(mixer, type);
    onSend(slotCommand(channel.id, slotIndex, type, true, mixer.catalog, defaultsFor(nextDef)), true);
  };
  const toggleBypass = () => {
    if (!def) return;
    onSend(slotCommand(channel.id, slotIndex, slot.type, !slot.enabled, mixer.catalog, values), true);
  };
  const remove = () => onSend(`${channel.id}|${slotIndex}|empty`, true);
  const resetDefaults = () => {
    if (!def) return;
    setDraft(null);
    onSend(slotCommand(channel.id, slotIndex, slot.type, slot.enabled, mixer.catalog, defaultsFor(def)), true);
  };

  const choices = def ? def.params.filter((param) => param.choices) : [];
  const continuous = def ? def.params.filter((param) => !param.choices) : [];

  return (
    <aside className="smv-editor" style={{ '--ch-colour': colour } as CSSProperties} aria-label="Insert editor">
      <header className="smv-editor-head">
        <div className="smv-editor-title">
          <span className="smv-kicker smv-mono">
            {channel.name} ┬╖ INSERT {letter}
          </span>
          <strong>{filled && def ? def.name : 'Empty insert'}</strong>
        </div>
        <button type="button" className="smv-editor-close" onClick={onClose} aria-label="Close insert editor">
          ├ù
        </button>
      </header>

      {!filled && (
        <>
          <p className="smv-editor-hint">
            Choose a processor for slot {letter} of the {channel.name} strip.
          </p>
          <div className="smv-fx-picker">
            {mixer.catalog
              .filter((entry) => entry.id !== 'empty')
              .map((entry) => (
                <button
                  key={entry.id}
                  type="button"
                  className="smv-fx-pick"
                  onClick={() => assign(entry.id)}
                >
                  <span className="smv-fx-pick-tag smv-mono">{entry.tag}</span>
                  <span>{entry.name}</span>
                  <em className="smv-mono">{entry.params.length} ctl</em>
                </button>
              ))}
          </div>
        </>
      )}

      {filled && def && (
        <>
          <div className="smv-editor-bar">
            <button
              type="button"
              className={`smv-bypass${slot.enabled ? ' is-active' : ''}`}
              onClick={toggleBypass}
              aria-pressed={!slot.enabled}
            >
              <span className="smv-bypass-led" aria-hidden="true" />
              {slot.enabled ? 'ACTIVE' : 'BYPASSED'}
            </button>
            <span className="smv-editor-tag smv-mono">{def.tag}</span>
          </div>

          <div className="smv-knob-grid">
            {continuous.map((param) => (
              <FxKnob
                key={param.id}
                def={param}
                value={values[param.id] ?? param.default}
                colour={colour}
                onChange={(value) => setValue(param.id, value)}
              />
            ))}
          </div>

          {choices.map((param) => {
            const options = param.choices.split('|');
            const current = Math.round((values[param.id] ?? param.default) - param.min);
            return (
              <div className="smv-choice-row" key={param.id}>
                <span className="smv-choice-label smv-mono">{param.name}</span>
                <div className="smv-choice-options" role="group" aria-label={param.name}>
                  {options.map((option, index) => (
                    <button
                      key={option}
                      type="button"
                      className={index === current ? 'is-on' : ''}
                      aria-pressed={index === current}
                      onClick={() => {
                        const next = { ...values, [param.id]: param.min + index };
                        setDraft(next);
                        commit(next, true);
                      }}
                    >
                      {option}
                    </button>
                  ))}
                </div>
              </div>
            );
          })}

          <div className="smv-editor-actions">
            <button type="button" className="smv-text-btn" onClick={resetDefaults}>
              Defaults
            </button>
            <button type="button" className="smv-text-btn smv-text-btn--danger" onClick={remove}>
              Remove insert
            </button>
          </div>
        </>
      )}

      <footer className="smv-chain smv-mono" aria-label="Signal chain">
        <span>IN</span>
        {channel.slots.map((entry, index) => {
          const entryDef = catalogFor(mixer, entry.type);
          const active = entry.type !== 'empty';
          const isCurrent = index === slotIndex;
          return (
            <span key={index} className="smv-chain-step">
              <i>ΓÇ║</i>
              <button
                type="button"
                className={`${active ? 'is-filled' : ''}${active && !entry.enabled ? ' is-bypassed' : ''}${
                  isCurrent ? ' is-current' : ''
                }`}
                title={active ? `${entryDef?.name ?? entry.type} (click to edit)` : `Empty slot ${SLOT_LABELS[index]}`}
                onClick={() => onSelectSlot(channel.id, index)}
              >
                {SLOT_LABELS[index]}:{active ? entryDef?.tag ?? entry.type : 'ΓÇö'}
              </button>
            </span>
          );
        })}
        <span className="smv-chain-step"><i>ΓÇ║</i><b>{channel.master ? 'OUT' : 'MASTER'}</b></span>
      </footer>
    </aside>
  );
}

/* --------------------------------------------------------------- strip -- */

function ChannelStrip({
  channel,
  mixer,
  params,
  selected,
  onSelectSlot,
  onAssignSlot,
}: {
  channel: MixerChannelState;
  mixer: MixerState;
  params: Params;
  selected: { channelId: string; slotIndex: number } | null;
  onSelectSlot: (slotIndex: number) => void;
  onAssignSlot: (slotIndex: number, action: string) => void;
}) {
  const colour = channelColour(channel.id);
  const gainParam = params[channel.master ? 'mix_master_gain' : `mix_${channel.id}_gain`];
  const panParam = channel.master ? undefined : params[`mix_${channel.id}_pan`];
  const muteParam = channel.master ? undefined : params[`track_${channel.id}_mute`];
  const soloParam = channel.master ? undefined : params[`track_${channel.id}_solo`];
  const muted = isOn(muteParam);
  const soloed = isOn(soloParam);
  const meterIds = channel.master ? ['out.l', 'out.r'] : [`${channel.id}.lvl`];
  const channelIndex = mixer.channels.findIndex((entry) => entry.id === channel.id);
  const activeInserts = channel.slots.filter((slot) => slot.type !== 'empty' && slot.enabled).length;
  const loadedInserts = channel.slots.filter((slot) => slot.type !== 'empty').length;
  const faderHeight = channel.master ? 192 : 176;

  return (
    <section
      className={`smv-strip${channel.master ? ' smv-strip--master' : ''}${muted ? ' is-muted' : ''}${
        soloed ? ' is-soloed' : ''
      }`}
      data-channel={channel.id}
      aria-label={`${channel.name} strip`}
      style={{ '--ch-colour': colour } as CSSProperties}
    >
      <div className="smv-strip-cap" aria-hidden="true" />
      <header className="smv-strip-head">
        <span className="smv-strip-name">{channel.name}</span>
        <span className="smv-strip-sub smv-mono">
          <i className="smv-strip-ch smv-mono">
            {channel.master ? 'M' : channelIndex + 1}
          </i>
          {channel.master ? 'MAIN OUT 1-2' : `MIDI ${channelIndex + 1} ┬╖ BUS`}
        </span>
      </header>

      <div className="smv-inserts">
        <div className="smv-section-label smv-mono">
          <span>Inserts</span>
          <span className="smv-insert-count" title={`${activeInserts} active, ${loadedInserts} loaded of 3 slots`}>
            {loadedInserts}/3{activeInserts !== loadedInserts ? ` ┬╖ ${activeInserts} on` : ''}
          </span>
        </div>
        {channel.slots.map((slot, index) => (
          <div key={index} data-slot={`${channel.id}:${index}`}>
            <SlotButton
              channel={channel}
              index={index}
              slot={slot}
              mixer={mixer}
              selected={selected?.channelId === channel.id && selected?.slotIndex === index}
              onSelect={() => onSelectSlot(index)}
              onAssign={(action) => onAssignSlot(index, action)}
            />
          </div>
        ))}
      </div>

      <div className="smv-pan-row">
        {channel.master ? (
          <div className="smv-master-badge">
            <span className="smv-mono">STEREO</span>
            <em className="smv-mono">BUS</em>
          </div>
        ) : (
          <PanDial param={panParam} colour={colour} name={channel.name} />
        )}
      </div>

      <div className="smv-automation-row">
        {channel.master ? (
          <span className="smv-master-route smv-mono">SUM ΓåÆ OUT</span>
        ) : (
          <>
            <button
              type="button"
              className={`smv-ms smv-ms--mute${muted ? ' is-on' : ''}`}
              aria-pressed={muted}
              title="Mute"
              onClick={() => toggleParam(muteParam)}
            >
              M
            </button>
            <button
              type="button"
              className={`smv-ms smv-ms--solo${soloed ? ' is-on' : ''}`}
              aria-pressed={soloed}
              title="Solo"
              onClick={() => toggleParam(soloParam)}
            >
              S
            </button>
            <span className="smv-route smv-mono" title="Output routing">ΓåÆ MSTR</span>
          </>
        )}
      </div>

      <div className="smv-fader-row">
        <MixerFader
          param={gainParam}
          colour={colour}
          ariaLabel={`${channel.name} fader`}
          height={faderHeight}
        />
        <div className="smv-meter-col">
          <StripMeter ids={meterIds} height={faderHeight} labels />
        </div>
      </div>
    </section>
  );
}

/* ---------------------------------------------------------------- view -- */

export function SmokinmelodyView({
  surface,
  params,
}: {
  surface: SurfaceDef;
  params: Params;
  name?: string;
  theme?: string;
  onThemeChange?: (theme: string) => void;
}) {
  const pluginState = usePluginState();
  const mixer = mixerFromState(pluginState);
  const [tab, setTab] = useState<ModeTab>('mixer');
  const [selected, setSelected] = useState<{ channelId: string; slotIndex: number } | null>(null);

  // Coalesce continuous insert edits (knob drags) so the host bridge gets at
  // most one edit per ~50 ms while pointer-up changes are sent immediately.
  // The pending edit keeps its slot identity and parameter values so a quick
  // bypass click right after a drag still carries the latest value.
  const pendingRef = useRef<{
    payload: string | null;
    timer: ReturnType<typeof setTimeout> | null;
    channelId: string;
    slotIndex: number;
    params: Record<string, number> | null;
  }>({ payload: null, timer: null, channelId: '', slotIndex: -1, params: null });

  useEffect(
    () => () => {
      if (pendingRef.current.timer !== null) clearTimeout(pendingRef.current.timer);
    },
    [],
  );

  // Sends whatever continuous edit is waiting (if any) right now. Never drops
  // a pending edit: it goes out before the action that triggered the flush.
  const flushPending = useCallback(() => {
    const pending = pendingRef.current;
    if (pending.timer !== null) {
      clearTimeout(pending.timer);
      pending.timer = null;
    }
    if (pending.payload !== null) {
      const payload = pending.payload;
      pending.payload = null;
      pending.channelId = '';
      pending.slotIndex = -1;
      pending.params = null;
      send({ type: 'action', id: 'mixer.slot', payload });
    }
  }, []);

  const sendImmediate = useCallback(
    (payload: string) => {
      flushPending();
      send({ type: 'action', id: 'mixer.slot', payload });
    },
    [flushPending],
  );

  const sendSlot = useCallback(
    (
      payload: string,
      immediate = false,
      context?: { channelId: string; slotIndex: number; params: Record<string, number> },
    ) => {
      if (immediate) {
        sendImmediate(payload);
        return;
      }
      const pending = pendingRef.current;
      pending.payload = payload;
      pending.channelId = context?.channelId ?? '';
      pending.slotIndex = context?.slotIndex ?? -1;
      pending.params = context?.params ?? null;
      if (pending.timer === null) pending.timer = setTimeout(flushPending, 50);
    },
    [flushPending, sendImmediate],
  );

  const selectSlot = useCallback(
    (channelId: string, slotIndex: number) => {
      flushPending();
      setSelected({ channelId, slotIndex });
    },
    [flushPending],
  );

  const assignSlot = (channelId: string, slotIndex: number, action: string) => {
    const channel = mixer?.channels.find((entry) => entry.id === channelId);
    const slot = channel?.slots[slotIndex];
    if (!channel || !slot || !mixer) return;
    if (action === 'bypass' || action === 'enable') {
      const enabled = action === 'enable';
      const pending = pendingRef.current;
      const latest =
        pending.payload !== null &&
        pending.channelId === channelId &&
        pending.slotIndex === slotIndex &&
        pending.params
          ? pending.params
          : slot.params;
      // sendImmediate flushes the pending knob edit first, then this command
      // carries the same latest values so the bypass never reverts them.
      sendImmediate(slotCommand(channelId, slotIndex, slot.type, enabled, mixer.catalog, latest));
      return;
    }
    const def = catalogFor(mixer, action);
    sendImmediate(slotCommand(channelId, slotIndex, action, true, mixer.catalog, defaultsFor(def)));
    setSelected({ channelId, slotIndex });
  };

  const resetMixer = () => {
    flushPending();
    send({ type: 'action', id: 'mixer.reset' });
  };

  const selectedChannel = selected ? mixer?.channels.find((entry) => entry.id === selected.channelId) : undefined;
  const selectedSlot = selectedChannel?.slots[selected?.slotIndex ?? -1];
  const totalSlots = mixer ? mixer.channels.reduce((sum, entry) => sum + entry.slots.length, 0) : 0;
  const activeFx = mixer
    ? mixer.channels.reduce(
        (sum, entry) => sum + entry.slots.filter((slot) => slot.type !== 'empty' && slot.enabled).length,
        0,
      )
    : 0;
  const loadedFx = mixer
    ? mixer.channels.reduce(
        (sum, entry) => sum + entry.slots.filter((slot) => slot.type !== 'empty').length,
        0,
      )
    : 0;

  return (
    <div className="smv">
      <header className="smv-header">
        <div className="smv-brand">
          <span className="smv-brand-wave" aria-hidden="true">
            <i />
            <i />
            <i />
            <i />
            <i />
          </span>
          <div>
            <h1>SmokinMelody</h1>
            <span className="smv-brand-sub smv-mono">OVERLAY MELODY ┬╖ 5-TRACK MIXER</span>
          </div>
        </div>

        <nav className="smv-tabs" role="tablist" aria-label="Editor page">
          {MODE_TABS.map((entry) => (
            <button
              key={entry}
              type="button"
              role="tab"
              aria-selected={tab === entry}
              className={tab === entry ? 'is-active' : ''}
              onClick={() => setTab(entry)}
            >
              {entry === 'mixer' ? 'Mixer' : 'Rack'}
            </button>
          ))}
        </nav>

        <div className="smv-header-actions">
          {tab === 'mixer' && mixer && (
            <>
              <span className="smv-stat smv-mono" title={`${loadedFx} loaded, ${activeFx} active inserts of ${totalSlots} slots`}>
                <i className={activeFx > 0 ? 'is-on' : ''} aria-hidden="true" />
                FX {activeFx}/{totalSlots}
              </span>
              <button
                type="button"
                className="smv-ghost-btn"
                onClick={resetMixer}
                disabled={loadedFx === 0}
                title="Clear every insert slot"
              >
                Clear inserts
              </button>
            </>
          )}
        </div>
      </header>

      {tab === 'rack' ? (
        <div className="smv-rack">
          <Surface def={surface} params={params} />
        </div>
      ) : !mixer ? (
        <div className="smv-empty">Waiting for the mixer stateΓÇª</div>
      ) : (
        <div className="smv-console">
          <div className="smv-strips-wrap">
            <div className="smv-strips">
              {mixer.channels
                .filter((channel) => !channel.master)
                .map((channel) => (
                  <ChannelStrip
                    key={channel.id}
                    channel={channel}
                    mixer={mixer}
                    params={params}
                    selected={selected}
                    onSelectSlot={(slotIndex) => selectSlot(channel.id, slotIndex)}
                    onAssignSlot={(slotIndex, action) => assignSlot(channel.id, slotIndex, action)}
                  />
                ))}
              <div className="smv-strips-gap" aria-hidden="true" />
              {mixer.channels
                .filter((channel) => channel.master)
                .map((channel) => (
                  <ChannelStrip
                    key={channel.id}
                    channel={channel}
                    mixer={mixer}
                    params={params}
                    selected={selected}
                    onSelectSlot={(slotIndex) => selectSlot(channel.id, slotIndex)}
                    onAssignSlot={(slotIndex, action) => assignSlot(channel.id, slotIndex, action)}
                  />
                ))}
            </div>
          </div>

          {selected && selectedChannel && selectedSlot ? (
            <FxEditor
              key={`${selected.channelId}:${selected.slotIndex}:${selectedSlot.type}:${selectedSlot.enabled ? 'on' : 'off'}`}
              mixer={mixer}
              channel={selectedChannel}
              slotIndex={selected.slotIndex}
              slot={selectedSlot}
              onSend={sendSlot}
              onSelectSlot={selectSlot}
              onClose={() => {
                flushPending();
                setSelected(null);
              }}
            />
          ) : (
            <aside className="smv-editor smv-editor--idle" aria-label="Insert editor">
              <header className="smv-editor-head">
                <div className="smv-editor-title">
                  <span className="smv-kicker smv-mono">Insert editor</span>
                  <strong>No insert selected</strong>
                </div>
              </header>
              <p className="smv-editor-hint">
                Click an insert slot on any strip (or pick a processor from its <b>+ FX</b>{' '}
                menu) to open it here. Each track and the master bus carry three
                insert slots; signal runs insert A ΓåÆ B ΓåÆ C ΓåÆ pan ΓåÆ fader ΓåÆ master.
              </p>
              <ol className="smv-legend">
                <li><i className="smv-legend-led is-on" /> Lit slot LED: insert active</li>
                <li><i className="smv-legend-led" /> Dark LED: bypassed</li>
                <li><span className="smv-legend-ms">M</span> Mute / <span className="smv-legend-ms">S</span> Solo</li>
                <li><span className="smv-legend-fader" /> Drag a fader; double-click for 0 dB</li>
              </ol>
            </aside>
          )}
        </div>
      )}
    </div>
  );
}


