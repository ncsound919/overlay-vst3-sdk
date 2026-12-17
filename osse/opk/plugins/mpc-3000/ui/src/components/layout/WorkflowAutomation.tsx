import { useEffect, useRef } from 'react';
import { engineActions } from '../../hooks/useEngine';
import { useWorkflowPrefs } from '../../lib/workflowPrefs';
import { commitSlicesToPads } from '../../lib/commitSlices';
import { useEngineState } from '../../state/store';

/**
 * Background "it just works" chaining for the beat path: threshold-detect
 * when a sample arrives sliceless, then commit fresh slices to pads in drum
 * programs. Each step fires once per sample/slice-signature, respects its
 * Settings toggle, and never steals the workspace — only the manual bar
 * button navigates to Perform.
 */
export function WorkflowAutomation() {
  const sampleId = useEngineState((s) => s.sample?.id ?? null);
  const sliceCount = useEngineState((s) => s.slices.length);
  const programMode = useEngineState((s) => s.project.programMode);
  const bank = useEngineState((s) => s.project.bank);
  const startPad = useEngineState((s) => s.project.startPad ?? 0);
  const prefs = useWorkflowPrefs();

  // Guard keys already include the sample id, so a new sample automatically
  // re-arms both steps — no reset effect needed.
  const autoDetectedRef = useRef<string | null>(null);
  const autoCommittedRef = useRef<string | null>(null);

  useEffect(() => {
    if (!prefs.autoDetectOnImport || !sampleId || sliceCount > 0) return;
    if (autoDetectedRef.current === sampleId) return;
    autoDetectedRef.current = sampleId;
    engineActions.detectSlices('threshold', { threshold: 0.5, minTimeMs: 25 });
  }, [prefs.autoDetectOnImport, sampleId, sliceCount]);

  useEffect(() => {
    // Recommits per sample+count so a re-Detect refreshes pads without looping.
    if (!prefs.autoCommitAfterDetect || !sampleId || sliceCount === 0) return;
    // Sample programs play the whole sample chromatically — committing chop
    // slices to pads would destroy that mapping, so automation stays out.
    if (programMode !== 'drum') return;
    const key = `${sampleId}:${sliceCount}`;
    if (autoCommittedRef.current === key) return;
    autoCommittedRef.current = key;
    // Same clamp and summary as the manual Build, so an automatic commit
    // never writes past pad 16 or drops slices without saying so.
    commitSlicesToPads(bank, startPad ?? 0, sliceCount);
  }, [prefs.autoCommitAfterDetect, sampleId, sliceCount, programMode, bank, startPad]);

  return null;
}
