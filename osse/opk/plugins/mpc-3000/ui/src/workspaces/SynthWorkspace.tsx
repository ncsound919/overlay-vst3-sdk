import { useEffect, useMemo, useState } from 'react';
import { Ban, Cpu, ExternalLink, Plus, Power, RefreshCcw, Save, Search, Shuffle, Sliders, Trash2, X } from 'lucide-react';
import { ChipStringOverlay } from '../components/chipstring/ChipStringOverlay';
import { SampleFxControls } from '../components/editor/SampleFxControls';
import { Show } from '../components/layout/Visibility';
import { engineActions } from '../hooks/useEngine';
import { assignSoundToMixer } from '../lib/mixerAssign';
import { useEngineState } from '../state/store';
import type { SynthInfo, SynthParamDef } from '../types/protocol';

function groupParams(params: SynthParamDef[] | undefined): Array<[string, SynthParamDef[]]> {
  const map = new Map<string, SynthParamDef[]>();
  for (const p of params ?? []) {
    const g = p.group || 'Other';
    if (!map.has(g)) map.set(g, []);
    map.get(g)!.push(p);
  }
  return [...map.entries()];
}

function ParamRow({ synthId, p }: { synthId: string; p: SynthParamDef }) {
  const step = p.step && p.step > 0 ? p.step : (p.max - p.min) / 200;
  const display = p.text && p.text.length > 0
    ? p.text
    : p.isDiscrete && p.numSteps && p.numSteps > 1
      ? String(Math.round(p.value * (p.numSteps - 1)) + 1)
      : p.value.toFixed(p.max <= 2 ? 3 : 1);
  const hasChoices = p.isDiscrete && p.choices && p.choices.length > 1 && p.choices.length <= 64;
  return (
    <label className="flex items-center gap-2 text-[11px] text-[var(--mpc-muted)]">
      <span className="w-28 shrink-0 truncate font-mono-tech text-[10px] text-[var(--mpc-faint)]" title={p.name}>{p.name}</span>
      {hasChoices ? (
        <select
          className="hardware-btn min-w-0 flex-1 rounded bg-transparent px-1 py-0.5 font-mono-tech text-[10px] text-[var(--mpc-text)]"
          value={String(Math.round(p.value * ((p.numSteps ?? p.choices!.length) - 1)))}
          onChange={(e) => {
            const idx = Number(e.target.value);
            const denom = Math.max(1, (p.numSteps ?? p.choices!.length) - 1);
            engineActions.setSynthParam(synthId, p.id, idx / denom);
          }}
        >
          {p.choices!.map((c, i) => <option key={i} value={i} style={{ color: '#111' }}>{c || String(i + 1)}</option>)}
        </select>
      ) : (
        <input
          className="h-1.5 w-full accent-[var(--mpc-accent)]"
          type="range"
          min={p.min}
          max={p.max}
          step={step}
          value={p.value}
          onChange={(e) => engineActions.setSynthParam(synthId, p.id, Number(e.target.value))}
        />
      )}
      <span className="w-20 shrink-0 truncate text-right font-mono-tech text-[10px] text-[var(--mpc-text)]" title={display}>{display}</span>
    </label>
  );
}

function SynthCard({ synth, selected, onSelect }: { synth: SynthInfo; selected: boolean; onSelect: () => void }) {
  return (
    <button
      type="button"
      onClick={onSelect}
      className={`instrument-panel relative w-full overflow-hidden rounded-lg px-3 py-2.5 text-left transition ${selected ? 'border-[var(--mpc-accent)]/55 shadow-[0_0_0_1px_rgba(229,166,63,0.18),0_0_22px_rgba(229,166,63,0.08)]' : 'hover:border-[var(--mpc-border)]'}`}
    >
      <div className="relative z-10">
        <div className="flex items-center justify-between gap-2">
          <div className="flex items-center gap-2">
            <span className={`led ${selected ? 'on-amber' : ''} !h-1.5 !w-1.5`} />
            <span className="text-[12px] font-semibold text-[var(--mpc-text)]">{synth.name}</span>
          </div>
          <span className={`nameplate rounded px-1.5 py-0.5 font-mono-tech text-[9px] uppercase tracking-[0.08em] ${synth.active ? 'text-[var(--mpc-accent)]' : 'text-[var(--mpc-faint)]'}`}>
            {synth.type}
          </span>
        </div>
        <div className="mt-1 font-mono-tech text-[10px] text-[var(--mpc-faint)]" title={(synth.features ?? []).join(' · ')}>{synth.vendor || 'Unknown'} · {synth.patchName || '—'}</div>
      </div>
    </button>
  );
}

