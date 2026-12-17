import type { KeyboardEvent } from "react";
import * as Juce from "../opkBridge";
import { useRelayState } from "../juceHooks";
import { useMidiMenu } from "../MidiLearn";

// Protocol segmented: radiogroup, 26px items, checked = amber fill + inset ring.
// `labels` shortens the visible text (e.g. "Phase Vocoder" -> "Phase") while the
// full choice name stays available as a tooltip.
export function Segmented({ id, labels }: { id: string; labels?: string[] }) {
  const state = useRelayState(Juce.getComboBoxState(id));
  const openMidiMenu = useMidiMenu();
  const choices: string[] = state.properties.choices;
  const index = state.getChoiceIndex();

  // ARIA radio groups are a single tab stop: arrows move both selection and
  // focus, Home/End jump to the ends.
  const move = (e: KeyboardEvent<HTMLButtonElement>, from: number) => {
    let next = -1;
    if (e.key === "ArrowRight" || e.key === "ArrowDown") next = (from + 1) % choices.length;
    else if (e.key === "ArrowLeft" || e.key === "ArrowUp")
      next = (from - 1 + choices.length) % choices.length;
    else if (e.key === "Home") next = 0;
    else if (e.key === "End") next = choices.length - 1;
    if (next < 0) return;
    e.preventDefault();
    state.setChoiceIndex(next);
    const target = e.currentTarget.parentElement?.children[next];
    if (target instanceof HTMLElement) target.focus();
  };

  return (
    <div
      className="segmented"
      role="radiogroup"
      aria-label={state.properties.name}
      onContextMenu={(e) => {
        e.preventDefault();
        openMidiMenu(id, e.clientX, e.clientY);
      }}
    >
      {choices.map((choice, i) => (
        <button
          key={i}
          type="button"
          role="radio"
          aria-checked={i === index}
          tabIndex={i === index ? 0 : -1}
          className="seg-item"
          title={choice}
          onClick={() => state.setChoiceIndex(i)}
          onKeyDown={(e) => move(e, i)}
        >
          {labels?.[i] ?? choice}
        </button>
      ))}
    </div>
  );
}
