// @vitest-environment jsdom
import { cleanup, fireEvent, render, screen, waitFor } from '@testing-library/react';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';

vi.mock('../hooks/useEngine', () => ({
  engineActions: new Proxy({}, { get: () => vi.fn() }),
}));

import { MixologyWorkspace } from './MixologyWorkspace';
import { applyPreset, resetPreferences, setSectionVisible } from '../lib/preferences';

type Reply = { body?: unknown; ok?: boolean; status?: number; text?: string; error?: Error };
type Route = Reply | ((init?: RequestInit) => Reply);

let calls: { url: string; init?: RequestInit }[] = [];
let routes: Record<string, Route> = {};

const TARGETS = [
  {
    id: 't1',
    name: 'Channel Strip A',
    category: 'mixer',
    protocol: 'bridge',
    status: 'ok',
    capabilities: ['param-map'],
    notes: 'loaded via param-map',
  },
  {
    id: 't2',
    name: 'Bus Comp',
    category: 'bus',
    protocol: 'bridge',
    status: 'unavailable',
    capabilities: [],
    notes: 'missing plugin',
  },
  {
    id: 't3',
    name: 'Master EQ',
    category: 'master',
    protocol: 'osc',
    status: 'loaded',
    capabilities: ['param-map'],
  },
];

const READY_ACTION = {
  type: 'set-gain',
  targetId: 't1',
  protocol: 'bridge',
  label: 'Set gain',
  payload: { gainDb: -1 },
  status: 'ready',
};

const BLOCKED_ACTION = {
  type: 'mute',
  targetId: 't2',
  protocol: 'bridge',
  label: 'Mute bus',
  status: 'blocked',
  reason: 'target unavailable',
};

const RUN = {
  runId: 'run-9',
  profile: 'mix_master',
  mode: 'assistant',
  status: 'running',
  currentStage: 'analyze',
  safeToApply: false,
  stages: [
    { id: 'analyze', status: 'ok' },
    { id: 'verify', status: 'planned' },
  ],
  artifacts: {
    verify: {
      policy: {
        risk: 'low',
        confidence: 0.8,
        canAutoApply: false,
        reasons: ['needs approval'],
      },
      issues: [{ message: 'low headroom' }, 'clipping risk'],
    },
    apply: { rollback: { token: 'tok-0' } },
  },
};

function defaultRoutes(): Record<string, Route> {
  return {
    '/api/control/bridge/status': {
      body: {
        enabled: true,
        configured: true,
        health: { ok: true, name: 'Mixology', version: '1.2', loadedPlugins: 3 },
      },
    },
    '/api/control/targets': { body: { targets: TARGETS } },
  };
}

function responseFor(reply: Reply): Response {
  if (reply.error) throw reply.error;
  const text = reply.text ?? JSON.stringify(reply.body ?? null);
  return {
    ok: reply.ok ?? true,
    status: reply.status ?? 200,
    text: async () => text,
  } as unknown as Response;
}

function installFetch(): void {
  vi.stubGlobal(
    'fetch',
    vi.fn(async (url: string, init?: RequestInit) => {
      calls.push({ url, init });
      const key = Object.keys(routes).find((route) => url.includes(route));
      const entry = key ? routes[key] : { body: { targets: [] } };
      const reply = typeof entry === 'function' ? entry(init) : entry;
      return responseFor(reply);
    }),
  );
}

function callsTo(fragment: string) {
  return calls.filter((call) => call.url.includes(fragment));
}

function bodyOf(call: { init?: RequestInit } | undefined): Record<string, unknown> {
  return call?.init?.body ? (JSON.parse(String(call.init.body)) as Record<string, unknown>) : {};
}

function stubBlobUrls() {
  if (typeof URL.createObjectURL !== 'function') {
    Object.defineProperty(URL, 'createObjectURL', { configurable: true, writable: true, value: () => '' });
  }
  if (typeof URL.revokeObjectURL !== 'function') {
    Object.defineProperty(URL, 'revokeObjectURL', { configurable: true, writable: true, value: () => {} });
  }
  const create = vi.spyOn(URL, 'createObjectURL').mockReturnValue('blob:mock');
  const revoke = vi.spyOn(URL, 'revokeObjectURL').mockImplementation(() => {});
  return { create, revoke };
}

