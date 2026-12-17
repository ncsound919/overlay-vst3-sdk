const NOTE_NAMES = ['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'A#', 'B'];

/** MIDI note number → scientific pitch name (60 → C4). */
export function midiNoteName(midi: number): string {
  const rounded = Math.round(midi);
  const name = NOTE_NAMES[((rounded % 12) + 12) % 12];
  const octave = Math.floor(rounded / 12) - 1;
  return `${name}${octave}`;
}

/** Chromatic pad layout: A01 = C3, A16 = D#4 before transpose. */
export function padNoteName(localPad: number, transpose = 0): string {
  return midiNoteName(48 + localPad + Math.round(transpose));
}
