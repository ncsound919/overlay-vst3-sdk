import { useEffect, useMemo, useState } from 'react';
import { ArrowRightLeft, Cable, CircleDot, Download, Trash2, Upload } from 'lucide-react';
import { Panel } from '../components/layout/Panel';
import { Show } from '../components/layout/Visibility';
import { engineActions } from '../hooks/useEngine';
import { padLabel } from '../lib/pads';
import { useEngineState } from '../state/store';
import {
  MIXER_STRIP_PARAM_DEFS,
  PAD_PARAM_DEFS,
  PARAMETER_CATALOG,
  mixerParamId,
  padParamId,
  type MidiLearnTarget,
  type MidiMapping,
  type MixerStripId,
} from '../types/protocol';

interface TargetRow {
  key: string;
  label: string;
  target: MidiLearnTarget;
}

const TRANSPORT_TARGETS: TargetRow[] = [
  { key: 'play', label: 'Play', target: { kind: 'transport', id: 'transport:play' } },
  { key: 'stop', label: 'Stop', target: { kind: 'transport', id: 'transport:stop' } },
  { key: 'toggle', label: 'Play / Stop toggle', target: { kind: 'transport', id: 'transport:toggle' } },
  { key: 'record', label: 'Record', target: { kind: 'transport', id: 'transport:record' } },
  { key: 'rewind', label: 'Rewind', target: { kind: 'transport', id: 'transport:rewind' } },
  { key: 'next', label: 'Next pattern', target: { kind: 'transport', id: 'transport:nextPattern' } },
  { key: 'prev', label: 'Previous pattern', target: { kind: 'transport', id: 'transport:prevPattern' } },
];

function messageLabel(mapping: MidiMapping): string {
  if (mapping.message === 'note') return `NOTE ${mapping.number}`;
  if (mapping.message === 'cc') return `CC ${mapping.number}`;
  if (mapping.message === 'pressure') return 'AFTERTOUCH';
  return 'PITCH BEND';
}

function channelLabel(channel: number): string {
  return channel === 0 ? 'OMNI' : `CH ${channel}`;
}

