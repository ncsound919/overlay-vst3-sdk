import { useBackendEvent } from "../hooks/useBackendEvent";

// Live actual pitch. Subscribes here so the 30 Hz event only re-renders this
// readout instead of the whole app.
export function LivePitch() {
  const actualPitch = useBackendEvent<number>("actualPitch", 0);
  const text = `${actualPitch >= 0 ? "+" : ""}${actualPitch.toFixed(2)}`.replace("-", "\u2212");

  return (
    <div className="live-pitch">
      <span className="eyebrow">Actual</span>
      <span className="live-value">{text}</span>
      <span className="live-unit">st</span>
    </div>
  );
}
