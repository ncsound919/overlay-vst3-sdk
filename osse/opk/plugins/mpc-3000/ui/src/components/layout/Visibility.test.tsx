// @vitest-environment jsdom
import { afterEach, describe, expect, it } from 'vitest';
import { cleanup, render, screen } from '@testing-library/react';
import { Show, ShowAny, useAnyVisible } from './Visibility';
import { resetPreferences, setSectionVisible } from '../../lib/preferences';

afterEach(() => {
  cleanup();
  resetPreferences();
});

describe('Show', () => {
  it('renders children for a section visible by default', () => {
    render(
      <Show section="chrome.transport">
        <span>transport controls</span>
      </Show>,
    );
    expect(screen.getByText('transport controls')).toBeTruthy();
  });

  it('hides children for an advanced section under the standard preset', () => {
    render(
      <Show section="editor.externalFx">
        <span>destructive edit</span>
      </Show>,
    );
    expect(screen.queryByText('destructive edit')).toBeNull();
  });

  it('follows setSectionVisible toggles', () => {
    const { rerender } = render(
      <Show section="editor.externalFx">
        <span>destructive edit</span>
      </Show>,
    );
    expect(screen.queryByText('destructive edit')).toBeNull();
    setSectionVisible('editor.externalFx', true);
    rerender(
      <Show section="editor.externalFx">
        <span>destructive edit</span>
      </Show>,
    );
    expect(screen.getByText('destructive edit')).toBeTruthy();
  });
});

describe('ShowAny / useAnyVisible', () => {
  function Probe({ sections }: { sections: Parameters<typeof useAnyVisible>[0] }) {
    return <span>{useAnyVisible(sections) ? 'any-on' : 'any-off'}</span>;
  }

  it('is true when at least one section is visible', () => {
    render(<Probe sections={['chrome.transport', 'editor.sampleEdit']} />);
    expect(screen.getByText('any-on')).toBeTruthy();
  });

  it('ShowAny hides the wrapper when every section is off', () => {
    setSectionVisible('chrome.transport', false);
    setSectionVisible('chrome.program', false);
    render(
      <ShowAny sections={['chrome.transport', 'chrome.program']}>
        <span>chrome bits</span>
      </ShowAny>,
    );
    expect(screen.queryByText('chrome bits')).toBeNull();
  });
});