export function SynthWorkspace() {
  const synths = useEngineState((s) => s.synths);
  const pluginHost = useEngineState((s) => s.pluginHost);
  const [selectedId, setSelectedId] = useState<string | null>(null);
  const [query, setQuery] = useState('');
  const [showScanDetails, setShowScanDetails] = useState(false);
  const [showHostedIssues, setShowHostedIssues] = useState(false);
  const activeId = synths.activeSynthId ?? synths.synths[0]?.id ?? null;
  const currentId = selectedId ?? activeId;
  const synth = synths.synths.find((s) => s.id === currentId) ?? synths.synths[0];
  const groups = useMemo(() => groupParams(synth?.params), [synth?.params]);
  const [selectedPresetId, setSelectedPresetId] = useState('');
  const isChip = synth?.id === 'chipstring';
  // The studio-rack overlay covers the whole window, so it opens only when the
  // user asks for it. Entering the Synths screen used to throw a full-screen
  // frame over the rack immediately, which read as "the synth UI is stuck".
  const [showChip, setShowChip] = useState(false);
  const [showHostedControls, setShowHostedControls] = useState(true);

  useEffect(() => {
    setShowHostedControls(true);
  }, [synth?.id]);

  // Pulling up ChipString opens its original studio-rack interface. Closing it
  // leaves a launcher behind so the workspace is never a dead end.
  useEffect(() => {
    if (isChip) {
      engineActions.selectSynth('chipstring');
      assignSoundToMixer('ChipString', 'builtin');
    }
  }, [isChip]);

  const loadedPluginIds = new Set(
    pluginHost.hosted.filter((h) => h.role === 'instrument').map((h) => h.pluginId),
  );
  const available = pluginHost.plugins
    .filter((plugin) => plugin.isInstrument)
    .filter((plugin) => {
      const q = query.trim().toLowerCase();
      return !q || plugin.name.toLowerCase().includes(q) || plugin.vendor.toLowerCase().includes(q);
    });
  const hostedIssues = pluginHost.hosted.filter((h) => h.status === 'missing' || h.status === 'failed');

  const loadInstrument = (plugin: { id: string; name: string; vendor: string }) => {
    const slug = plugin.name.toLowerCase().replace(/[^a-z0-9]+/g, '-').replace(/^-|-$/g, '') || 'vst3';
    const instanceId = `synth-${slug}-${Date.now().toString(36)}`;
    engineActions.loadVst3(instanceId, plugin.id, 'instrument');
    setSelectedId(instanceId);
    assignSoundToMixer(plugin.name, 'vst3', plugin.vendor);
  };

  return (
    <div className="flex h-full min-h-0 gap-3">
      <aside className="flex w-72 shrink-0 flex-col gap-2 overflow-auto pr-1">
        <div className="flex items-center justify-between">
          <div className="font-mono-tech text-[11px] uppercase tracking-[0.15em] text-[var(--mpc-faint)]">Synth Rack</div>
          <div className="flex items-center gap-2">
            <div className="font-mono-tech text-[10px] text-[var(--mpc-faint)]">{synths.synths.length} loaded</div>
            <button
              type="button"
              onClick={() => (pluginHost.scanning ? engineActions.cancelVst3Scan() : engineActions.scanVst3())}
              className="hardware-btn grid h-6 w-6 place-items-center rounded text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]"
              title={pluginHost.scanning ? 'Cancel VST3 scan' : 'Scan VST3 folders for instruments'}
              aria-label={pluginHost.scanning ? 'Cancel VST3 scan' : 'Scan VST3 instruments'}
            >
              {pluginHost.scanning ? <X size={11} /> : <RefreshCcw size={11} />}
            </button>
          </div>
        </div>
        {synths.synths.map((s) => (
          <SynthCard
            key={s.id}
            synth={s}
            selected={s.id === currentId}
            onSelect={() => {
              // Selecting a synth in the rack is the same intent as playing it:
              // no separate "Set Active" step.
              setSelectedId(s.id);
              engineActions.selectSynth(s.id);
            }}
          />
        ))}

        <Show section="synths.browser">
        <div className="instrument-panel mt-1 rounded-lg p-2.5">
          <div className="mb-2 flex items-center gap-2">
            <div className="silkscreen text-[10px] text-[var(--t-low)]">vst3 instruments</div>
            <div className="etched-line flex-1" />
            <span className="font-mono-tech text-[9px] text-[var(--t-low)] tnum">
              {pluginHost.scanned ? available.length : '—'}
            </span>
          </div>
          {pluginHost.scanning && (
            <div className="mb-1.5">
              <div className="mb-1 flex justify-between font-mono-tech text-[9px] text-[var(--t-low)]">
                <span>scanning folders</span>
                <span className="tnum">{Math.round(pluginHost.scanProgress * 100)}%</span>
              </div>
              <div className="h-1 overflow-hidden rounded-full bg-[rgba(255,255,255,0.08)]">
                <div className="h-full bg-[var(--a)] transition-[width] duration-150" style={{ width: `${Math.round(pluginHost.scanProgress * 100)}%` }} />
              </div>
            </div>
          )}
          {pluginHost.scanError && (
            <div className="mb-1.5 rounded border border-[rgba(255,90,90,0.25)] bg-[rgba(255,60,60,0.06)] px-2 py-1 font-mono-tech text-[9px] text-[rgb(255,140,140)]" title={pluginHost.scanError}>
              scan: {pluginHost.scanError}
            </div>
          )}
          {(pluginHost.lastScanAt || (pluginHost.folderStats && pluginHost.folderStats.length > 0) || (pluginHost.synthFolders && pluginHost.synthFolders.length > 0)) && (
            <button type="button" onClick={() => setShowScanDetails((v) => !v)} className="mb-1.5 font-mono-tech text-[9px] text-[var(--t-low)] hover:text-[var(--t-mid)]">
              {showScanDetails ? 'Hide scan details' : 'Scan details'}
            </button>
          )}
          {showScanDetails && pluginHost.lastScanAt ? <div className="mb-1.5 font-mono-tech text-[9px] text-[var(--t-low)]">{new Date(pluginHost.lastScanAt).toLocaleString()}</div> : null}
          {showScanDetails && pluginHost.folderStats && pluginHost.folderStats.length > 0 ? (
            <div className="mb-1.5 space-y-0.5">
              {pluginHost.folderStats.map((s) => (
                <div key={s.path} className="flex items-center justify-between gap-2 font-mono-tech text-[9px] text-[var(--t-low)]" title={s.path}>
                  <span className="truncate">{s.label}</span>
                  <span className="shrink-0 tnum">{s.pluginCount}</span>
                </div>
              ))}
            </div>
          ) : showScanDetails && pluginHost.synthFolders && pluginHost.synthFolders.length > 0 ? (
            <div className="mb-1.5 truncate font-mono-tech text-[9px] text-[var(--t-low)]" title={pluginHost.synthFolders.join('\n')}>{pluginHost.synthFolders.length} folders</div>
          ) : null}
          {pluginHost.scanned ? (
            <>
              <div className="mb-1.5 flex items-center gap-1 rounded border border-[var(--line-soft)] bg-[var(--s-inset)] px-2 py-1">
                <Search size={11} className="text-[var(--t-low)]" />
                <input
                  aria-label="Filter VST3 instruments"
                  placeholder="filter instruments"
                  value={query}
                  onChange={(event) => setQuery(event.target.value)}
                  className="min-w-0 flex-1 bg-transparent font-mono-tech text-[10px] text-[var(--t-hi)] outline-none placeholder:text-[var(--t-dim)]"
                />
              </div>
              <div className="max-h-56 space-y-1 overflow-y-auto pr-0.5">
                {available.length === 0 && (
                  <div className="px-1 py-2 font-mono-tech text-[10px] text-[var(--t-low)]">
                    {query ? 'no matching instruments' : 'no instrument VST3s in the scanned list'}
                  </div>
                )}
                {available.map((plugin) => {
                  const loaded = loadedPluginIds.has(plugin.id);
                  return (
                    <button
                      key={plugin.id}
                      type="button"
                      disabled={loaded}
                      onClick={() => loadInstrument(plugin)}
                      className="rack-bay flex w-full items-center gap-2 rounded px-1.5 py-1 text-left transition-colors hover:border-[var(--a-line)] hover:bg-[var(--a-dim)] disabled:cursor-default disabled:opacity-45"
                      title={`${plugin.vendor} · ${plugin.category}${plugin.source ? ` · ${plugin.source}` : ''}${loaded ? ' · already loaded' : ' · load'}`}
                    >
                      <span className="min-w-0 flex-1">
                        <span className="block truncate text-[10px] font-medium text-[var(--t-hi)]">{plugin.name}</span>
                        <span className="block truncate font-mono-tech text-[9px] uppercase tracking-wider text-[var(--t-low)]">
                          {plugin.vendor} · {plugin.category}
                        </span>
                      </span>
                      {loaded ? (
                        <span className="shrink-0 font-mono-tech text-[9px] text-[var(--ok)]">loaded</span>
                      ) : (
                        <Plus size={12} className="shrink-0 text-[var(--a)]" />
                      )}
                    </button>
                  );
                })}
              </div>
              {hostedIssues.length > 0 && (
                <div className="mt-2 border-t border-[var(--line-soft)] pt-2">
                  <button type="button" onClick={() => setShowHostedIssues((v) => !v)} className="font-mono-tech text-[9px] uppercase text-[rgb(255,140,140)]">{hostedIssues.length} hosted issue{hostedIssues.length > 1 ? 's' : ''}</button>
                  {showHostedIssues && (
                    <div className="mt-1 space-y-1">
                      {hostedIssues.map((h) => (
                        <div key={h.instanceId} className="rounded border border-[rgba(255,90,90,0.25)] bg-[rgba(255,60,60,0.06)] px-2 py-1" title={h.error || h.status}>
                          <div className="flex items-center justify-between gap-2">
                            <span className="truncate text-[10px] text-[var(--t-hi)]">{h.name || h.instanceId}</span>
                            <span className="shrink-0 font-mono-tech text-[9px] uppercase text-[rgb(255,140,140)]">{h.status}</span>
                          </div>
                          {h.error && <div className="truncate font-mono-tech text-[9px] text-[var(--t-low)]">{h.error}</div>}
                        </div>
                      ))}
                    </div>
                  )}
                </div>
              )}
            </>
          ) : (
            <button
              type="button"
              onClick={() => (pluginHost.scanning ? engineActions.cancelVst3Scan() : engineActions.scanVst3())}
              className="hardware-btn w-full rounded px-2 py-1.5 font-mono-tech text-[10px] uppercase tracking-wider text-[var(--a-hot)]"
            >
              {pluginHost.scanning ? `cancel scan ${Math.round(pluginHost.scanProgress * 100)}%` : 'scan vst3 folders'}
            </button>
          )}
        </div>
        </Show>

       
      </aside>

      <section className="instrument-panel flex min-h-0 min-w-0 flex-1 flex-col overflow-hidden rounded-lg">
        <header className="flex items-center justify-between gap-3 border-b border-[rgba(0,0,0,0.45)] px-4 py-3 shadow-[0_1px_0_rgba(255,255,255,0.045)]">
          <div className="min-w-0">
            <div className="flex items-center gap-2">
              <Sliders size={14} className="text-[var(--mpc-accent)]" />
              <h2 className="panel-heading !text-[13px]">{synth?.name ?? 'No Synth'}</h2>
              <span className="font-mono-tech text-[10px] uppercase tracking-[0.1em] text-[var(--mpc-faint)]">{synth?.type}</span>
            </div>
            <div className="mt-0.5 font-mono-tech text-[10px] text-[var(--mpc-faint)]">
              {synth?.vendor ?? '—'} · Patch: {synth?.patchName ?? '—'} · {synth?.active ? 'Active' : 'Inactive'}
            </div>
          </div>
          <div className="flex flex-wrap items-center justify-end gap-2">
            {isChip && (
              <button
                type="button"
                onClick={() => setShowChip(true)}
                className="hardware-btn rounded-md border-[rgba(229,166,63,0.4)] px-2 py-1 font-mono-tech text-[11px] text-[var(--mpc-accent)]"
              >
                <Sliders size={12} className="mr-1 inline" />Open ChipString UI
              </button>
            )}
            {synth?.presets && synth.presets.length > 0 && (
              <select
                className="hardware-btn rounded-md bg-transparent px-2 py-1 font-mono-tech text-[11px] text-[var(--mpc-text)]"
                value={selectedPresetId}
                onChange={(e) => {
                  const v = e.target.value;
                  setSelectedPresetId(v);
                  if (synth && v) engineActions.synthPresetAction(synth.id, 'load', v);
                }}
                title="Load preset"
              >
                <option value="" style={{ color: '#111' }}>Presets…</option>
                {synth.presets.map((p) => <option key={p.id} value={p.id} style={{ color: '#111' }}>{p.category ? `${p.category}: ${p.name}` : p.name}</option>)}
              </select>
            )}
            {synth && synth.type === 'builtin' && (
              <>
                <button type="button" onClick={() => {
                  const name = window.prompt('Save user preset as:', synth.patchName || 'My Preset');
                  if (name && name.trim()) engineActions.synthPresetAction(synth.id, 'save', selectedPresetId.startsWith('u:') ? selectedPresetId : undefined, name.trim());
                }} className="hardware-btn rounded-md px-2 py-1 text-[11px] font-mono-tech text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]"><Save size={12} className="mr-1 inline" />Save</button>
                <button type="button" disabled={!selectedPresetId.startsWith('u:')} onClick={() => {
                  if (synth && selectedPresetId.startsWith('u:')) { engineActions.synthPresetAction(synth.id, 'delete', selectedPresetId); setSelectedPresetId(''); }
                }} className="hardware-btn rounded-md px-2 py-1 text-[11px] font-mono-tech text-[var(--mpc-faint)] hover:text-[var(--mpc-text)] disabled:opacity-40"><Trash2 size={12} className="mr-1 inline" />Del</button>
              </>
            )}
            {synth?.type === 'vst3' && (
              <button type="button" onClick={() => synth && engineActions.setVst3Editor(synth.id, true)} className="hardware-btn rounded-md px-2 py-1 text-[11px] font-mono-tech text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]"><ExternalLink size={12} className="mr-1 inline" />Open Editor</button>
            )}
           
            {synth?.type === 'builtin' && (
              <>
                <button type="button" onClick={() => synth && engineActions.synthPresetAction(synth.id, 'reset')} className="hardware-btn rounded-md px-2 py-1 text-[11px] font-mono-tech text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]"><RefreshCcw size={12} className="mr-1 inline" />Reset</button>
                <button type="button" onClick={() => synth && engineActions.synthPresetAction(synth.id, 'randomize')} className="hardware-btn rounded-md px-2 py-1 text-[11px] font-mono-tech text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]"><Shuffle size={12} className="mr-1 inline" />Randomize</button>
              </>
            )}
            <button type="button" onClick={() => engineActions.synthPanic()} className="hardware-btn rounded-md px-2 py-1 text-[11px] font-mono-tech text-[var(--mpc-faint)] hover:text-[var(--mpc-text)]" title="All notes off (panic)"><Ban size={12} className="mr-1 inline" />Panic</button>
          </div>
        </header>

        <div className="min-h-0 flex-1 overflow-auto p-4">
          {!synth ? (
            <div className="grid h-full place-items-center text-[12px] text-[var(--mpc-faint)]">No synth available.</div>
          ) : isChip ? (
            <div className="mx-auto max-w-2xl">
              <div className="instrument-panel rounded-xl p-4">
                <div className="flex items-center justify-between gap-3">
                  <div className="flex items-center gap-2">
                    <Cpu size={16} className="text-[var(--mpc-accent)]" />
                    <div className="panel-heading !text-[12px]">ChipString</div>
                    <span className="font-mono-tech text-[10px] text-[var(--mpc-faint)]">Built-in synth</span>
                  </div>
                  <button
                    type="button"
                    onClick={() => setShowChip(true)}
                    className="hardware-btn rounded-md px-3 py-1.5 text-[11px] font-medium text-[var(--mpc-accent)]"
                  >
                    Open UI
                  </button>
                </div>
              </div>
            </div>
          ) : synth.params && synth.params.length > 0 ? (
            <div className="grid grid-cols-1 gap-4 xl:grid-cols-2">
              {groups.map(([group, params]) => (
                <div key={group} className="instrument-panel-inset rounded-lg p-3">
                  <div className="mb-2 font-mono-tech text-[10px] uppercase tracking-[0.14em] text-[var(--mpc-accent)]">{group}</div>
                  <div className="space-y-1.5">
                    {params.map((p) => <ParamRow key={p.id} synthId={synth.id} p={p} />)}
                  </div>
                </div>
              ))}
            </div>
          ) : synth.type === 'vst3' ? (
            <div className="mx-auto max-w-3xl">
              <div className="mb-2 flex items-center justify-between gap-2">
                <span className="panel-heading !text-[11px]">VST3 Instrument</span>
                <span className="font-mono-tech text-[10px] text-[var(--t-low)]">{synth.vendor || 'Hosted'}</span>
              </div>
              {showHostedControls && (
                <SampleFxControls instanceId={synth.id} onClose={() => setShowHostedControls(false)} />
              )}
              {!showHostedControls && (
                <button
                  type="button"
                  onClick={() => setShowHostedControls(true)}
                  className="hardware-btn rounded-md px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-muted)]"
                >
                  Show controls
                </button>
              )}
            </div>
          ) : (
            <div className="grid h-full place-items-center text-[12px] text-[var(--mpc-faint)]">No controls exposed for this synth.</div>
          )}
        </div>
      </section>
      {showChip && isChip && <ChipStringOverlay onClose={() => setShowChip(false)} />}
    </div>
  );
}