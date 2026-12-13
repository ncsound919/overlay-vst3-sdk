import { describe, expect, test } from 'bun:test';
import { pascal, slugify } from './new';

describe('opk new naming', () => {
  test('slugs are lowercase, kebab and start with a letter', () => {
    expect(slugify('Tone Wheel')).toBe('tone-wheel');
    expect(slugify('  Glass   Keys! ')).toBe('glass-keys');
    expect(slugify('808 Bass')).toBe('plugin-808-bass');
    expect(slugify('!!!')).toBe('plugin-one');
  });

  test('Pascal of the slug matches the codegen symbol namespace', () => {
    expect(pascal(slugify('Tone Wheel'))).toBe('ToneWheel');
    expect(pascal(slugify('808 Bass'))).toBe('Plugin808Bass');
    expect(pascal(slugify('Glass Keys'))).toBe('GlassKeys');
  });
});
