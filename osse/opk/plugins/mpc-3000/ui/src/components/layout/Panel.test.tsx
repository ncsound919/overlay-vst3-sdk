// @vitest-environment jsdom
import { cleanup, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, describe, expect, it } from 'vitest';
import { Panel, PanelRow } from './Panel';

afterEach(() => cleanup());

describe('Panel', () => {
  it('renders title and children', () => {
    render(
      <Panel title="Soft keys">
        <span>hello-panel</span>
      </Panel>,
    );
    expect(screen.getByText('Soft keys')).toBeTruthy();
    expect(screen.getByText('hello-panel')).toBeTruthy();
  });

  it('renders without title', () => {
    const { container } = render(
      <Panel>
        <span>no-title-child</span>
      </Panel>,
    );
    expect(screen.getByText('no-title-child')).toBeTruthy();
    expect(container.querySelector('h2')).toBeNull();
  });

  it('collapses and expands when the header is clicked', () => {
    const { container } = render(
      <Panel title="Collapse me" collapsible>
        <span>hidden-body</span>
      </Panel>,
    );
    const toggle = container.querySelector('button[aria-expanded]') as HTMLButtonElement;
    expect(toggle).toBeTruthy();
    expect(screen.getByText('hidden-body')).toBeTruthy();
    fireEvent.click(toggle);
    expect(screen.queryByText('hidden-body')).toBeNull();
    fireEvent.click(toggle);
    expect(screen.getByText('hidden-body')).toBeTruthy();
  });

  it('stays open when not collapsible', () => {
    render(
      <Panel title="Fixed">
        <span>always-here</span>
      </Panel>,
    );
    expect(screen.getByText('always-here')).toBeTruthy();
  });

  it('applies custom class names', () => {
    const { container } = render(
      <Panel title="T" className="custom-class" bodyClassName="custom-body">
        <span>x</span>
      </Panel>,
    );
    expect(container.firstChild).toBeTruthy();
    expect(container.innerHTML).toContain('custom-class');
    expect(container.innerHTML).toContain('custom-body');
  });
});

describe('PanelRow', () => {
  it('renders label and value with title tooltip', () => {
    render(<PanelRow label="Voices" value="4" />);
    expect(screen.getByText('Voices')).toBeTruthy();
    expect(screen.getByText('4')).toBeTruthy();
    expect(screen.getByTitle('4')).toBeTruthy();
  });

  it('applies mono class when requested', () => {
    const { container } = render(<PanelRow label="L" value="v" mono />);
    expect(container.innerHTML).toContain('font-mono-tech');
  });
});
