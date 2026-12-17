import { useEffect, useMemo, useRef, useState } from 'react';
import { ChevronRight, Copy, Download, FolderOpen, GripVertical, Layers, Play, Plus, RefreshCw, Save, Search, Send, Square, Trash2, Upload } from 'lucide-react';
import { Show, useAnyVisible } from '../components/layout/Visibility';
import { engineActions } from '../hooks/useEngine';
import { getWorkflowPrefs } from '../lib/workflowPrefs';
import { useEngineState } from '../state/store';
import { peekPendingBrowserQuery, savePadSound, takePendingBrowserQuery } from '../lib/padSoundMemory';
import { BANKS, padLabel } from '../lib/pads';

type Compartment = {
  id: string; kind: string; group: string; name: string; count: number;
  slots?: Record<string, number>; source?: string; quick?: boolean;
};
type Manifest = {
  summary?: { compartments?: number; drums?: number; rompler?: number; irs?: number; kits?: number; bankRoot?: string };
  compartments?: Compartment[];
};
type KitItem = { n: string; p: string; s?: string; k?: string; sr?: number; ch?: number; bits?: number; d?: number; note?: number };
type CompartmentDoc = { id: string; kind: string; group: string; name: string; count: number; slots?: Record<string, number>; items: KitItem[] };

type KitSlot = { id: string; label: string; layers: KitLayer[] };
type KitLayer = { name: string; path: string; gain: number; pan: number; tune: number; mute: boolean; solo: boolean };

/** A folder in the tree: a server compartment, or a directory in a local folder. */
type FolderNode = {
  id: string;
  name: string;
  count: number;
  compId?: string;
  localPath?: string;
  children: FolderNode[];
};
type LocalFile = { name: string; path: string; size: number; file?: File; url?: string };
type LocalNode = { name: string; path: string; dirs: LocalNode[]; files: LocalFile[] };

const DEFAULT_MANIFEST = 'C:/Users/Asus/Downloads/SuperSynth/build/personal-kit/Index/manifest.json';
// The personal-kit server sends no CORS headers, so the dev server proxies it at /kit.
const DEFAULT_KIT_BASE = import.meta.env.DEV ? '/kit' : 'http://127.0.0.1:8765';
const SLOT_LABELS = ['Kick','Snare','Clap/Rim','Hat C','Hat O','Tom/808','Perc','FX','Bass','Pad','Lead','Keys','Vox','Fill','Rise','Tex'];
const KIND_LABEL: Record<string, string> = { drums: 'drums', rompler: 'instruments', irs: 'ir / reverb', songs: 'songs' };

