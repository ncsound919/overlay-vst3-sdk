import { useEffect, useState } from 'react';
import { connect, mockEntry, send, type ParamInfo, type ToUi } from './bridge';
import { Surface } from './components/Surface';
import { PLUGINS } from './generated/opk-registry.generated';
import { pushMeters, setMeterInfo } from './meters';
import { pushPluginState, pushPrograms } from './pluginState';
import { pushResponse } from './response';
import { pushScope } from './scope';
import type { SurfaceDef } from './surface';
import { StudioView } from './plugins/StudioView';
import { STUDIO_PLUGIN_IDS } from './plugins/studioPlugins';
import { VocalPrepView } from './plugins/VocalPrepView';
import { SmokinmelodyView } from './plugins/SmokinmelodyView';

const THEMES = ['rack', 'tape', 'pitch'] as const;
type Theme = (typeof THEMES)[number];

const byId = (params: ParamInfo[]): Record<string, ParamInfo> =>
  Object.fromEntries(params.map((param) => [param.id, param]));

const FIRST_ENTRY = mockEntry;
const FIRST_SURFACE: SurfaceDef | null =
  FIRST_ENTRY && 'surface' in FIRST_ENTRY ? FIRST_ENTRY.surface : null;

function initialTheme(): Theme {
  const stored = localStorage.getItem('opk.theme');
  if (stored === 'tape' || stored === 'pitch' || stored === 'rack') return stored;
  return FIRST_SURFACE?.theme ?? 'rack';
}

export function App() {
  const [params, setParams] = useState<Record<string, ParamInfo>>({});
  const [status, setStatus] = useState('connecting');
  const [theme, setTheme] = useState<Theme>(initialTheme);
  const [pluginName, setPluginName] = useState('OPK');
  const [pluginKind, setPluginKind] = useState<string>(FIRST_ENTRY?.id ?? '');
  const [surface, setSurface] = useState<SurfaceDef | null>(FIRST_SURFACE);

  useEffect(() => {
    document.documentElement.dataset.theme = theme;
    localStorage.setItem('opk.theme', theme);
  }, [theme]);

  useEffect(() => {
    connect((message: ToUi) => {
      if (message.type === 'init') {
        const entry = PLUGINS[String(message.pluginId) as keyof typeof PLUGINS];
        if (entry) {
          setPluginName(entry.meta.name);
          setPluginKind(entry.id);
          if ('surface' in entry) setSurface(entry.surface);
        }
        setMeterInfo(message.meters);
        setParams(byId(message.params));
        if (message.programs) pushPrograms(message.programs, message.program ?? 0);
        if (message.plugin !== undefined) pushPluginState(message.plugin);
        setStatus('ready');
      } else if (message.type === 'param.changed') {
        setParams((previous) =>
          previous[message.id]
            ? {
                ...previous,
                [message.id]: {
                  ...previous[message.id],
                  value: message.value,
                  normalized: message.normalized,
                },
              }
            : previous,
        );
      } else if (message.type === 'meters') {
        pushMeters(message.values);
        if (message.scope) pushScope(message.scope);
        if (message.response) pushResponse(message.response.points);
        if (message.changed?.length) {
          setParams((previous) => {
            const next = { ...previous };
            for (const change of message.changed ?? []) {
              if (next[change.id]) {
                next[change.id] = {
                  ...next[change.id],
                  value: change.value,
                  normalized: change.normalized,
                };
              }
            }
            return next;
          });
        }
      } else if (message.type === 'plugin.state') {
        if (message.programs) pushPrograms(message.programs, message.program ?? 0);
        pushPluginState(message.data);
      } else if (message.type === 'bridge.error') {
        setStatus(message.message);
      }
    });
    send({ type: 'ui.ready' });
  }, []);

  const isVocalPrep = pluginKind === 'vocal-prep';
  const isStudio = STUDIO_PLUGIN_IDS.has(pluginKind);
  const isSmokinmelody = pluginKind === 'smokinmelody';
  const hasCustomEditor = isVocalPrep || isStudio || isSmokinmelody;

  return (
    <div className="rack">
      {!hasCustomEditor && (
        <header className="rack-header">
          <div className="rack-identity">
            <h1>{pluginName}</h1>
            {status !== 'ready' && status !== 'connecting' && (
              <span className="rack-status">{status}</span>
            )}
          </div>
          <label className="theme-picker">
            <span>Theme</span>
            <select value={theme} onChange={(event) => setTheme(event.target.value as Theme)}>
              {THEMES.map((name) => (
                <option key={name} value={name}>
                  {name}
                </option>
              ))}
            </select>
          </label>
        </header>
      )}

      <main className="rack-body">
        {Object.keys(params).length === 0 ? (
          <p className="empty">No parameters received.</p>
        ) : isVocalPrep ? (
          <VocalPrepView
            params={params}
            theme={theme}
            onThemeChange={(next) => setTheme(next as Theme)}
          />
        ) : isSmokinmelody && surface ? (
          <SmokinmelodyView
            surface={surface}
            params={params}
            name={pluginName}
            theme={theme}
            onThemeChange={(next) => setTheme(next as Theme)}
          />
        ) : isStudio && surface ? (
          <StudioView
            surface={surface}
            params={params}
            name={pluginName}
            pluginId={pluginKind}
            theme={theme}
            onThemeChange={(next) => setTheme(next as Theme)}
          />
        ) : surface ? (
          <Surface def={surface} params={params} />
        ) : (
          <p className="empty">No surface for this plugin.</p>
        )}
      </main>

      {!hasCustomEditor && <footer className="rack-footer">OPK \u00b7 Overlay Plugin Kit</footer>}
    </div>
  );
}
