import { useState, type CSSProperties } from 'react';
import type { ParamInfo } from '../bridge';
import type { EngineStateDef, SurfaceDef, WidgetDef } from '../surface';
import { Fader } from './Fader';
import { Keys } from './Keys';
import { formatValue } from '../lib/format';
import { Knob } from './Knob';
import { Meter } from './Meter';
import { Panel } from './Panel';
import { Readout } from './Readout';
import { Segmented } from './Segmented';
import { Select } from './Select';
import { Toggle } from './Toggle';
import { XY } from './XY';
import { FileAction } from './FileAction';
import { ButtonAction } from './ButtonAction';
import { EchoView } from './visualizers/EchoView';
import { CurveEditor } from './CurveEditor';
import { PresetSelect } from './PresetSelect';
import { AutomationPanel } from './AutomationPanel';
import { IrView } from './visualizers/IrView';
import { Response } from './visualizers/Response';
import { Scope } from './visualizers/Scope';
import { Spectrum } from './visualizers/Spectrum';
import { Stereo } from './visualizers/Stereo';

function Widget({
  widget,
  params,
}: {
  widget: WidgetDef;
  params: Record<string, ParamInfo>;
}) {
  const param = widget.param ? params[widget.param] : undefined;
  const paramY = widget.paramY ? params[widget.paramY] : undefined;

  switch (widget.kind) {
    case 'knob':
      return param ? <Knob param={param} size={widget.size} /> : null;
    case 'fader':
      return param ? <Fader param={param} size={widget.size} /> : null;
    case 'toggle':
      return param ? <Toggle param={param} /> : null;
    case 'segmented':
      return param && widget.options ? (
        <Segmented param={param} options={widget.options} />
      ) : null;
    case 'select':
      return param && widget.options ? <Select param={param} options={widget.options} /> : null;
    case 'meter':
      return widget.meter ? <Meter id={widget.meter} /> : null;
    case 'readout':
      return param ? <Readout label={widget.label ?? param.name} value={formatValue(param)} /> : null;
    case 'xy':
      return param && paramY ? <XY x={param} y={paramY} /> : null;
    case 'keys':
      return <Keys />;
    case 'scope':
      return <Scope />;
    case 'spectrum':
      return <Spectrum />;
    case 'stereo':
      return <Stereo />;
    case 'response':
      return <Response />;
    case 'file':
      return <FileAction action={widget.action ?? ''} label={widget.label ?? 'Load file'} />;
    case 'button':
      return (
        <ButtonAction action={widget.action ?? ''} label={widget.label ?? 'Action'} />
      );
    case 'echo':
      return <EchoView />;
    case 'ir':
      return <IrView />;
    case 'curve':
      return <CurveEditor shaper={widget.curve ?? 0} />;
    case 'preset':
      return <PresetSelect />;
    case 'automation':
      return <AutomationPanel params={params} />;
    default:
      return null;
  }
}

const hexChannels = (hex: string): [number, number, number] | null => {
  const match = /^#([0-9a-f]{6})$/i.exec(hex);
  if (!match) return null;
  const value = Number.parseInt(match[1], 16);
  return [(value >> 16) & 255, (value >> 8) & 255, value & 255];
};

const withAlpha = (hex: string, alpha: number): string | null => {
  const rgb = hexChannels(hex);
  return rgb ? `rgba(${rgb[0]}, ${rgb[1]}, ${rgb[2]}, ${alpha})` : null;
};

/** Mix a tint into a base colour (0 = base, 1 = tint). */
const mixHex = (base: string, tint: string, amount: number): string | null => {
  const a = hexChannels(base);
  const b = hexChannels(tint);
  if (!a || !b) return null;
  const channel = (index: number) =>
    Math.round(a[index] + (b[index] - a[index]) * amount)
      .toString(16)
      .padStart(2, '0');
  return `#${channel(0)}${channel(1)}${channel(2)}`;
};

/** Palette for the active engine, painted as CSS variables on the surface. */
function engineStyle(states: EngineStateDef[], index: number): CSSProperties {
  const state = states[index];
  const style: Record<string, string> = {};
  if (!state) return style as CSSProperties;

  if (state.accent) {
    style['--opk-accent'] = state.accent;
    const line = withAlpha(state.accent, 0.45);
    const dim = withAlpha(state.accent, 0.14);
    if (line) style['--opk-accent-line'] = line;
    if (dim) style['--opk-accent-dim'] = dim;
    style['--opk-accent-glow'] = state.glow ?? withAlpha(state.accent, 0.22) ?? state.accent;

    const faceHi = mixHex('#454d55', state.accent, 0.3);
    const faceMid = mixHex('#232930', state.accent, 0.18);
    const faceLo = mixHex('#0c0f12', state.accent, 0.1);
    if (faceHi) style['--knob-face-hi'] = faceHi;
    if (faceMid) style['--knob-face-mid'] = faceMid;
    if (faceLo) style['--knob-face-lo'] = faceLo;
  }
  if (state.accentHot) style['--opk-accent-hot'] = state.accentHot;
  if (state.mod) style['--opk-mod'] = state.mod;
  return style as CSSProperties;
}

export function Surface({ def, params }: { def: SurfaceDef; params: Record<string, ParamInfo> }) {
  const [pageId, setPageId] = useState(def.pages[0]?.id ?? '');
  const page = def.pages.find((candidate) => candidate.id === pageId) ?? def.pages[0];
  if (!page) return null;

  const engineSwitch = def.engineSwitch;
  const engineParam = engineSwitch ? params[engineSwitch.param] : undefined;
  const engineCount = engineSwitch?.states.length ?? 0;
  const engineIndex =
    engineParam && engineCount > 1
      ? Math.round(Math.max(0, Math.min(1, engineParam.normalized)) * (engineCount - 1))
      : 0;
  const engineState = engineSwitch?.states[engineIndex];
  const palette = engineSwitch ? engineStyle(engineSwitch.states, engineIndex) : undefined;

  return (
    <div className="surface" data-engine={engineSwitch ? engineIndex : undefined} style={palette}>
      {engineState && (
        <div className="engine-badge" role="status" aria-live="polite">
          <span className="engine-badge-dot" aria-hidden="true" />
          {engineState.label}
        </div>
      )}
      {def.pages.length > 1 && (
        <nav className="page-tabs" aria-label="Pages">
          {def.pages.map((candidate) => (
            <button
              key={candidate.id}
              type="button"
              className={candidate.id === page.id ? 'is-active' : ''}
              onClick={() => setPageId(candidate.id)}
            >
              {candidate.title}
            </button>
          ))}
        </nav>
      )}
      <div
        className="surface-grid"
        style={{ gridTemplateColumns: `repeat(${def.columns ?? 12}, minmax(0, 1fr))` }}
      >
        {page.groups.map((group) => (
          <Panel key={group.title} title={group.title} span={group.span} tone={group.tone}>
            {group.widgets.map((widget, index) => (
              <div
                className="widget"
                key={`${group.title}-${index}`}
                style={{ flexGrow: widget.span ?? 0 }}
              >
                <Widget widget={widget} params={params} />
              </div>
            ))}
          </Panel>
        ))}
      </div>
    </div>
  );
}