function stubAnchorClicks() {
  const anchors: HTMLAnchorElement[] = [];
  const createElement = document.createElement.bind(document);
  vi.spyOn(document, 'createElement').mockImplementation(((
    tag: string,
    options?: ElementCreationOptions,
  ) => {
    const element = createElement(tag, options);
    if (tag === 'a') anchors.push(element as HTMLAnchorElement);
    return element;
  }) as typeof document.createElement);
  vi.spyOn(HTMLAnchorElement.prototype, 'click').mockImplementation(() => {});
  return anchors;
}

async function renderWorkspace() {
  render(<MixologyWorkspace />);
  await waitFor(() => expect(calls.length).toBeGreaterThanOrEqual(2));
  // The mount refresh disables every toolbar control until it settles, so wait
  // for that idle state; otherwise a click can land on a disabled button and
  // silently do nothing while the test waits on the text it would produce.
  await waitFor(() =>
    expect((screen.getByRole('button', { name: /refresh/i }) as HTMLButtonElement).disabled).toBe(false),
  );
}

beforeEach(() => {
  localStorage.clear();
  applyPreset('advanced');
  calls = [];
  routes = defaultRoutes();
  installFetch();
});

afterEach(() => {
  cleanup();
  vi.unstubAllGlobals();
  localStorage.clear();
  resetPreferences();
});

describe('MixologyWorkspace status', () => {
  it('renders the header and refreshes bridge health and targets', async () => {
    await renderWorkspace();
    expect(screen.getAllByText('Mixology').length).toBeGreaterThan(0);
    expect(screen.getByText('bridge-connected')).toBeTruthy();
    expect(screen.getByText('2 mapped')).toBeTruthy();
    expect(screen.getByText('1 blocked')).toBeTruthy();
    expect(screen.getByText('Channel Strip A')).toBeTruthy();
    expect(screen.getByText('Bus Comp')).toBeTruthy();
    expect(screen.getByText('missing plugin')).toBeTruthy();
    expect(screen.getByText(/Refreshed Mixology status/)).toBeTruthy();
    expect(screen.getByText(/3 targets/)).toBeTruthy();

    // Per-target readiness badges are rendered from capabilities/notes/status.
    expect(screen.getAllByText('ready').length).toBe(2);
    expect(screen.getByText('blocked')).toBeTruthy();
    expect(screen.getByRole('button', { name: /refresh/i })).toBeTruthy();
  });

  it('refreshes again on click without crashing', async () => {
    await renderWorkspace();
    fireEvent.click(screen.getByRole('button', { name: /refresh/i }));
    await waitFor(() => expect(callsTo('/api/control/bridge/status')).toHaveLength(2));
    expect(screen.getAllByText(/Refreshed Mixology status/)).toHaveLength(2);
  });

  it('shows a bridge error and an offline badge when refresh fails', async () => {
    routes['/api/control/bridge/status'] = {
      ok: false,
      status: 503,
      body: { error: 'bridge unreachable' },
    };
    render(<MixologyWorkspace />);
    expect(await screen.findByText('bridge unreachable')).toBeTruthy();
    expect(screen.getByText('bridge-offline')).toBeTruthy();
    expect(screen.getByText(/Status refresh failed/)).toBeTruthy();
    expect(screen.getByText('0 mapped')).toBeTruthy();
  });

  it('reports a plain HTTP error when the server sends no JSON', async () => {
    routes['/api/control/bridge/status'] = { ok: false, status: 500, text: 'boom' };
    render(<MixologyWorkspace />);
    expect(await screen.findByText('HTTP 500')).toBeTruthy();
    expect(screen.getByText(/Status refresh failed/)).toBeTruthy();
  });

  it('persists the server URL and editing the connection controls', async () => {
    await renderWorkspace();
    const server = screen.getByLabelText('Mixology Server') as HTMLInputElement;
    expect(server.value).toBe('http://127.0.0.1:3000');
    fireEvent.change(server, { target: { value: 'http://10.0.0.2:9000' } });
    expect(localStorage.getItem('tune.mixology.baseUrl')).toBe('http://10.0.0.2:9000');

    fireEvent.change(screen.getByLabelText('Mode'), { target: { value: 'auto' } });
    fireEvent.change(screen.getByLabelText('Profile'), { target: { value: 'sound_design' } });
    fireEvent.change(screen.getByLabelText('Scope'), { target: { value: 'bus' } });
    expect((screen.getByLabelText('Mode') as HTMLSelectElement).value).toBe('auto');
    expect((screen.getByLabelText('Profile') as HTMLSelectElement).value).toBe('sound_design');
    expect((screen.getByLabelText('Scope') as HTMLSelectElement).value).toBe('bus');

    fireEvent.change(screen.getByLabelText('Audio Path'), { target: { value: 'C:/mix.wav' } });
    fireEvent.change(screen.getByLabelText('Brief'), { target: { value: 'warm and punchy' } });
    fireEvent.change(screen.getByLabelText('Reference Path'), { target: { value: 'D:/ref.wav' } });
    expect((screen.getByLabelText('Audio Path') as HTMLInputElement).value).toBe('C:/mix.wav');
    expect((screen.getByLabelText('Brief') as HTMLInputElement).value).toBe('warm and punchy');

    fireEvent.click(screen.getByRole('button', { name: /refresh/i }));
    await waitFor(() => expect(callsTo('/api/control/bridge/status')).toHaveLength(2));
    expect(callsTo('http://10.0.0.2:9000/api/control/bridge/status')).toHaveLength(1);
  });

  it('starts reading a stored server URL on mount', async () => {
    localStorage.setItem('tune.mixology.baseUrl', 'http://studio:5000');
    await renderWorkspace();
    expect((screen.getByLabelText('Mixology Server') as HTMLInputElement).value).toBe(
      'http://studio:5000',
    );
    expect(callsTo('http://studio:5000/api/control/targets')).toHaveLength(1);
  });
});

