// Parameter metadata mirrored from PitchOAudioProcessor::createParameterLayout().
// The JUCE web relay does not expose default values, so the UI keeps its own copy
// for Alt/double-click reset. Keep in sync with Source/Plugin/PluginProcessor.cpp.

export const paramDefaults: Record<string, number> = {
  pitch: 0,
  formant: 0,
  rightOffset: 0,
  spring: 0.6,
  mass: 0.3,
  damping: 0.7,
  lfoRate: 2,
  lfoDepth: 0,
  lfoSyncBeats: 0,
  mix: 1,
  outputGain: 0,
  glideMs: 10,
  bendRange: 2,
  transpose: 0,
  referenceNote: 60,
  glide: 0.3,
  spread: 0.6,
  attack: 8,
  release: 120,
  v0degree: 2,
  v1degree: 4,
  v2degree: -2,
  v3degree: 0,
  v0level: 1,
  v1level: 1,
  v2level: 1,
  v3level: 1,
  v4degree: 0,
  v5degree: 0,
  v6degree: 0,
  v7degree: 0,
  v4level: 1,
  v5level: 1,
  v6level: 1,
  v7level: 1,
  v0detune: 0,
  v1detune: 0,
  v2detune: 0,
  v3detune: 0,
  v4detune: 0,
  v5detune: 0,
  v6detune: 0,
  v7detune: 0,
  v0pan: 0,
  v1pan: 0,
  v2pan: 0,
  v3pan: 0,
  v4pan: 0,
  v5pan: 0,
  v6pan: 0,
  v7pan: 0,
};

const noteNames = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"];

// Accepts "250 Hz", "10k", "−1.2 dB", "60%" ... Returns the numeric part in the
// parameter's scaled units, or null if the text is not a single value.
export function parseEntry(text: string): number | null {
  const cleaned = text.trim().toLowerCase().replace("\u2212", "-").replace(",", ".");
  const match = cleaned.match(/^([+-]?\d*\.?\d+)\s*(k|khz|hz|db|st|ms|%|beats|deg)?$/);
  if (!match) return null;
  let value = parseFloat(match[1]);
  if (!Number.isFinite(value)) return null;
  if (match[2] === "k" || match[2] === "khz") value *= 1000;
  if (match[2] === "%") value /= 100;
  return value;
}

export interface ValueParts {
  value: string;
  unit: string;
}

const minus = (s: string) => s.replace("-", "\u2212");

// Value and unit are always separate spans: "30.0" + dim "Hz".
export function formatParamParts(
  scaled: number,
  label: string,
  start: number,
  end: number,
  id?: string,
): ValueParts {
  if (id === "referenceNote") {
    const note = Math.round(scaled);
    return { value: `${noteNames[note % 12]}${Math.floor(note / 12) - 1}`, unit: "" };
  }

  const sign = scaled >= 0 ? "+" : "";

  switch (label) {
    case "st":
      return { value: minus(`${sign}${scaled.toFixed(2)}`), unit: "st" };
    case "dB":
      return { value: minus(`${sign}${scaled.toFixed(1)}`), unit: "dB" };
    case "Hz":
      return { value: scaled.toFixed(2), unit: "Hz" };
    case "beats":
      return { value: scaled.toFixed(2), unit: "beats" };
    case "ms":
      return { value: `${Math.round(scaled)}`, unit: "ms" };
    case "deg":
      return { value: minus(`${sign}${Math.round(scaled)}`), unit: "deg" };
    default:
      if (start === 0 && end === 1) return { value: `${Math.round(scaled * 100)}`, unit: "%" };
      return { value: scaled.toFixed(2), unit: "" };
  }
}

export function formatParamValue(
  scaled: number,
  label: string,
  start: number,
  end: number,
  id?: string,
): string {
  const { value, unit } = formatParamParts(scaled, label, start, end, id);
  return unit ? `${value} ${unit}` : value;
}
