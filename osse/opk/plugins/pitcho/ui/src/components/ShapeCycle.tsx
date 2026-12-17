import * as Juce from "../opkBridge";
import { useRelayState } from "../juceHooks";
import { useMidiMenu } from "../MidiLearn";

// Compact 24px replacement for the LFO shape select: shows the waveform and
// cycles through the choices on click. Right-click opens MIDI learn.
const SHAPES = [
  // sine
  "M1 5 C2.5 1 4 1 5.5 5 S8.5 9 10 5",
  // triangle
  "M1 5 L3.5 2 L6.5 8 L9 5 L11 3",
  // saw
  "M1 8 L5 2 L5 8 L9 2 L9 8 L11 5",
  // square
  "M1 8 L1 2 L4 2 L4 8 L7 8 L7 2 L10 2 L10 8",
];

export function ShapeCycle({ id }: { id: string }) {
  const state = useRelayState(Juce.getComboBoxState(id));
  const openMidiMenu = useMidiMenu();
  const choices = state.properties.choices as string[];
  const index = state.getChoiceIndex();
  const name = state.properties.name as string;

  return (
    <button
      type="button"
      className="icon-toggle shape-cycle"
      aria-label={`${name}: ${choices[index]}`}
      title={`${name}: ${choices[index]} (click to cycle)`}
      onClick={() => state.setChoiceIndex((index + 1) % choices.length)}
      onContextMenu={(e) => {
        e.preventDefault();
        openMidiMenu(id, e.clientX, e.clientY);
      }}
    >
      <svg width="12" height="10" viewBox="0 0 12 10" fill="none" stroke="currentColor" strokeWidth="1.2" strokeLinecap="round" strokeLinejoin="round">
        <path d={SHAPES[index % SHAPES.length]} />
      </svg>
    </button>
  );
}