describe('MixologyWorkspace pipeline', () => {
  function pipelineRoutes(run: Record<string, unknown> = RUN): void {
    routes = {
      ...defaultRoutes(),
      '/api/pipeline/start': { body: { runId: 'run-9' } },
      '/api/pipeline/run-9/step': {
        body: { run: { ...run, status: 'stepped', currentStage: 'verify' } },
      },
      '/api/pipeline/run-9/run-all': {
        body: { run: { ...run, status: 'done', currentStage: 'apply' } },
      },
      '/api/pipeline/run-9/revert': {
        body: { message: 'reverted', rollbackToken: 'tok-1' },
      },
      '/api/pipeline/run-9': { body: { run } },
    };
  }

  it('requires an audio path before starting', async () => {
    pipelineRoutes();
    await renderWorkspace();
    fireEvent.click(screen.getByRole('button', { name: 'Start' }));
    expect(
      (await screen.findAllByText(/audioPath is required by Mixology/)).length,
    ).toBeGreaterThan(0);
    expect(callsTo('/api/pipeline/start')).toHaveLength(0);
  });

  it('starts a pipeline and renders the run, stages and policy', async () => {
    pipelineRoutes();
    await renderWorkspace();
    fireEvent.change(screen.getByLabelText('Audio Path'), { target: { value: 'C:/mix.wav' } });
    fireEvent.change(screen.getByLabelText('Brief'), { target: { value: 'warm' } });
    fireEvent.click(screen.getByRole('button', { name: 'Start' }));

    expect(await screen.findByText('run-9')).toBeTruthy();
    const start = callsTo('/api/pipeline/start')[0];
    expect(start.init?.method).toBe('POST');
    expect(bodyOf(start)).toMatchObject({
      profile: 'mix_master',
      mode: 'assistant',
      audioPath: 'C:/mix.wav',
      brief: 'warm',
      context: { scope: 'master' },
    });

    expect(screen.getByText(/status running/)).toBeTruthy();
    expect(screen.getByText('analyze:ok')).toBeTruthy();
    expect(screen.getByText('verify:planned')).toBeTruthy();
    expect(screen.getByText(/risk:low/)).toBeTruthy();
    expect(screen.getByText('80%')).toBeTruthy();
    expect(screen.getByText('gated')).toBeTruthy();
    expect(screen.getByText('needs approval')).toBeTruthy();
    expect(screen.getByText(/low headroom/)).toBeTruthy();
    expect(screen.getByText(/clipping risk/)).toBeTruthy();
    expect(screen.getByText(/rollback token/)).toBeTruthy();
    expect(screen.getByText(/tok-0/)).toBeTruthy();
    expect(screen.getByText(/policy: gated/)).toBeTruthy();
  });

  it('steps and runs all only once a run exists', async () => {
    pipelineRoutes();
    await renderWorkspace();
    expect((screen.getByRole('button', { name: 'Step' }) as HTMLButtonElement).disabled).toBe(true);
    expect((screen.getByRole('button', { name: 'Run All' }) as HTMLButtonElement).disabled).toBe(true);
    expect((screen.getByRole('button', { name: 'Revert' }) as HTMLButtonElement).disabled).toBe(true);

    fireEvent.change(screen.getByLabelText('Audio Path'), { target: { value: 'C:/mix.wav' } });
    fireEvent.click(screen.getByRole('button', { name: 'Start' }));
    await screen.findByText('run-9');

    fireEvent.click(screen.getByRole('button', { name: 'Step' }));
    expect(await screen.findByText(/status stepped/)).toBeTruthy();
    expect(callsTo('/api/pipeline/run-9/step')).toHaveLength(1);

    fireEvent.click(screen.getByRole('button', { name: 'Run All' }));
    expect(await screen.findByText(/status done/)).toBeTruthy();
    expect(callsTo('/api/pipeline/run-9/run-all')).toHaveLength(1);
  });

  it('surfaces start failures from the server', async () => {
    routes['/api/pipeline/start'] = { ok: false, status: 502, body: { error: 'server down' } };
    await renderWorkspace();
    fireEvent.change(screen.getByLabelText('Audio Path'), { target: { value: 'C:/mix.wav' } });
    fireEvent.click(screen.getByRole('button', { name: 'Start' }));
    expect(await screen.findByText('server down')).toBeTruthy();
    expect(screen.getByText(/Pipeline start failed/)).toBeTruthy();
  });

  it('rejects a start response without a runId', async () => {
    routes['/api/pipeline/start'] = { body: {} };
    await renderWorkspace();
    fireEvent.change(screen.getByLabelText('Audio Path'), { target: { value: 'C:/mix.wav' } });
    fireEvent.click(screen.getByRole('button', { name: 'Start' }));
    expect(await screen.findByText('Pipeline start did not return runId')).toBeTruthy();
  });

  it('records a revert intent with its rollback token', async () => {
    pipelineRoutes();
    await renderWorkspace();
    fireEvent.change(screen.getByLabelText('Audio Path'), { target: { value: 'C:/mix.wav' } });
    fireEvent.click(screen.getByRole('button', { name: 'Start' }));
    await screen.findByText('run-9');

    fireEvent.click(screen.getByRole('button', { name: 'Revert' }));
    expect(await screen.findByText('Revert intent recorded')).toBeTruthy();
    expect(screen.getByText('Rollback token')).toBeTruthy();
    expect(screen.getByText(/tok-1/)).toBeTruthy();
  });

  it('reports revert failures and a missing run', async () => {
    pipelineRoutes();
    routes['/api/pipeline/run-9/revert'] = { ok: false, status: 500, body: { error: 'no rollback' } };
    await renderWorkspace();
    fireEvent.change(screen.getByLabelText('Audio Path'), { target: { value: 'C:/mix.wav' } });
    fireEvent.click(screen.getByRole('button', { name: 'Start' }));
    await screen.findByText('run-9');

    fireEvent.click(screen.getByRole('button', { name: 'Revert' }));
    expect(await screen.findByText('no rollback')).toBeTruthy();
    expect(screen.getByText(/Revert failed\/unavailable/)).toBeTruthy();
  });

  it('runs all pipeline stages and shows step errors', async () => {
    pipelineRoutes();
    routes['/api/pipeline/run-9/step'] = { ok: false, status: 500, body: { error: 'step failed' } };
    await renderWorkspace();
    fireEvent.change(screen.getByLabelText('Audio Path'), { target: { value: 'C:/mix.wav' } });
    fireEvent.click(screen.getByRole('button', { name: 'Start' }));
    await screen.findByText('run-9');

    fireEvent.click(screen.getByRole('button', { name: 'Step' }));
    expect(await screen.findByText('step failed')).toBeTruthy();

    fireEvent.click(screen.getByRole('button', { name: 'Run All' }));
    await waitFor(() => expect(callsTo('/api/pipeline/run-9/run-all')).toHaveLength(1));
  });
});

