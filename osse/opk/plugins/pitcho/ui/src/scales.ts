// Scale tables shared by the harmony ring, the suggestion panel and the
// diatonic voice logic. Order matches pitcho::ScaleType in Source/DSP/Scale.h.
export const NOTE_NAMES = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"];

export const SCALES: number[][] = [
  [0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11], // Chromatic
  [0, 2, 4, 5, 7, 9, 11],                  // Major
  [0, 2, 3, 5, 7, 8, 10],                  // Natural minor
  [0, 2, 3, 5, 7, 8, 11],                  // Harmonic minor
  [0, 2, 3, 5, 7, 9, 10],                  // Dorian
  [0, 1, 3, 5, 7, 8, 10],                  // Phrygian
  [0, 2, 4, 6, 7, 9, 11],                  // Lydian
  [0, 2, 4, 5, 7, 9, 10],                  // Mixolydian
  [0, 2, 4, 7, 9],                         // Major pentatonic
  [0, 3, 5, 7, 10],                        // Minor pentatonic
  [0, 3, 5, 6, 7, 10],                     // Blues
];

export const SCALE_NAMES = [
  "Chromatic",
  "Major",
  "Natural minor",
  "Harmonic minor",
  "Dorian",
  "Phrygian",
  "Lydian",
  "Mixolydian",
  "Major pentatonic",
  "Minor pentatonic",
  "Blues",
];

export function noteName(midi: number): string {
  const n = Math.round(midi);
  return `${NOTE_NAMES[((n % 12) + 12) % 12]}${Math.floor(n / 12) - 1}`;
}

// Semitone offset of scale degree `degree` (may be negative / beyond one octave).
export function degreeSemitones(scale: number[], degree: number): number {
  const len = scale.length;
  if (len === 0) return 0;
  const octave = Math.floor(degree / len);
  const idx = ((degree % len) + len) % len;
  return scale[idx] + 12 * octave;
}
