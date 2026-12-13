import type { ParamInfo } from '../bridge';

/** Human-readable value with the parameter's own unit. */
export function formatValue(param: ParamInfo): string {
  const value = param.value;
  if (param.unit === 'Hz' && Math.abs(value) >= 1000) return `${(value / 1000).toFixed(2)} kHz`;
  const digits = Math.abs(value) >= 100 ? 0 : Math.abs(value) >= 10 ? 1 : 2;
  return `${value.toFixed(digits)}${param.unit ? ' ' + param.unit : ''}`;
}
