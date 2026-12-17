import { useEffect, useState } from "react";
import { backend } from "../opkBridge";

// Listen to an event emitted by the plugin through OPK's plugin.state channel.
// Subscribing inside the component that needs the data keeps 30 Hz telemetry
// from re-rendering the whole app.
export function useBackendEvent<T>(eventId: string, initial: T): T {
  const [value, setValue] = useState<T>(initial);

  useEffect(() => {
    const handle = backend.addEventListener(eventId, (payload: T) => setValue(payload));
    return () => backend.removeEventListener(handle);
  }, [eventId]);

  return value;
}