export function MidiWorkspace() {
  const midi = useEngineState((s) => s.midi);
  const selectedPad = useEngineState((s) => s.selectedPad);
  const selectedChannel = useEngineState((s) => s.mixer.selectedChannelId);
  const synths = useEngineState((s) => s.synths);
  const pluginHost = useEngineState((s) => s.pluginHost);
  const vst3Params = useEngineState((s) => s.vst3Params);
  const [search, setSearch] = useState('');
  const [globalLearn, setGlobalLearn] = useState(false);
  const [retargetId, setRetargetId] = useState<string | null>(null);
  const [autoMapTarget, setAutoMapTarget] = useState('');
  const [replaceCollisions, setReplaceCollisions] = useState(false);

  const padRows = useMemo<TargetRow[]>(() => {
    const label = padLabel(selectedPad);
    return [
      { key: `pad-${selectedPad}-trigger`, label: `${label} trigger`, target: { kind: 'pad', id: `pad.${selectedPad}`, index: selectedPad } },
      ...PAD_PARAM_DEFS.map((def) => ({
        key: `pad-${selectedPad}-${def.key}`,
        label: `${label} ${def.label}`,
        target: { kind: 'param' as const, id: padParamId(selectedPad, def.key) },
      })),
    ];
  }, [selectedPad]);

  const mixerRows = useMemo<TargetRow[]>(() => {
    const strip = selectedChannel as MixerStripId;
    return MIXER_STRIP_PARAM_DEFS.map((def) => ({
      key: `mix-${strip}-${def.key}`,
      label: `${strip === 'master' ? 'Master' : strip} ${def.label}`,
      target: { kind: 'param' as const, id: mixerParamId(strip, def.key) },
    }));
  }, [selectedChannel]);

  const synthRows = useMemo<TargetRow[]>(
    () =>
      synths.synths.flatMap((synth) =>
        (synth.params ?? []).map((param) => ({
          key: `synth-${synth.id}-${param.id}`,
          label: `${synth.name} · ${param.name}`,
          target: {
            kind: 'vst3' as const,
            id: synth.id === 'chipstring' ? `synth:chipstring:${param.id}` : `vst3:${synth.id}:${param.id}`,
            min: 0,
            max: 1,
          },
        })),
      ),
    [synths],
  );

  useEffect(() => {
    for (const hosted of pluginHost.hosted) {
      if (hosted.role !== 'effect') continue;
      if (vst3Params[hosted.instanceId]) continue;
      engineActions.requestVst3Params(hosted.instanceId);
    }
  }, [pluginHost.hosted, vst3Params]);

  const effectRows = useMemo<TargetRow[]>(() => {
    const rows: TargetRow[] = [];
    for (const hosted of pluginHost.hosted) {
      if (hosted.role !== 'effect') continue;
      const params = [...(vst3Params[hosted.instanceId] ?? [])].sort((a, b) => (b.rank ?? 0) - (a.rank ?? 0));
      for (const param of params) {
        rows.push({
          key: `vst3-${hosted.instanceId}-${param.id}`,
          label: `${hosted.name} · ${param.name}${param.category ? ` [${param.category}]` : ''}`,
          target: { kind: 'vst3' as const, id: `vst3:${hosted.instanceId}:${param.id}`, min: 0, max: 1 },
        });
      }
    }
    return rows;
  }, [pluginHost.hosted, vst3Params]);

  const globalRows = useMemo<TargetRow[]>(
    () =>
      PARAMETER_CATALOG.filter((param) => param.group !== 'pad' && !param.group.startsWith('mix.'))
        .map((param) => ({
          key: `param-${param.id}`,
          label: `${param.label} (${param.group})`,
          target: { kind: 'param' as const, id: param.id },
        })),
    [],
  );

  const allRows = useMemo(
    () => [...TRANSPORT_TARGETS, ...padRows, ...mixerRows, ...synthRows, ...effectRows, ...globalRows],
    [padRows, mixerRows, synthRows, effectRows, globalRows],
  );

  const filtered = useMemo(() => {
    const needle = search.trim().toLowerCase();
    if (!needle) return allRows;
    return allRows.filter((row) => `${row.label} ${row.target.id}`.toLowerCase().includes(needle));
  }, [allRows, search]);

  const mappings = useMemo(
    () => [...midi.global.map((entry) => ({ entry, global: true })), ...midi.project.map((entry) => ({ entry, global: false }))],
    [midi.global, midi.project],
  );

  const collisionKeys = useMemo(() => {
    const counts = new Map<string, number>();
    for (const { entry } of mappings) {
      const key = `${entry.message}:${entry.channel}:${entry.number}`;
      counts.set(key, (counts.get(key) ?? 0) + 1);
    }
    return new Set([...counts.entries()].filter(([, count]) => count > 1).map(([key]) => key));
  }, [mappings]);

  const learn = (target: MidiLearnTarget) => {
    if (retargetId) {
      engineActions.retargetMidiMapping(retargetId, target);
      setRetargetId(null);
      return;
    }
    engineActions.learnMidi({ ...target, global: globalLearn });
  };

  return (
    <div className="flex h-full min-h-0 gap-3">
      <div className="flex min-w-0 flex-1 flex-col gap-3">
        <Panel
          title="MIDI Learn"
          bodyClassName="flex flex-col gap-3"
          className="shrink-0"
        >
          <Show section="midi.io">
          <div className="flex flex-wrap items-center gap-2">
            <button type="button" onClick={engineActions.importMpc} className="hardware-btn flex items-center gap-2 rounded-md px-3 py-2 text-[12px]">
              <Upload size={14} />
              Import MPC project
            </button>
            <button type="button" onClick={engineActions.importMidiProfile} className="hardware-btn flex items-center gap-2 rounded-md px-3 py-2 text-[12px]">
              <Cable size={14} />
              Import .mcn map
            </button>
            <button type="button" onClick={engineActions.exportMidiProfile} className="hardware-btn flex items-center gap-2 rounded-md px-3 py-2 text-[12px]">
              <Download size={14} />
              Export .mcn map
            </button>
            <button type="button" onClick={engineActions.exportMpcProgram} className="hardware-btn flex items-center gap-2 rounded-md px-3 py-2 text-[12px]">
              <Download size={14} />
              Export .xpm
            </button>
            <button type="button" onClick={engineActions.exportMpcSequence} className="hardware-btn flex items-center gap-2 rounded-md px-3 py-2 text-[12px]">
              <Download size={14} />
              Export .sxq
            </button>
            <button type="button" onClick={engineActions.exportMidi} className="hardware-btn flex items-center gap-2 rounded-md px-3 py-2 text-[12px]">
              <Download size={14} />
              Export .mid
            </button>
            <button type="button" onClick={engineActions.exportMpcPgm} className="hardware-btn flex items-center gap-2 rounded-md px-3 py-2 text-[12px]">
              <Download size={14} />
              Export .pgm
            </button>
            <button type="button" onClick={engineActions.exportMpcAps} className="hardware-btn flex items-center gap-2 rounded-md px-3 py-2 text-[12px]">
              <Download size={14} />
              Export .aps
            </button>
            <label className="ml-auto flex items-center gap-2 text-[12px] text-[var(--mpc-muted)]">
              <input
                type="checkbox"
                checked={globalLearn}
                onChange={(event) => setGlobalLearn(event.target.checked)}
                className="accent-[var(--mpc-accent)]"
              />
              learn into global profile
            </label>
          </div>
          </Show>
          <Show section="midi.autoMap">
          <div className="flex flex-wrap items-center gap-2">
            <select className="hardware-btn rounded-md px-2 py-1 text-[12px] bg-transparent text-[var(--mpc-text)]" value={autoMapTarget} onChange={(e)=>setAutoMapTarget(e.target.value)} title="VST3 instance to auto-map">
              <option value="" style={{ color:'#111' }}>Auto-map target?</option>
              {synths.synths.filter((s)=>s.id!=='chipstring').map((s)=>(<option key={s.id} value={s.id} style={{ color:'#111' }}>{s.name}</option>))}
              {pluginHost.hosted.filter((h)=>h.role==='effect').map((h)=>(
                <option key={h.instanceId} value={h.instanceId} style={{ color:'#111' }}>{h.mixerChannel !== undefined && h.mixerChannel >= 0 ? `CH${h.mixerChannel + 1} · ` : ''}{h.name}</option>
              ))}
            </select>
            <label className="flex items-center gap-1 text-[11px] text-[var(--mpc-faint)]" title="Replace existing mappings on the same CC instead of skipping them">
              <input type="checkbox" checked={replaceCollisions} onChange={(e) => setReplaceCollisions(e.target.checked)} className="accent-[var(--mpc-accent)]" />
              replace collisions
            </label>
            <button type="button" className="hardware-btn rounded-md px-3 py-2 text-[12px]" disabled={!autoMapTarget} onClick={()=>autoMapTarget&&engineActions.autoMapMidi(autoMapTarget,globalLearn,replaceCollisions)} title="Rank discovered VST3 params and map common MIDI CCs">Auto-map CCs</button>
            <button type="button" className="hardware-btn rounded-md px-3 py-2 text-[12px]" disabled={!autoMapTarget} onClick={()=>autoMapTarget&&engineActions.revertAutoMapMidi(autoMapTarget,globalLearn)} title="Remove auto-generated mappings for this instance and restore its pre-auto-map template">Revert auto</button>
          </div>
          </Show>
          {midi.autoMap && (
            <p className="text-[11px] text-[var(--mpc-faint)]">
              auto-map: {midi.autoMap.added} added, {midi.autoMap.template} template
              {midi.autoMap.conflicts ? `, ${midi.autoMap.conflicts} collisions${midi.autoMap.replaced ? ' replaced' : ' skipped'}` : ''}
            </p>
          )}
          {midi.autoMapRevert && (
            <p className="text-[11px] text-[var(--mpc-faint)]">
              reverted auto-map for {midi.autoMapRevert.target}: {midi.autoMapRevert.removed} mappings removed
            </p>
          )}

          {retargetId ? (
            <div className="flex items-center gap-2 rounded-md border border-[rgba(90,162,232,0.45)] bg-[rgba(90,162,232,0.08)] px-3 py-2">
              <ArrowRightLeft size={14} className="text-[var(--mpc-info)]" />
              <span className="font-mono-tech text-[12px] text-[var(--mpc-info)]">
                retargeting mapping — pick a target below
              </span>
              <span className="truncate font-mono-tech text-[11px] text-[var(--mpc-faint)]">{retargetId}</span>
              <button
                type="button"
                onClick={() => setRetargetId(null)}
                className="ml-auto text-[11px] text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]"
              >
                cancel
              </button>
            </div>
          ) : midi.learning ? (
            <div className="flex items-center gap-2 rounded-md border border-[var(--mpc-accent)]/40 bg-[rgba(232,163,61,0.08)] px-3 py-2">
              <CircleDot size={14} className="animate-pulse text-[var(--mpc-accent)]" />
              <span className="font-mono-tech text-[12px] text-[var(--mpc-accent)]">
                waiting for MIDI — move a knob, hit a pad or press a key
              </span>
              <span className="truncate font-mono-tech text-[11px] text-[var(--mpc-faint)]">
                {midi.learnTarget?.id ?? ''}
              </span>
              <button
                type="button"
                onClick={engineActions.cancelMidiLearn}
                className="ml-auto text-[11px] text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]"
              >
                cancel
              </button>
            </div>
          ) : (
            <p className="text-[12px] leading-relaxed text-[var(--mpc-faint)]">
              Pick a target, press Learn, then move a hardware control. The first CC, note, aftertouch or pitch-bend
              message is captured. Global mappings live in <span className="font-mono-tech">%APPDATA%\MPC3000\midi-mappings.json</span>;
              project mappings are stored with the DAW project. Importing an MPC <span className="font-mono-tech">Midi Controller.mcn</span> seeds the global profile.
              Use the retarget button on a mapping to assign its physical control to a different target.
            </p>
          )}
        </Panel>

        <Show section="midi.targets">
        <Panel title="Targets" bodyClassName="flex min-h-0 flex-col gap-2" className="min-h-0 flex-1">
          <input
            value={search}
            onChange={(event) => setSearch(event.target.value)}
            placeholder="search pads, mixer, FX, synth, transport…"
            className="w-full rounded-md border border-[var(--mpc-border)] bg-[var(--mpc-bg)] px-3 py-2 text-[12px] text-[var(--mpc-text)] outline-none focus-ring"
          />
          <div className="min-h-0 flex-1 overflow-y-auto pr-1">
            <div className="grid grid-cols-1 gap-1 md:grid-cols-2">
              {filtered.slice(0, 240).map((row) => (
                <div
                  key={row.key}
                  className="flex items-center gap-2 rounded-md border border-[rgba(255,255,255,0.06)] bg-[rgba(255,255,255,0.02)] px-2 py-1.5"
                >
                  <span className="min-w-0 flex-1 truncate text-[12px] text-[var(--mpc-muted)]" title={row.target.id}>
                    {row.label}
                  </span>
                  <span className="rounded bg-black/20 px-1.5 py-0.5 font-mono-tech text-[9px] uppercase tracking-wider text-[var(--mpc-faint)]">
                    {row.target.kind}
                  </span>
                  <button
                    type="button"
                    onClick={() => learn(row.target)}
                    className="hardware-btn rounded px-2 py-1 text-[10px] font-mono-tech uppercase tracking-wider text-[var(--mpc-accent)]"
                  >
                    {retargetId ? 'Assign' : 'Learn'}
                  </button>
                </div>
              ))}
              {filtered.length === 0 && (
                <p className="px-2 py-6 text-center text-[12px] text-[var(--mpc-faint)]">no targets match “{search}”</p>
              )}
            </div>
          </div>
        </Panel>
        </Show>
      </div>

      <aside className="flex w-[360px] shrink-0 flex-col gap-3">
        <Panel title="Mappings" bodyClassName="flex min-h-0 flex-col gap-2" className="min-h-0 flex-1">
          <div className="flex gap-2">
            <button
              type="button"
              onClick={() => engineActions.clearMidiMappings(false)}
              className="hardware-btn flex-1 rounded-md px-2 py-1.5 text-[11px] text-[var(--mpc-faint)]"
            >
              clear project
            </button>
            <button
              type="button"
              onClick={() => engineActions.clearMidiMappings(true)}
              className="hardware-btn flex-1 rounded-md px-2 py-1.5 text-[11px] text-[var(--mpc-faint)]"
            >
              clear global
            </button>
          </div>
          <div className="min-h-0 flex-1 overflow-y-auto pr-1">
            {mappings.length === 0 ? (
              <p className="px-1 py-6 text-center text-[12px] text-[var(--mpc-faint)]">no mappings yet</p>
            ) : (
              <div className="flex flex-col gap-1">
                {mappings.map(({ entry, global }) => (
                  <div
                    key={`${global ? 'g' : 'p'}-${entry.id}`}
                    className="rounded-md border border-[rgba(255,255,255,0.06)] bg-[rgba(255,255,255,0.02)] px-2 py-1.5"
                  >
                    <div className="flex items-center gap-2">
                      <span className="font-mono-tech text-[11px] text-[var(--mpc-accent)]">{messageLabel(entry)}</span>
                      <span className="font-mono-tech text-[10px] text-[var(--mpc-faint)]">{channelLabel(entry.channel)}</span>
                      <span className="rounded bg-black/20 px-1.5 py-0.5 font-mono-tech text-[9px] uppercase tracking-wider text-[var(--mpc-faint)]">
                        {global ? 'global' : 'project'}
                      </span>
                      {entry.origin === 'auto' && (
                        <span className="rounded bg-[rgba(232,163,61,0.16)] px-1.5 py-0.5 font-mono-tech text-[9px] uppercase tracking-wider text-[var(--mpc-accent)]">
                          AUTO
                        </span>
                      )}
                      {collisionKeys.has(`${entry.message}:${entry.channel}:${entry.number}`) && (
                        <span className="rounded bg-[rgba(255,122,102,0.16)] px-1.5 py-0.5 font-mono-tech text-[9px] uppercase tracking-wider text-[var(--mpc-console-red-hi)]">
                          COLLISION
                        </span>
                      )}
                      <button
                        type="button"
                        onClick={() => setRetargetId((cur) => (cur === entry.id ? null : entry.id))}
                        className={`ml-auto ${retargetId === entry.id ? 'text-[var(--mpc-info)]' : 'text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]'}`}
                        aria-label="Retarget mapping"
                        title="Retarget this mapping"
                      >
                        <ArrowRightLeft size={13} />
                      </button>
                      <button
                        type="button"
                        onClick={() => engineActions.deleteMidiMapping(entry.id)}
                        className="text-[var(--mpc-faint)] hover:text-[var(--mpc-danger)]"
                        aria-label="Delete mapping"
                      >
                        <Trash2 size={13} />
                      </button>
                    </div>
                    <div className="mt-0.5 truncate font-mono-tech text-[11px] text-[var(--mpc-muted)]" title={entry.targetId}>
                      {entry.label || entry.targetId}
                    </div>
                    <div className="truncate font-mono-tech text-[10px] text-[var(--mpc-faint)]" title={entry.targetId}>
                      {entry.targetKind} · {entry.targetId || '—'}
                    </div>
                  </div>
                ))}
              </div>
            )}
          </div>
        </Panel>

        <Show section="midi.templates">
        <Panel title="VST3 templates" bodyClassName="flex min-h-0 flex-col gap-2" className="min-h-0">
          <div className="flex gap-2">
            <button type="button" onClick={() => engineActions.refreshMidiTemplates()}
              className="hardware-btn flex-1 rounded-md px-2 py-1 text-[11px] text-[var(--mpc-faint)]">
              refresh
            </button>
            <button type="button" onClick={() => engineActions.clearMidiTemplate()}
              className="hardware-btn flex-1 rounded-md px-2 py-1 text-[11px] text-[var(--mpc-faint)]">
              clear all
            </button>
          </div>
          <p className="text-[10px] text-[var(--mpc-faint)] break-all">
            {midi.templateStore?.path ?? '%APPDATA%\\MPC3000\\vst3-params.json'}
            <span className={midi.templateStore?.saveOk === false ? 'text-[var(--mpc-console-red-hi)]' : 'text-[var(--mpc-console-green-hi)]'}>
              {midi.templateStore?.saveOk === false ? ' · save failed' : ' · saved'}
            </span>
          </p>
          {midi.autoMap && (
            <p className="text-[10px] text-[var(--mpc-faint)]">
              last auto-map: {midi.autoMap.added} mappings · {midi.autoMap.template} from template
            </p>
          )}
          <div className="min-h-0 max-h-[260px] overflow-y-auto pr-1 flex flex-col gap-2">
            {(midi.templates ?? []).length === 0 ? (
              <p className="px-1 py-3 text-center text-[11px] text-[var(--mpc-faint)]">no stored templates</p>
            ) : (midi.templates ?? []).map((t) => (
              <div key={t.pluginId} className="rounded border border-white/10 bg-black/20 p-2">
                <div className="flex items-center gap-2">
                  <span className="min-w-0 flex-1 truncate text-[11px] text-[var(--mpc-text)]" title={t.pluginId}>{t.name || t.pluginId}</span>
                  <button type="button" className="text-[10px] text-[var(--mpc-faint)] hover:text-[var(--mpc-console-red-hi)]"
                    onClick={() => engineActions.clearMidiTemplate(t.pluginId)}>clear</button>
                </div>
                <div className="mt-1 flex flex-col gap-0.5">
                  {t.entries.map((e) => (
                    <div key={e.paramId} className="flex items-center gap-1.5 text-[10px] font-mono-tech text-[var(--mpc-faint)]">
                      <span className="min-w-0 flex-1 truncate" title={e.paramId}>{e.paramId}</span>
                      {e.auto && <span className="rounded bg-[rgba(232,163,61,0.16)] px-1 text-[8px] text-[var(--mpc-accent)]">AUTO</span>}
                      <label className="flex items-center gap-0.5" title="MIDI CC number">
                        CC
                        <input
                          key={`${e.paramId}-${e.cc}-${e.channel}-${e.auto ? 'a' : 'm'}`}
                          type="number" min={0} max={127} defaultValue={e.cc}
                          className="w-10 rounded border border-[var(--mpc-border)] bg-[var(--mpc-bg)] px-1 py-0.5 text-center text-[10px]"
                          onKeyDown={(ev) => { if (ev.key === 'Enter') (ev.currentTarget as HTMLInputElement).blur(); }}
                          onBlur={(ev) => {
                            const cc = Math.max(0, Math.min(127, Number(ev.currentTarget.value) || 0));
                            engineActions.setMidiTemplateEntry(t.pluginId, e.paramId, cc, e.channel, e.relative);
                          }}
                        />
                      </label>
                      <label className="flex items-center gap-0.5" title="0 = omni, 1-16 = MIDI channel">
                        CH
                        <input
                          key={`${e.paramId}-${e.channel}-${e.cc}-${e.auto ? 'a' : 'm'}`}
                          type="number" min={0} max={16} defaultValue={e.channel}
                          className="w-8 rounded border border-[var(--mpc-border)] bg-[var(--mpc-bg)] px-1 py-0.5 text-center text-[10px]"
                          onKeyDown={(ev) => { if (ev.key === 'Enter') (ev.currentTarget as HTMLInputElement).blur(); }}
                          onBlur={(ev) => {
                            const channel = Math.max(0, Math.min(16, Number(ev.currentTarget.value) || 0));
                            engineActions.setMidiTemplateEntry(t.pluginId, e.paramId, e.cc, channel, e.relative);
                          }}
                        />
                      </label>
                      <button type="button" className={`px-0.5 ${e.relative ? 'text-[var(--mpc-console-amber)]' : ''}`}
                        title="Toggle relative mode"
                        onClick={() => engineActions.setMidiTemplateEntry(t.pluginId, e.paramId, e.cc, e.channel, !e.relative)}>
                        {e.relative ? 'REL' : 'ABS'}
                      </button>
                      <button type="button" className="hover:text-[var(--mpc-console-red-hi)]"
                        onClick={() => engineActions.deleteMidiTemplateEntry(t.pluginId, e.paramId)}>×</button>
                    </div>
                  ))}
                </div>
              </div>
            ))}
          </div>
        </Panel>
        </Show>

        <Show section="midi.notes">
        <Panel title="Quick notes" bodyClassName="text-[12px] leading-relaxed text-[var(--mpc-faint)]" collapsible defaultOpen={false}>
          <p>Pad mappings trigger the pad directly; note-off releases it.</p>
          <p className="mt-2">Parameter mappings write through the engine parameter store, so a learned CC moves the same control the UI shows.</p>
          <p className="mt-2">Use the retarget button on an imported Q-Link/mapping to assign that physical control to any target.</p>
          <p className="mt-2">Hosted VST3 parameter writes are drained before the hosted chain each block for lower latency, but still not sample-accurate.</p>
          <p className="mt-2">
            Auto-map, manual learn, retarget, and delete all keep the per-plugin template in sync.
            Clear or remove individual entries above to reset the same plugin in other projects.
          </p>
        </Panel>
        </Show>
      </aside>
    </div>
  );
}
