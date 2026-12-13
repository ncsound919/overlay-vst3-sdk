// Declarative UI surface, generated from surface.json by opk-codegen.
// The renderer only knows these widget kinds; a surface is data, never code.

export type WidgetKind =
  | 'knob'
  | 'fader'
  | 'toggle'
  | 'segmented'
  | 'select'
  | 'meter'
  | 'readout'
  | 'xy'
  | 'keys'
  | 'scope'
  | 'spectrum'
  | 'stereo'
  | 'response'
  | 'file'
  | 'ir'
  | 'curve'
  | 'preset'
  | 'automation'
  | 'button'
  | 'echo';

export type WidgetSize = 'sm' | 'md' | 'lg';

export interface WidgetDef {
  kind: WidgetKind;
  param?: string;
  paramY?: string;
  meter?: string;
  label?: string;
  action?: string;
  curve?: number;
  options?: string[];
  span?: number;
  size?: WidgetSize;
}

export interface GroupDef {
  title: string;
  span?: number;
  tone?: 'panel' | 'inset';
  widgets: WidgetDef[];
}

export interface PageDef {
  id: string;
  title: string;
  groups: GroupDef[];
}

export interface SurfaceDef {
  version: 'opk.ui/2';
  theme: 'rack' | 'tape' | 'pitch';
  columns?: number;
  pages: PageDef[];
}
