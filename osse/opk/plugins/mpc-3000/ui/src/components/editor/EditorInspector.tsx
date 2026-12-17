import { ParamKnob } from '../controls/Knob';
import { Panel } from '../layout/Panel';
import { clamp } from '../../lib/format';
import { bankOffset, padLabel } from '../../lib/pads';
import { padParamId } from '../../types/protocol';
import type { BankId, ProgramMode, Slice } from '../../types/protocol';

const BANKS: BankId[] = ['A', 'B', 'C', 'D', 'E', 'F', 'G', 'H'];
const AUTO_ROUTE_OPTIONS = [
  { value: 'none', label: 'No auto-route' },
  { value: 'by-bank', label: 'By bank' },
  { value: 'by-pad-group', label: 'By pad group' },
  { value: 'single', label: 'Single channel' },
] as const;

export type AutoRoute = (typeof AUTO_ROUTE_OPTIONS)[number]['value'];

interface EditorInspectorProps {
  slices: Slice[];
  commitBank: BankId;
  startPad: number;
  programMode: ProgramMode;
  autoCommit: boolean;
  autoRoute: AutoRoute;
  onCommitBankChange: (bank: BankId) => void;
  onStartPadChange: (pad: number) => void;
  onAutoCommitChange: (value: boolean) => void;
  onAutoRouteChange: (value: AutoRoute) => void;
  onProgramModeChange?: (mode: ProgramMode) => void;
  onCommit: () => void;
  onSendSlices: (mode: 'normal' | 'original') => void;
  selectedSlice?: number | null;
  onRenameSlice?: (index: number, name: string) => void;
  commitBlocked?: boolean;
  commitBlockedMessage?: string;
  /** Free target computed while latched ("try B01") — one click applies it. */
  commitSuggestion?: { bank: string; startPad: number } | null;
  onApplySuggestion?: () => void;
}

