import { useEffect, useState } from "react";
import * as Juce from "./opkBridge";

// Keep a component in sync with a JUCE web relay state object.
export function useRelayState<T extends { valueChangedEvent: any; propertiesChangedEvent: any }>(state: T): T {
  const [, setTick] = useState(0);

  useEffect(() => {
    const force = () => setTick((t) => t + 1);
    const a = state.valueChangedEvent.addListener(force);
    const b = state.propertiesChangedEvent.addListener(force);
    return () => {
      state.valueChangedEvent.removeListener(a);
      state.propertiesChangedEvent.removeListener(b);
    };
  }, [state]);

  return state;
}

// Current index of a choice parameter (kept in sync with the backend).
export function useComboValue(id: string): number {
  return useRelayState(Juce.getComboBoxState(id)).getChoiceIndex();
}