function uid() { return Math.random().toString(36).slice(2, 10); }
function copyText(text: string) {
  if (navigator.clipboard?.writeText) return navigator.clipboard.writeText(text).catch(() => {});
  const ta = document.createElement('textarea'); ta.value = text; document.body.appendChild(ta); ta.select(); document.execCommand('copy'); document.body.removeChild(ta);
  return Promise.resolve();
}
function downloadJson(name: string, obj: unknown) {
  const blob = new Blob([JSON.stringify(obj, null, 2)], { type: 'application/json' });
  const a = document.createElement('a'); a.href = URL.createObjectURL(blob); a.download = name; a.click(); URL.revokeObjectURL(a.href);
}
function sampleUrl(base: string, comp: Compartment, item: KitItem) {
  const enc = item.p.split('/').map(encodeURIComponent).join('/');
  if (comp.kind === 'drums' && item.p.startsWith('_MPC-Default/')) return `${base}/samples/quick/${enc.split('/').slice(1).join('/')}`;
  if (comp.kind === 'songs') return `${base}/samples/${comp.group === 'Music' ? 'music' : 'songbank'}/${enc}`;
  const root = comp.kind === 'drums' ? 'drums' : comp.kind === 'rompler' ? 'Rompler' : 'IRs';
  return `${base}/samples/${root}/${enc}`;
}
function absPath(summaryRoot: string | undefined, comp: Compartment, item: KitItem) {
  const root = (summaryRoot || 'E:/Soundbanks').replace(/\//g, '\\');
  if (comp.kind === 'drums' && item.p.startsWith('_MPC-Default/')) return `${(comp.source || '').replace(/\//g, '\\')}\\${item.p.split('/').pop()}`;
  if (comp.kind === 'songs') {
    const base = comp.group === 'Music' ? 'C:\\Users\\Asus\\Music' : 'E:\\music';
    return `${base}\\${item.p.split('/').join('\\')}`;
  }
  const sub = comp.kind === 'drums' ? 'drums' : comp.kind === 'rompler' ? 'Rompler' : 'IRs';
  return `${root}\\${sub}\\${item.p.split('/').join('\\')}`;
}
function fmtDur(d?: number) { if (!d || d <= 0) return ''; const s = Math.round(d * 10) / 10; return s < 10 ? `${s.toFixed(1)}s` : `${Math.round(s)}s`; }
function fmtSize(bytes: number) {
  if (bytes >= 1024 * 1024) return `${(bytes / (1024 * 1024)).toFixed(1)} MB`;
  if (bytes >= 1024) return `${Math.round(bytes / 1024)} KB`;
  return `${bytes} B`;
}
/** `s` is the slot/voice (kick, snare, hat_closed); `k` is the file format. */
function slotOf(item: KitItem): string {
  const s = item.s?.trim();
  if (s) return s.replace(/_/g, ' ');
  const k = item.k?.trim();
  if (k) return k.replace(/_/g, ' ');
  const dir = item.p.includes('/') ? item.p.split('/')[0] : '';
  return dir || 'samples';
}
function pathsFromDrop(dt: DataTransfer): string[] {
  const multi = dt.getData('application/x-mpc-sample-paths');
  if (multi) {
    try {
      const parsed = JSON.parse(multi);
      if (Array.isArray(parsed)) {
        const paths = parsed.filter((p): p is string => typeof p === 'string' && p.length > 0);
        if (paths.length > 0) return paths;
      }
    } catch { /* fall through to the single-path payloads */ }
  }
  const single = dt.getData('application/x-mpc-sample-path') || dt.getData('text/plain');
  return single ? [single] : [];
}
function layersFromPaths(paths: string[]): KitLayer[] {
  return paths.map((p) => ({ name: (p.split(/[\\/]/).pop() || p).replace(/\.[^.]+$/, ''), path: p, gain: 0, pan: 0, tune: 0, mute: false, solo: false }));
}

function makeEmptyKit(name = 'New 16-Pad Kit'): { name: string; slots: KitSlot[] } {
  return { name, slots: Array.from({ length: 16 }, (_, i) => ({ id: uid(), label: SLOT_LABELS[i] || `Pad ${i + 1}`, layers: [] })) };
}

function sortNode(node: LocalNode): LocalNode {
  return {
    ...node,
    dirs: node.dirs.map(sortNode).sort((a, b) => a.name.localeCompare(b.name, undefined, { numeric: true })),
    files: [...node.files].sort((a, b) => a.name.localeCompare(b.name, undefined, { numeric: true })),
  };
}

function localTreeNode(node: LocalNode, prefix: string): FolderNode {
  const children = node.dirs.map((d) => localTreeNode(d, prefix));
  return {
    id: `${prefix}/${node.path}`,
    name: node.name,
    count: node.files.length + children.reduce((n, c) => n + c.count, 0),
    localPath: node.path,
    children,
  };
}

function findLocal(root: LocalNode, path: string): LocalNode | null {
  if (root.path === path) return root;
  for (const d of root.dirs) { const hit = findLocal(d, path); if (hit) return hit; }
  return null;
}

async function readDirEntries(reader: FileSystemDirectoryReader): Promise<FileSystemEntry[]> {
  const all: FileSystemEntry[] = [];
  // readEntries returns at most ~100 per call, so keep reading until it is empty.
  for (;;) {
    const batch = await new Promise<FileSystemEntry[]>((resolve, reject) => reader.readEntries(resolve, reject));
    if (batch.length === 0) return all;
    all.push(...batch);
  }
}

async function entryToNode(entry: FileSystemEntry, depth = 0): Promise<LocalNode> {
  if (entry.isFile) {
    const file = await new Promise<File>((resolve, reject) => (entry as FileSystemFileEntry).file(resolve, reject));
    return { name: entry.name, path: entry.fullPath, dirs: [], files: [{ name: entry.name, path: entry.fullPath, size: file.size, file }] };
  }
  const dir: LocalNode = { name: entry.name, path: entry.fullPath, dirs: [], files: [] };
  if (depth > 6) return dir;
  const entries = await readDirEntries((entry as FileSystemDirectoryEntry).createReader());
  for (const child of entries) {
    const node = await entryToNode(child, depth + 1);
    if (child.isDirectory) dir.dirs.push(node);
    else dir.files.push(...node.files);
  }
  return dir;
}

export function fileListToNode(list: FileList, fallbackName: string): LocalNode {
  const root: LocalNode = { name: fallbackName, path: fallbackName, dirs: [], files: [] };
  for (const file of Array.from(list)) {
    const rel = (file as File & { webkitRelativePath?: string }).webkitRelativePath || file.name;
    const parts = rel.split('/');
    if (parts.length > 1) root.name = parts[0];
    let node = root;
    for (let i = 1; i < parts.length - 1; i += 1) {
      let next = node.dirs.find((d) => d.name === parts[i]);
      if (!next) {
        next = { name: parts[i], path: parts.slice(0, i + 1).join('/'), dirs: [], files: [] };
        node.dirs.push(next);
      }
      node = next;
    }
    node.files.push({ name: parts[parts.length - 1], path: rel, size: file.size, file });
  }
  return sortNode(root);
}

interface FolderTreeProps {
  nodes: FolderNode[];
  expanded: Set<string>;
  selectedCompId: string | null;
  selectedLocalPath: string | null;
  onToggle: (id: string) => void;
  onComp: (id: string) => void;
  onLocal: (rootIdx: number, path: string) => void;
  depth?: number;
  rootIdx?: number;
}

function FolderTree({ nodes, expanded, selectedCompId, selectedLocalPath, onToggle, onComp, onLocal, depth = 0, rootIdx }: FolderTreeProps) {
  return (
    <>
      {nodes.map((node) => {
        const open = expanded.has(node.id);
        const current = node.compId ? selectedCompId === node.compId : node.localPath != null && selectedLocalPath === node.localPath && !selectedCompId;
        return (
          <div key={node.id}>
            <button
              type="button"
              onClick={() => {
                if (node.compId) onComp(node.compId);
                else if (node.localPath != null && rootIdx != null) onLocal(rootIdx, node.localPath);
                if (node.children.length > 0) onToggle(node.id);
              }}
              className={`flex w-full items-center gap-1 rounded px-1 py-[3px] text-left ${
                current ? 'bg-[var(--mpc-accent)]/12 text-[var(--mpc-accent)]' : 'text-[var(--mpc-muted)] hover:bg-white/5'
              }`}
              style={{ paddingLeft: 4 + depth * 10 }}
              title={node.name}
            >
              <ChevronRight size={11} className={`shrink-0 transition-transform ${open ? 'rotate-90' : ''} ${node.children.length ? 'opacity-70' : 'opacity-0'}`} aria-hidden />
              <FolderOpen size={11} className="shrink-0 opacity-70" aria-hidden />
              <span className="min-w-0 flex-1 truncate font-mono-tech text-[11px]">{node.name}</span>
              <span className="shrink-0 font-mono-tech text-[9px] text-[var(--mpc-faint)] tnum">{node.count}</span>
            </button>
            {open && node.children.length > 0 && (
              <FolderTree
                nodes={node.children}
                expanded={expanded}
                selectedCompId={selectedCompId}
                selectedLocalPath={selectedLocalPath}
                onToggle={onToggle}
                onComp={onComp}
                onLocal={onLocal}
                depth={depth + 1}
                rootIdx={rootIdx}
              />
            )}
          </div>
        );
      })}
    </>
  );
}

export function BrowserWorkspace() {
  const selectedPad = useEngineState((s) => s.selectedPad);
  const projectBank = useEngineState((s) => s.project.bank);
  const pads = useEngineState((s) => s.pads);
  const [manifestPath, setManifestPath] = useState(DEFAULT_MANIFEST);
  const [kitBase, setKitBase] = useState(DEFAULT_KIT_BASE);
  const [manifest, setManifest] = useState<Manifest | null>(null);
  const [q, setQ] = useState('');
  const [selectedCompId, setSelectedCompId] = useState<string | null>(null);
  const [compDocs, setCompDocs] = useState<Record<string, CompartmentDoc>>({});
  const [compLoading, setCompLoading] = useState(false);
  // A step-row "+ Sound" queues a sample hint for the next Browser mount;
  // it filters the file list (itemQ), not the folder tree.
  // Peek in the initializer (StrictMode double-invokes it) and consume in
  // an effect so the one-shot value survives a dev remount.
  const [itemQ, setItemQ] = useState(() => peekPendingBrowserQuery() ?? '');
  useEffect(() => { takePendingBrowserQuery(); }, []);
  const [slotFilter, setSlotFilter] = useState<string | null>(null);
  const [selectedItemIdxs, setSelectedItemIdxs] = useState<Set<number>>(new Set());
  const [lastClickedIdx, setLastClickedIdx] = useState<number | null>(null);
  const [targetPad, setTargetPad] = useState(0);
  const [targetBank, setTargetBank] = useState<0|1|2|3|4|5|6|7>(0);
  const [kit, setKit] = useState(() => makeEmptyKit());
  const [kitSlot, setKitSlot] = useState(0);
  const [kitFillMode, setKitFillMode] = useState<'replace' | 'append'>('replace');
  const [programName, setProgramName] = useState('New Program');
  const [status, setStatus] = useState('');
  const audioRef = useRef<HTMLAudioElement | null>(null);
  const [playing, setPlaying] = useState<string | null>(null);
  // Local folders opened with the folder picker or dropped on the tree.
  const [localRoots, setLocalRoots] = useState<LocalNode[]>([]);
  const [selectedLocal, setSelectedLocal] = useState<{ rootIdx: number; path: string } | null>(null);
  const [expanded, setExpanded] = useState<Set<string>>(() => new Set());
  const [showKit, setShowKit] = useState(false);
  const [dragOverTree, setDragOverTree] = useState(false);
  const folderInputRef = useRef<HTMLInputElement | null>(null);

  useEffect(() => { setTargetPad(selectedPad % 16); setTargetBank(Math.floor(selectedPad / 16) as 0|1|2|3|4|5|6|7); }, [selectedPad]);

  useEffect(() => {
    const onManifest = async (ev: Event) => {
      const detail = (ev as CustomEvent).detail as { manifest?: Manifest; path?: string };
      if (detail?.path) setManifestPath(detail.path);
      let next = detail?.manifest;
      // Outside the plugin there is no native manifest reader, so the dev
      // preview reads the same file the bridge would have supplied.
      if (import.meta.env.DEV && (next?.compartments?.length ?? 0) === 0) {
        try {
          const res = await fetch(`${DEFAULT_KIT_BASE}/Index/manifest.json`);
          if (res.ok) next = (await res.json()) as Manifest;
        } catch {
          // Kit server not running; keep whatever the bridge sent.
        }
      }
      if (next) setManifest(next);
    };
    window.addEventListener('mpc:browser-manifest', onManifest as EventListener);
    engineActions.requestBrowserManifest(DEFAULT_MANIFEST);
    return () => window.removeEventListener('mpc:browser-manifest', onManifest as EventListener);
  }, []);

  const compartments = useMemo(() => manifest?.compartments ?? [], [manifest]);

  // Folder tree: kind -> group -> compartment, one column like a hardware browser.
  const folderTree = useMemo<FolderNode[]>(() => {
    const needle = q.trim().toLowerCase();
    const byKind = new Map<string, Map<string, Compartment[]>>();
    for (const c of compartments) {
      if (needle && !`${c.name} ${c.group} ${c.kind} ${c.source ?? ''} ${c.id}`.toLowerCase().includes(needle)) continue;
      const byGroup = byKind.get(c.kind) ?? new Map<string, Compartment[]>();
      byGroup.set(c.group, [...(byGroup.get(c.group) ?? []), c]);
      byKind.set(c.kind, byGroup);
    }
    return [...byKind.entries()]
      .sort((a, b) => a[0].localeCompare(b[0]))
      .map(([kind, byGroup]) => {
        const groups: FolderNode[] = [...byGroup.entries()]
          .sort((a, b) => a[0].localeCompare(b[0]))
          .map(([group, comps]) => ({
            id: `kind:${kind}:group:${group}`,
            name: group,
            count: comps.reduce((n, c) => n + c.count, 0),
            children: comps
              .sort((a, b) => a.name.localeCompare(b.name))
              .map((c) => ({ id: `comp:${c.id}`, name: c.name, count: c.count, compId: c.id, children: [] })),
          }));
        return {
          id: `kind:${kind}`,
          name: KIND_LABEL[kind] ?? kind,
          count: groups.reduce((n, g) => n + g.children.length, 0),
          children: groups,
        };
      });
  }, [compartments, q]);

  const localFolderTree = useMemo<FolderNode[]>(
    () => localRoots.map((root, i) => localTreeNode(root, `local:${i}`)),
    [localRoots],
  );

  const selectedComp = compartments.find((c) => c.id === selectedCompId) ?? null;
  const localRoot = selectedLocal ? localRoots[selectedLocal.rootIdx] ?? null : null;
  const localNode = localRoot && selectedLocal ? findLocal(localRoot, selectedLocal.path) : null;
  const isLocal = !selectedComp && !!localNode;

  // Every bank starts unfolded: folders should be reachable without hunting.
  useEffect(() => {
    setExpanded((prev) => {
      let changed = false;
      const next = new Set(prev);
      for (const kind of folderTree) {
        if (!next.has(kind.id)) { next.add(kind.id); changed = true; }
        for (const group of kind.children) if (!next.has(group.id)) { next.add(group.id); changed = true; }
      }
      return changed ? next : prev;
    });
  }, [folderTree]);

  useEffect(() => {
    if (!selectedComp || compDocs[selectedComp.id]) { setCompLoading(false); return; }
    let cancelled = false;
    setCompLoading(true);
    fetch(`${kitBase}/Index/compartments/${selectedComp.id}.json`)
      .then(r => r.ok ? r.json() : Promise.reject(new Error(String(r.status))))
      .then((doc: CompartmentDoc) => { if (!cancelled) { setCompDocs((m) => ({ ...m, [selectedComp.id]: doc })); setCompLoading(false); } })
      .catch(() => { if (!cancelled) setCompLoading(false); });
    return () => { cancelled = true; };
  }, [selectedComp?.id, kitBase, compDocs]); // eslint-disable-line react-hooks/exhaustive-deps

  const compDoc = selectedComp ? compDocs[selectedComp.id] ?? null : null;
  const items = compDoc?.items ?? [];
  /** Files matching the text filter; the slot filter and counts build off this. */
  const searchedItems = useMemo(() => {
    const needle = itemQ.trim().toLowerCase();
    if (!needle) return items;
    return items.filter(it => `${it.n} ${it.p} ${it.s ?? ''}`.toLowerCase().includes(needle));
  }, [items, itemQ]);
  const slotCounts = useMemo(() => {
    const counts = new Map<string, number>();
    for (const it of searchedItems) counts.set(slotOf(it), (counts.get(slotOf(it)) ?? 0) + 1);
    return [...counts.entries()].sort((a, b) => a[0].localeCompare(b[0]));
  }, [searchedItems]);
  const filteredItems = useMemo(
    () => (slotFilter ? searchedItems.filter((it) => slotOf(it) === slotFilter) : searchedItems),
    [searchedItems, slotFilter],
  );
  useEffect(() => { setSlotFilter(null); }, [selectedComp?.id, itemQ]);
  useEffect(() => { setSelectedItemIdxs(new Set()); setLastClickedIdx(null); }, [itemQ, slotFilter, selectedCompId, selectedLocal]);

  const primaryIdx = lastClickedIdx != null && selectedItemIdxs.has(lastClickedIdx)
    ? lastClickedIdx
    : (selectedItemIdxs.size === 1 ? [...selectedItemIdxs][0] : null);
  const selectedItem = primaryIdx != null ? filteredItems[primaryIdx] ?? null : null;
  const selectedItems = useMemo(() => [...selectedItemIdxs].sort((a, b) => a - b).map(i => filteredItems[i]).filter(Boolean) as KitItem[], [selectedItemIdxs, filteredItems]);
  const localFiles = useMemo(() => {
    if (!localNode) return [];
    const needle = itemQ.trim().toLowerCase();
    return localNode.files.filter((f) => !needle || f.name.toLowerCase().includes(needle));
  }, [localNode, itemQ]);

  useEffect(() => () => { audioRef.current?.pause(); }, []);

  function toggleFolder(id: string) {
    setExpanded((prev) => {
      const next = new Set(prev);
      if (next.has(id)) next.delete(id); else next.add(id);
      return next;
    });
  }

  function selectCompartment(id: string) {
    setSelectedLocal(null);
    setSelectedCompId(id);
  }

  function selectLocal(rootIdx: number, path: string) {
    setSelectedCompId(null);
    setSelectedLocal({ rootIdx, path });
    setExpanded((prev) => new Set(prev).add(`local:${rootIdx}/${path}`));
  }

  function addLocalRoot(root: LocalNode) {
    const idx = localRoots.length;
    setLocalRoots((prev) => [...prev, root]);
    setSelectedCompId(null);
    setSelectedLocal({ rootIdx: idx, path: root.path });
    setExpanded((prev) => new Set(prev).add(`local:${idx}/${root.path}`));
    setStatus(`Opened local folder ${root.name}`);
  }

  async function handleFolderDrop(event: React.DragEvent) {
    const entries = Array.from(event.dataTransfer.items ?? [])
      .map((it) => (it as DataTransferItem & { webkitGetAsEntry?: () => FileSystemEntry | null }).webkitGetAsEntry?.() ?? null)
      .filter(Boolean) as FileSystemEntry[];
    if (entries.length === 0) return;
    event.preventDefault();
    setDragOverTree(false);
    for (const entry of entries) {
      if (!entry.isDirectory) continue;
      try {
        addLocalRoot(sortNode(await entryToNode(entry)));
      } catch {
        setStatus(`Could not read ${entry.name} — browser blocked folder access`);
      }
    }
  }

  function openPreview(file: LocalFile) {
    const key = `local:${file.path}`;
    if (playing === key && audioRef.current) { audioRef.current.pause(); setPlaying(null); return; }
    if (!audioRef.current) audioRef.current = new Audio();
    const url = file.url ?? URL.createObjectURL(file.file as File);
    if (!file.url) file.url = url;
    audioRef.current.src = url;
    audioRef.current.play().then(() => setPlaying(key)).catch(() => setStatus(`Preview failed: ${file.name}`));
    audioRef.current.onended = () => setPlaying(null);
  }

  function playItem(comp: Compartment, item: KitItem) {
    const url = sampleUrl(kitBase, comp, item);
    const key = `${comp.id}:${item.p}`;
    if (playing === key && audioRef.current) { audioRef.current.pause(); setPlaying(null); return; }
    if (!audioRef.current) audioRef.current = new Audio();
    audioRef.current.src = url;
    audioRef.current.play().then(() => setPlaying(key)).catch(() => setStatus(`Preview failed: ${url}`));
    audioRef.current.onended = () => setPlaying(null);
  }

  function addLayerToKitSlot(item: KitItem, comp: Compartment) {
    const layer: KitLayer = { name: item.n, path: absPath(manifest?.summary?.bankRoot, comp, item), gain: 0, pan: 0, tune: 0, mute: false, solo: false };
    setKit(k => ({ ...k, slots: k.slots.map((s, i) => i === kitSlot ? { ...s, layers: [...s.layers, layer] } : s) }));
    setStatus(`Added ${item.n} to kit slot ${kitSlot + 1} (${kit.slots[kitSlot]?.label})`);
  }

  function loadByPath(item: KitItem, comp: Compartment) {
    const path = absPath(manifest?.summary?.bankRoot, comp, item);
    copyText(path);
    engineActions.importSamplePath(path);
    setStatus(`Sent load-by-path: ${item.n}`);
    // The sample lands in the Editor (waveform, chop, pads) — take the user
    // there so detect/commit automation is visible instead of silent.
    if (getWorkflowPrefs().autoOpenEditorOnSend) engineActions.selectWorkspace('editor');
  }

  function processWithTape(item: KitItem, comp: Compartment) {
    const path = absPath(manifest?.summary?.bankRoot, comp, item);
    engineActions.importSamplePath(path);
    engineActions.openSampleFx('tape');
    setStatus(`Loaded ${item.n} and opened Custom Studio Tape`);
    if (getWorkflowPrefs().autoOpenEditorOnSend) engineActions.selectWorkspace('editor');
  }

  function nextEmptyPadInBank(bank: number, fromPad = 0): number | null {
    for (let i = 0; i < 16; i++) {
      const local = (fromPad + i) % 16;
      const abs = bank * 16 + local;
      if (pads[abs]?.sliceIndex === null || pads[abs]?.sliceIndex === undefined) return local;
    }
    return null;
  }

  function loadItemToPad(item: KitItem, comp: Compartment, localPad: number) {
    const absPad = targetBank * 16 + localPad;
    const path = absPath(manifest?.summary?.bankRoot, comp, item);
    engineActions.selectPad(absPad);
    engineActions.importSampleToPad(path, absPad);
    savePadSound(absPad, { name: item.n, path });
    return absPad;
  }

  function sendToPad(item: KitItem, comp: Compartment) {
    const absPad = loadItemToPad(item, comp, targetPad);
    setStatus(`Loading to pad ${padLabel(targetBank * 16 + targetPad)}: ${item.n}`);
    // Kit-building flow: the next click lands on the next empty pad, so
    // sixteen taps fill A01-A16 in order. Engine selection stays on the pad
    // just loaded; only the Browser target advances.
    if (getWorkflowPrefs().autoAdvancePad) {
      const next = nextEmptyPadInBank(targetBank, (targetPad + 1) % 16);
      if (next !== null && next !== targetPad) setTargetPad(next);
    }
    return absPad;
  }

  function sendToNextEmpty(item: KitItem, comp: Compartment) {
    const local = nextEmptyPadInBank(targetBank, targetPad);
    if (local === null) { setStatus(`No empty pad in bank ${BANKS[targetBank]}`); return; }
    setTargetPad(local);
    loadItemToPad(item, comp, local);
    setStatus(`Loading to next empty pad ${padLabel(targetBank * 16 + local)}: ${item.n}`);
  }

  function sendSelectedToNextEmptyPads() {
    if (!selectedComp || selectedItems.length === 0) return;
    const used = new Set<number>();
    let cursor = targetPad;
    const assigned: string[] = [];
    for (const item of selectedItems) {
      let local: number | null = null;
      for (let i = 0; i < 16; i++) {
        const cand = (cursor + i) % 16;
        const abs = targetBank * 16 + cand;
        if (used.has(cand)) continue;
        if (pads[abs]?.sliceIndex === null || pads[abs]?.sliceIndex === undefined) { local = cand; break; }
      }
      if (local === null) break;
      used.add(local);
      cursor = (local + 1) % 16;
      const absPad = targetBank * 16 + local;
      const path = absPath(manifest?.summary?.bankRoot, selectedComp, item);
      engineActions.importSampleToPad(path, absPad);
      savePadSound(absPad, { name: item.n, path });
      assigned.push(padLabel(targetBank * 16 + local));
    }
    if (assigned.length === 0) { setStatus(`No empty pads in bank ${BANKS[targetBank]}`); return; }
    const lastLocal = parseInt(assigned[assigned.length - 1].slice(1), 10) - 1;
    setTargetPad(lastLocal);
    engineActions.selectPad(targetBank * 16 + lastLocal);
    const skipped = selectedItems.length - assigned.length;
    setStatus(`Loaded ${assigned.length} sample${assigned.length === 1 ? '' : 's'} to ${assigned[0]}${assigned.length > 1 ? `–${assigned[assigned.length - 1]}` : ''}${skipped > 0 ? ` (${skipped} skipped, bank full)` : ''}`);
  }

  function addSelectedToKitSlots() {
    if (!selectedComp || selectedItems.length === 0) return;
    const start = kitSlot;
    setKit(k => {
      const slots = k.slots.map(s => ({ ...s, layers: [...s.layers] }));
      selectedItems.forEach((item, offset) => {
        const idx = start + offset;
        if (idx >= slots.length) return;
        const layer: KitLayer = { name: item.n, path: absPath(manifest?.summary?.bankRoot, selectedComp, item), gain: 0, pan: 0, tune: 0, mute: false, solo: false };
        slots[idx] = kitFillMode === 'append' && slots[idx].layers.length > 0
          ? { ...slots[idx], layers: [...slots[idx].layers, layer] }
          : { ...slots[idx], label: item.n.slice(0, 16), layers: [layer] };
      });
      return { ...k, slots };
    });
    const count = Math.min(selectedItems.length, 16 - start);
    setKitSlot(Math.min(15, start + count - 1));
    setStatus(`${kitFillMode === 'append' ? 'Appended to' : 'Filled'} ${count} kit slot${count === 1 ? '' : 's'} from ${start + 1}${count > 1 ? `–${start + count}` : ''}`);
  }

  function dropLayersOnSlot(slotIdx: number, event: React.DragEvent) {
    const paths = pathsFromDrop(event.dataTransfer);
    if (paths.length === 0) return;
    event.preventDefault();
    const layers = layersFromPaths(paths);
    setKit(k => {
      const slots = k.slots.map(s => ({ ...s, layers: [...s.layers] }));
      slots[slotIdx] = kitFillMode === 'append' && slots[slotIdx].layers.length > 0
        ? { ...slots[slotIdx], layers: [...slots[slotIdx].layers, ...layers] }
        : { ...slots[slotIdx], label: layers[0]?.name.slice(0, 16) || slots[slotIdx].label, layers };
      return { ...k, slots };
    });
    setKitSlot(slotIdx);
    setStatus(`${kitFillMode === 'append' ? 'Appended' : 'Loaded'} ${layers.length} sample${layers.length === 1 ? '' : 's'} to kit slot ${slotIdx + 1}`);
  }

  function exportKit() {
    const payload = {
      type: 'mpc-kit-16', version: 1, name: kit.name, createdAt: new Date().toISOString(),
      slots: kit.slots.map((s, i) => ({ index: i, label: s.label, layers: s.layers })),
    };
    downloadJson(`${kit.name.replace(/[^a-z0-9-_ ]/gi,'_') || 'kit'}.kit.json`, payload);
    setStatus(`Exported kit ${kit.name}`);
  }

  function exportProgram() {
    const payload = {
      type: 'mpc-program', version: 1, name: programName, createdAt: new Date().toISOString(),
      pads: kit.slots.flatMap((s, slotIdx) => s.layers.map((l, li) => ({ pad: slotIdx, layer: li, ...l }))),
    };
    downloadJson(`${programName.replace(/[^a-z0-9-_ ]/gi,'_') || 'program'}.program.json`, payload);
    setStatus(`Exported program ${programName}`);
  }

  function saveToBank() {
    // Save into personal kit bank as a kit JSON for reuse
    const payload = { type: 'mpc-kit-16', version: 1, name: kit.name, bank: projectBank, createdAt: new Date().toISOString(), slots: kit.slots };
    downloadJson(`${kit.name.replace(/[^a-z0-9-_ ]/gi,'_')}.${projectBank}.bank.json`, payload);
    setStatus(`Saved kit to bank file (${projectBank}). Move to personal-kit/Kits for reuse.`);
  }

  const showCreator = useAnyVisible(['browser.kitCreator', 'browser.programCreator']);
  const activeSlot = kit.slots[kitSlot];
  const folderLabel = selectedComp
    ? [KIND_LABEL[selectedComp.kind] ?? selectedComp.kind, selectedComp.group, selectedComp.name].join(' / ')
    : selectedLocal ? selectedLocal.path.replace(/^\//, '') : 'no folder';

  return (
    <div className="flex h-full min-h-0 flex-col gap-2">
      <div className="instrument-panel flex shrink-0 flex-wrap items-center gap-2 rounded-lg px-3 py-2">
        <div className="flex items-baseline gap-2">
          <span className="silkscreen text-[11px] text-[var(--mpc-faint)]">browser</span>
          <span className="font-mono-tech text-[10px] text-[var(--mpc-muted)]">
            {compartments.length} {compartments.length === 1 ? 'folder' : 'folders'}
            {localRoots.length > 0 ? ` · ${localRoots.length} local` : ''}
          </span>
        </div>
        <div className="h-4 w-px bg-[var(--mpc-border)]" />
        <button
          type="button"
          className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-muted)]"
          onClick={() => folderInputRef.current?.click()}
          title="Open a folder from this computer"
        >
          <span className="inline-flex items-center gap-1"><Upload size={12} /> Open Folder</span>
        </button>
        <input
          ref={folderInputRef}
          type="file"
          multiple
          className="hidden"
          {...({ webkitdirectory: '', directory: '' } as Record<string, string>)}
          onChange={(e) => {
            if (e.target.files && e.target.files.length > 0) addLocalRoot(fileListToNode(e.target.files, 'Local folder'));
            e.target.value = '';
          }}
        />
        <button type="button" className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-muted)]" onClick={() => engineActions.requestBrowserManifest(manifestPath)}>
          <span className="inline-flex items-center gap-1"><RefreshCw size={12} /> Refresh</span>
        </button>
        <button
          type="button"
          className={`hardware-btn rounded px-2 py-1 font-mono-tech text-[10px] ${showKit ? 'text-[var(--mpc-accent)]' : 'text-[var(--mpc-muted)]'}`}
          onClick={() => setShowKit((v) => !v)}
          title="16-pad kit and program tools"
        >
          <span className="inline-flex items-center gap-1"><Layers size={12} /> Kit</span>
        </button>
        <div className="flex flex-1 justify-end">
          <div className="flex items-center gap-1 rounded border border-[var(--mpc-border)] bg-black/20 px-2 py-1">
            <Search size={12} className="text-[var(--mpc-faint)]" />
            <input className="w-40 bg-transparent font-mono-tech text-[11px] text-[var(--mpc-text)] outline-none" placeholder="search folders" value={q} onChange={(e) => setQ(e.target.value)} />
          </div>
        </div>
      </div>

      {status && <div className="rounded border border-[var(--mpc-border)] bg-black/20 px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-accent)]">{status}</div>}

      <div className="grid min-h-0 flex-1 gap-2" style={{ gridTemplateColumns: '248px minmax(0, 1fr)' }}>
        {/* folders */}
        <div
          className={`instrument-panel flex min-h-0 flex-col overflow-hidden rounded-lg p-2 ${dragOverTree ? 'ring-1 ring-[var(--mpc-accent)]/60' : ''}`}
          onDragOver={(e) => { if (e.dataTransfer.types.includes('Files')) { e.preventDefault(); setDragOverTree(true); } }}
          onDragLeave={() => setDragOverTree(false)}
          onDrop={handleFolderDrop}
        >
          <div className="mb-2 flex items-center gap-2 px-1">
            <div className="silkscreen text-[10px] text-[var(--mpc-faint)]">folders</div>
            <div className="etched-line flex-1" />
            <span className="font-mono-tech text-[9px] text-[var(--mpc-faint)]">{folderTree.length + localFolderTree.length}</span>
          </div>
          <div className="min-h-0 flex-1 overflow-auto pr-1">
            {folderTree.length === 0 && localFolderTree.length === 0 && (
              <div className="rounded border border-dashed border-[var(--mpc-border)] px-2 py-3 font-mono-tech text-[10px] text-[var(--mpc-faint)]">
                No bank folders yet. Drop a folder here or use Open Folder.
              </div>
            )}
            <FolderTree
              nodes={folderTree}
              expanded={expanded}
              selectedCompId={selectedCompId}
              selectedLocalPath={selectedLocal?.path ?? null}
              onToggle={toggleFolder}
              onComp={selectCompartment}
              onLocal={selectLocal}
            />
            {localFolderTree.length > 0 && (
              <>
                <div className="mt-2 mb-1 flex items-center gap-2 px-1">
                  <span className="font-mono-tech text-[9px] uppercase tracking-wider text-[var(--mpc-muted)]">this computer</span>
                  <div className="etched-line flex-1" />
                </div>
                {localFolderTree.map((root, i) => (
                  <FolderTree
                    key={root.id}
                    nodes={[root]}
                    expanded={expanded}
                    selectedCompId={selectedCompId}
                    selectedLocalPath={selectedLocal?.path ?? null}
                    onToggle={toggleFolder}
                    onComp={selectCompartment}
                    onLocal={selectLocal}
                    rootIdx={i}
                  />
                ))}
              </>
            )}
          </div>
          <div className={`mt-1 rounded border border-dashed px-2 py-1 text-center font-mono-tech text-[9px] ${dragOverTree ? 'border-[var(--mpc-accent)]/60 text-[var(--mpc-accent)]' : 'border-[var(--mpc-border)] text-[var(--mpc-faint)]'}`}>
            drop a folder to browse it
          </div>
        </div>

        {/* files */}
        <div className="instrument-panel flex min-h-0 flex-col overflow-hidden rounded-lg p-2">
          <div className="mb-2 flex items-center gap-2 px-1">
            <div className="silkscreen shrink-0 text-[10px] text-[var(--mpc-faint)]">files</div>
            <div className="min-w-0 truncate font-mono-tech text-[10px] text-[var(--mpc-muted)]">{folderLabel}</div>
            <div className="etched-line flex-1" />
            {isLocal && <span className="font-mono-tech text-[9px] text-[var(--mpc-faint)]">local · preview only</span>}
            {selectedItems.length > 0 && <span className="font-mono-tech text-[10px] text-[var(--mpc-accent)]">{selectedItems.length} sel</span>}
            <span className="font-mono-tech text-[10px] text-[var(--mpc-faint)]">{isLocal ? localFiles.length : filteredItems.length}</span>
          </div>
          <div className="mb-2 flex gap-2">
            <input className="flex-1 rounded border border-[var(--mpc-border)] bg-black/20 px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-text)] outline-none" placeholder="filter files..." value={itemQ} onChange={e=>setItemQ(e.target.value)} />
            {!isLocal && (
              <select
                aria-label="filter by slot"
                className="max-w-[150px] rounded border border-[var(--mpc-border)] bg-black/20 px-1 py-1 font-mono-tech text-[10px] text-[var(--mpc-muted)]"
                value={slotFilter ?? ''}
                onChange={(e) => setSlotFilter(e.target.value || null)}
                title="Show only one slot type (kicks, snares, loops…)"
              >
                <option value="">all slots ({searchedItems.length})</option>
                {slotCounts.map(([slot, count]) => <option key={slot} value={slot}>{slot} ({count})</option>)}
              </select>
            )}
          </div>

          <div className="min-h-0 flex-1 overflow-auto pr-1">
            {compLoading && <div className="px-2 py-3 font-mono-tech text-[10px] text-[var(--mpc-faint)]">Loading folder...</div>}
            {!compLoading && selectedComp && !compDoc && <div className="px-2 py-3 font-mono-tech text-[10px] text-[var(--mpc-faint)]">Could not load this folder. Start the personal-kit server at {kitBase}.</div>}
            {!compLoading && !selectedComp && !selectedLocal && (
              <div className="px-2 py-3 font-mono-tech text-[10px] text-[var(--mpc-faint)]">Pick a folder on the left.</div>
            )}
            {!compLoading && selectedComp && compDoc && filteredItems.length === 0 && (
              <div className="px-2 py-3 font-mono-tech text-[10px] text-[var(--mpc-faint)]">No sounds match the filter.</div>
            )}

            {isLocal && localFiles.map((f) => {
              const key = `local:${f.path}`;
              const isPlay = playing === key;
              return (
                <div key={key} className="mb-1 flex items-center gap-1 rounded border border-[var(--mpc-border)] bg-black/10 px-2 py-1">
                  <button type="button" className="hardware-btn rounded px-1 py-0.5" onClick={() => openPreview(f)} title="Preview">{isPlay ? <Square size={11}/> : <Play size={11}/>}</button>
                  <div className="min-w-0 flex-1">
                    <div className="truncate font-mono-tech text-[11px] text-[var(--mpc-text)]">{f.name}</div>
                    <div className="truncate font-mono-tech text-[10px] text-[var(--mpc-faint)]">{f.path.replace(/^\//, '')} · {fmtSize(f.size)}</div>
                  </div>
                </div>
              );
            })}

            {!isLocal && selectedComp && filteredItems.map((it, i) => {
              const key = `${selectedComp.id}:${it.p}`;
              const isSel = selectedItemIdxs.has(i);
              const isPlay = playing === key;
              return (
                <div
                  key={key}
                  draggable
                  onDragStart={(e) => {
                    const dragItems = (selectedItemIdxs.has(i) && selectedItems.length > 1) ? selectedItems : [it];
                    const paths = dragItems.map(item => absPath(manifest?.summary?.bankRoot, selectedComp, item));
                    e.dataTransfer.setData('application/x-mpc-sample-path', paths[0] ?? '');
                    e.dataTransfer.setData('application/x-mpc-sample-paths', JSON.stringify(paths));
                    e.dataTransfer.setData('text/plain', paths[0] ?? '');
                    e.dataTransfer.effectAllowed = 'copy';
                  }}
                  className={`mb-1 flex cursor-grab items-center gap-1 rounded border px-2 py-1 active:cursor-grabbing ${isSel ? 'border-[var(--mpc-accent)]/50 bg-[var(--mpc-accent)]/10' : 'border-[var(--mpc-border)] bg-black/10'}`}
                  title="Drag to a pad or kit slot to assign. Ctrl/Cmd+click to multi-select, Shift+click for range."
                >
                  <GripVertical size={11} className="shrink-0 text-[var(--mpc-faint)]" aria-hidden />
                  <button type="button" className="hardware-btn rounded px-1 py-0.5" onClick={() => playItem(selectedComp, it)} title="Preview">{isPlay ? <Square size={11}/> : <Play size={11}/>}</button>
                  <button type="button" className="min-w-0 flex-1 text-left" onClick={(e) => {
                    if (e.shiftKey && lastClickedIdx != null) {
                      const next = new Set(e.ctrlKey || e.metaKey ? selectedItemIdxs : []);
                      for (let position = Math.min(lastClickedIdx, i); position <= Math.max(lastClickedIdx, i); position++) next.add(position);
                      setSelectedItemIdxs(next);
                      setLastClickedIdx(i);
                      return;
                    }
                    if (e.ctrlKey || e.metaKey) {
                      const next = new Set(selectedItemIdxs);
                      if (next.has(i)) next.delete(i); else next.add(i);
                      setSelectedItemIdxs(next);
                      setLastClickedIdx(i);
                      return;
                    }
                    setSelectedItemIdxs(new Set([i]));
                    setLastClickedIdx(i);
                  }}>
                    <div className="truncate font-mono-tech text-[11px] text-[var(--mpc-text)]">{it.n}</div>
                    <div className="truncate font-mono-tech text-[10px] text-[var(--mpc-faint)]">{slotOf(it)} {fmtDur(it.d)} {it.sr ? `${it.sr}hz` : ''}</div>
                  </button>
                  <button type="button" className="hardware-btn rounded px-1 py-0.5" title="Add to kit slot" onClick={() => addLayerToKitSlot(it, selectedComp)}><Plus size={11}/></button>
                </div>
              );
            })}
          </div>

          <Show section="browser.sendTo">
          <div className="mt-2 rounded border border-[var(--mpc-border)] bg-black/20 px-2 py-1.5">
            <div className="flex flex-wrap items-center gap-1">
              <span className="mr-1 inline-flex items-center gap-1 font-mono-tech text-[9px] uppercase tracking-wide text-[var(--mpc-faint)]"><Send size={11} className="text-[var(--mpc-accent)]"/>to</span>
              <label className="font-mono-tech text-[10px] text-[var(--mpc-muted)]">Bank <select className="rounded border border-[var(--mpc-border)] bg-black/30 px-1" value={targetBank} onChange={e=>setTargetBank(Number(e.target.value) as any)}>{BANKS.map((b,i)=><option key={b} value={i}>{b}</option>)}</select></label>
              <label className="font-mono-tech text-[10px] text-[var(--mpc-muted)]">Pad <select className="rounded border border-[var(--mpc-border)] bg-black/30 px-1" value={targetPad} onChange={e=>setTargetPad(Number(e.target.value))}>{Array.from({length:16},(_,i)=><option key={i} value={i}>{i+1}</option>)}</select></label>
              <button type="button" disabled={!selectedItem || !selectedComp} className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-accent)] disabled:opacity-40" onClick={() => selectedItem && selectedComp && sendToPad(selectedItem, selectedComp)}>Send to Pad</button>
              <button type="button" disabled={!selectedItem || !selectedComp} className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-muted)] disabled:opacity-40" onClick={() => selectedItem && selectedComp && sendToNextEmpty(selectedItem, selectedComp)} title="Send primary selected sample to next empty pad in selected bank">Next Empty</button>
              <button type="button" disabled={selectedItems.length === 0 || !selectedComp} className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-muted)] disabled:opacity-40" onClick={sendSelectedToNextEmptyPads} title="Send all selected samples to next empty pads in selected bank">Fill Pads</button>
              <button type="button" disabled={!selectedItem || !selectedComp} className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-muted)] disabled:opacity-40" onClick={() => selectedItem && selectedComp && loadByPath(selectedItem, selectedComp)}>Editor</button>
              <button type="button" disabled={!selectedItem || !selectedComp} className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-muted)] disabled:opacity-40" onClick={() => selectedItem && selectedComp && processWithTape(selectedItem, selectedComp)} title="Load this sample into the editor and open Custom Studio Tape">Tape</button>
              <button type="button" disabled={!selectedItem || !selectedComp} className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-muted)] disabled:opacity-40" onClick={() => selectedItem && selectedComp && copyText(absPath(manifest?.summary?.bankRoot, selectedComp, selectedItem))}><span className="inline-flex items-center gap-1"><Copy size={11}/>Path</span></button>
              <span className="ml-auto max-w-[200px] truncate font-mono-tech text-[10px] text-[var(--mpc-muted)]" title={selectedItem?.n}>{selectedItems.length > 1 ? `${selectedItems.length} samples` : (selectedItem?.n || 'nothing selected')}</span>
            </div>
          </div>
          </Show>
        </div>
      </div>

      {/* kit / program tools, collapsed by default so the browser stays a browser */}
      {showKit && showCreator && (
        <div className="instrument-panel max-h-[46%] shrink-0 overflow-auto rounded-lg p-2 flex flex-col gap-2">
          <div className="flex flex-wrap items-center gap-1 px-1">
            <Layers size={12} className="text-[var(--mpc-accent)]"/>
            <div className="silkscreen text-[10px] text-[var(--mpc-faint)]">16-pad kit</div>
            <div className="etched-line min-w-6 flex-1"/>
            <button type="button" className={`hardware-btn rounded px-1.5 py-0.5 font-mono-tech text-[9px] ${kitFillMode === 'append' ? 'text-[var(--mpc-accent)]' : 'text-[var(--mpc-muted)]'}`} onClick={() => setKitFillMode(m => m === 'append' ? 'replace' : 'append')} title="Fill mode: Replace overwrites a slot, Append adds a layer">Fill: {kitFillMode === 'append' ? 'Append' : 'Replace'}</button>
            <button type="button" disabled={selectedItems.length === 0 || !selectedComp} className="hardware-btn rounded px-1.5 py-0.5 font-mono-tech text-[9px] text-[var(--mpc-muted)] disabled:opacity-40" onClick={addSelectedToKitSlots}>Fill Slots</button>
            <button type="button" disabled={!selectedItem || !selectedComp} className="hardware-btn rounded px-1.5 py-0.5 font-mono-tech text-[9px] text-[var(--mpc-muted)] disabled:opacity-40" onClick={() => selectedItem && selectedComp && addLayerToKitSlot(selectedItem, selectedComp)}>Add Layer</button>
            <button type="button" className="hardware-btn rounded px-1.5 py-0.5 font-mono-tech text-[9px] text-[var(--mpc-muted)]" onClick={() => setKit(makeEmptyKit())}>New</button>
          </div>
          <div className="flex flex-wrap items-center gap-1">
            <input className="min-w-0 flex-1 rounded border border-[var(--mpc-border)] bg-black/20 px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-text)]" value={kit.name} onChange={e=>setKit(k=>({...k,name:e.target.value}))} />
            <label className="font-mono-tech text-[10px] text-[var(--mpc-muted)]">Slot <select className="rounded border border-[var(--mpc-border)] bg-black/30 px-1" value={kitSlot} onChange={e=>setKitSlot(Number(e.target.value))}>{kit.slots.map((s,i)=><option key={s.id} value={i}>{i+1} {s.label}</option>)}</select></label>
            <input className="w-40 rounded border border-[var(--mpc-border)] bg-black/20 px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-faint)]" value={kitBase} onChange={e=>setKitBase(e.target.value)} title="Personal kit server base URL" aria-label="kit server base url" />
          </div>
          <div className="grid grid-cols-8 gap-1">
            {kit.slots.map((s, i) => (
              <button
                key={s.id}
                type="button"
                onClick={()=>setKitSlot(i)}
                onDragOver={(e) => { if (pathsFromDrop(e.dataTransfer).length > 0 || e.dataTransfer.types.includes('text/plain')) { e.preventDefault(); e.dataTransfer.dropEffect = 'copy'; } }}
                onDrop={(e) => dropLayersOnSlot(i, e)}
                className={`rounded border px-1 py-1 text-left ${kitSlot===i ? 'border-[var(--mpc-accent)]/60 bg-[var(--mpc-accent)]/10' : 'border-[var(--mpc-border)] bg-black/10'}`}
                title="Click to select. Drop sample(s) here to load/append."
              >
                <div className="font-mono-tech text-[9px] text-[var(--mpc-faint)]">{i+1}</div>
                <div className="truncate font-mono-tech text-[10px] text-[var(--mpc-text)]">{s.label}</div>
                <div className="font-mono-tech text-[9px] text-[var(--mpc-muted)]">{s.layers.length} lyr</div>
              </button>
            ))}
          </div>
          <div className="flex flex-wrap items-center gap-1">
            <input className="w-40 rounded border border-[var(--mpc-border)] bg-black/20 px-2 py-1 font-mono-tech text-[10px] text-[var(--mpc-text)]" value={programName} onChange={e=>setProgramName(e.target.value)} placeholder="program name" />
            <button type="button" className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px]" onClick={exportProgram}><span className="inline-flex items-center gap-1"><Download size={11}/>Export Program</span></button>
            <button type="button" className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px]" onClick={exportKit}><span className="inline-flex items-center gap-1"><Download size={11}/>Export Kit</span></button>
            <button type="button" className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px]" onClick={saveToBank}><span className="inline-flex items-center gap-1"><Save size={11}/>Save to Bank</span></button>
            <span className="ml-auto font-mono-tech text-[9px] text-[var(--mpc-faint)]">slot {kitSlot + 1} · {activeSlot?.layers.length ?? 0} layers</span>
          </div>
          {(activeSlot?.layers.length ?? 0) > 0 && (
            <div className="flex max-h-24 flex-col gap-1 overflow-auto">
              {(activeSlot?.layers ?? []).map((l, li) => (
                <div key={li} className="flex items-center gap-1 rounded border border-[var(--mpc-border)] bg-black/20 px-1 py-0.5">
                  <div className="min-w-0 flex-1 truncate font-mono-tech text-[10px] text-[var(--mpc-text)]" title={l.path}>{l.name}</div>
                  <button type="button" className="hardware-btn rounded px-1" onClick={()=>setKit(k=>({...k,slots:k.slots.map((s,i)=>i!==kitSlot?s:{...s,layers:s.layers.filter((_,x)=>x!==li)})}))}><Trash2 size={11}/></button>
                </div>
              ))}
            </div>
          )}
        </div>
      )}
    </div>
  );
}
