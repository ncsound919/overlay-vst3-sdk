// Mixer bookkeeping for loaded sounds.
//
// MPC's console has eight strips. Loading a synth used to leave the strips
// reading "Ch 2"… forever, so there was no way to see which sound owned which
// channel. These helpers claim the next free strip, label it with the sound and
// route the built-in melodic engine to it. Re-loading the same sound reuses its
// strip instead of creating duplicates.

import { engineActions } from '../hooks/useEngine';
import { getState } from '../state/store';

const DEFAULT_NAME = /^Ch \d+$/i;
const BUILTIN_SOURCE = 'Built-in · ChipString';

function isFree(source: string, name: string): boolean {
  return source === 'Program' && DEFAULT_NAME.test(name);
}

export function assignSoundToMixer(name: string, kind: 'vst3' | 'builtin', vendor = ''): number {
  const channels = getState().mixer.channels;
  if (channels.length === 0) return 0;

  const source = kind === 'builtin' ? BUILTIN_SOURCE : `VST3 · ${vendor || 'plugin'}`;

  // Same sound already owns a strip: keep its position and just re-select it.
  let index = channels.findIndex((c) => c.source === source && c.name === name);
  if (index < 0) index = channels.findIndex((c) => c.source === source);

  if (index < 0) {
    // Keep channel 1 for the sample program; synths start at channel 2.
    index = channels.findIndex((c, i) => i > 0 && isFree(c.source, c.name));
  }
  if (index < 0) index = 1; // console is full: share the first synth strip

  const channel = channels[index];
  engineActions.setMixerChannel(channel.id, {
    name: name.slice(0, 14),
    source,
  });
  engineActions.selectMixerChannel(channel.id);
  // Built-in melodic voices follow the assigned strip. Hosted instruments are
  // still summed by the VST3 host, but the strip is their tracking home.
  engineActions.synthChannel(index);
  return index;
}

let lastSampleLabel = '';

/**
 * Labels channel 1 with the loaded sample. Only touches the strip while it is
 * still the default (or still carries the previous sample's name), so user
 * renames survive.
 */
export function labelProgramChannel(sampleName: string | undefined): void {
  if (!sampleName) return;
  const channels = getState().mixer.channels;
  const channel = channels[0];
  if (!channel) return;
  const base = sampleName.replace(/\.[^.]+$/, '').slice(0, 14);
  if (base === lastSampleLabel) return;
  if (!(isFree(channel.source, channel.name) || channel.name === lastSampleLabel)) return;
  lastSampleLabel = base;
  engineActions.setMixerChannel(channel.id, { name: base, source: 'Sample · Program' });
}
