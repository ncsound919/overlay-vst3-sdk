import { useCallback, useEffect, useMemo, useState } from 'react';
import { Show } from '../components/layout/Visibility';

type Mode = 'assistant' | 'auto';
type Profile = 'mix_master' | 'sound_design';

type BridgeStatus = {
  enabled?: boolean;
  configured?: boolean;
  baseUrl?: string;
  dryRun?: boolean;
  hasToken?: boolean;
  health?: { ok?: boolean; error?: string; name?: string; version?: string; loadedPlugins?: number };
};

type ControlTarget = {
  id: string;
  name: string;
  vendor?: string;
  category: string;
  role?: string;
  protocol: string;
  status: string;
  capabilities: string[];
  notes?: string;
};

type ControlAction = {
  type: string;
  targetId: string;
  protocol: string;
  label: string;
  payload?: any;
  status: 'ready' | 'planned' | 'blocked';
  reason?: string;
};

type PipelineStage = {
  id: string;
  status: string;
  error?: string | null;
  artifact?: any;
};

type PipelineRun = {
  runId: string;
  profile: Profile;
  mode: Mode;
  status: string;
  currentStage: string | null;
  safeToApply?: boolean;
  stages: PipelineStage[];
  artifacts?: any;
  controlPlan?: { targets?: any[]; actions?: ControlAction[] };
  policy?: any;
};

type ApplyLogEntry = {
  id: string;
  at: string;
  kind: 'dry-run' | 'apply' | 'revert' | 'info' | 'error';
  label: string;
  detail?: string;
};

const LS_KEY = 'tune.mixology.baseUrl';
const DEFAULT_BASE_URL = 'http://127.0.0.1:3000';

function nowIso() {
  return new Date().toLocaleTimeString();
}

function uid() {
  return `${Date.now()}-${Math.random().toString(36).slice(2, 8)}`;
}

async function api<T>(baseUrl: string, path: string, init?: RequestInit): Promise<T> {
  const res = await fetch(`${baseUrl}${path}`, {
    ...init,
    headers: {
      'Content-Type': 'application/json',
      ...(init?.headers || {}),
    },
  });
  const text = await res.text();
  let json: any = null;
  try { json = text ? JSON.parse(text) : null; } catch { json = { raw: text }; }
  if (!res.ok) {
    const msg = json?.error || json?.message || `HTTP ${res.status}`;
    throw new Error(String(msg));
  }
  return json as T;
}

function badgeTone(status: string): string {
  const s = status.toLowerCase();
  if (s.includes('ready') || s.includes('ok') || s.includes('loaded') || s.includes('connected') || s.includes('done')) return 'text-[var(--mpc-ok)] border-[rgba(122,209,155,0.35)]';
  if (s.includes('block') || s.includes('error') || s.includes('fail') || s.includes('missing')) return 'text-[var(--mpc-danger)] border-[rgba(255,120,120,0.35)]';
  if (s.includes('planned') || s.includes('warn') || s.includes('pending')) return 'text-[var(--mpc-warn)] border-[rgba(255,200,120,0.35)]';
  return 'text-[var(--mpc-muted)] border-[rgba(255,255,255,0.12)]';
}

function StatusBadge({ label }: { label: string }) {
  return <span className={`inline-flex items-center rounded border px-1.5 py-0.5 font-mono-tech text-[9px] uppercase tracking-[0.08em] ${badgeTone(label)}`}>{label}</span>;
}

