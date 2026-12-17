// SmokinMelody mixer payload (uiStateJson()["mixer"]) and helpers.
//
// The plugin owns the truth: every channel strip has three insert slots and
// the catalogue lists every built-in effect with its parameter descriptors.
// The browser preview (no WebView2) mirrors the same catalogue in
// `smokinmelodyMockMixer` so the console can be developed without a DAW.

export interface MixerFxParamDef {
  id: string;
  name: string;
  min: number;
  max: number;
  default: number;
  unit: string;
  choices: string;
}

export interface MixerFxDef {
  id: string;
  name: string;
  tag: string;
  params: MixerFxParamDef[];
}

export interface MixerSlotState {
  type: string;
  enabled: boolean;
  params: Record<string, number>;
}

export interface MixerChannelState {
  id: string;
  name: string;
  master: boolean;
  slots: MixerSlotState[];
}

export interface MixerState {
  slotsPerTrack: number;
  channels: MixerChannelState[];
  catalog: MixerFxDef[];
}

/** Per-channel accent colours; Pro Tools-like track colour coding. */
export const CHANNEL_COLOURS: Record<string, string> = {
  progression: '#ff8a3d',
  bass: '#35c9d8',
  accents: '#b48cff',
  rhythm: '#5bd18b',
  vocals: '#ff6fa5',
  master: '#e6e0d4',
};

export function channelColour(id: string): string {
  return CHANNEL_COLOURS[id] ?? '#9aa3ad';
}

export function mixerFromState(state: unknown): MixerState | null {
  if (!state || typeof state !== 'object') return null;
  const mixer = (state as { mixer?: unknown }).mixer;
  if (!mixer || typeof mixer !== 'object') return null;
  const candidate = mixer as Partial<MixerState>;
  if (!Array.isArray(candidate.channels) || !Array.isArray(candidate.catalog)) return null;
  return candidate as MixerState;
}

export function catalogFor(mixer: MixerState, type: string): MixerFxDef | undefined {
  return mixer.catalog.find((entry) => entry.id === type);
}

/** Parses an FX parameter into a base value and serialises it back. */
export function slotCommand(
  channelId: string,
  slotIndex: number,
  type: string,
  enabled: boolean,
  catalog: MixerFxDef[],
  params: Record<string, number>,
): string {
  if (type === 'empty') return `${channelId}|${slotIndex}|empty`;
  const def = catalog.find((entry) => entry.id === type);
  const values = (def?.params ?? []).map((param) => {
    const rawValue = params[param.id];
    const value = Number.isFinite(rawValue) ? rawValue : param.default;
    return String(Number(value.toFixed(4)));
  });
  return `${channelId}|${slotIndex}|${type}|${enabled ? 1 : 0}|${values.join(',')}`;
}

export function defaultsFor(def: MixerFxDef | undefined): Record<string, number> {
  const out: Record<string, number> = {};
  for (const param of def?.params ?? []) out[param.id] = param.default;
  return out;
}

export function formatFxValue(param: MixerFxParamDef, value: number): string {
  const choices = param.choices ? param.choices.split('|') : [];
  if (choices.length > 1) {
    const index = Math.max(0, Math.min(choices.length - 1, Math.round(value - param.min)));
    return choices[index] ?? String(value);
  }
  const unit = param.unit;
  if (unit === 'Hz') {
    const khz = value >= 1000;
    return `${khz ? (value / 1000).toFixed(value >= 10000 ? 0 : 1) : Math.round(value)} ${khz ? 'kHz' : 'Hz'}`;
  }
  if (unit === 'ms') return `${Math.round(value)} ms`;
  if (unit === ':1') return `${value >= 10 ? value.toFixed(1) : value.toFixed(2)}:1`;
  if (unit === 'dB') return `${value >= 0 ? '+' : ''}${value.toFixed(1)} dB`;
  const range = param.max - param.min;
  if (range <= 1.0001) return `${Math.round(value * 100)}%`;
  return value.toFixed(2);
}

// ---------------------------------------------------------------------------
// Browser preview (mirrors plugins/smokinmelody/src/mixer/MixerFx.h)
// ---------------------------------------------------------------------------

function p(
  id: string,
  name: string,
  min: number,
  max: number,
  def: number,
  unit = '',
  choices = '',
): MixerFxParamDef {
  return { id, name, min, max, default: def, unit, choices };
}