describe('MixologyWorkspace action review', () => {
  function actionRoutes(executeReply?: (init?: RequestInit) => Reply): void {
    routes = {
      ...defaultRoutes(),
      '/api/control/plan': { body: { actions: [READY_ACTION, BLOCKED_ACTION] } },
      '/api/control/execute':
        executeReply ??
        ((init) => {
          const body = init?.body ? JSON.parse(String(init.body)) : {};
          return {
            body: {
              ok: true,
              executed: !body.dryRun,
              policy: { risk: 'medium', confidence: 0.5, canAutoApply: true, reasons: ['ok'] },
            },
          };
        }),
    };
  }

  it('plans actions and shows blocked payloads', async () => {
    actionRoutes();
    await renderWorkspace();
    expect(screen.getByText('No actions planned yet.')).toBeTruthy();

    fireEvent.click(screen.getByRole('button', { name: 'Plan Actions' }));
    expect(await screen.findByText('Set gain')).toBeTruthy();
    expect(screen.getByText('Mute bus')).toBeTruthy();
    expect(screen.getByText('target unavailable')).toBeTruthy();
    expect(screen.getByText('Payload / dry-run diff')).toBeTruthy();

    const planCall = callsTo('/api/control/plan')[0];
    expect(bodyOf(planCall)).toMatchObject({
      profile: 'mix_master',
      mode: 'assistant',
      targets: ['t1', 't3'],
      master: { lowGain: -1, highGain: 0.5, outputGainDb: -0.5 },
    });

    const applyButtons = screen.getAllByRole('button', { name: 'Approve & Apply' });
    expect((applyButtons[0] as HTMLButtonElement).disabled).toBe(true);
    expect((applyButtons[1] as HTMLButtonElement).disabled).toBe(true);
    const dryRunButtons = screen.getAllByRole('button', { name: 'Dry-run' });
    expect((dryRunButtons[0] as HTMLButtonElement).disabled).toBe(false);
    expect((dryRunButtons[1] as HTMLButtonElement).disabled).toBe(true);
  });

  it('dry-runs every actionable item and one action at a time', async () => {
    actionRoutes();
    await renderWorkspace();
    fireEvent.click(screen.getByRole('button', { name: 'Plan Actions' }));
    await screen.findByText('Set gain');

    fireEvent.click(screen.getByRole('button', { name: 'Dry-run all' }));
    await waitFor(() => expect(callsTo('/api/control/execute')).toHaveLength(1));
    expect(bodyOf(callsTo('/api/control/execute')[0])).toMatchObject({
      dryRun: true,
      mode: 'assistant',
      profile: 'mix_master',
      userApproved: true,
      action: { label: 'Set gain' },
    });
    expect(await screen.findByText(/Dry-run: Set gain/)).toBeTruthy();

    // The run-all loop keeps busy set between actions, which disables the
    // per-action button; wait for it rather than racing the request.
    const perActionDryRun = screen.getAllByRole('button', { name: 'Dry-run' })[0] as HTMLButtonElement;
    await waitFor(() => expect(perActionDryRun.disabled).toBe(false));
    fireEvent.click(perActionDryRun);
    await waitFor(() => expect(callsTo('/api/control/execute')).toHaveLength(2));
  });

  it('requires approval before applying and resets it after a successful apply', async () => {
    actionRoutes();
    await renderWorkspace();
    fireEvent.click(screen.getByRole('button', { name: 'Plan Actions' }));
    await screen.findByText('Set gain');

    const approval = screen.getByLabelText('Approve bounded apply') as HTMLInputElement;
    expect(approval.checked).toBe(false);
    fireEvent.click(approval);
    expect(approval.checked).toBe(true);

    fireEvent.click(screen.getAllByRole('button', { name: 'Approve & Apply' })[0]);
    expect(await screen.findByText('Apply completed; approval reset')).toBeTruthy();
    const applyCall = callsTo('/api/control/execute')[0];
    expect(bodyOf(applyCall)).toMatchObject({ dryRun: false, userApproved: true });
    expect((screen.getByLabelText('Approve bounded apply') as HTMLInputElement).checked).toBe(false);
    expect(screen.getByText(/risk:medium/)).toBeTruthy();
    expect(screen.getByText('50%')).toBeTruthy();
  });

  it('logs a blocked apply when the server degrades to a planned payload', async () => {
    actionRoutes(() => ({
      body: { ok: false, fallback: 'planned-payload', reason: 'unsupported target' },
    }));
    await renderWorkspace();
    fireEvent.click(screen.getByRole('button', { name: 'Plan Actions' }));
    await screen.findByText('Set gain');
    fireEvent.click(screen.getByLabelText('Approve bounded apply'));
    fireEvent.click(screen.getAllByRole('button', { name: 'Approve & Apply' })[0]);
    expect(await screen.findByText(/unsupported target/)).toBeTruthy();
    expect(screen.getByText(/Apply: Set gain/)).toBeTruthy();
  });

  it('reports apply failures', async () => {
    actionRoutes(() => ({ error: new Error('host refused') }));
    await renderWorkspace();
    fireEvent.click(screen.getByRole('button', { name: 'Plan Actions' }));
    await screen.findByText('Set gain');
    fireEvent.click(screen.getByLabelText('Approve bounded apply'));
    fireEvent.click(screen.getAllByRole('button', { name: 'Approve & Apply' })[0]);
    expect(await screen.findByText('host refused')).toBeTruthy();
    expect(screen.getByText(/Apply failed/)).toBeTruthy();
  });

  it('allows auto mode to apply without an explicit approval', async () => {
    actionRoutes();
    await renderWorkspace();
    fireEvent.change(screen.getByLabelText('Mode'), { target: { value: 'auto' } });
    fireEvent.click(screen.getByRole('button', { name: 'Plan Actions' }));
    await screen.findByText('Set gain');
    expect((screen.getAllByRole('button', { name: 'Approve & Apply' })[0] as HTMLButtonElement).disabled).toBe(
      false,
    );
  });

  it('exports the session report', async () => {
    const { create, revoke } = stubBlobUrls();
    const anchors = stubAnchorClicks();
    await renderWorkspace();
    fireEvent.click(screen.getByRole('button', { name: 'Export Report' }));
    await waitFor(() => expect(create).toHaveBeenCalledTimes(1));
    expect(anchors[0]?.download).toBe('mixology-report-session.json');
    expect(revoke).toHaveBeenCalledWith('blob:mock');
    expect(screen.getByText(/Exported Mixology report/)).toBeTruthy();
  });
});

