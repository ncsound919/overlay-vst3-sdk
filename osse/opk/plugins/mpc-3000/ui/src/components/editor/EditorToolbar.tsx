import type { ChopMode, MemoryState, SampleInfo, Slice } from '../../types/protocol';
import { clamp, formatBytes, formatFramesAsClock } from '../../lib/format';

const MODES: { id: ChopMode; label: string }[] = [
  { id: 'threshold', label: 'Threshold' },
  { id: 'grid', label: 'Grid' },
  { id: 'regions', label: 'Regions' },
  { id: 'bpm', label: 'BPM' },
  { id: 'manual', label: 'Manual' },
];

interface EditorToolbarProps {
  mode: ChopMode;
  onModeChange: (mode: ChopMode) => void;
  slices: number;
  onSlicesChange: (slices: number) => void;
  gridDivisions: number;
  onGridDivisionsChange: (divisions: number) => void;
  sensitivity: number;
  onSensitivityChange: (sensitivity: number) => void;
  onDetect: () => void;
  onZoomOut: () => void;
  onZoomIn: () => void;
  onFit: () => void;
  snapToZero: boolean;
  onSnapToZeroChange: (value: boolean) => void;
  sample: SampleInfo;
  selected: Slice | null;
  selection?: { start: number; end: number } | null;
  memory: MemoryState;
}

export function EditorToolbar({
  mode,
  onModeChange,
  slices,
  onSlicesChange,
  gridDivisions,
  onGridDivisionsChange,
  sensitivity,
  onSensitivityChange,
  onDetect,
  onZoomOut,
  onZoomIn,
  onFit,
  snapToZero,
  onSnapToZeroChange,
  sample,
  selected,
  selection,
  memory,
}: EditorToolbarProps) {
  return (
    <div className="flex flex-wrap items-center gap-2">
      <div className="instrument-panel-inset flex overflow-hidden rounded-md p-0.5">
        {MODES.map((item) => (
          <button
            key={item.id}
            type="button"
            aria-pressed={mode === item.id}
            onClick={() => onModeChange(item.id)}
            className={[
              'rounded-[4px] px-2.5 py-1.5 text-[11px] font-medium transition-colors',
              mode === item.id
                ? 'bg-[var(--mpc-accent)]/16 text-[var(--mpc-accent)] shadow-[inset_0_0_0_1px_rgba(232,163,61,0.25)]'
                : 'text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]',
            ].join(' ')}
          >
            {item.label}
          </button>
        ))}
      </div>

      {mode === 'threshold' && (
        <label className="flex items-center gap-1.5 font-mono-tech text-[11px] text-[var(--mpc-faint)]">
          sensitivity
          <input
            type="number"
            min={0}
            max={100}
            value={sensitivity}
            onChange={(event) => onSensitivityChange(clamp(Number(event.target.value) || 0, 0, 100))}
            className="w-14 rounded border border-[var(--mpc-border)] bg-[var(--mpc-bg)] px-1.5 py-1 text-[var(--mpc-text)] focus-ring"
          />
        </label>
      )}

      {mode === 'grid' && (
        <label className="flex items-center gap-1.5 font-mono-tech text-[11px] text-[var(--mpc-faint)]">
          divisions
          <input
            type="number"
            min={2}
            max={128}
            value={gridDivisions}
            onChange={(event) => onGridDivisionsChange(clamp(Number(event.target.value) || 16, 2, 128))}
            className="w-14 rounded border border-[var(--mpc-border)] bg-[var(--mpc-bg)] px-1.5 py-1 text-[var(--mpc-text)] focus-ring"
          />
        </label>
      )}

      {mode === 'regions' && (
        <label className="flex items-center gap-1.5 font-mono-tech text-[11px] text-[var(--mpc-faint)]">
          slices
          <input
            type="number"
            min={2}
            max={64}
            value={slices}
            onChange={(event) => onSlicesChange(clamp(Number(event.target.value) || 8, 2, 64))}
            className="w-14 rounded border border-[var(--mpc-border)] bg-[var(--mpc-bg)] px-1.5 py-1 text-[var(--mpc-text)] focus-ring"
          />
        </label>
      )}

      <button
        type="button"
        onClick={onDetect}
        disabled={mode === 'manual'}
        title="Detect slices (D)"
        className="hardware-btn rounded-md px-3 py-1.5 text-[11px] font-medium text-[var(--mpc-text)] disabled:opacity-40"
      >
        Detect <span className="opacity-50">D</span>
      </button>

      <button
        type="button"
        onClick={() => onSnapToZeroChange(!snapToZero)}
        aria-pressed={snapToZero}
        title="Zero-crossing magnet: peak-based during drag, engine-accurate snap on commit"
        className={[
          'hardware-btn rounded-md px-2.5 py-1.5 font-mono-tech text-[11px]',
          snapToZero ? 'hardware-btn-active' : 'text-[var(--mpc-faint)]',
        ].join(' ')}
      >
        ZC
      </button>

      <div className="flex min-w-0 flex-1 basis-[280px] flex-wrap items-center gap-x-4 gap-y-1 rounded-md border border-white/[0.045] bg-black/20 px-2 py-1.5">
        <div
          className="flex min-w-0 items-baseline gap-2"
          title={`${sample.name} · ${formatFramesAsClock(sample.frames, sample.sampleRate)} · ${
            sample.channels === 2 ? 'stereo' : 'mono'
          } · ${(sample.sampleRate / 1000).toFixed(1)}k · ${formatBytes(memory.liveBytes)}`}
        >
          <span className="truncate font-mono-tech text-[12px] text-[var(--mpc-text)]">{sample.name}</span>
          <span className="shrink-0 font-mono-tech text-[11px] text-[var(--mpc-faint)]">
            {formatFramesAsClock(sample.frames, sample.sampleRate)} · {(sample.sampleRate / 1000).toFixed(1)}k
          </span>
        </div>
        <div className="flex min-w-0 items-baseline gap-2">
          <span className="truncate font-mono-tech text-[11px] text-[var(--mpc-muted)]">
            {selection
              ? `${formatFramesAsClock(selection.start, sample.sampleRate)} → ${formatFramesAsClock(selection.end, sample.sampleRate)}`
              : selected
                ? `SL ${String(selected.index + 1).padStart(2, '0')} · ${formatFramesAsClock(selected.startFrame, sample.sampleRate)} → ${formatFramesAsClock(selected.endFrame, sample.sampleRate)}`
                : 'none selected'}
          </span>
        </div>
      </div>

      <div className="ml-auto flex items-center gap-1">
        <button
          type="button"
          onClick={onZoomOut}
          className="hardware-btn grid h-7 w-7 place-items-center rounded text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]"
          aria-label="Zoom out"
          title="Zoom out"
        >
          −
        </button>
        <button
          type="button"
          onClick={onZoomIn}
          className="hardware-btn grid h-7 w-7 place-items-center rounded text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]"
          aria-label="Zoom in"
          title="Zoom in"
        >
          +
        </button>
        <button
          type="button"
          onClick={onFit}
          aria-label="Fit sample to view"
          title="Fit sample to view (F)"
          className="hardware-btn h-7 rounded px-2 font-mono-tech text-[11px] text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]"
        >
          fit
        </button>
      </div>
    </div>
  );
}