const MOCK_CATALOG: MixerFxDef[] = [
  { id: 'empty', name: 'Empty', tag: '--', params: [] },
  {
    id: 'eq',
    name: 'Console EQ',
    tag: 'EQ',
    params: [
      p('low_gain', 'Low', -15, 15, 0, 'dB'),
      p('low_freq', 'Low Freq', 40, 400, 120, 'Hz'),
      p('mid_gain', 'Mid', -15, 15, 0, 'dB'),
      p('mid_freq', 'Mid Freq', 200, 6000, 1000, 'Hz'),
      p('mid_q', 'Mid Q', 0.2, 6, 1),
      p('high_gain', 'High', -15, 15, 0, 'dB'),
      p('high_freq', 'High Freq', 2000, 16000, 8000, 'Hz'),
    ],
  },
  {
    id: 'comp',
    name: 'Compressor',
    tag: 'CMP',
    params: [
      p('threshold', 'Threshold', -48, 0, -18, 'dB'),
      p('ratio', 'Ratio', 1, 20, 4, ':1'),
      p('attack', 'Attack', 0.5, 100, 10, 'ms'),
      p('release', 'Release', 20, 1000, 120, 'ms'),
      p('knee', 'Knee', 0, 24, 6, 'dB'),
      p('makeup', 'Makeup', 0, 24, 0, 'dB'),
      p('mix', 'Mix', 0, 1, 1),
    ],
  },
  {
    id: 'drive',
    name: 'Drive',
    tag: 'DRV',
    params: [
      p('drive', 'Drive', 0, 10, 3),
      p('tone', 'Tone', 0, 1, 0.6),
      p('mix', 'Mix', 0, 1, 1),
      p('output', 'Output', -12, 12, 0, 'dB'),
    ],
  },
  {
    id: 'chorus',
    name: 'Chorus',
    tag: 'CHR',
    params: [
      p('rate', 'Rate', 0.05, 5, 0.6, 'Hz'),
      p('depth', 'Depth', 0, 10, 3, 'ms'),
      p('mix', 'Mix', 0, 1, 0.4),
      p('width', 'Width', 0, 1, 0.8),
    ],
  },
  {
    id: 'delay',
    name: 'Delay',
    tag: 'DLY',
    params: [
      p('time', 'Time', 20, 1000, 280, 'ms'),
      p('feedback', 'Feedback', 0, 0.9, 0.3),
      p('tone', 'Tone', 0, 1, 0.45),
      p('mix', 'Mix', 0, 1, 0.25),
      p('pingpong', 'Ping-Pong', 0, 1, 0, '', 'Off|On'),
    ],
  },
  {
    id: 'reverb',
    name: 'Reverb',
    tag: 'RVB',
    params: [
      p('size', 'Size', 0, 1, 0.5),
      p('damping', 'Damping', 0, 1, 0.5),
      p('width', 'Width', 0, 1, 1),
      p('predelay', 'Pre-delay', 0, 120, 12, 'ms'),
      p('mix', 'Mix', 0, 1, 0.3),
    ],
  },
  {
    id: 'filter',
    name: 'Filter',
    tag: 'FLT',
    params: [
      p('cutoff', 'Cutoff', 30, 18000, 4000, 'Hz'),
      p('resonance', 'Resonance', 0, 0.95, 0.2),
      p('mode', 'Mode', 0, 3, 0, '', 'LP|HP|BP|Notch'),
      p('mix', 'Mix', 0, 1, 1),
    ],
  },
  {
    id: 'limiter',
    name: 'Limiter',
    tag: 'LIM',
    params: [
      p('ceiling', 'Ceiling', -12, 0, -0.6, 'dB'),
      p('release', 'Release', 5, 500, 80, 'ms'),
      p('drive', 'Drive', 0, 12, 0),
    ],
  },
];

const MOCK_CHANNELS: Array<{ id: string; name: string; master: boolean }> = [
  { id: 'progression', name: 'Progression', master: false },
  { id: 'bass', name: 'Bass', master: false },
  { id: 'accents', name: 'Accents', master: false },
  { id: 'rhythm', name: 'Rhythm', master: false },
  { id: 'vocals', name: 'Background Vocals', master: false },
  { id: 'master', name: 'Master', master: true },
];

export function createMockMixer(): MixerState {
  return {
    slotsPerTrack: 3,
    catalog: MOCK_CATALOG,
    channels: MOCK_CHANNELS.map((channel) => ({
      ...channel,
      slots: Array.from({ length: 3 }, () => ({ type: 'empty', enabled: false, params: {} })),
    })),
  };
}

/** Browser-only stand-in for uiAction("mixer.slot" | "mixer.reset"). */
export function applyMockMixerAction(
  mixer: MixerState,
  actionId: string,
  payload: string,
): void {
  if (actionId === 'mixer.reset') {
    for (const channel of mixer.channels) {
      for (const slot of channel.slots) {
        slot.type = 'empty';
        slot.enabled = false;
        slot.params = {};
      }
    }
    return;
  }
  if (actionId !== 'mixer.slot') return;
  const parts = payload.split('|');
  if (parts.length < 3) return;
  const channel = mixer.channels.find((entry) => entry.id === parts[0]);
  const slotIndex = Math.round(Number(parts[1]));
  if (!channel || !(slotIndex >= 0 && slotIndex < channel.slots.length)) return;
  const def = mixer.catalog.find((entry) => entry.id === parts[2]);
  const slot = channel.slots[slotIndex]!;
  if (!def || def.id === 'empty') {
    slot.type = 'empty';
    slot.enabled = false;
    slot.params = {};
    return;
  }
  slot.type = def.id;
  slot.enabled = parts.length >= 4 ? parts[3] === '1' : true;
  const values = parts.length >= 5 ? parts[4].split(',') : [];
  const params: Record<string, number> = {};
  def.params.forEach((param, index) => {
    const value = values[index] !== undefined ? Number(values[index]) : param.default;
    params[param.id] = Number.isFinite(value) ? Math.max(param.min, Math.min(param.max, value)) : param.default;
  });
  slot.params = params;
}
