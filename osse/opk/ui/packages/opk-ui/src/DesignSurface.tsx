import { useState } from 'react';
import { Surface } from './components/Surface';
import type { ParamInfo } from './bridge';
import type { SurfaceDef, WidgetDef, WidgetKind } from './surface';

interface ParamLike {
  id: string;
  name: string;
  unit: string;
  min: number;
  max: number;
  default: number;
}

interface MeterLike {
  id: string;
}

const KINDS: WidgetKind[] = [
  'knob', 'fader', 'toggle', 'segmented', 'select', 'meter', 'readout', 'xy', 'keys',
  'scope', 'spectrum', 'stereo', 'automation',
];

const NEEDS_PARAM = new Set<WidgetKind>([
  'knob', 'fader', 'toggle', 'segmented', 'select', 'readout',
]);
const NEEDS_OPTIONS = new Set<WidgetKind>(['segmented', 'select']);

const clone = (surface: SurfaceDef): SurfaceDef => JSON.parse(JSON.stringify(surface));

function validate(surface: SurfaceDef, paramIds: string[], meterIds: string[]): string[] {
  const errors: string[] = [];
  for (const page of surface.pages) {
    for (const group of page.groups) {
      if (!group.title) errors.push(`${page.id}: a group has no title`);
      for (const widget of group.widgets) {
        const where = `${page.id}/${group.title || '?'}`;
        if (widget.param && !paramIds.includes(widget.param)) {
          errors.push(`${where}: unknown param "${widget.param}"`);
        }
        if (widget.paramY && !paramIds.includes(widget.paramY)) {
          errors.push(`${where}: unknown paramY "${widget.paramY}"`);
        }
        if (widget.meter && !meterIds.includes(widget.meter)) {
          errors.push(`${where}: unknown meter "${widget.meter}"`);
        }
        if (widget.kind === 'xy' && (!widget.param || !widget.paramY)) {
          errors.push(`${where}: xy needs two parameters`);
        }
        if (NEEDS_OPTIONS.has(widget.kind) && (!widget.options || widget.options.length < 2)) {
          errors.push(`${where}: ${widget.kind} needs two options`);
        }
      }
    }
  }
  return errors;
}

