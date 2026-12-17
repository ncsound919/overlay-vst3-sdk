import { bankColor } from '../components/controls/Pad';
import { resolveMixerChannelId } from './routing';
import type { MixerChannelState, MixerState, SequencerState } from '../types/protocol';

/**
 * Mixer strip colour coding.
 *
 * The console used to paint every strip from its own stored colour, so it
 * never lined up with the Perform screen. Here one rule decides the accent:
 *
 * - pad channels (source "Pad A03") follow the pad's bank colour, exactly
 *   like the pads in Perform and the slice strip in the Editor;
 * - program channels follow the colour of the pattern routed to them, so the
 *   strip matches the Playlist block and the Piano Roll lane;
 * - buses and master keep their console colour (they are not pads/programs).
 */

const BANK_LETTERS = 'ABCDEFGH';
const PAD_SOURCE = /^pad\s*([A-H])\s*0?([1-9]|1[0-6])$/i;

/** Absolute pad index (0-127) for a channel source like "Pad A03", else null. */
export function padFromSource(source: string | undefined): number | null {
  if (!source) return null;
  const match = PAD_SOURCE.exec(source.trim());
  if (!match) return null;
  const bank = BANK_LETTERS.indexOf(match[1].toUpperCase());
  const slot = Number(match[2]);
  if (bank < 0 || !Number.isInteger(slot) || slot < 1 || slot > 16) return null;
  return bank * 16 + (slot - 1);
}

export type StripAccentKind = 'pad' | 'program' | 'bus' | 'master' | 'plain';

export interface StripAccent {
  color: string;
  /** Tinted companion for borders and backgrounds. */
  soft: string;
  kind: StripAccentKind;
  /** Short badge: "A03" for a pad, "PRG"/"BUS"/"MST" otherwise. */
  tag: string;
}

function softOf(color: string): string {
  return `color-mix(in srgb, ${color} 24%, transparent)`;
}

export function stripAccent(
  channel: MixerChannelState,
  sequencer: SequencerState,
  mixer: MixerState,
): StripAccent {
  const pad = padFromSource(channel.source);
  if (pad !== null) {
    const color = bankColor(pad);
    const tag = `${BANK_LETTERS[Math.floor(pad / 16)]}${String((pad % 16) + 1).padStart(2, '0')}`;
    return { color, soft: softOf(color), kind: 'pad', tag };
  }
  if (mixer.buses.some((bus) => bus.id === channel.id)) {
    return { color: channel.color, soft: softOf(channel.color), kind: 'bus', tag: 'BUS' };
  }
  if (channel.id === mixer.master.id) {
    return { color: channel.color, soft: softOf(channel.color), kind: 'master', tag: 'MST' };
  }
  const pattern = sequencer.patterns.find(
    (p) => resolveMixerChannelId(p.channelId, mixer) === channel.id,
  );
  if (pattern) {
    return { color: pattern.color, soft: softOf(pattern.color), kind: 'program', tag: 'PRG' };
  }
  return { color: channel.color, soft: softOf(channel.color), kind: 'plain', tag: 'CH' };
}

/** Strips visible at once. The console pages by this to keep 8 on screen. */
export const MIXER_BANK_SIZE = 8;
/** Full console width the pager offers (MPC-scale 48 input channels). */
export const MIXER_MAX_CHANNELS = 48;

export interface MixerBank {
  index: number;
  /** Inclusive channel index range. */
  start: number;
  end: number;
  label: string;
  /** False when the engine exposes no channels in this range yet. */
  allocated: boolean;
}

export function mixerBanks(channelCount: number): MixerBank[] {
  const rounded = Math.ceil(Math.max(0, channelCount) / MIXER_BANK_SIZE) * MIXER_BANK_SIZE;
  const total = Math.max(MIXER_MAX_CHANNELS, rounded);
  return Array.from({ length: total / MIXER_BANK_SIZE }, (_, index) => {
    const start = index * MIXER_BANK_SIZE;
    const end = start + MIXER_BANK_SIZE;
    return { index, start, end, label: `${start + 1}–${end}`, allocated: channelCount > start };
  });
}
