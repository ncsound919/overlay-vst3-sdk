import { useEffect, useMemo, useRef, useState } from 'react';
import { Check, Plus, RefreshCw, X } from 'lucide-react';
import { FxRackUnit } from '../components/fx/FxRackUnit';
import { MiniModMatrix } from '../components/fx/MiniModMatrix';
import { Show, ShowAny, useAnyVisible } from '../components/layout/Visibility';
import { Vst3EditorWindow } from '../components/fx/Vst3EditorWindow';
import { Vst3RackUnit } from '../components/fx/Vst3RackUnit';
import { FX_MODULES, FX_MODULE_BY_TYPE, type FxKind } from '../components/fx/rackModules';
import { engineActions } from '../hooks/useEngine';
import { useEngineState } from '../state/store';
import type { Vst3PluginInfo } from '../types/protocol';

type LibraryFilter = 'all' | FxKind;
type LibraryTab = 'modules' | 'vst3';
type BusId = 'master' | 'auxA' | 'auxB';

const BUSES: BusId[] = ['master', 'auxA', 'auxB'];

type RackEntry =
  | { kind: 'builtin'; id: string; type: string }
  | { kind: 'vst3'; id: string; instanceId: string };

const INITIAL_RACK: RackEntry[] = []; // start clean; user opts in (was previously shown-but-not-sent)