describe('MixologyWorkspace preferences', () => {
  it('hides the pipeline, targets and audit panels', async () => {
    setSectionVisible('mixology.pipeline', false);
    setSectionVisible('mixology.targets', false);
    setSectionVisible('mixology.audit', false);
    await renderWorkspace();
    expect(screen.queryByText('Pipeline')).toBeNull();
    expect(screen.queryByText('Targets')).toBeNull();
    expect(screen.queryByText('Audit / Revert Log')).toBeNull();
    expect(screen.getByText('Action Review / Apply')).toBeTruthy();
  });

  it('shows the policy from the run when no verify artifact is present', async () => {
    routes = {
      ...defaultRoutes(),
      '/api/pipeline/start': { body: { runId: 'run-1' } },
      '/api/pipeline/run-1': {
        body: {
          run: {
            runId: 'run-1',
            profile: 'mix_master',
            mode: 'assistant',
            status: 'running',
            policy: { risk: 'high', confidence: 0.4, canAutoApply: true, reasons: ['manual only'] },
            stages: [],
          },
        },
      },
    };
    await renderWorkspace();
    fireEvent.change(screen.getByLabelText('Audio Path'), { target: { value: 'C:/mix.wav' } });
    fireEvent.click(screen.getByRole('button', { name: 'Start' }));
    expect(await screen.findByText(/risk:high/)).toBeTruthy();
    expect(screen.getByText('40%')).toBeTruthy();
    // 'auto' also labels the mode <option>, so assert the badge via *All*.
    expect(screen.getAllByText('auto').length).toBeGreaterThan(1);
    expect(screen.getByText('manual only')).toBeTruthy();
  });

  it('shows empty target and action states', async () => {
    routes['/api/control/targets'] = { body: { targets: [] } };
    await renderWorkspace();
    expect(screen.getByText('No targets loaded.')).toBeTruthy();
    expect(screen.getByText('0 mapped')).toBeTruthy();
    expect(screen.getByText('0 blocked')).toBeTruthy();
    expect(screen.getByText('No actions planned yet.')).toBeTruthy();
  });
});