export function MixologyWorkspace() {
  const [baseUrl, setBaseUrl] = useState(() => localStorage.getItem(LS_KEY) || DEFAULT_BASE_URL);
  const [mode, setMode] = useState<Mode>('assistant');
  const [profile, setProfile] = useState<Profile>('mix_master');
  const [scope, setScope] = useState<'selection' | 'bus' | 'master'>('master');
  const [audioPath, setAudioPath] = useState('');
  const [brief, setBrief] = useState('');
  const [referencePath, setReferencePath] = useState('');
  const [userApproved, setUserApproved] = useState(false);
  const [busy, setBusy] = useState<string | null>(null);
  const [error, setError] = useState<string | null>(null);

  const [bridge, setBridge] = useState<BridgeStatus | null>(null);
  const [targets, setTargets] = useState<ControlTarget[]>([]);
  const [actions, setActions] = useState<ControlAction[]>([]);
  const [run, setRun] = useState<PipelineRun | null>(null);
  const [policy, setPolicy] = useState<any>(null);
  const [log, setLog] = useState<ApplyLogEntry[]>([]);

  const addLog = useCallback((kind: ApplyLogEntry['kind'], label: string, detail?: string) => {
    setLog((prev) => [{ id: uid(), at: nowIso(), kind, label, detail }, ...prev].slice(0, 60));
  }, []);

  const saveBaseUrl = useCallback((v: string) => {
    setBaseUrl(v);
    localStorage.setItem(LS_KEY, v);
  }, []);

  const refreshStatus = useCallback(async () => {
    setBusy('status');
    setError(null);
    try {
      const [bridgeRes, targetsRes] = await Promise.all([
        api<BridgeStatus>(baseUrl, '/api/control/bridge/status'),
        api<{ targets: ControlTarget[] }>(baseUrl, '/api/control/targets'),
      ]);
      setBridge(bridgeRes);
      setTargets(targetsRes.targets || []);
      addLog('info', 'Refreshed Mixology status', `${targetsRes.targets?.length ?? 0} targets`);
    } catch (e) {
      const msg = e instanceof Error ? e.message : String(e);
      setError(msg);
      addLog('error', 'Status refresh failed', msg);
    } finally {
      setBusy(null);
    }
  }, [addLog, baseUrl]);

  useEffect(() => { void refreshStatus(); }, []); // eslint-disable-line react-hooks/exhaustive-deps

  const startPipeline = useCallback(async () => {
    setBusy('pipeline');
    setError(null);
    try {
      if (!audioPath.trim()) {
        throw new Error('audioPath is required by Mixology /api/pipeline/start. Provide a server-accessible audio file path.');
      }
      const payload = {
        profile,
        mode,
        audioPath: audioPath.trim(),
        brief: brief.trim() || undefined,
        referencePath: referencePath.trim() || undefined,
        context: {
          scope,
          master: { lowGain: 0, midGain: 0, highGain: 0, outputGainDb: 0 },
        },
      };
      const started = await api<{ runId?: string; run?: PipelineRun }>(baseUrl, '/api/pipeline/start', {
        method: 'POST', body: JSON.stringify(payload),
      });
      const runId = started.runId || started.run?.runId;
      if (!runId) throw new Error('Pipeline start did not return runId');
      const status = await api<PipelineRun | { run: PipelineRun }>(baseUrl, `/api/pipeline/${runId}`);
      const nextRun = (status as any).run || status;
      setRun(nextRun);
      setPolicy(nextRun?.artifacts?.verify?.policy ?? nextRun?.policy ?? null);
      addLog('info', 'Pipeline started', runId);
    } catch (e) {
      const msg = e instanceof Error ? e.message : String(e);
      setError(msg);
      addLog('error', 'Pipeline start failed', msg);
    } finally {
      setBusy(null);
    }
  }, [addLog, audioPath, baseUrl, brief, mode, profile, referencePath, scope]);

  const runStep = useCallback(async () => {
    if (!run?.runId) return;
    setBusy('step');
    setError(null);
    try {
      const next = await api<any>(baseUrl, `/api/pipeline/${run.runId}/step`, { method: 'POST', body: JSON.stringify({}) });
      const nextRun = next.run || next;
      setRun(nextRun);
      setPolicy(nextRun?.artifacts?.verify?.policy ?? nextRun?.policy ?? policy);
      addLog('info', 'Pipeline step executed', nextRun?.currentStage || 'step');
    } catch (e) {
      const msg = e instanceof Error ? e.message : String(e);
      setError(msg); addLog('error', 'Pipeline step failed', msg);
    } finally { setBusy(null); }
  }, [addLog, baseUrl, policy, run?.runId]);

  const runAll = useCallback(async () => {
    if (!run?.runId) return;
    setBusy('run-all');
    setError(null);
    try {
      const next = await api<any>(baseUrl, `/api/pipeline/${run.runId}/run-all`, { method: 'POST', body: JSON.stringify({}) });
      const nextRun = next.run || next;
      setRun(nextRun);
      setPolicy(nextRun?.artifacts?.verify?.policy ?? nextRun?.policy ?? policy);
      addLog('info', 'Pipeline run-all completed', nextRun?.status || 'done');
    } catch (e) {
      const msg = e instanceof Error ? e.message : String(e);
      setError(msg); addLog('error', 'Pipeline run-all failed', msg);
    } finally { setBusy(null); }
  }, [addLog, baseUrl, policy, run?.runId]);

  const planActions = useCallback(async () => {
    setBusy('plan');
    setError(null);
    try {
      const body = {
        profile,
        mode,
        targets: targets.filter((t) => t.status !== 'unavailable').slice(0, 8).map((t) => t.id),
        master: scope === 'master' ? { lowGain: -1, highGain: 0.5, outputGainDb: -0.5 } : {},
        channels: scope === 'bus' ? [{ bus: 'A', params: { compThresh: -18, satDrive: 2 } }] : [],
      };
      const res = await api<{ actions: ControlAction[]; targets: ControlTarget[] }>(baseUrl, '/api/control/plan', { method: 'POST', body: JSON.stringify(body) });
      setActions(res.actions || []);
      addLog('info', 'Planned control actions', `${res.actions?.length ?? 0} actions`);
    } catch (e) {
      const msg = e instanceof Error ? e.message : String(e);
      setError(msg); addLog('error', 'Plan failed', msg);
    } finally { setBusy(null); }
  }, [addLog, baseUrl, mode, profile, scope, targets]);

  const executeAction = useCallback(async (action: ControlAction, dryRun: boolean) => {
    setBusy(dryRun ? 'dry-run' : 'apply');
    setError(null);
    try {
      const res = await api<any>(baseUrl, '/api/control/execute', {
        method: 'POST',
        body: JSON.stringify({
          action,
          dryRun,
          mode,
          profile,
          userApproved: dryRun ? true : userApproved,
          hasReference: false,
        }),
      });
      if (res.policy) setPolicy(res.policy);
      const blocked = !!res.blocked || res.fallback === 'planned-payload' && !res.ok;
      const kind = dryRun ? 'dry-run' : (blocked ? 'error' : 'apply');
      addLog(kind, `${dryRun ? 'Dry-run' : 'Apply'}: ${action.label}`, res.reason || res.error || (res.ok ? 'ok' : 'blocked'));
      if (!dryRun && res.ok && res.executed) {
        setUserApproved(false);
        addLog('info', 'Apply completed; approval reset', 'Re-approve before next apply');
      }
    } catch (e) {
      const msg = e instanceof Error ? e.message : String(e);
      setError(msg); addLog('error', `${dryRun ? 'Dry-run' : 'Apply'} failed`, msg);
    } finally { setBusy(null); }
  }, [addLog, baseUrl, mode, profile, userApproved]);

  const runAllDryRun = useCallback(async () => {
    for (const a of actions.filter((x) => x.status !== 'blocked')) {
      // eslint-disable-next-line no-await-in-loop
      await executeAction(a, true);
    }
  }, [actions, executeAction]);

  const revertLast = useCallback(async () => {
    if (!run?.runId) { addLog('error', 'Revert unavailable', 'No active pipeline run'); return; }
    setBusy('revert');
    setError(null);
    try {
      const res = await api<any>(baseUrl, `/api/pipeline/${run.runId}/revert`, { method: 'POST', body: JSON.stringify({ userApproved: true }) });
      addLog('revert', 'Revert intent recorded', res?.message || res?.status || 'ok');
      if (res?.rollbackToken) addLog('info', 'Rollback token', String(res.rollbackToken));
    } catch (e) {
      const msg = e instanceof Error ? e.message : String(e);
      addLog('error', 'Revert failed/unavailable', msg);
      setError(msg);
    } finally {
      setBusy(null);
    }
  }, [addLog, baseUrl, run?.runId]);

  const exportReport = useCallback(() => {
    const report = {
      exportedAt: new Date().toISOString(),
      baseUrl,
      mode,
      profile,
      scope,
      audioPath: audioPath || null,
      brief: brief || null,
      referencePath: referencePath || null,
      bridge,
      policy,
      run,
      actions,
      log,
    };
    const blob = new Blob([JSON.stringify(report, null, 2)], { type: 'application/json' });
    const url = URL.createObjectURL(blob);
    const a = document.createElement('a');
    a.href = url;
    a.download = `mixology-report-${run?.runId || 'session'}.json`;
    a.click();
    URL.revokeObjectURL(url);
    addLog('info', 'Exported Mixology report', a.download);
  }, [actions, addLog, audioPath, baseUrl, brief, bridge, log, mode, policy, profile, referencePath, run, scope]);

  const bridgeConnected = !!bridge?.health?.ok;
  const mappedTargets = useMemo(() => targets.filter((t) => /param-map/i.test(t.notes || '') || t.capabilities.includes('param-map')), [targets]);
  const blockedTargets = useMemo(() => targets.filter((t) => t.status === 'unavailable' || t.status === 'blocked'), [targets]);

  return (
    <div className="flex h-full min-h-0 flex-col gap-3 overflow-hidden">
      <div className="flex flex-wrap items-center justify-between gap-2">
        <div>
          <div className="font-mono-tech text-[12px] uppercase tracking-[0.16em] text-[var(--mpc-accent)]">Mixology</div>
          <div className="text-[11px] text-[var(--mpc-faint)]">Plan, gate, and apply control actions.</div>
        </div>
        <div className="flex flex-wrap items-center gap-2">
          <StatusBadge label={bridgeConnected ? 'bridge-connected' : 'bridge-offline'} />
          <StatusBadge label={`${mappedTargets.length} mapped`} />
          <StatusBadge label={`${blockedTargets.length} blocked`} />
          <button type="button" className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px]" onClick={() => void refreshStatus()} disabled={busy === 'status'}>
            {busy === 'status' ? 'Refreshing…' : 'Refresh'}
          </button>
        </div>
      </div>

      {error && <div className="rounded border border-[rgba(255,120,120,0.35)] bg-[rgba(80,20,20,0.2)] px-2 py-1 text-[11px] text-[var(--mpc-danger)]">{error}</div>}

      <div className="grid min-h-0 flex-1 gap-3 xl:grid-cols-[360px_minmax(0,1fr)]">
        <div className="flex min-h-0 flex-col gap-3 overflow-auto pr-1">
          <details className="rounded border border-[rgba(255,255,255,0.08)] bg-[rgba(0,0,0,0.12)] p-3">
            <summary className="cursor-pointer font-mono-tech text-[10px] uppercase tracking-[0.12em] text-[var(--mpc-faint)]">Connection</summary>
            <div className="mt-2 space-y-2">
              <label className="block text-[10px] text-[var(--mpc-faint)]">Mixology Server
                <input className="mt-1 w-full rounded border border-[rgba(255,255,255,0.12)] bg-black/20 px-2 py-1 font-mono-tech text-[11px] text-[var(--mpc-text)]" value={baseUrl} onChange={(e) => saveBaseUrl(e.target.value)} />
              </label>
              <div className="grid grid-cols-2 gap-2">
                <label className="text-[10px] text-[var(--mpc-faint)]">Mode
                  <select className="mt-1 w-full rounded border border-[rgba(255,255,255,0.12)] bg-black/20 px-2 py-1 font-mono-tech text-[11px]" value={mode} onChange={(e) => setMode(e.target.value as Mode)}>
                    <option value="assistant">assistant</option>
                    <option value="auto">auto</option>
                  </select>
                </label>
                <label className="text-[10px] text-[var(--mpc-faint)]">Profile
                  <select className="mt-1 w-full rounded border border-[rgba(255,255,255,0.12)] bg-black/20 px-2 py-1 font-mono-tech text-[11px]" value={profile} onChange={(e) => setProfile(e.target.value as Profile)}>
                    <option value="mix_master">mix/master</option>
                    <option value="sound_design">sound design</option>
                  </select>
                </label>
              </div>
            </div>
          </details>

          <details className="rounded border border-[rgba(255,255,255,0.08)] bg-[rgba(0,0,0,0.12)] p-3">
            <summary className="cursor-pointer font-mono-tech text-[10px] uppercase tracking-[0.12em] text-[var(--mpc-faint)]">Scope</summary>
            <div className="mt-2 space-y-2">
              <label className="block text-[10px] text-[var(--mpc-faint)]">Scope
                <select className="mt-1 w-full rounded border border-[rgba(255,255,255,0.12)] bg-black/20 px-2 py-1 font-mono-tech text-[11px]" value={scope} onChange={(e) => setScope(e.target.value as any)}>
                  <option value="selection">selection</option>
                  <option value="bus">bus</option>
                  <option value="master">master</option>
                </select>
              </label>
              <label className="block text-[10px] text-[var(--mpc-faint)]">Audio Path
                <input className="mt-1 w-full rounded border border-[rgba(255,255,255,0.12)] bg-black/20 px-2 py-1 font-mono-tech text-[11px] text-[var(--mpc-text)]" value={audioPath} onChange={(e) => setAudioPath(e.target.value)} placeholder="C:\path\to\mix.wav" />
              </label>
              <label className="block text-[10px] text-[var(--mpc-faint)]">Brief
                <input className="mt-1 w-full rounded border border-[rgba(255,255,255,0.12)] bg-black/20 px-2 py-1 font-mono-tech text-[11px] text-[var(--mpc-text)]" value={brief} onChange={(e) => setBrief(e.target.value)} placeholder="Warm, punchy..." />
              </label>
              <label className="block text-[10px] text-[var(--mpc-faint)]">Reference Path
                <input className="mt-1 w-full rounded border border-[rgba(255,255,255,0.12)] bg-black/20 px-2 py-1 font-mono-tech text-[11px] text-[var(--mpc-text)]" value={referencePath} onChange={(e) => setReferencePath(e.target.value)} placeholder="Optional" />
              </label>
            </div>
          </details>

          <details className="rounded border border-[rgba(255,255,255,0.08)] bg-[rgba(0,0,0,0.12)] p-3">
            <summary className="cursor-pointer font-mono-tech text-[10px] uppercase tracking-[0.12em] text-[var(--mpc-faint)]">Policy</summary>
            <div className="mt-2">
              <label className="flex items-center gap-2 text-[11px] text-[var(--mpc-text)]">
                <input type="checkbox" checked={userApproved} onChange={(e) => setUserApproved(e.target.checked)} />
                Approve bounded apply
              </label>
              {policy && (
                <div className="mt-2 rounded border border-[rgba(255,255,255,0.08)] p-2 text-[10px]">
                  <div className="mb-1 flex flex-wrap gap-1"><StatusBadge label={`risk:${policy.risk || 'unknown'}`} /><StatusBadge label={`${Math.round((policy.confidence || 0) * 100)}%`} /><StatusBadge label={policy.canAutoApply ? 'auto' : 'gated'} /></div>
                  <div className="text-[var(--mpc-faint)]">{Array.isArray(policy.reasons) ? policy.reasons.join(' ') : ''}</div>
                </div>
              )}
            </div>
          </details>

          <Show section="mixology.pipeline">
          <details className="rounded border border-[rgba(255,255,255,0.08)] bg-[rgba(0,0,0,0.12)] p-3">
            <summary className="mb-2 cursor-pointer font-mono-tech text-[10px] uppercase tracking-[0.12em] text-[var(--mpc-faint)]">Pipeline</summary>
            <div className="flex flex-wrap gap-2">
              <button type="button" className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px]" onClick={() => void startPipeline()} disabled={!!busy}>Start</button>
              <button type="button" className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px]" onClick={() => void runStep()} disabled={!!busy || !run?.runId}>Step</button>
              <button type="button" className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px]" onClick={() => void runAll()} disabled={!!busy || !run?.runId}>Run All</button>
              <button type="button" className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px]" onClick={() => void planActions()} disabled={!!busy}>Plan Actions</button>
              <button type="button" className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px]" onClick={() => void revertLast()} disabled={!!busy || !run?.runId}>Revert</button>
              <button type="button" className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px]" onClick={exportReport} disabled={!!busy}>Export Report</button>
            </div>
            {run && (
              <div className="mt-2 text-[10px] text-[var(--mpc-faint)]">
                <div>run <span className="font-mono-tech text-[var(--mpc-text)]">{run.runId}</span></div>
                <div>status {run.status} · stage {run.currentStage || 'n/a'} · safeToApply {String(!!run.safeToApply)}</div>
                <div className="mt-1 flex flex-wrap gap-1">{(run.stages || []).map((s) => <StatusBadge key={s.id} label={`${s.id}:${s.status}`} />)}</div>
                {Array.isArray(run.artifacts?.verify?.issues) && run.artifacts.verify.issues.length > 0 && (
                  <div className="mt-2 rounded border border-[rgba(255,200,120,0.25)] p-2 text-[var(--mpc-warn)]">
                    <div className="font-mono-tech uppercase tracking-[0.08em]">Verify Issues</div>
                    {run.artifacts.verify.issues.slice(0, 6).map((issue: any, i: number) => <div key={i}>- {String(issue?.message || issue)}</div>)}
                  </div>
                )}
                {run.artifacts?.apply?.rollback?.token && (
                  <div className="mt-2 text-[var(--mpc-faint)]">rollback token <span className="font-mono-tech text-[var(--mpc-text)]">{String(run.artifacts.apply.rollback.token)}</span></div>
                )}
                {run.artifacts?.verify?.policy && (
                  <div className="mt-2 text-[var(--mpc-faint)]">policy: {String(run.artifacts.verify.policy.decision || run.artifacts.verify.policy.status || (run.artifacts.verify.policy.canAutoApply ? 'auto-allowed' : 'gated'))}</div>
                )}
              </div>
            )}
          </details>
          </Show>

          <Show section="mixology.targets">
          <details className="rounded border border-[rgba(255,255,255,0.08)] bg-[rgba(0,0,0,0.12)] p-3">
            <summary className="mb-2 cursor-pointer font-mono-tech text-[10px] uppercase tracking-[0.12em] text-[var(--mpc-faint)]">Targets</summary>
            <div className="max-h-56 overflow-auto text-[10px]">
              {targets.length === 0 ? <div className="text-[var(--mpc-faint)]">No targets loaded.</div> : targets.slice(0, 30).map((t) => {
                const mapped = /param-map/i.test(t.notes || '') || t.capabilities.includes('param-map');
                const loaded = /loaded/i.test(t.notes || '') || t.status === 'loaded';
                const blockedReason = t.status === 'unavailable' || t.status === 'blocked' ? (t.notes || t.status) : null;
                const readiness = blockedReason ? 'blocked' : (mapped && bridgeConnected && loaded ? 'ready' : mapped ? 'mapped' : 'planned');
                return (
                  <details key={t.id} className="mb-1 border-b border-[rgba(255,255,255,0.04)] pb-1">
                    <summary className="flex cursor-pointer items-center justify-between gap-2">
                      <span className="min-w-0 truncate text-[var(--mpc-text)]">{t.name}</span>
                      <StatusBadge label={readiness} />
                    </summary>
                    <div className="mt-1 flex flex-wrap gap-1"><StatusBadge label={loaded ? 'loaded' : 'not-loaded'} /><StatusBadge label={mapped ? 'mapped' : 'unmapped'} /><StatusBadge label={bridgeConnected ? 'bridge-ok' : 'no-bridge'} /></div>
                    {blockedReason && <div className="mt-0.5 truncate text-[9px] text-[var(--mpc-warn)]">{blockedReason}</div>}
                  </details>
                );
              })}
            </div>
          </details>
          </Show>
        </div>

        <div className="flex min-h-0 flex-col gap-3 overflow-hidden">
          <details open className="min-h-0 flex-1 overflow-auto rounded border border-[rgba(255,255,255,0.08)] bg-[rgba(0,0,0,0.12)] p-3">
            <summary className="mb-2 flex cursor-pointer items-center justify-between gap-2">
              <span className="font-mono-tech text-[10px] uppercase tracking-[0.12em] text-[var(--mpc-faint)]">Action Review / Apply</span>
              <button type="button" className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px]" onClick={(e) => { e.preventDefault(); void runAllDryRun(); }} disabled={!!busy || actions.length === 0}>Dry-run all</button>
            </summary>
            <div className="text-[10px] text-[var(--mpc-faint)] mb-2">Dry-run has no mutation. Apply requires approval and policy gate; unsafe/unsupported targets degrade to planned/blocked.</div>
            <div className="space-y-2">
              {actions.length === 0 ? <div className="text-[11px] text-[var(--mpc-faint)]">No actions planned yet.</div> : actions.map((a, idx) => (
                <div key={`${a.targetId}-${a.type}-${idx}`} className="rounded border border-[rgba(255,255,255,0.07)] p-2">
                  <div className="flex flex-wrap items-center justify-between gap-2">
                    <div className="min-w-0">
                      <div className="text-[11px] text-[var(--mpc-text)]">{a.label}</div>
                      <div className="font-mono-tech text-[9px] text-[var(--mpc-faint)]">{a.targetId} · {a.protocol} · {a.type}</div>
                    </div>
                    <div className="flex items-center gap-1"><StatusBadge label={a.status} /></div>
                  </div>
                  {a.reason && <div className="mt-1 text-[10px] text-[var(--mpc-warn)]">{a.reason}</div>}
                  {a.payload && (
                    <details className="mt-1 text-[10px] text-[var(--mpc-faint)]">
                      <summary className="cursor-pointer font-mono-tech uppercase tracking-[0.08em]">Payload / dry-run diff</summary>
                      <pre className="mt-1 max-h-32 overflow-auto whitespace-pre-wrap break-all rounded border border-[rgba(255,255,255,0.06)] bg-black/20 p-2">{JSON.stringify(a.payload, null, 2)}</pre>
                    </details>
                  )}
                  <div className="mt-2 flex flex-wrap gap-2">
                    <button type="button" className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px]" disabled={!!busy || a.status === 'blocked'} onClick={() => void executeAction(a, true)}>Dry-run</button>
                    <button type="button" className="hardware-btn rounded px-2 py-1 font-mono-tech text-[10px]" disabled={!!busy || a.status === 'blocked' || (!userApproved && mode !== 'auto')} onClick={() => void executeAction(a, false)}>Approve & Apply</button>
                  </div>
                </div>
              ))}
            </div>
          </details>

          <Show section="mixology.audit">
          <details className="max-h-48 overflow-auto rounded border border-[rgba(255,255,255,0.08)] bg-[rgba(0,0,0,0.12)] p-3">
            <summary className="mb-2 cursor-pointer font-mono-tech text-[10px] uppercase tracking-[0.12em] text-[var(--mpc-faint)]">Audit / Revert Log</summary>
            {log.length === 0 ? <div className="text-[11px] text-[var(--mpc-faint)]">No actions yet.</div> : (
              <div className="space-y-1 text-[10px]">
                {log.map((e) => (
                  <div key={e.id} className="flex gap-2 border-b border-[rgba(255,255,255,0.04)] pb-1">
                    <span className="shrink-0 font-mono-tech text-[var(--mpc-faint)]">{e.at}</span>
                    <StatusBadge label={e.kind} />
                    <span className="text-[var(--mpc-text)]">{e.label}</span>
                    {e.detail && <span className="truncate text-[var(--mpc-faint)]">— {e.detail}</span>}
                  </div>
                ))}
              </div>
            )}
            <div className="mt-2 text-[10px] text-[var(--mpc-faint)]">Revert token/audit persistence is handled by host bridge/pipeline execution when available; this panel surfaces execution outcomes and policy gates.</div>
          </details>
          </Show>
        </div>
      </div>
    </div>
  );
}