export function FxWorkspace() {
  const pads = useEngineState((s) => s.pads);
  const pluginHost = useEngineState((s) => s.pluginHost);
  const bridgeMode = useEngineState((s) => s.bridgeMode);
  // The engine owns every chain. Selecting a bus only picks which rack is being
  // edited and sent; each bus keeps its own local rack + bypass map.
  const [bus, setBus] = useState<BusId>('master');
  const [racks, setRacks] = useState<Record<BusId, RackEntry[]>>({ master: INITIAL_RACK, auxA: [], auxB: [] });
  const [bypassByBus, setBypassByBus] = useState<Record<BusId, Record<string, boolean>>>({ master: {}, auxA: {}, auxB: {} });
  const rack = racks[bus];
  const bypassed = bypassByBus[bus];
  const setRack = (update: (current: RackEntry[]) => RackEntry[]) =>
    setRacks((all) => ({ ...all, [bus]: update(all[bus]) }));
  const setBypassed = (update: (current: Record<string, boolean>) => Record<string, boolean>) =>
    setBypassByBus((all) => ({ ...all, [bus]: update(all[bus]) }));
  const builtinSlots = (entries: RackEntry[], bypassMap: Record<string, boolean>) =>
    entries
      .filter((entry): entry is Extract<RackEntry, { kind: 'builtin' }> => entry.kind === 'builtin')
      .map((entry) => ({ type: entry.type, bypass: bypassMap[entry.type] ?? false }));
  // Only an explicit user edit pushes a chain. Mounting the workspace must never
  // send: the first local rack is empty, and sending it would clear the chain the
  // engine restored from the project before hydration could adopt it.
  const pushChain = (entries: RackEntry[], bypassMap: Record<string, boolean>) => {
    engineActions.fxChainSet(builtinSlots(entries, bypassMap), bus);
  };
  // Compared as a string so an unchanged snapshot does not re-trigger hydration.
  const fxSignature = useEngineState((s) => JSON.stringify(s.fx ?? { master: [], auxA: [], auxB: [] }));
  const [filter, setFilter] = useState<LibraryFilter>('all');
  const [libraryTab, setLibraryTab] = useState<LibraryTab>('modules');
  const [showScanDetails, setShowScanDetails] = useState(false);
  const [folderInput, setFolderInput] = useState('');
  const instanceCounter = useRef(1);

  const voices = pads.reduce((sum, pad) => sum + pad.voices, 0);
  const level = Math.min(1, voices / 6);
  const openEditor = pluginHost.hosted.find((entry) => entry.editorOpen);
  const openEditorCount = pluginHost.hosted.filter((entry) => entry.editorOpen).length;
  const instruments = pluginHost.hosted.filter((entry) => entry.role === 'instrument');
  const activeInstrument = instruments.find((entry) => entry.active === true) ?? instruments[0];
  const instrumentChannel = activeInstrument
    ? (activeInstrument.midiChannel ?? 0) > 0
      ? `ch ${activeInstrument.midiChannel}`
      : 'omni'
    : '—';

  const hostedFor = (entry: RackEntry) =>
    entry.kind === 'vst3'
      ? pluginHost.hosted.find((hosted) => hosted.instanceId === entry.instanceId)
      : undefined;

  const entryBypassed = (entry: RackEntry) =>
    entry.kind === 'builtin'
      ? (bypassed[entry.type] ?? false)
      : (hostedFor(entry)?.bypassed ?? false);

  const bypassedCount = rack.filter(entryBypassed).length;
  const activeInserts = rack.length - bypassedCount;
  const builtins = rack.filter((entry): entry is Extract<RackEntry, { kind: 'builtin' }> => entry.kind === 'builtin');
  const vst3Effects = rack.filter((entry): entry is Extract<RackEntry, { kind: 'vst3' }> => entry.kind === 'vst3');

  const library = useMemo(
    () => FX_MODULES.filter((module) => filter === 'all' || module.kind === filter),
    [filter],
  );

  const addModule = (type: string) => {
    if (rack.some((entry) => entry.kind === 'builtin' && entry.type === type)) return;
    // Built-ins stay ahead of hosted effects so the list matches processing order.
    const at = rack.findIndex((entry) => entry.kind === 'vst3');
    const entry: RackEntry = { kind: 'builtin', id: type, type };
    const nextRack = at < 0 ? [...rack, entry] : [...rack.slice(0, at), entry, ...rack.slice(at)];
    const nextBypass = { ...bypassed, [type]: false };
    setRack(() => nextRack);
    setBypassed(() => nextBypass);
    pushChain(nextRack, nextBypass);
  };

  const addVst3 = (plugin: Vst3PluginInfo) => {
    const instanceId = `vst3-${instanceCounter.current++}`;
    setRack((current) => [...current, { kind: 'vst3', id: instanceId, instanceId }]);
    engineActions.loadVst3(instanceId, plugin.id, 'effect');
  };

  const addInstrument = (plugin: Vst3PluginInfo) => {
    if (pluginHost.hosted.some((hosted) => hosted.role === 'instrument' && hosted.pluginId === plugin.id)) return;
    const instanceId = `vst3-inst-${instanceCounter.current++}`;
    engineActions.loadVst3(instanceId, plugin.id, 'instrument');
  };

  const removeEntry = (entry: RackEntry) => {
    const nextRack = rack.filter((candidate) => candidate.id !== entry.id);
    setRack(() => nextRack);
    if (entry.kind === 'vst3') engineActions.unloadVst3(entry.instanceId);
    else pushChain(nextRack, bypassed);
  };

  // Reorders only within the built-in chain; hosted VST3 effects always process after it.
  const moveBuiltin = (index: number, direction: -1 | 1) => {
    const count = rack.filter((entry) => entry.kind === 'builtin').length;
    const target = index + direction;
    if (target < 0 || target >= count) return;
    const nextRack = [...rack];
    [nextRack[index], nextRack[target]] = [nextRack[target], nextRack[index]];
    setRack(() => nextRack);
    pushChain(nextRack, bypassed);
  };

  const toggleEntry = (entry: RackEntry) => {
    if (entry.kind === 'builtin') {
      const nextBypass = { ...bypassed, [entry.type]: !bypassed[entry.type] };
      setBypassed(() => nextBypass);
      pushChain(rack, nextBypass);
    } else {
      engineActions.setVst3Bypass(entry.instanceId, !(hostedFor(entry)?.bypassed ?? false));
    }
  };

  // Adopt the chains the engine reports. Without this, mounting the editor would
  // send its empty local rack and wipe a chain restored from the project.
  useEffect(() => {
    const chains = JSON.parse(fxSignature) as Record<BusId, { type: string; bypass: boolean }[]>;
    setRacks((all) => {
      let changed = false;
      const next = { ...all };
      BUSES.forEach((id) => {
        const incoming = chains[id] ?? [];
        const builtinsNow = next[id].filter((entry) => entry.kind === 'builtin');
        const same = builtinsNow.length === incoming.length
          && incoming.every((slot, i) => builtinsNow[i].type === slot.type);
        if (same) return;
        // Hosted effects live only in the UI, so keep them and replace built-ins.
        const hosted = next[id].filter((entry) => entry.kind === 'vst3');
        next[id] = [
          ...incoming.map((slot) => ({ kind: 'builtin' as const, id: slot.type, type: slot.type })),
          ...hosted,
        ];
        changed = true;
      });
      return changed ? next : all;
    });
    setBypassByBus((all) => {
      let changed = false;
      const next = { ...all };
      BUSES.forEach((id) => {
        const incoming: Record<string, boolean> = {};
        (chains[id] ?? []).forEach((slot) => { incoming[slot.type] = slot.bypass; });
        const current = next[id];
        const same = Object.keys(incoming).length === Object.keys(current).length
          && Object.keys(incoming).every((type) => current[type] === incoming[type]);
        if (same) return;
        next[id] = incoming;
        changed = true;
      });
      return changed ? next : all;
    });
  }, [fxSignature]);

  const scanProgress = Math.round(pluginHost.scanProgress * 100);
  const showFxSide = useAnyVisible(['fx.library', 'fx.modMatrix']);
  return (
    <div className="flex h-full min-h-0 flex-col gap-2.5">
      <div className="flex shrink-0 items-end justify-between gap-4">
        <div className="min-w-0">
          <div className="flex items-center gap-2">
            <h1 className="silkscreen text-[11px] text-[var(--mpc-faint)]">fx rack</h1>
          </div>
          <p className="mt-1 truncate text-[11px] text-[var(--mpc-faint)]">
            Built-ins first, hosted VST3 effects after.
          </p>
        </div>
        <div className="flex shrink-0 items-center gap-2">
          {openEditorCount > 0 && (
            <button
              type="button"
              onClick={() => {
                pluginHost.hosted
                  .filter((entry) => entry.editorOpen)
                  .forEach((entry) => engineActions.setVst3Editor(entry.instanceId, false));
              }}
              className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-warn)]"
              title="Close every floating plugin editor (recovers windows that opened off-screen)"
            >
              close editors ({openEditorCount})
            </button>
          )}
          <span className="flex items-center gap-1.5">
            <span
              aria-hidden
              className="h-1.5 w-1.5 rounded-full"
              style={{
                backgroundColor: bypassedCount === rack.length && rack.length > 0 ? 'var(--mpc-warn)' : 'var(--mpc-ok)',
                boxShadow:
                  bypassedCount === rack.length && rack.length > 0
                    ? '0 0 6px rgba(226,176,74,0.55)'
                    : '0 0 6px rgba(111,207,151,0.55)',
              }}
            />
            <span className="font-mono-tech text-[10px] text-[var(--mpc-faint)]">
              {rack.length === 0 ? 'empty' : bypassedCount > 0 ? `${bypassedCount} bypassed` : 'all active'}
            </span>
          </span>
          <span className="nameplate rounded px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-muted)] tnum">
            {String(rack.length).padStart(2, '0')} modules
          </span>
        </div>
      </div>

      <div className="instrument-panel flex shrink-0 items-center gap-2 rounded-lg px-3 py-1.5 font-mono-tech text-[10px] text-[var(--mpc-faint)]" title="Editing the selected bus chain: master post-mix, or the aux A/B returns">
        <div className="flex items-center gap-1">
          {BUSES.map((id) => (
            <button
              key={id}
              type="button"
              onClick={() => setBus(id)}
              aria-pressed={bus === id}
              className={[
                'hardware-btn rounded px-1.5 py-0.5 font-mono-tech text-[9px] uppercase tracking-wider',
                bus === id ? 'hardware-btn-active' : 'text-[var(--mpc-faint)]',
              ].join(' ')}
            >
              {id === 'master' ? 'master' : id === 'auxA' ? 'aux a' : 'aux b'}
            </button>
          ))}
        </div>
        <span className="h-3 w-px bg-[var(--mpc-border)]" />
        <span className="text-[var(--mpc-text)]">{bus === 'master' ? 'Master bus' : bus === 'auxA' ? 'Aux A return' : 'Aux B return'}</span>
        <span className="h-3 w-px bg-[var(--mpc-border)]" />
        <span className="truncate text-[var(--mpc-muted)]">{activeInstrument ? `${activeInstrument.name} · midi ${instrumentChannel}` : 'No instrument'}</span>
        <span className="ml-auto text-[var(--mpc-text)] tnum">{rack.length === 0 ? 'empty' : `${activeInserts}/${rack.length} active`}</span>
      </div>

      <div
        className="grid min-h-0 flex-1 gap-2.5"
        style={{ gridTemplateColumns: showFxSide ? 'minmax(0,1.1fr) minmax(0,0.9fr)' : 'minmax(0,1fr)' }}
      >
        <div className="min-h-0 min-w-0 overflow-y-auto pr-0.5">
          <Show section="fx.instrumentBay">
          <div className="mb-2">
            <div className="mb-1 flex items-center gap-2 px-0.5">
              <div className="silkscreen text-[11px] text-[var(--mpc-faint)]">program instrument</div>
              <div className="etched-line flex-1" />
              <span className="font-mono-tech text-[9px] uppercase tracking-wider text-[var(--t-mid)]">
                {activeInstrument ? `midi 36–99 · ${instrumentChannel}` : 'midi 36–99 · no instrument'}
              </span>
            </div>
            {instruments.length > 0 ? (
              <div className="flex flex-col gap-1">
                {instruments.map((instrument) => (
                  <Vst3RackUnit
                    key={instrument.instanceId}
                    hosted={instrument}
                    position={1}
                    total={1}
                    onToggle={() => engineActions.setVst3Bypass(instrument.instanceId, !instrument.bypassed)}
                    onOpenEditor={() => engineActions.setVst3Editor(instrument.instanceId, true)}
                    onRemove={() => engineActions.unloadVst3(instrument.instanceId)}
                    onRoutingChange={(midiChannel, receivesMidi) =>
                      engineActions.setVst3Routing(instrument.instanceId, midiChannel, receivesMidi)}
                  />
                ))}
              </div>
            ) : (
              <button
                type="button"
                onClick={() => setLibraryTab('vst3')}
                className="rack-bay flex h-16 w-full flex-col items-center justify-center gap-1 rounded-md px-2 font-mono-tech text-[9px] uppercase tracking-[0.1em] text-[var(--mpc-faint)] hover:border-[rgba(229,166,63,0.4)] hover:text-[var(--mpc-accent)]"
              >
                <span className="flex items-center gap-2"><Plus size={12} /> No instrument loaded</span>
                <span className="text-[8px] normal-case tracking-[0.04em] text-[var(--mpc-faint)]/80">Choose a hosted VST3 instrument from the library</span>
              </button>
            )}
          </div>
          </Show>

          <div className="rack-case p-1.5">
            <div className="flex items-center gap-2 px-1.5 pb-1 font-mono-tech text-[8px] uppercase tracking-[0.14em] text-[var(--mpc-faint)]">
              <div className="etched-line flex-1" />
              <span className="tnum">{String(builtins.length).padStart(2, '0')}</span>
            </div>

            <div className="flex flex-col gap-1">
              {builtins.map((entry, index) => {
                const spec = FX_MODULE_BY_TYPE[entry.type];
                if (!spec) return null;
                return (
                  <FxRackUnit
                    key={entry.id}
                    spec={spec}
                    position={index + 1}
                    total={builtins.length}
                    bypassed={bypassed[entry.type] ?? false}
                    level={level}
                    onToggle={() => toggleEntry(entry)}
                    onMoveUp={() => moveBuiltin(index, -1)}
                    onMoveDown={() => moveBuiltin(index, 1)}
                    onRemove={() => removeEntry(entry)}
                  />
                );
              })}

              {vst3Effects.length > 0 && <div className="etched-line mx-1 my-0.5" />}

              {vst3Effects.map((entry, index) => (
                <Vst3RackUnit
                  key={entry.id}
                  hosted={hostedFor(entry)}
                  position={index + 1}
                  total={vst3Effects.length}
                  onToggle={() => toggleEntry(entry)}
                  onOpenEditor={() => engineActions.setVst3Editor(entry.instanceId, true)}
                  onRemove={() => removeEntry(entry)}
                />
              ))}

              {rack.length === 0 && (
                <div className="rack-bay flex min-h-[120px] flex-col items-center justify-center gap-2 rounded-md px-4 text-center">
                  <span className="font-mono-tech text-[10px] uppercase tracking-[0.14em] text-[var(--mpc-muted)]">Empty chain</span>
                  <span className="font-mono-tech text-[9px] text-[var(--mpc-faint)]">Add module or VST3</span>
                </div>
              )}
            </div>
          </div>
        </div>

        <ShowAny sections={['fx.modMatrix', 'fx.library']}>
        <div className="flex min-h-0 min-w-0 flex-col gap-2.5">
          <Show section="fx.modMatrix">
          <MiniModMatrix />
          </Show>

          <Show section="fx.library">
          <aside className="instrument-panel flex min-h-0 flex-1 flex-col rounded-lg p-2.5">
            <div className="mb-2 flex items-center gap-2">
              <div className="silkscreen text-[11px] text-[var(--mpc-faint)]">module library</div>
              <div className="etched-line flex-1" />
              <span className="font-mono-tech text-[10px] text-[var(--mpc-faint)] tnum">
                {FX_MODULES.length + pluginHost.plugins.length}
              </span>
            </div>

            <div className="mb-2 grid shrink-0 grid-cols-2 gap-1">
              {(['modules', 'vst3'] as const).map((tab) => (
                <button
                  key={tab}
                  type="button"
                  onClick={() => setLibraryTab(tab)}
                  aria-pressed={libraryTab === tab}
                  className={[
                    'hardware-btn rounded px-1 py-1 font-mono-tech text-[9px] uppercase tracking-wider',
                    libraryTab === tab ? 'hardware-btn-active' : 'text-[var(--mpc-faint)]',
                  ].join(' ')}
                >
                  {tab === 'vst3' ? 'vst3 host' : 'modules'}
                </button>
              ))}
            </div>

            {libraryTab === 'modules' ? (
              <>
                <div className="mb-2 grid shrink-0 grid-cols-3 gap-1">
                  {(['all', 'mpc', 'insert'] as const).map((value) => (
                    <button
                      key={value}
                      type="button"
                      onClick={() => setFilter(value)}
                      aria-pressed={filter === value}
                      className={[
                        'hardware-btn rounded px-1 py-1 font-mono-tech text-[9px] uppercase tracking-wider',
                        filter === value ? 'hardware-btn-active' : 'text-[var(--mpc-faint)]',
                      ].join(' ')}
                    >
                      {value}
                    </button>
                  ))}
                </div>

                <div className="min-h-0 flex-1 space-y-1 overflow-y-auto pr-0.5">
                  {library.map((spec) => {
                    const inRack = rack.some((entry) => entry.kind === 'builtin' && entry.type === spec.type);
                    return (
                      <button
                        key={spec.type}
                        type="button"
                        onClick={() => addModule(spec.type)}
                        disabled={inRack}
                        className={[
                          'rack-bay flex w-full items-center gap-2 rounded px-1.5 py-1 text-left transition-colors',
                          inRack ? 'cursor-default opacity-45' : 'hover:border-[rgba(232,163,61,0.35)] hover:bg-white/[0.03]',
                        ].join(' ')}
                        title={`${spec.model} · ${spec.params.length} controls · ${spec.note}`}
                      >
                        <span className="min-w-0 flex-1 truncate text-[10px] font-medium text-[var(--mpc-text)]">{spec.name}</span>
                        <span className="shrink-0 font-mono-tech text-[8px] uppercase tracking-wider text-[var(--mpc-faint)]">{spec.kind}</span>
                        {inRack ? <Check size={11} className="shrink-0 text-[var(--mpc-ok)]" /> : <Plus size={12} className="shrink-0 text-[var(--mpc-accent)]" />}
                      </button>
                    );
                  })}
                </div>

              </>
            ) : (
              <>
                <div className="mb-2 flex shrink-0 items-center gap-2">
                  <span className="font-mono-tech text-[9px] uppercase tracking-[0.1em] text-[var(--mpc-console-blue-hi)]">
                    {pluginHost.scanned ? `${pluginHost.plugins.length} scanned` : 'not scanned'}
                  </span>
                  <button
                    type="button"
                    onClick={() => (pluginHost.scanning ? engineActions.cancelVst3Scan() : engineActions.scanVst3())}
                    className="hardware-btn ml-auto flex items-center gap-1 rounded px-1.5 py-1 font-mono-tech text-[9px] uppercase tracking-wider text-[var(--mpc-console-blue-hi)]"
                  >
                    {pluginHost.scanning ? <X size={10} /> : <RefreshCw size={10} className={pluginHost.scanning ? 'motion-safe:animate-spin' : undefined} />}
                    {pluginHost.scanning ? 'cancel' : pluginHost.scanned ? 'rescan' : 'scan'}
                  </button>
                </div>

                {pluginHost.scanning && (
                  <div className="mb-2 shrink-0">
                    <div className="mb-1 flex justify-between font-mono-tech text-[9px] text-[var(--mpc-faint)]">
                      <span>scanning vst3 folders</span>
                      <span className="tnum">{scanProgress}%</span>
                    </div>
                    <div className="h-1.5 overflow-hidden rounded-full border border-black/40 bg-[var(--mpc-bg)]">
                      <div
                        className="h-full rounded-full bg-[var(--mpc-console-blue-hi)] transition-[width] duration-200"
                        style={{ width: `${scanProgress}%` }}
                      />
                    </div>
                  </div>
                )}
                {pluginHost.scanError && (
                  <div className="mb-2 shrink-0 rounded border border-[rgba(255,90,90,0.25)] bg-[rgba(255,60,60,0.06)] px-2 py-1 font-mono-tech text-[9px] text-[rgb(255,140,140)]" title={pluginHost.scanError}>
                    {pluginHost.scanError}
                  </div>
                )}
                {(pluginHost.lastScanAt || (pluginHost.folderStats && pluginHost.folderStats.length > 0)) && (
                  <button type="button" onClick={() => setShowScanDetails((v) => !v)} className="mb-1 shrink-0 font-mono-tech text-[9px] text-[var(--mpc-faint)] hover:text-[var(--mpc-muted)]">
                    {showScanDetails ? 'Hide scan details' : 'Scan details'}
                  </button>
                )}
                {showScanDetails && pluginHost.lastScanAt ? (
                  <div className="mb-1 shrink-0 font-mono-tech text-[9px] text-[var(--mpc-faint)]">{new Date(pluginHost.lastScanAt).toLocaleString()}</div>
                ) : null}
                {showScanDetails && pluginHost.folderStats && pluginHost.folderStats.length > 0 && (
                  <div className="mb-2 shrink-0 space-y-0.5">
                    {pluginHost.folderStats.map((s) => (
                      <div key={s.path} className="flex items-center justify-between gap-2 font-mono-tech text-[9px] text-[var(--mpc-faint)]" title={s.path}>
                        <span className="truncate">{s.label}</span>
                        <span className="flex items-center gap-1 shrink-0">
                          <span className="tnum">{s.pluginCount}</span>
                          {s.label === 'User-added' && (
                            <button type="button" className="text-[var(--mpc-faint)] hover:text-[var(--mpc-warn)]" title="Remove folder"
                              onClick={() => engineActions.removeVst3Folder(s.path)}>×</button>
                          )}
                        </span>
                      </div>
                    ))}
                  </div>
                )}

                <div className="mb-2 flex shrink-0 items-center gap-1">
                  <input
                    value={folderInput}
                    onChange={(e) => setFolderInput(e.target.value)}
                    placeholder="Add VST3 folder path"
                    className="min-w-0 flex-1 rounded border border-[var(--mpc-border)] bg-[var(--mpc-bg)] px-1.5 py-1 font-mono-tech text-[9px] text-[var(--mpc-text)] focus-ring"
                  />
                  <button
                    type="button"
                    className="hardware-btn rounded px-1.5 py-1 font-mono-tech text-[9px] uppercase tracking-wider text-[var(--mpc-console-blue-hi)]"
                    onClick={() => { const p = folderInput.trim(); if (p) { engineActions.addVst3Folder(p); setFolderInput(''); } }}
                  >Add</button>
                </div>

                {!pluginHost.scanned && !pluginHost.scanning ? (
                  <div className="flex min-h-0 flex-1 flex-col items-center justify-center gap-2 text-center">
                    <span className="font-mono-tech text-[11px] text-[var(--mpc-faint)]">no plugins scanned</span>
                    <button
                      type="button"
                      onClick={() => engineActions.scanVst3()}
                      className="hardware-btn rounded px-3 py-1.5 font-mono-tech text-[10px] uppercase tracking-wider text-[var(--mpc-console-blue-hi)]"
                    >
                      scan vst3 folders
                    </button>
                  </div>
                ) : (
                  <div className="min-h-0 flex-1 space-y-1 overflow-y-auto pr-0.5">
                    {pluginHost.plugins.map((plugin) => {
                      const instances = pluginHost.hosted.filter((hosted) => hosted.pluginId === plugin.id).length;
                      const isInstrument = plugin.isInstrument;
                      const loadedInstrument =
                        isInstrument && pluginHost.hosted.some((hosted) => hosted.role === 'instrument' && hosted.pluginId === plugin.id);
                      return (
                        <button
                          key={plugin.id}
                          type="button"
                          onClick={() => (isInstrument ? addInstrument(plugin) : addVst3(plugin))}
                          className="rack-bay flex w-full items-center gap-2 rounded px-1.5 py-1 text-left transition-colors hover:border-[rgba(141,183,242,0.4)] hover:bg-[var(--mpc-console-blue-hi)]/[0.04]"
                          title={`${plugin.vendor} · ${plugin.category}${plugin.source ? ` · ${plugin.source}` : ''} · ${plugin.path}`}
                        >
                          <span className="min-w-0 flex-1">
                            <span className="block truncate text-[10px] font-medium text-[var(--mpc-text)]">{plugin.name}</span>
                            <span className="block truncate font-mono-tech text-[8px] uppercase tracking-wider text-[var(--mpc-faint)]">{plugin.vendor}</span>
                          </span>
                          {loadedInstrument ? <Check size={11} className="shrink-0 text-[var(--mpc-ok)]" /> : instances > 0 ? <span className="shrink-0 font-mono-tech text-[8px] text-[var(--mpc-faint)] tnum">×{instances}</span> : null}
                          <Plus size={12} className="shrink-0 text-[var(--mpc-console-blue-hi)]" />
                        </button>
                      );
                    })}
                  </div>
                )}

              </>
            )}
          </aside>
          </Show>
        </div>
        </ShowAny>
      </div>

      {openEditor && bridgeMode === 'mock' && (
        <Vst3EditorWindow
          hosted={openEditor}
          onClose={() => engineActions.setVst3Editor(openEditor.instanceId, false)}
        />
      )}
    </div>
  );
}