export function EditorInspector({
  slices,
  commitBank,
  startPad,
  programMode,
  autoCommit,
  autoRoute,
  onCommitBankChange,
  onStartPadChange,
  onAutoCommitChange,
  onAutoRouteChange,
  onProgramModeChange,
  onCommit,
  onSendSlices,
  selectedSlice,
  commitBlocked,
  commitBlockedMessage,
  commitSuggestion,
  onApplySuggestion,
  onRenameSlice,
}: EditorInspectorProps) {
  const sampleProgram = programMode === 'sample';
  const commitLabel = `Build program (${slices.length} slice${slices.length === 1 ? '' : 's'})`;

  return (
    <aside className="flex shrink-0 flex-col gap-2">
      <Panel title="Chop & Build Program">
        <div className="flex items-center gap-1.5">
          {BANKS.map((id) => (
            <button
              key={id}
              type="button"
              onClick={() => onCommitBankChange(id)}
              className={[
                'hardware-btn h-7 w-8 rounded font-mono-tech text-[11px]',
                commitBank === id ? 'hardware-btn-active' : 'text-[var(--mpc-faint)]',
              ].join(' ')}
            >
              {id}
            </button>
          ))}
          <label className="ml-auto flex items-center gap-1 font-mono-tech text-[11px] text-[var(--mpc-faint)]">
            pad
            <input
              type="number"
              min={1}
              max={16}
              value={startPad + 1}
              onChange={(event) => onStartPadChange(clamp((Number(event.target.value) || 1) - 1, 0, 15))}
              className="w-12 rounded border border-[var(--mpc-border)] bg-[var(--mpc-bg)] px-1.5 py-1 text-[var(--mpc-text)] focus-ring"
            />
          </label>
        </div>

        <label className="mt-2 flex items-center justify-between gap-2 font-mono-tech text-[11px] text-[var(--mpc-faint)]">
          <span>Auto-commit chops</span>
          <button
            type="button"
            role="switch"
            aria-checked={autoCommit}
            onClick={() => onAutoCommitChange(!autoCommit)}
            className={[
              'hardware-btn h-6 w-11 rounded-full px-0.5 transition-colors',
              autoCommit ? 'text-[var(--mpc-accent)]' : 'text-[var(--mpc-faint)]',
            ].join(' ')}
            style={autoCommit ? { borderColor: 'rgba(232,163,61,0.45)' } : undefined}
            title="When enabled, tap/keyboard chops immediately commit slices to pads"
          >
            <span
              className="block h-4 w-4 rounded-full bg-current transition-transform"
              style={{ transform: autoCommit ? 'translateX(20px)' : 'translateX(2px)' }}
            />
          </button>
        </label>

        <label className="mt-2 flex items-center justify-between gap-2 font-mono-tech text-[11px] text-[var(--mpc-faint)]">
          <span>Auto-route</span>
          <select
            value={autoRoute}
            onChange={(event) => onAutoRouteChange(event.target.value as AutoRoute)}
            className="rounded border border-[var(--mpc-border)] bg-[var(--mpc-bg)] px-1.5 py-1 text-[11px] text-[var(--mpc-text)] focus-ring"
            title="Apply routing only to pads still on default channel 0"
          >
            {AUTO_ROUTE_OPTIONS.map((opt) => (
              <option key={opt.value} value={opt.value}>{opt.label}</option>
            ))}
          </select>
        </label>
        <div className="mt-2 flex items-center justify-between gap-2" role="group" aria-label="Program mode">
          <span className="font-mono-tech text-[11px] text-[var(--mpc-faint)]">Program</span>
          <div className="flex overflow-hidden rounded-md border border-[var(--mpc-border)]">
            {(['drum', 'sample'] as const).map((mode) => (
              <button
                key={mode}
                type="button"
                aria-pressed={programMode === mode}
                onClick={() => onProgramModeChange?.(mode)}
                title={mode === 'drum' ? 'Drum: pads trigger slices' : 'Sample: chromatic across pads'}
                className={[
                  'px-2.5 py-1 font-mono-tech text-[10px] uppercase tracking-[0.08em]',
                  programMode === mode ? 'bg-[var(--mpc-accent)]/16 text-[var(--mpc-accent)]' : 'text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]',
                ].join(' ')}
              >
                {mode}
              </button>
            ))}
          </div>
        </div>
        <div className="mt-1 font-mono-tech text-[10px] text-[var(--mpc-faint)]">
          {sampleProgram ? 'Sample mode: one root slice maps across keyboard.' : 'Drum mode: slices assign to pads in order.'}
          {' '}Route applies only to pads on default channel.
        </div>

        <button
          type="button"
          onClick={onCommit}
          disabled={slices.length === 0 || commitBlocked}
          title={commitBlocked ? (commitBlockedMessage ?? 'Bank full — pick a target') : 'Build program to pads (B)'}
          className="hardware-btn mt-2 w-full rounded-md py-1.5 text-[11px] font-medium text-[var(--mpc-accent)] disabled:opacity-40"
          style={
            slices.length > 0
              ? { borderColor: 'rgba(232,163,61,0.45)', background: 'linear-gradient(180deg,rgba(232,163,61,0.14),rgba(232,163,61,0.06))' }
              : undefined
          }
        >
          {commitLabel} <span className="opacity-50">B</span>
        </button>
        <div className="mt-2 flex items-center gap-1.5">
            <span className="font-mono-tech text-[10px] text-[var(--mpc-faint)]">piano:</span>
            <button
              type="button"
              onClick={() => onSendSlices('normal')}
              disabled={slices.length === 0}
              className="hardware-btn flex-1 rounded px-2 py-1 text-[10px] text-[var(--mpc-text)] disabled:opacity-40"
              title="Write one piano-roll note per slice, spread over the loop length"
            >
              Normal
            </button>
            <button
              type="button"
              onClick={() => onSendSlices('original')}
              disabled={slices.length === 0}
              className="hardware-btn flex-1 rounded px-2 py-1 text-[10px] text-[var(--mpc-text)] disabled:opacity-40"
              title="Write one piano-roll note per slice at its real time in the loop"
            >
              Original
            </button>
        </div>
        {commitBlocked && (
          <div className="mt-1 font-mono-tech text-[10px] text-[var(--mpc-accent)]">
            <div>{commitBlockedMessage ?? 'Bank full — pick a target'}</div>
            <div className="mt-0.5 text-[var(--mpc-faint)]">
              A repeat Build would overwrite the bank just filled. Pick any bank/pad, or the suggestion below.
            </div>
            {commitSuggestion && onApplySuggestion && (
              <button
                type="button"
                onClick={onApplySuggestion}
                className="hardware-btn mt-1 rounded px-2 py-1 text-[10px] text-[var(--mpc-accent)]"
                style={{ borderColor: 'rgba(232,163,61,0.45)' }}
                title={`Move the commit target to ${commitSuggestion.bank}${String(commitSuggestion.startPad + 1).padStart(2, '0')} and unblock Build`}
              >
                Use {commitSuggestion.bank}{String(commitSuggestion.startPad + 1).padStart(2, '0')}
              </button>
            )}
          </div>
        )}
      </Panel>
      <SliceShapePanel
        slices={slices}
        commitBank={commitBank}
        startPad={startPad}
        onRenameSlice={onRenameSlice}
        selectedSlice={selectedSlice ?? null}
      />
    </aside>
  );
}

function SliceShapePanel({
  slices,
  commitBank,
  startPad,
  selectedSlice,
  onRenameSlice,
}: {
  slices: Slice[];
  commitBank: BankId;
  startPad: number;
  selectedSlice: number | null;
  onRenameSlice?: (index: number, name: string) => void;
}) {
  if (selectedSlice === null || !slices[selectedSlice]) return null;
  const slice = slices[selectedSlice];
  const pad = bankOffset(commitBank) + startPad + selectedSlice;
  if (pad < 0 || pad > 127) return null;
  const titleName = slice.name ? ` “${slice.name}”` : '';
  return (
    <Panel title={`Slice ${selectedSlice + 1}${titleName} → ${padLabel(pad)}`}>
      <input
        key={selectedSlice}
        type="text"
        defaultValue={slice.name ?? ''}
        placeholder={`Region name (e.g. S${selectedSlice + 1} kick)`}
        maxLength={24}
        onBlur={(e) => onRenameSlice?.(selectedSlice, e.target.value.trim())}
        onKeyDown={(e) => { if (e.key === 'Enter') (e.target as HTMLInputElement).blur(); }}
        className="mb-1 w-full rounded border border-[var(--mpc-border)] bg-[var(--mpc-bg)] px-1.5 py-1 font-mono-tech text-[11px] text-[var(--mpc-text)] focus-ring"
        title="Name this slice region — shown in chop rows and pad titles"
      />
      <div className="flex items-start justify-around gap-1">
        <ParamKnob id={padParamId(pad, 'tune')} shortLabel />
        <ParamKnob id={padParamId(pad, 'decay')} shortLabel />
      </div>
      <div className="mt-1 font-mono-tech text-[10px] text-[var(--mpc-faint)]">
        Sample edit processes target the selected slice (or the selection).
      </div>
    </Panel>
  );
}
