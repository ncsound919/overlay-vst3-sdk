import { describe, expect, test } from 'bun:test';
import { canonicalJson, sha256, validateSurface } from './codegen';

const surface = {
  version: 'opk.ui/2',
  theme: 'rack',
  columns: 12,
  pages: [
    {
      id: 'main',
      title: 'Main',
      groups: [
        {
          title: 'Filter',
          widgets: [
            { kind: 'knob' as const, param: 'cutoff' },
            { kind: 'meter' as const, meter: 'out.l' },
          ],
        },
      ],
    },
  ],
};

const params = [{ id: 'cutoff' }];
const meters = [{ id: 'out.l' }];

describe('surface validation', () => {
  test('a bound surface is valid', () => {
    expect(validateSurface(surface, params, meters)).toEqual([]);
  });

  test('unknown parameters and meters are rejected', () => {
    const errors = validateSurface(
      {
        ...surface,
        pages: [
          {
            ...surface.pages[0],
            groups: [
              {
                title: 'G',
                widgets: [
                  { kind: 'knob' as const, param: 'nope' },
                  { kind: 'meter' as const, meter: 'nope' },
                ],
              },
            ],
          },
        ],
      },
      params,
      meters,
    );
    expect(errors.some((e) => e.includes('"nope" is not a parameter'))).toBe(true);
    expect(errors.some((e) => e.includes('"nope" is not a meter'))).toBe(true);
  });

  test('a widget that needs a binding without one is rejected', () => {
    const errors = validateSurface(
      {
        ...surface,
        pages: [
          {
            ...surface.pages[0],
            groups: [{ title: 'G', widgets: [{ kind: 'knob' as const }] }],
          },
        ],
      },
      params,
      meters,
    );
    expect(errors.some((e) => e.includes('param is required'))).toBe(true);
  });

  test('segmented needs options and pages are unique', () => {
    const errors = validateSurface(
      {
        ...surface,
        pages: [
          {
            ...surface.pages[0],
            groups: [
              { title: 'G', widgets: [{ kind: 'segmented' as const, param: 'cutoff' }] },
            ],
          },
          { ...surface.pages[0] },
        ],
      },
      params,
      meters,
    );
    expect(errors.some((e) => e.includes('options needs at least two'))).toBe(true);
    expect(errors.some((e) => e.includes('is duplicated'))).toBe(true);
  });

  test('version and theme are enforced', () => {
    const errors = validateSurface({ ...surface, version: 'nope', theme: 'neon' }, params, meters);
    expect(errors.some((e) => e.includes('opk.ui/2'))).toBe(true);
    expect(errors.some((e) => e.includes('rack, tape or pitch'))).toBe(true);
  });

  test('columns, spans, tone and size are validated', () => {
    const errors = validateSurface(
      {
        ...surface,
        columns: 8,
        pages: [
          {
            ...surface.pages[0],
            groups: [
              {
                title: 'G',
                span: 99,
                tone: 'nope' as never,
                widgets: [
                  { kind: 'knob' as const, param: 'cutoff', span: 99, size: 'huge' as never },
                ],
              },
            ],
          },
        ],
      },
      params,
      meters,
    );
    expect(errors.some((e) => e.includes('span must be an integer between 1 and 8'))).toBe(true);
    expect(errors.some((e) => e.includes('tone'))).toBe(true);
    expect(errors.some((e) => e.includes('size'))).toBe(true);
  });

  test('xy needs both axes, select needs options, paramY stays on xy', () => {
    const errors = validateSurface(
      {
        ...surface,
        pages: [
          {
            ...surface.pages[0],
            groups: [
              {
                title: 'G',
                widgets: [
                  { kind: 'xy' as const, param: 'cutoff' },
                  { kind: 'select' as const, param: 'cutoff' },
                  { kind: 'knob' as const, param: 'cutoff', paramY: 'cutoff' },
                ],
              },
            ],
          },
        ],
      },
      params,
      meters,
    );
    expect(errors.some((e) => e.includes('paramY is required for xy'))).toBe(true);
    expect(errors.some((e) => e.includes('options needs at least two entries for select'))).toBe(
      true,
    );
    expect(errors.some((e) => e.includes('paramY is only valid for xy'))).toBe(true);
  });

  test('an invalid column count is rejected', () => {
    const errors = validateSurface({ ...surface, columns: 2 }, params, meters);
    expect(errors.some((e) => e.includes('surface.columns'))).toBe(true);
  });
});

describe('canonical identity', () => {
  test('object order never changes the hash', () => {
    expect(canonicalJson({ b: 1, a: { d: 2, c: 3 } })).toBe(
      canonicalJson({ a: { c: 3, d: 2 }, b: 1 }),
    );
    expect(sha256(canonicalJson({ b: 1, a: 2 }))).toBe(sha256(canonicalJson({ a: 2, b: 1 })));
  });

  test('different content gives a different hash', () => {
    expect(sha256(canonicalJson(surface))).not.toBe(sha256(canonicalJson({ ...surface, theme: 'tape' })));
  });

  test('hashes are prefixed and stable', () => {
    const hash = sha256('opk');
    expect(hash.startsWith('sha256:')).toBe(true);
    expect(hash).toBe(sha256('opk'));
  });
});
