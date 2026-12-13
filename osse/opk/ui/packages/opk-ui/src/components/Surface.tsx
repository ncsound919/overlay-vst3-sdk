import { useState } from 'react';
import type { ParamInfo } from '../bridge';
import type { SurfaceDef, WidgetDef } from '../surface';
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

export function Surface({ def, params }: { def: SurfaceDef; params: Record<string, ParamInfo> }) {
  const [pageId, setPageId] = useState(def.pages[0]?.id ?? '');
  const page = def.pages.find((candidate) => candidate.id === pageId) ?? def.pages[0];
  if (!page) return null;

  return (
    <div className="surface">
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
