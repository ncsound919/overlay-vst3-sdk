import { bankColor, Pad } from '../controls/Pad';
import { engineActions } from '../../hooks/useEngine';
import { PAD_ROWS_DISPLAY } from '../../lib/keymap';
import { padNoteName } from '../../lib/notes';
import { padLabel } from '../../lib/pads';
import { useEngineState } from '../../state/store';
import { denormalise, PARAM_BY_ID, type BankId } from '../../types/protocol';

const BANKS: BankId[] = ['A', 'B', 'C', 'D', 'E', 'F', 'G', 'H'];

export function PadGrid({ fill = false, onPadContextMenu }: { fill?: boolean; onPadContextMenu?: (pad: number, event: React.MouseEvent<HTMLButtonElement>) => void }) {
  const pads = useEngineState((s) => s.pads);
  const selectedPad = useEngineState((s) => s.selectedPad);
  const bank = useEngineState((s) => s.project.bank);
  const programMode = useEngineState((s) => s.project.programMode);
  const transposeNorm = useEngineState((s) => s.params['program.transpose'] ?? 0);
  const padMuteMode = useEngineState((s) => s.performance.padMuteMode);
  const mutedPads = useEngineState((s) => s.performance.mutedPads);

  const transposeSpec = PARAM_BY_ID['program.transpose'];
  const transpose = transposeSpec ? Math.round(denormalise(transposeSpec, transposeNorm)) : 0;

  const bankOffset = { A: 0, B: 16, C: 32, D: 48, E: 64, F: 80, G: 96, H: 112 }[bank];

  return (
    <div className={fill ? 'flex h-full min-h-0 flex-col gap-2' : 'flex flex-col gap-3'}>
      <div className="flex shrink-0 items-center justify-between">
        <div className="flex gap-1.5">
          {BANKS.map((id) => (
            <button
              key={id}
              type="button"
              onClick={() => engineActions.selectBank(id)}
              className={[
                'hardware-btn h-8 w-9 rounded font-mono-tech text-[11px] font-medium',
                bank === id ? 'hardware-btn-active' : 'text-[var(--mpc-faint)]',
              ].join(' ')}
              aria-pressed={bank === id}
            >
              {id}
            </button>
          ))}
        </div>
        <div className="silkscreen text-[11px] text-[var(--mpc-faint)]">
          bank {bank} · pads {bankOffset + 1}–{bankOffset + 16}
        </div>
      </div>

      <div className={['pad-housing grid grid-cols-4 grid-rows-4 gap-2', fill ? 'min-h-0 flex-1' : 'aspect-square'].join(' ')}>
        {PAD_ROWS_DISPLAY.flat().map((localPad) => {
          const pad = bankOffset + localPad;
          const state = pads[pad];
          if (!state) return null;
          const sliceIndex = state.sliceIndex;
          const detailLabel =
            programMode === 'sample'
              ? padNoteName(localPad, transpose)
              : sliceIndex === null
                ? null
                : String(sliceIndex + 1).padStart(2, '0');
          const isMuted = mutedPads.includes(pad);
          return (
            <Pad
              key={pad}
              state={state}
              label={padLabel(pad)}
              detailLabel={isMuted ? 'MUTE' : detailLabel}
              detailNoun={isMuted ? 'state' : (programMode === 'sample' ? 'note' : 'slice')}
              selected={selectedPad === pad}
              muted={isMuted}
              accent={bankColor(pad)}
              onTrigger={(velocity) => {
                if (padMuteMode) { engineActions.togglePadMute(pad); engineActions.selectPad(pad); return; }
                engineActions.triggerPad(pad, velocity);
              }}
              onRelease={() => { if (!padMuteMode) engineActions.releasePad(pad); }}
              onSelect={() => { engineActions.selectPad(pad); if (padMuteMode) engineActions.togglePadMute(pad); }}
              onSampleDrop={(path, paths) => {
                const list = paths && paths.length > 0 ? paths : [path];
                const maxPads = pads.length || 128;
                const assigned: number[] = [];
                for (let i = 0; i < list.length; i++) {
                  const target = pad + i;
                  if (target >= maxPads) break;
                  engineActions.importSampleToPad(list[i], target);
                  assigned.push(target);
                }
                if (assigned.length > 0) engineActions.selectPad(assigned[assigned.length - 1]);
              }}
              onContextMenu={(event) => onPadContextMenu?.(pad, event)}
            />
          );
        })}
      </div>
    </div>
  );
}
