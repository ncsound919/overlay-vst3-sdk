import { useEffect, useRef, useState } from 'react';
import { useEngineState } from '../../state/store';
import { formatBarBeat, formatFramesAsClock } from '../../lib/format';
import { padNoteName } from '../../lib/notes';
import { denormalise, PARAM_BY_ID } from '../../types/protocol';

/**
 * Modern instrument display. It fills whatever space its parent gives it, so
 * the performance workspace can spend saved pad height on a genuinely large
 * screen instead of a fixed-size widget. Below ~170px the layout switches to a
 * compact readout so nothing clips when the window is short.
 */
export function LcdCanvas({ chrome = true }: { chrome?: boolean }) {
  const transport = useEngineState((s) => s.transport);
  const sample = useEngineState((s) => s.sample);
  const project = useEngineState((s) => s.project);
  const memory = useEngineState((s) => s.memory);
  const slices = useEngineState((s) => s.slices);
  const pads = useEngineState((s) => s.pads);
  const programMode = useEngineState((s) => s.project.programMode);
  const transposeNorm = useEngineState((s) => s.params['program.transpose'] ?? 0);

  const transposeSpec = PARAM_BY_ID['program.transpose'];
  const transpose = transposeSpec ? Math.round(denormalise(transposeSpec, transposeNorm)) : 0;

  const screenRef = useRef<HTMLDivElement | null>(null);
  const [compact, setCompact] = useState(false);

  useEffect(() => {
    const element = screenRef.current;
    if (!element) return;
    const observer = new ResizeObserver((entries) => {
      const height = entries[0]?.contentRect.height ?? 0;
      setCompact(height < 170);
    });
    observer.observe(element);
    return () => observer.disconnect();
  }, []);

  const totalVoices = pads.reduce((sum, pad) => sum + pad.voices, 0);
  const ramRatio = memory.liveCap > 0 ? memory.liveBytes / memory.liveCap : 0;

  const screen = (
    <div
      ref={screenRef}
      className="lcd-screen relative flex h-full min-h-[104px] w-full flex-col overflow-hidden rounded-[8px] ring-1 ring-white/10"
    >
      <div className="pointer-events-none absolute inset-x-0 top-0 z-[1] h-16 bg-gradient-to-b from-white/[0.05] to-transparent" />

      {/* Header */}
      <div
        className={[
          'relative flex shrink-0 items-center justify-between border-b border-[rgba(229,166,63,0.16)] bg-[linear-gradient(180deg,rgba(229,166,63,0.16),rgba(229,166,63,0.055))] px-4',
          compact ? 'py-1' : 'py-1.5',
        ].join(' ')}
      >
        <div className="flex items-center gap-2.5">
          <span aria-hidden className="led on-amber !h-1.5 !w-1.5" />
          <span className="font-mono-tech text-[12px] font-semibold uppercase leading-none tracking-[0.2em] text-[var(--mpc-champagne)]">
            BeatHouse 1
          </span>
          <span className="rounded-[2px] border border-[rgba(229,166,63,0.22)] px-1.5 py-0.5 font-mono-tech text-[9px] tracking-[0.1em] text-[var(--mpc-accent)]/85">
            V1.0
          </span>
        </div>
        <div className="flex items-center gap-4 font-mono-tech text-[11px] tracking-[0.06em] text-[var(--mpc-muted)]">
          <span className="rounded-[2px] border border-[rgba(229,166,63,0.2)] px-1.5 py-0.5 text-[9px] tracking-[0.12em] text-[var(--mpc-accent)]/90">
            {programMode === 'sample' ? 'SAMPLE' : 'DRUM'}
          </span>
          <span>SEQ {String(transport.sequence).padStart(2, '0')}</span>
          <span className="flex items-center gap-1.5">
            <span
              className={`led !h-1.5 !w-1.5 ${transport.playing ? 'on-green pulse' : transport.recording ? 'on-red pulse' : ''}`}
            />
            {transport.playing ? 'RUN' : transport.recording ? 'REC' : 'STOP'}
          </span>
        </div>
      </div>

      {/* Body */}
      <div
        className={[
          'relative grid min-h-0 flex-1 grid-cols-[1.3fr_1fr] overflow-hidden px-4',
          compact ? 'gap-3 py-2' : 'gap-4 py-3',
        ].join(' ')}
      >
        <div className="flex min-h-0 min-w-0 flex-col">
          <div className="silkscreen text-[10px] text-[var(--mpc-faint)]">sample</div>
          <div
            className="mt-1 truncate font-mono-tech text-[clamp(14px,1.9vw,22px)] font-medium leading-tight text-[var(--mpc-text-bright)]"
            title={sample?.name ?? 'no sample loaded'}
          >
            {sample?.name ?? 'no sample loaded'}
          </div>
          <div className="mt-1 flex flex-wrap gap-x-3 gap-y-0.5 font-mono-tech text-[11px] text-[var(--mpc-muted)]">
            {!compact && <span>{sample ? formatFramesAsClock(sample.frames, sample.sampleRate) : '—'}</span>}
            <span>
              {sample ? `${sample.channels}ch · ${(sample.sampleRate / 1000).toFixed(1)}k` : '—'}
            </span>
            <span className="text-[var(--mpc-accent)]/80">
              {programMode === 'sample' ? 'sample program' : project.chopMode}
            </span>
          </div>

          {!compact && (
            <div className="mt-auto pt-2">
              <div className="mb-1 flex items-baseline justify-between">
                <span className="silkscreen text-[10px] text-[var(--mpc-faint)]">
                  {programMode === 'sample' ? 'note map' : 'slice map'}
                </span>
                <span className="font-mono-tech text-[10px] text-[var(--mpc-muted)] tnum">
                  {programMode === 'sample' ? '16 pads' : `${slices.length} slices`}
                </span>
              </div>
              <div className="flex h-6 overflow-hidden rounded-[3px] border border-black/45 bg-black/30">
                {programMode === 'sample' ? (
                  Array.from({ length: 16 }, (_, index) => {
                    const black = [1, 3, 6, 8, 10].includes(index % 12);
                    return (
                      <div
                        key={index}
                        className="min-w-0 flex-1 border-r border-black/35 last:border-r-0"
                        style={{
                          backgroundColor: black ? 'rgba(0,0,0,0.62)' : 'rgba(232,163,61,0.2)',
                          boxShadow: black ? 'inset 0 1px 0 rgba(255,255,255,0.05)' : undefined,
                        }}
                        title={padNoteName(index, transpose)}
                      />
                    );
                  })
                ) : slices.length > 0 ? (
                  slices.map((slice, index) => (
                    <div
                      key={slice.index}
                      className="flex min-w-0 items-center justify-center border-r border-black/35 last:border-r-0"
                      style={{
                        flexGrow: Math.max(1, slice.endFrame - slice.startFrame),
                        flexBasis: 0,
                        backgroundColor:
                          index % 2 === 0 ? 'rgba(232,163,61,0.22)' : 'rgba(232,163,61,0.12)',
                      }}
                      title={`slice ${index + 1}`}
                    >
                      <span className="truncate px-0.5 font-mono-tech text-[9px] leading-none text-[var(--mpc-text)]">
                        {index + 1}
                      </span>
                    </div>
                  ))
                ) : (
                  <div className="grid flex-1 place-items-center font-mono-tech text-[10px] text-[var(--mpc-console-slate)]">
                    no slices
                  </div>
                )}
                {programMode !== 'sample' && (
                  <div
                    className="shrink-0 bg-[var(--mpc-accent)]/35"
                    style={{ width: `${Math.max(0, Math.min(100, ramRatio * 12))}%` }}
                    title="sample RAM"
                  />
                )}
              </div>
              <div className="mt-1 flex justify-between font-mono-tech text-[9px] text-[var(--mpc-console-slate)]">
                <span>{programMode === 'sample' ? padNoteName(0, transpose) : '001'}</span>
                <span>
                  {programMode === 'sample'
                    ? padNoteName(15, transpose)
                    : sample
                      ? formatFramesAsClock(sample.frames, sample.sampleRate)
                      : ''}
                </span>
              </div>
            </div>
          )}
        </div>

        <div className="flex min-h-0 flex-col justify-between border-l border-white/[0.07] pl-4">
          <div>
            <div className="silkscreen text-[10px] text-[var(--mpc-faint)]">tempo</div>
            <div className="flex items-baseline gap-1.5">
              <span className="font-mono-tech text-[clamp(30px,4.2vw,48px)] font-semibold leading-none tracking-tight text-[var(--mpc-accent)] tnum">
                {transport.tempo.toFixed(1)}
              </span>
              <span className="font-mono-tech text-[10px] uppercase tracking-[0.12em] text-[var(--mpc-muted)]">bpm</span>
            </div>
          </div>

          <div className="grid grid-cols-2 gap-x-4 gap-y-2">
            <Readout label="swing" value={`${transport.swing.toFixed(0)}%`} />
            <Readout label="voices" value={String(totalVoices).padStart(2, '0')} />
            {!compact && <Readout label="bank" value={project.bank} />}
            {!compact && (
              <Readout
                label="ram"
                value={`${(memory.liveBytes / (1024 * 1024)).toFixed(1)}M`}
              />
            )}
          </div>
        </div>
      </div>

      {/* Footer */}
      <div
        className={[
          'relative flex shrink-0 items-center justify-between border-t border-white/[0.07] bg-white/[0.025] px-4 font-mono-tech text-[10px] tracking-[0.04em]',
          compact ? 'py-1' : 'py-1.5',
        ].join(' ')}
      >
        <span className="text-[var(--mpc-muted)] tnum">{formatBarBeat(transport.positionBeats)}</span>
        <span className="flex items-center gap-1.5 text-[var(--mpc-faint)]">
          <span className="h-1 w-1 rounded-full bg-[var(--mpc-accent)]/80" />
          {transport.recording ? 'RECORD' : transport.playing ? 'PLAYING' : 'READY'}
        </span>
        <span className="text-[var(--mpc-console-slate)]">16-BIT · 44.1K</span>
      </div>
    </div>
  );

  if (!chrome) return screen;

  return (
    <div className="instrument-panel flex min-h-0 flex-1 flex-col gap-2 rounded-lg p-3">
      <div className="flex shrink-0 items-center gap-2">
        <div className="silkscreen text-[11px] text-[var(--mpc-faint)]">display</div>
        <div className="etched-line flex-1" />
      </div>
      {screen}
    </div>
  );
}

function Readout({ label, value }: { label: string; value: string }) {
  return (
    <div>
      <div className="silkscreen text-[9px] text-[var(--mpc-faint)]">{label}</div>
      <div className="font-mono-tech text-[13px] leading-tight text-[var(--mpc-text)] tnum">{value}</div>
    </div>
  );
}
