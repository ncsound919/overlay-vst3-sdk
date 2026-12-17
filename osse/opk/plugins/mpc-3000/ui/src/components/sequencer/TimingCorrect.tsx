import { useState } from 'react';
import { engineActions } from '../../hooks/useEngine';
import {
  clampStrength,
  DEFAULT_QUANTIZE_STRENGTH,
  DEFAULT_TIMING_PRESET_ID,
  TIMING_PRESETS,
  timingPresetBeats,
} from '../../lib/timing';
import { useEngineState } from '../../state/store';

/**
 * MPC Timing Correct as a shared compact control.
 *
 * One row: note value (1/8 · 1/16 · 1/16T · 1/32), strength %, Quantize.
 * Lives in the always-visible piano-roll toolbar AND on the Perform screen,
 * because on the MPC timing correction is reachable from Main Mode — it is
 * not a step-edit-only feature. Previously whole-pattern quantize sat behind
 * the advanced-only toolbar, invisible on the Simple preset.
 */
export function TimingCorrect({ patternId }: { patternId?: string }) {
  const [presetId, setPresetId] = useState(DEFAULT_TIMING_PRESET_ID);
  const [strengthPct, setStrengthPct] = useState(DEFAULT_QUANTIZE_STRENGTH * 100);
  const activePatternId = useEngineState((s) => s.transport.activePatternId);
  const selectedPatternId = useEngineState((s) => s.sequencer.selectedPatternId);

  const target = patternId ?? activePatternId ?? selectedPatternId;

  const apply = () => {
    if (!target) return;
    engineActions.quantizePattern(target, timingPresetBeats(presetId), clampStrength(strengthPct / 100));
  };

  return (
    <div className="flex items-center gap-1" title="Timing correct: snap the pattern to the grid (MPC Timing Correct)">
      <span className="silkscreen text-[10px] text-[var(--mpc-faint)]">TC</span>
      <div className="flex items-center gap-0.5" role="group" aria-label="Timing correct note value">
        {TIMING_PRESETS.map((preset) => (
          <button
            key={preset.id}
            type="button"
            onClick={() => setPresetId(preset.id)}
            aria-pressed={presetId === preset.id}
            title={`${preset.label} note (${preset.beats} beats)`}
            className={`rounded px-1.5 py-1 font-mono-tech text-[11px] ${
              presetId === preset.id
                ? 'bg-[var(--mpc-accent)]/20 text-[var(--mpc-accent)] shadow-[inset_0_0_0_1px_rgba(232,163,61,0.25)]'
                : 'text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]'
            }`}
          >
            {preset.label}
          </button>
        ))}
      </div>
      <label className="flex items-center gap-1 font-mono-tech text-[11px] text-[var(--mpc-faint)]" title="How far notes move to the grid (100% = full)">
        <input
          type="number"
          min={0}
          max={100}
          step={5}
          value={Math.round(strengthPct)}
          onChange={(e) => setStrengthPct(Math.max(0, Math.min(100, Number(e.target.value) || 0)))}
          aria-label="Timing correct strength percent"
          className="w-12 rounded border border-[var(--mpc-border)] bg-[var(--mpc-bg)] px-1 py-0.5 text-[var(--mpc-text)] focus-ring"
        />
        %
      </label>
      <button
        type="button"
        onClick={apply}
        disabled={!target}
        aria-label="Timing correct: quantize pattern"
        title={target ? `Quantize ${target} to ${presetId} at ${Math.round(strengthPct)}%` : 'No pattern to quantize'}
        className="hardware-btn rounded-md px-2 py-1 font-mono-tech text-[11px] text-[var(--mpc-accent)] disabled:opacity-40"
      >
        Quantize
      </button>
    </div>
  );
}
