import { describe, expect, it } from 'vitest';
import { DEFAULT_RACK, FX_MODULE_BY_TYPE, FX_MODULES } from './rackModules';
import { palette } from '../../lib/palette';
import { PARAM_BY_ID } from '../../types/protocol';

describe('FX rack catalogue', () => {
  it('has unique module types', () => {
    const types = FX_MODULES.map((module) => module.type);
    expect(new Set(types).size).toBe(types.length);
  });

  it('indexes every module by type', () => {
    for (const module of FX_MODULES) {
      expect(FX_MODULE_BY_TYPE[module.type]).toBe(module);
    }
  });

  it('only ships the four classic MPC modules and modern inserts', () => {
    for (const module of FX_MODULES) {
      expect(['mpc', 'insert']).toContain(module.kind);
      expect(module.name.length).toBeGreaterThan(0);
      expect(module.model.length).toBeGreaterThan(0);
      expect(module.note.length).toBeGreaterThan(0);
      expect(module.accent in palette || typeof module.accent === 'string').toBe(true);
      expect(module.params.length).toBeGreaterThan(0);
    }
  });

  it('binds every parameter id to the shared protocol catalogue', () => {
    for (const module of FX_MODULES) {
      for (const id of module.params) {
        expect(PARAM_BY_ID[id], `missing param ${id}`).toBeDefined();
      }
    }
  });

  it('defaults the rack to modules that exist', () => {
    expect(DEFAULT_RACK.length).toBeGreaterThan(0);
    for (const type of DEFAULT_RACK) {
      expect(FX_MODULE_BY_TYPE[type]).toBeDefined();
    }
  });
});
