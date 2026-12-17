import { describe, expect, it } from 'vitest';
import { readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { cssVar, palette, type PaletteKey } from './palette';

const css = readFileSync(fileURLToPath(new URL('../index.css', import.meta.url)), 'utf8');

function declaredToken(name: string): string | null {
  const match = new RegExp(`--mpc-${name.replace(/[.*+?^${}()|[\]\\]/g, '\\$&')}\\s*:\\s*(#[0-9a-fA-F]{6})`).exec(css);
  return match ? match[1].toLowerCase() : null;
}

describe('palette', () => {
  it('matches the CSS token declarations', () => {
    for (const [key, value] of Object.entries(palette)) {
      const declared = declaredToken(key);
      expect(declared, key).not.toBeNull();
      expect(declared, key).toBe(value.toLowerCase());
    }
  });

  it('builds CSS variable references', () => {
    expect(cssVar('accent')).toBe('var(--mpc-accent)');
    expect(cssVar('console-paper')).toBe('var(--mpc-console-paper)');
  });

  it('keeps token keys unique', () => {
    const keys = Object.keys(palette) as PaletteKey[];
    expect(new Set(keys).size).toBe(keys.length);
  });
});
