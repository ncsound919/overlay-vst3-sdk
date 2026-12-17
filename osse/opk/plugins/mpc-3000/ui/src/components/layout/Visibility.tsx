import { useSyncExternalStore, type ReactNode } from 'react';
import { getPreferences, subscribePreferences, useVisible, type SectionId } from '../../lib/preferences';

/**
 * Renders its children only when the section is enabled in Interface settings.
 * Use it instead of sprinkling `useVisible` calls through large JSX trees.
 */
export function Show({ section, children }: { section: SectionId; children: ReactNode }) {
  return useVisible(section) ? <>{children}</> : null;
}

/** True when at least one of the given sections is enabled. */
export function useAnyVisible(sections: SectionId[]): boolean {
  const getSnapshot = () => sections.some((section) => getPreferences().sections[section] !== false);
  return useSyncExternalStore(subscribePreferences, getSnapshot, getSnapshot);
}

/**
 * Visibility gate for a wrapper column. The container disappears together with
 * its last visible child, so a hidden panel never leaves an empty rail behind.
 */
export function ShowAny({ sections, children }: { sections: SectionId[]; children: ReactNode }) {
  return useAnyVisible(sections) ? <>{children}</> : null;
}
