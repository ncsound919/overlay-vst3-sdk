import { useEffect, useState } from 'react';
import { connect, send, type ParamInfo } from './bridge';
import { DesignSurface } from './DesignSurface';
import { Fader } from './components/Fader';
import { Knob } from './components/Knob';
import { Meter } from './components/Meter';
import { Panel } from './components/Panel';
import { Readout } from './components/Readout';
import { Segmented } from './components/Segmented';
import { Select } from './components/Select';
import { Toggle } from './components/Toggle';
import { XY } from './components/XY';
import { Keys } from './components/Keys';
import { Response } from './components/visualizers/Response';
import { Scope } from './components/visualizers/Scope';
import { Spectrum } from './components/visualizers/Spectrum';
import { Stereo } from './components/visualizers/Stereo';
import { pushResponse } from './response';
import { PLUGIN_IDS, PLUGINS } from './generated/opk-registry.generated';
import { pushMeters, setMeterInfo } from './meters';
import { pushScope } from './scope';

const THEMES = ['rack', 'tape', 'pitch'] as const;
type Theme = (typeof THEMES)[number];

const entry = PLUGINS[PLUGIN_IDS[0]];

function staticParam(id: string): ParamInfo {
  const meta = entry?.params.find((p) => p.id === id) ?? entry?.params[0];
  if (!meta) {
    return {
      id: 'none', name: 'None', unit: '', min: 0, max: 1, default: 0, value: 0, normalized: 0,
    };
  }
  const normalized = meta.max > meta.min ? (meta.default - meta.min) / (meta.max - meta.min) : 0;
  return {
    id: meta.id,
    name: meta.name,
    unit: meta.unit,
    min: meta.min,
    max: meta.max,
    default: meta.default,
    value: meta.default,
    normalized,
  };
}

/** Design review route: every widget at every size, all themes.
 *  Open the UI in a browser with ?lab=1 (never embedded in a plugin). */
export function SurfaceLab() {
  const [theme, setTheme] = useState<Theme>('rack');
  const [design, setDesign] = useState(false);
  const [live, setLive] = useState<Record<string, ParamInfo>>({});
  const labSurface = entry && 'surface' in entry ? entry.surface : null;

  // The mock bridge makes the lab interactive: drags and key presses update
  // the same widgets the plugin renders.
  useEffect(() => {
    connect((message) => {
      if (message.type === 'init') {
        setLive(Object.fromEntries(message.params.map((p) => [p.id, p])));
      } else if (message.type === 'param.changed') {
        setLive((previous) =>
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
      }
    });
    send({ type: 'ui.ready' });
  }, []);

  const param = (id: string): ParamInfo => live[id] ?? staticParam(id);

  useEffect(() => {
    document.documentElement.dataset.theme = theme;
  }, [theme]);

  useEffect(() => {
    if (!entry) return;
    setMeterInfo([...entry.meters]);
    const timer = setInterval(() => {
      const t = performance.now() / 1000;
      pushMeters({
        'out.l': -22 + 16 * Math.abs(Math.sin(t * 1.7)),
        'out.r': -22 + 16 * Math.abs(Math.sin(t * 1.7 + 0.6)),
      });

      const frames = 128;
      const data: number[] = [];
      for (let i = 0; i < frames; i++) {
        const phase = (i / frames) * Math.PI * 6 + t * 4;
        data.push(Math.sin(phase) * 0.6, Math.sin(phase * 0.9 + 0.5) * 0.5);
      }
      pushScope({ frames, data });

      const points = Array.from({ length: 64 }, (_, i) => {
        const hz = 20 * Math.pow(1000, i / 63);
        const db = 12 - 24 * Math.log10(1 + (hz / 1200) ** 2);
        return [hz, db] as [number, number];
      });
      pushResponse(points);
    }, 100);
    return () => clearInterval(timer);
  }, []);

  const cutoff = param('cutoff');
  const drive = param('drive');
  const level = param('level');
  const resonance = param('resonance');

  return (
    <div className="rack">
      <header className="rack-header">
        <div className="rack-identity">
          <h1>Surface Lab</h1>
          <span className="rack-status">design review</span>
        </div>
        <div className="lab-actions">
          <label className="theme-picker">
            <input
              type="checkbox"
              checked={design}
              onChange={(event) => setDesign(event.target.checked)}
            />
            <span>Design</span>
          </label>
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
        </div>
      </header>

      <main className="rack-body">
        {design && labSurface ? (
          <DesignSurface initial={labSurface} params={entry.params} meters={entry.meters} />
        ) : null}
        {!design && (
        <>
        <Panel title="Knob - sm / md / lg" span={6}>
          <Knob param={cutoff} size="sm" />
          <Knob param={cutoff} />
          <Knob param={cutoff} size="lg" />
        </Panel>
        <Panel title="Fader - md / lg + Toggle" span={6}>
          <Fader param={level} />
          <Fader param={level} size="lg" />
          <Toggle param={drive} />
        </Panel>
        <Panel title="Segmented / Select / Readout" span={6}>
          <Segmented param={drive} options={['Clean', 'Warm', 'Drive']} />
          <Select param={drive} options={['Clean', 'Warm', 'Drive', 'Fuzz']} />
          <Readout label="Level" value={`${level.value.toFixed(2)} ${level.unit}`} />
        </Panel>
        <Panel title="XY / Meters" span={6} tone="inset">
          <XY x={cutoff} y={resonance} />
          <Meter id="out.l" />
          <Meter id="out.r" />
        </Panel>
        <Panel title="Keys" span={6}>
          <Keys />
        </Panel>
        <Panel title="Scope / Spectrum / Stereo" span={6}>
          <Scope />
          <Spectrum />
          <Stereo />
        </Panel>
        <Panel title="Response" span={6}>
          <Response />
        </Panel>
        </>
        )}
      </main>

      <footer className="rack-footer">OPK \u00b7 Surface Lab</footer>
    </div>
  );
}
