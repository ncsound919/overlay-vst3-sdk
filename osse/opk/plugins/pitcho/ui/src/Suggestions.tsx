import * as Juce from "./opkBridge";
import { useBackendEvent } from "./hooks/useBackendEvent";
import { useComboValue } from "./juceHooks";
import { NOTE_NAMES, SCALES, noteName } from "./scales";

const INTERVAL_LABELS: Record<number, string> = { 2: "3rd", 4: "5th", 6: "7th", [-2]: "3rd↓" };

// Writes a scale-step offset into a harmony voice.
function setVoice(index: number, degree: number) {
  Juce.getToggleState(`v${index}on`).setValue(true);

  const state = Juce.getSliderState(`v${index}degree`);
  const { start, end, skew } = state.properties;
  if (!(end > start)) return;

  const norm = Math.pow((degree - start) / (end - start), skew);
  state.setNormalisedValue(Math.max(0, Math.min(1, norm)));
}

// Nearest scale degree (index) to a MIDI note.
function nearestDegree(note: number, scale: number[], root: number): number {
  const pc = (((note - root) % 12) + 12) % 12;
  let best = 0;
  let bestDist = 1e9;
  for (let d = 0; d < scale.length; ++d) {
    const raw = Math.abs(scale[d] - pc);
    const dist = Math.min(raw, 12 - raw);
    if (dist < bestDist) {
      bestDist = dist;
      best = d;
    }
  }
  return best;
}

interface Chord {
  name: string;
  degrees: number[];
}

export function Suggestions() {
  const detected = useBackendEvent<number>("detectedNote", -1);
  const root = useComboValue("scaleRoot");
  const scaleType = useComboValue("scaleType");

  const scale = SCALES[scaleType] ?? SCALES[1];
  const voiced = detected >= 0;
  const degree = voiced ? nearestDegree(detected, scale, root) : 0;
  const len = scale.length;

  const semitonesFor = (k: number): number => {
    const d = degree + k;
    const octave = Math.floor(d / len);
    const idx = ((d % len) + len) % len;
    return scale[idx] + 12 * octave - scale[degree];
  };

  const intervals = [2, 4, 6, -2].map((k) => ({
    k,
    label: INTERVAL_LABELS[k] ?? `${k} deg`,
    name: noteName((voiced ? Math.round(detected) : 60) + semitonesFor(k)),
  }));

  const chords: Chord[] = [];
  if (voiced && len === 7) {
    const inputPc = ((Math.round(detected) % 12) + 12) % 12;
    for (let t = 0; t < 7; ++t) {
      const pcs = [0, 2, 4].map((o) => (root + scale[(t + o) % 7]) % 12);
      if (!pcs.includes(inputPc)) continue;

      const third = scale[(t + 2) % 7] + (t + 2 >= 7 ? 12 : 0) - scale[t];
      const fifth = scale[(t + 4) % 7] + (t + 4 >= 7 ? 12 : 0) - scale[t];
      const quality =
        third === 3 && fifth === 7 ? "m"
        : third === 4 && fifth === 7 ? ""
        : third === 3 && fifth === 6 ? "dim"
        : third === 4 && fifth === 8 ? "aug"
        : "";

      const degrees = [0, 2, 4].map((o) => {
        let k = ((t + o - degree) % 7 + 7) % 7;
        if (k > 3) k -= 7;
        return k;
      });

      chords.push({ name: NOTE_NAMES[(root + scale[t]) % 12] + quality, degrees });
    }
  }

  const applyChord = (chord: Chord) => {
    const tones = chord.degrees.filter((d) => d !== 0);
    tones.forEach((d, i) => setVoice(i, d));
  };

  return (
    <div className="suggest">
      <div className="suggest-input">
        <span className="eyebrow">Input</span>
        <span className="suggest-note">{voiced ? noteName(detected) : "…"}</span>
      </div>

      {voiced && (
        <>
          <div className="suggest-group">
            <span className="eyebrow">Intervals</span>
            <div className="chip-row">
              {intervals.map((it) => (
                <button key={it.k} className="chip" onClick={() => setVoice(0, it.k)} title={`Set voice 1 to ${it.label}`}>
                  {it.name} <span className="chip-sub">{it.label}</span>
                </button>
              ))}
            </div>
          </div>

          {chords.length > 0 && (
            <div className="suggest-group">
              <span className="eyebrow">Chords</span>
              <div className="chip-row">
                {chords.map((chord) => (
                  <button key={chord.name} className="chip" onClick={() => applyChord(chord)} title="Set the harmony voices to this chord">
                    {chord.name}
                  </button>
                ))}
              </div>
            </div>
          )}
        </>
      )}
    </div>
  );
}
