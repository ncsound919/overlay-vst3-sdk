import type { MixerChannelState, MixerState, Pattern, SequencerState } from '../types/protocol';

export interface RouteTarget {
  id: string;
  label: string;
  kind: 'channel' | 'bus' | 'master';
}

export function getRouteTargets(mixer: MixerState): RouteTarget[] {
  return [
    ...mixer.channels.map((c) => ({ id: c.id, label: `${c.name} (${c.id})`, kind: 'channel' as const })),
    ...mixer.buses.map((b) => ({ id: b.id, label: `${b.name}`, kind: 'bus' as const })),
    { id: mixer.master.id, label: mixer.master.name, kind: 'master' as const },
  ];
}

export function resolveMixerChannelId(channelId: string | undefined, mixer: MixerState, trackIndex?: number): string | null {
  if (channelId) {
    const direct = mixer.channels.find((c) => c.id === channelId) ?? mixer.buses.find((b) => b.id === channelId) ?? (mixer.master.id === channelId ? mixer.master : null);
    if (direct && direct.id !== mixer.master.id && !direct.id.startsWith('bus-')) return direct.id;
    const byName = mixer.channels.find((c) => c.name.toLowerCase() === channelId.toLowerCase());
    if (byName) return byName.id;
    const trackMatch = /^track[-_ ]?(\d+)$/i.exec(channelId);
    if (trackMatch) {
      const idx = Math.max(1, Number(trackMatch[1])) - 1;
      return mixer.channels[idx]?.id ?? null;
    }
    if (channelId === 'drums' || channelId === 'pads') return mixer.channels[0]?.id ?? null;
    if (channelId === 'synth') return mixer.channels[5]?.id ?? mixer.channels[0]?.id ?? null;
    if (channelId === 'midi') return mixer.channels[4]?.id ?? mixer.channels[0]?.id ?? null;
  }
  if (typeof trackIndex === 'number') return mixer.channels[trackIndex]?.id ?? null;
  return null;
}

export function patternsForMixerChannel(channelId: string, sequencer: SequencerState, mixer: MixerState): Pattern[] {
  return sequencer.patterns.filter((p) => resolveMixerChannelId(p.channelId, mixer) === channelId || p.channelId === channelId);
}

export function describeChannelRouting(channel: MixerChannelState, sequencer: SequencerState, mixer: MixerState): string {
  const pats = patternsForMixerChannel(channel.id, sequencer, mixer);
  if (pats.length === 0) return channel.source || 'Unrouted';
  const names = pats.slice(0, 2).map((p) => p.name).join(', ');
  return pats.length > 2 ? `${names} +${pats.length - 2}` : names;
}