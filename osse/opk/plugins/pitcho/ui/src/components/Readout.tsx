import type { CSSProperties } from "react";
import * as Juce from "../opkBridge";
import { useRelayState, useComboValue } from "../juceHooks";
import { useBackendEvent } from "../hooks/useBackendEvent";
import { formatParamParts } from "../params";
import { NOTE_NAMES, SCALE_NAMES, noteName } from "../scales";

const MIN_ST = -24;

// Target / actual pitch plate under the wheel: amber target marker, cyan
// actual-pitch ghost, bipolar ruler.
export function PitchReadout() {
  const state = useRelayState(Juce.getSliderState("pitch"));
  const actual = useBackendEvent<number>("actualPitch", 0);

  const target = state.getScaledValue();
  const targetParts = formatParamParts(target, "st", MIN_ST, -MIN_ST);
  const actualParts = formatParamParts(actual, "st", MIN_ST, -MIN_ST);
  const pct = (Math.abs(target) / 24) * 50;
  const fillStyle: CSSProperties =
    target >= 0 ? { left: "50%", width: `${pct}%` } : { right: "50%", width: `${pct}%` };

  return (
    <div className="readout">
      <div className="ro-cell">
        <span className="k">Target</span>
        <span className="v">
          {targetParts.value}
          <i>{targetParts.unit}</i>
        </span>
      </div>
      <div className="ro-ruler">
        <div className="ends">
          <span>−24</span>
          <span>+24</span>
        </div>
        <div className="ro-rule">
          <span className="fill" style={fillStyle} />
          <span className="zero" />
          <span className="ghost" style={{ left: `${50 + (actual / 24) * 50}%` }} />
          <span className="mark" style={{ left: `${50 + (target / 24) * 50}%` }} />
        </div>
      </div>
      <div className="ro-cell actual live">
        <span className="k">Actual</span>
        <span className="v">
          {actualParts.value}
          <i>{actualParts.unit}</i>
        </span>
      </div>
    </div>
  );
}

const WHITE_PC = new Set([0, 2, 4, 5, 7, 9, 11]);

// White-key index from C3, for the one-octave readout keyboard.
function whiteIndexFromC3(midi: number): number {
  if (midi < 48) return 0;
  let count = 0;
  for (let n = 48; n < Math.round(midi); n++) {
    if (WHITE_PC.has(((n % 12) + 12) % 12)) count++;
  }
  return Math.min(13, count);
}

function MiniKeyboard({ lit }: { lit: number }) {
  const whites = 14;
  const w = 100 / whites;
  const keys = [];
  for (let i = 0; i < whites; i++) {
    keys.push(
      <div key={`w${i}`} className={`wk${i === lit ? " lit" : ""}`} style={{ left: `${i * w}%`, width: `${w}%` }} />,
    );
  }
  const blacks = [0, 1, 3, 4, 5];
  for (let i = 0; i < whites - 1; i++) {
    if (blacks.includes(i % 7)) {
      keys.push(
        <div key={`b${i}`} className="bk" style={{ left: `${(i + 1) * w - w * 0.3}%`, width: `${w * 0.6}%` }} />,
      );
    }
  }
  return <div className="keys">{keys}</div>;
}

// Input note / keyboard / scale plate for harmonizer mode.
export function HarmonyReadout() {
  const input = useBackendEvent<number>("detectedNote", -1);
  const root = useComboValue("scaleRoot");
  const scaleType = useComboValue("scaleType");
  const voiced = input >= 0;

  return (
    <div className="readout harmony-readout">
      <div className="ro-cell io live">
        <span className="k">Input</span>
        <span className="v">
          {voiced ? noteName(input) : "…"}
          <i>{voiced ? Math.round(input) : ""}</i>
        </span>
      </div>
      <div className="ro-kb">
        <div className="ends">
          <span>C3</span>
          <span>C4</span>
        </div>
        <MiniKeyboard lit={voiced ? whiteIndexFromC3(input) : 0} />
      </div>
      <div className="ro-cell actual io">
        <span className="k">Scale</span>
        <span className="v">
          {NOTE_NAMES[root]}
          <i>{SCALE_NAMES[scaleType] ?? ""}</i>
        </span>
      </div>
    </div>
  );
}