export function DesignSurface({
  initial,
  params,
  meters,
}: {
  initial: SurfaceDef;
  params: readonly ParamLike[];
  meters: readonly MeterLike[];
}) {
  const paramIds = params.map((param) => param.id);
  const meterIds = meters.map((meter) => meter.id);

  // Layout preview: real names and ranges, default values.
  const previewParams: Record<string, ParamInfo> = Object.fromEntries(
    params.map((param) => {
      const normalized =
        param.max > param.min ? (param.default - param.min) / (param.max - param.min) : 0;
      return [
        param.id,
        {
          id: param.id,
          name: param.name,
          unit: param.unit,
          min: param.min,
          max: param.max,
          default: param.default,
          value: param.default,
          normalized,
        },
      ];
    }),
  );

  const [draft, setDraft] = useState<SurfaceDef>(() => clone(initial));
  const [pageIndex, setPageIndex] = useState(0);
  const [drag, setDrag] = useState<{ group: number; widget: number } | null>(null);

  const [newKind, setNewKind] = useState<WidgetKind>('knob');
  const [newParam, setNewParam] = useState(paramIds[0] ?? '');
  const [newParamY, setNewParamY] = useState(paramIds[1] ?? paramIds[0] ?? '');
  const [newMeter, setNewMeter] = useState(meterIds[0] ?? '');
  const [newOptions, setNewOptions] = useState('Option A, Option B');

  const page = draft.pages[pageIndex];
  const errors = validate(draft, paramIds, meterIds);

  const edit = (mutate: (next: SurfaceDef) => void) => {
    const next = clone(draft);
    mutate(next);
    setDraft(next);
  };

  const editGroup = (groupIndex: number, mutate: (group: SurfaceDef['pages'][number]['groups'][number]) => void) => {
    edit((next) => mutate(next.pages[pageIndex].groups[groupIndex]));
  };

  const addWidget = (groupIndex: number) => {
    const widget: WidgetDef = { kind: newKind };
    if (NEEDS_PARAM.has(newKind)) widget.param = newParam;
    if (newKind === 'xy') {
      widget.param = newParam;
      widget.paramY = newParamY;
    }
    if (newKind === 'meter') widget.meter = newMeter;
    if (NEEDS_OPTIONS.has(newKind)) {
      widget.options = newOptions.split(',').map((option) => option.trim()).filter(Boolean);
    }
    editGroup(groupIndex, (group) => group.widgets.push(widget));
  };

  const moveWidget = (groupIndex: number, from: number, to: number) => {
    if (from === to) return;
    editGroup(groupIndex, (group) => {
      const [widget] = group.widgets.splice(from, 1);
      group.widgets.splice(to, 0, widget);
    });
  };

  const json = JSON.stringify(draft, null, 2);

  const copy = () => {
    void navigator.clipboard?.writeText(json);
  };

  const download = () => {
    const url = URL.createObjectURL(new Blob([json], { type: 'application/json' }));
    const link = document.createElement('a');
    link.href = url;
    link.download = 'surface.json';
    link.click();
    URL.revokeObjectURL(url);
  };

  return (
    <div className="design">
      <div className="design-toolbar">
        <input
          className="design-title"
          aria-label="Page title"
          value={page?.title ?? ''}
          onChange={(event) =>
            edit((next) => {
              next.pages[pageIndex].title = event.target.value;
            })
          }
        />
        <nav className="page-tabs" aria-label="Pages">
          {draft.pages.map((candidate, index) => (
            <button
              key={candidate.id}
              type="button"
              className={index === pageIndex ? 'is-active' : ''}
              onClick={() => setPageIndex(index)}
            >
              {candidate.title}
            </button>
          ))}
        </nav>
        <div className="design-actions">
          <button
            type="button"
            onClick={() =>
              edit((next) => {
                const id = `page-${next.pages.length + 1}`;
                next.pages.push({ id, title: id, groups: [] });
              })
            }
          >
            Add page
          </button>
          <button type="button" onClick={() => setDraft(clone(initial))}>
            Reset
          </button>
          <button type="button" onClick={copy}>
            Copy JSON
          </button>
          <button type="button" onClick={download}>
            Download
          </button>
        </div>
      </div>

      {errors.length > 0 && (
        <ul className="design-errors" aria-label="Surface errors">
          {errors.map((error) => (
            <li key={error}>{error}</li>
          ))}
        </ul>
      )}

      <div className="design-groups">
        {page?.groups.map((group, groupIndex) => (
          <section className="design-group" key={groupIndex}>
            <header className="design-group-head">
              <input
                className="design-title"
                aria-label="Group title"
                value={group.title}
                onChange={(event) =>
                  editGroup(groupIndex, (target) => {
                    target.title = event.target.value;
                  })
                }
              />
              <span className="design-span">
                span {group.span ?? 4}
                <button type="button" onClick={() => editGroup(groupIndex, (target) => { target.span = Math.max(1, (target.span ?? 4) - 1); })}>
                  -
                </button>
                <button type="button" onClick={() => editGroup(groupIndex, (target) => { target.span = Math.min(12, (target.span ?? 4) + 1); })}>
                  +
                </button>
              </span>
              <button
                type="button"
                onClick={() => edit((next) => next.pages[pageIndex].groups.splice(groupIndex, 1))}
              >
                Remove group
              </button>
            </header>

            <ul className="design-widgets">
              {group.widgets.map((widget, widgetIndex) => (
                <li
                  key={widgetIndex}
                  className="design-widget"
                  draggable
                  onDragStart={() => setDrag({ group: groupIndex, widget: widgetIndex })}
                  onDragOver={(event) => event.preventDefault()}
                  onDrop={() => {
                    if (!drag) return;
                    if (drag.group === groupIndex) {
                      moveWidget(groupIndex, drag.widget, widgetIndex);
                    } else {
                      // Move across groups, inserting at the drop position.
                      edit((next) => {
                        const source = next.pages[pageIndex].groups[drag.group];
                        const target = next.pages[pageIndex].groups[groupIndex];
                        const [widget] = source.widgets.splice(drag.widget, 1);
                        target.widgets.splice(widgetIndex, 0, widget);
                      });
                    }
                    setDrag(null);
                  }}
                >
                  <span className="design-handle" aria-hidden="true">
                    ::
                  </span>
                  <span className="design-kind">{widget.kind}</span>
                  <span className="design-binding">
                    {widget.param ?? widget.meter ?? (widget.kind === 'keys' ? 'notes' : '-')}
                    {widget.paramY ? ` / ${widget.paramY}` : ''}
                  </span>
                  <span className="design-span">
                    size {widget.size ?? 'md'}
                    <button
                      type="button"
                      onClick={() =>
                        editGroup(groupIndex, (target) => {
                          const order = ['sm', 'md', 'lg'] as const;
                          const current = order.indexOf(target.widgets[widgetIndex].size ?? 'md');
                          target.widgets[widgetIndex].size = order[(current + 1) % order.length];
                        })
                      }
                    >
                      cycle
                    </button>
                  </span>
                  <button
                    type="button"
                    onClick={() => editGroup(groupIndex, (target) => target.widgets.splice(widgetIndex, 1))}
                  >
                    Remove
                  </button>
                </li>
              ))}
            </ul>

            <div className="design-add">
              <select value={newKind} onChange={(event) => setNewKind(event.target.value as WidgetKind)} aria-label="Widget kind">
                {KINDS.map((kind) => (
                  <option key={kind} value={kind}>
                    {kind}
                  </option>
                ))}
              </select>
              {NEEDS_PARAM.has(newKind) && (
                <select value={newParam} onChange={(event) => setNewParam(event.target.value)} aria-label="Parameter">
                  {paramIds.map((id) => (
                    <option key={id} value={id}>
                      {id}
                    </option>
                  ))}
                </select>
              )}
              {newKind === 'xy' && (
                <select value={newParamY} onChange={(event) => setNewParamY(event.target.value)} aria-label="Y parameter">
                  {paramIds.map((id) => (
                    <option key={id} value={id}>
                      {id}
                    </option>
                  ))}
                </select>
              )}
              {newKind === 'meter' && (
                <select value={newMeter} onChange={(event) => setNewMeter(event.target.value)} aria-label="Meter">
                  {meterIds.map((id) => (
                    <option key={id} value={id}>
                      {id}
                    </option>
                  ))}
                </select>
              )}
              {NEEDS_OPTIONS.has(newKind) && (
                <input
                  value={newOptions}
                  onChange={(event) => setNewOptions(event.target.value)}
                  aria-label="Options, comma separated"
                />
              )}
              <button type="button" onClick={() => addWidget(groupIndex)}>
                Add widget
              </button>
            </div>
          </section>
        ))}
      </div>

      <button
        type="button"
        className="design-add-group"
        onClick={() =>
          edit((next) =>
            next.pages[pageIndex].groups.push({
              title: `Group ${next.pages[pageIndex].groups.length + 1}`,
              span: 4,
              widgets: [],
            }),
          )
        }
      >
        Add group
      </button>

      <section className="design-preview" aria-label="Live preview">
        <h3 className="panel-title">Live preview</h3>
        <Surface def={draft} params={previewParams} />
      </section>

      <textarea className="design-json" readOnly value={json} aria-label="Surface JSON" />
    </div>
  );
}
