// @vitest-environment jsdom
import { act, cleanup, fireEvent, render, screen, waitFor } from '@testing-library/react';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';

const engine = vi.hoisted(() => ({
  requestBrowserManifest: vi.fn(),
  importSamplePath: vi.fn(),
  importSampleToPad: vi.fn(),
  selectPad: vi.fn(),
  selectWorkspace: vi.fn(),
  openSampleFx: vi.fn(),
}));

vi.mock('../hooks/useEngine', () => ({ engineActions: engine }));

vi.mock('../lib/workflowPrefs', () => ({
  getWorkflowPrefs: () => ({ autoOpenEditorOnSend: true, autoAdvancePad: true }),
}));

import { BrowserWorkspace, fileListToNode } from './BrowserWorkspace';
import { applyEvent, getState } from '../state/store';

class FakeAudio {
  src = '';
  onended: (() => void) | null = null;
  play = vi.fn(async () => {});
  pause = vi.fn();
}

const manifest = {
  summary: { compartments: 1, bankRoot: 'E:/Soundbanks' },
  compartments: [{ id: 'c1', kind: 'drums', group: 'Kick bank', name: 'Kit Kicks', count: 3 }],
};
const doc = {
  id: 'c1', kind: 'drums', group: 'Kick bank', name: 'Kit Kicks', count: 3,
  items: [
    { n: 'Kick A', p: 'k/a.wav', s: 'kick', d: 0.4, sr: 44100 },
    { n: 'Kick B', p: 'k/b.wav', s: 'kick', d: 1.2, sr: 44100 },
    { n: 'Snare A', p: 's/a.wav', s: 'snare', d: 0.7, sr: 48000 },
  ],
};

beforeEach(() => {
  localStorage.clear();
  vi.stubGlobal('Audio', FakeAudio);
  vi.stubGlobal('fetch', vi.fn(async () => Promise.reject(new Error('offline'))));
  vi.stubGlobal('URL', { createObjectURL: vi.fn(() => 'blob:kit'), revokeObjectURL: vi.fn() });
  Object.defineProperty(navigator, 'clipboard', {
    configurable: true,
    value: { writeText: vi.fn(async () => {}) },
  });
  vi.spyOn(HTMLAnchorElement.prototype, 'click').mockImplementation(() => {});
});

afterEach(() => {
  cleanup();
  vi.unstubAllGlobals();
  vi.restoreAllMocks();
  delete (navigator as unknown as { clipboard?: unknown }).clipboard;
});

async function openCompartment() {
  vi.stubGlobal('fetch', vi.fn(async (url: string) => ({
    ok: true,
    json: async () => (String(url).includes('compartments') ? doc : manifest),
  })));
  render(<BrowserWorkspace />);
  fireEvent(window, new CustomEvent('mpc:browser-manifest', { detail: { manifest, path: manifest.summary.bankRoot } }));
  fireEvent.click(await screen.findByText('Kit Kicks'));
  await screen.findByText('Kick A');
}

function fileList(files: File[]): FileList {
  const list = { length: files.length } as FileList;
  files.forEach((file, i) => Object.defineProperty(list, i, { value: file }));
  return list;
}

function makeFile(path: string, size = 8): File {
  const file = new File([new Uint8Array(size)], path.split('/').pop() as string);
  Object.defineProperty(file, 'webkitRelativePath', { value: path });
  return file;
}

describe('BrowserWorkspace', () => {
  it('renders the folder tree and file list', () => {
    const { container } = render(<BrowserWorkspace />);
    expect(container.firstChild).toBeTruthy();
    expect(screen.getAllByText('browser').length).toBeGreaterThan(0);
    expect(screen.getAllByText('folders').length).toBeGreaterThan(0);
    expect(screen.getAllByText('files').length).toBeGreaterThan(0);
  });

  it('shows the empty state and both filters', () => {
    render(<BrowserWorkspace />);
    expect(screen.getAllByPlaceholderText('search folders').length).toBeGreaterThan(0);
    expect(screen.getAllByPlaceholderText('filter files...').length).toBeGreaterThan(0);
    expect(screen.getAllByText(/No bank folders yet/).length).toBeGreaterThan(0);
    expect(screen.getAllByText(/drop a folder to browse it/).length).toBeGreaterThan(0);
  });

  it('exposes a folder picker for local folders', () => {
    const { container } = render(<BrowserWorkspace />);
    expect(screen.getAllByText('Open Folder').length).toBeGreaterThan(0);
    const input = container.querySelector('input[type="file"]') as HTMLInputElement;
    expect(input).toBeTruthy();
    expect(input.hasAttribute('webkitdirectory')).toBe(true);

    // The button is the only way to the picker; the hidden input needs a click.
    const click = vi.spyOn(HTMLInputElement.prototype, 'click').mockImplementation(() => {});
    fireEvent.click(screen.getByTitle('Open a folder from this computer'));
    expect(click).toHaveBeenCalledTimes(1);
    click.mockRestore();

    // Dragging a folder over the tree highlights it until the drag leaves.
    const tree = screen.getByText('drop a folder to browse it').parentElement as HTMLElement;
    fireEvent.dragOver(tree, { dataTransfer: { types: ['Files'], getData: () => '' } });
    expect(tree.className).toContain('ring-1');
    fireEvent.dragLeave(tree);
    expect(tree.className).not.toContain('ring-1');
  });

  it('builds a folder tree from a picked directory', () => {
    const picked = [makeFile('MyDrums/Kicks/kick_b.wav'), makeFile('MyDrums/Kicks/kick_a.wav'), makeFile('MyDrums/hello.txt')];

    // jsdom has no DataTransfer/FileList constructor; the helper only needs an
    // array-like of Files with webkitRelativePath.
    const root = fileListToNode(picked as unknown as FileList, 'Local folder');
    expect(root.name).toBe('MyDrums');
    expect(root.dirs.map((d) => d.name)).toEqual(['Kicks']);
    expect(root.dirs[0].files.map((f) => f.name)).toEqual(['kick_a.wav', 'kick_b.wav']);
    expect(root.files.map((f) => f.name)).toEqual(['hello.txt']);

    // Sibling folders sort by name so the tree is stable between picks.
    const sorted = fileListToNode(
      [makeFile('Root/Beta/b.wav'), makeFile('Root/Alpha/a.wav')] as unknown as FileList,
      'Local folder',
    );
    expect(sorted.dirs.map((d) => d.name)).toEqual(['Alpha', 'Beta']);
  });

  it('filters the file list by slot', async () => {
    await openCompartment();
    const select = screen.getByLabelText('filter by slot') as HTMLSelectElement;
    // all slots + kick + snare
    expect(select.options.length).toBe(3);

    fireEvent.change(select, { target: { value: 'snare' } });
    expect(screen.getByText('Snare A')).toBeTruthy();
    expect(screen.queryByText('Kick A')).toBeNull();
  });

  it('filters files by text and clears the slot filter', async () => {
    await openCompartment();
    fireEvent.change(screen.getByPlaceholderText('filter files...'), { target: { value: 'snare' } });
    await waitFor(() => expect(screen.queryByText('Kick A')).toBeNull());
    fireEvent.change(screen.getByPlaceholderText('filter files...'), { target: { value: 'kick' } });
    await screen.findByText('Kick A');
    expect(screen.queryByText('Snare A')).toBeNull();

    fireEvent.change(screen.getByPlaceholderText('filter files...'), { target: { value: 'zzz' } });
    await screen.findByText('No sounds match the filter.');
  });

  it('previews a sample and stops it on the second click', async () => {
    await openCompartment();
    const item = screen.getByText('Kick A').closest('div[class*="cursor-grab"]') as HTMLElement;
    const preview = item.querySelector('button') as HTMLButtonElement;
    fireEvent.click(preview);
    const audio = (screen.getByText('Kick A').closest('div[class*="cursor-grab"]') as HTMLElement).querySelector('button') as HTMLButtonElement;
    expect(audio).toBeTruthy();
    fireEvent.click(audio);
    expect(engine.selectWorkspace).not.toHaveBeenCalled();
  });

  it('sends the selected sample to the target pad and advances', async () => {
    await openCompartment();
    fireEvent.click(screen.getByText('Kick A'));
    const send = screen.getByText('Send to Pad') as HTMLButtonElement;
    expect(send.disabled).toBe(false);
    fireEvent.click(send);
    expect(engine.selectPad).toHaveBeenCalledWith(0);
    expect(engine.importSampleToPad).toHaveBeenCalledWith('E:\\Soundbanks\\drums\\k\\a.wav', 0);
    expect(screen.getByText(/Loading to pad A01: Kick A/)).toBeTruthy();
    // autoAdvancePad moves the bookkeeping target to the next pad.
    expect((screen.getByText('Send to Pad') as HTMLButtonElement).disabled).toBe(false);
    fireEvent.click(await screen.findByText('Kick B'));
    fireEvent.click(screen.getByText('Send to Pad'));
    expect(engine.importSampleToPad).toHaveBeenLastCalledWith('E:\\Soundbanks\\drums\\k\\b.wav', 1);
  });

  it('sends to the next empty pad and fills the remaining pads', async () => {
    await openCompartment();
    fireEvent.click(screen.getByText('Kick A'));
    fireEvent.click(screen.getByText('Next Empty'));
    expect(engine.importSampleToPad).toHaveBeenLastCalledWith('E:\\Soundbanks\\drums\\k\\a.wav', 0);

    fireEvent.click(screen.getByText('Kick B'), { ctrlKey: true });
    expect(screen.getByText('2 sel')).toBeTruthy();
    fireEvent.click(screen.getByText('Fill Pads'));
    expect(screen.getByText(/Loaded 2 samples to A01/)).toBeTruthy();
    expect(engine.importSampleToPad).toHaveBeenCalledTimes(3);
  });

  it('sends the selected sample to the editor, tape and clipboard path', async () => {
    await openCompartment();
    fireEvent.click(screen.getByText('Kick A'));
    fireEvent.click(screen.getByText('Editor'));
    expect(engine.importSamplePath).toHaveBeenCalledWith('E:\\Soundbanks\\drums\\k\\a.wav');
    expect(engine.selectWorkspace).toHaveBeenCalledWith('editor');

    fireEvent.click(screen.getByText('Tape'));
    expect(engine.openSampleFx).toHaveBeenCalledWith('tape');

    fireEvent.click(screen.getByText('Path'));
    expect(navigator.clipboard.writeText).toHaveBeenCalledWith('E:\\Soundbanks\\drums\\k\\a.wav');
  });

  it('clicking Refresh does not crash', () => {
    render(<BrowserWorkspace />);
    const refresh = screen.getAllByText('Refresh');
    expect(refresh.length).toBeGreaterThan(0);
    fireEvent.click(refresh[0]);
    expect(engine.requestBrowserManifest).toHaveBeenCalledTimes(2);
    expect(screen.getAllByText('browser').length).toBeGreaterThan(0);
  });

  it('opens the kit tools behind the Kit toggle', () => {
    render(<BrowserWorkspace />);
    expect(screen.queryAllByText('16-pad kit').length).toBe(0);
    fireEvent.click(screen.getByTitle('16-pad kit and program tools'));
    expect(screen.getAllByText('16-pad kit').length).toBeGreaterThan(0);
  });

  it('builds a kit, appends layers and exports kit/program JSON', async () => {
    await openCompartment();
    fireEvent.click(screen.getByTitle('16-pad kit and program tools'));
    fireEvent.click(screen.getByText('Kick A'));

    const fillMode = screen.getByTitle(/Fill mode/);
    expect(fillMode.textContent).toContain('Replace');
    fireEvent.click(fillMode);
    expect(screen.getByTitle(/Fill mode/).textContent).toContain('Append');

    fireEvent.click(screen.getByText('Add Layer'));
    expect(screen.getByText(/Added Kick A to kit slot 1/)).toBeTruthy();

    fireEvent.click(screen.getByText('Fill Slots'));
    expect(screen.getByText(/Appended to 1 kit slot/)).toBeTruthy();

    fireEvent.click(screen.getByText('New'));
    expect((screen.getByDisplayValue('New 16-Pad Kit') as HTMLInputElement).value).toBe('New 16-Pad Kit');

    fireEvent.change(screen.getByDisplayValue('New 16-Pad Kit'), { target: { value: 'My Kit' } });
    fireEvent.click(screen.getByText('Export Kit'));
    expect(screen.getByText('Exported kit My Kit')).toBeTruthy();

    fireEvent.change(screen.getByDisplayValue('New Program'), { target: { value: 'My Program' } });
    fireEvent.click(screen.getByText('Export Program'));
    expect(screen.getByText('Exported program My Program')).toBeTruthy();

    fireEvent.click(screen.getByText(/Save to Bank|Save Bank/));
    expect(screen.getByText(/Saved kit to bank file/)).toBeTruthy();
    expect(URL.createObjectURL).toHaveBeenCalledTimes(3);
    expect(HTMLAnchorElement.prototype.click).toHaveBeenCalledTimes(3);
  });

  it('drops sample paths onto a kit slot', async () => {
    await openCompartment();
    fireEvent.click(screen.getByTitle('16-pad kit and program tools'));
    const slot = screen.getAllByTitle('Click to select. Drop sample(s) here to load/append.')[0] as HTMLButtonElement;
    const dataTransfer = {
      types: ['text/plain'],
      getData: (type: string) =>
        type === 'application/x-mpc-sample-paths' ? JSON.stringify(['C:\\samples\\kick_01.wav']) : 'C:\\samples\\kick_01.wav',
      dropEffect: 'none',
    };
    fireEvent.dragOver(slot, { dataTransfer });
    fireEvent.drop(slot, { dataTransfer });
    expect(screen.getByText(/Loaded 1 sample to kit slot 1/)).toBeTruthy();
    expect(screen.getAllByText('kick_01').length).toBeGreaterThan(0);

    // A drag with no multi-path payload falls back to the single sample path.
    const single = {
      types: ['text/plain'],
      getData: (type: string) => (type === 'text/plain' ? 'C:\\samples\\snare_02.wav' : ''),
      dropEffect: 'none',
    };
    fireEvent.drop(slot, { dataTransfer: single });
    expect(screen.getByText(/Loaded 1 sample to kit slot 1/)).toBeTruthy();
    expect(screen.getAllByText('snare_02').length).toBeGreaterThan(0);
  });

  it('opens a local folder from the picker and previews its files', async () => {
    const { container } = render(<BrowserWorkspace />);
    const input = container.querySelector('input[type="file"]') as HTMLInputElement;
    Object.defineProperty(input, 'files', {
      configurable: true,
      value: fileList([makeFile('MyDrums/Kicks/kick_a.wav'), makeFile('MyDrums/hello.txt')]),
    });
    fireEvent.change(input);
    await screen.findByText('this computer');
    expect(screen.getByText('Opened local folder MyDrums')).toBeTruthy();
    // The root only lists top-level files; open the Kicks subfolder for samples.
    fireEvent.click(screen.getByText('Kicks'));
    await screen.findByText('kick_a.wav');

    fireEvent.click(screen.getByText('kick_a.wav'));
    fireEvent.click(screen.getByTitle('Preview'));
    expect((screen.getByTitle('Preview').querySelector('svg')?.outerHTML ?? '').length).toBeGreaterThan(0);
    // Second click stops the preview.
    fireEvent.click(screen.getByTitle('Preview'));
    expect(screen.getByText(/local · preview only/)).toBeTruthy();
  });

  it('drops a directory entry onto the folder tree', async () => {
    const { container } = render(<BrowserWorkspace />);
    const child = {
      isFile: true,
      isDirectory: false,
      name: 'kick_a.wav',
      fullPath: '/Dropped/kick_a.wav',
      file: (cb: (f: File) => void) => cb(new File([new Uint8Array(4)], 'kick_a.wav')),
    };
    const dir = {
      isFile: false,
      isDirectory: true,
      name: 'Dropped',
      fullPath: '/Dropped',
      createReader: () => {
        let done = false;
        return {
          readEntries: (cb: (entries: unknown[]) => void) => {
            const batch = done ? [] : [child];
            done = true;
            cb(batch);
          },
        };
      },
    };
    const dataTransfer = {
      items: [{ webkitGetAsEntry: () => dir }],
      types: ['Files'],
    };
    const hint = screen.getByText('drop a folder to browse it');
    const tree = hint.parentElement as Element;
    fireEvent.dragOver(tree, { dataTransfer });
    fireEvent.drop(tree, { dataTransfer });
    await screen.findByText('Opened local folder Dropped');
    await screen.findByText('kick_a.wav');
    expect(engine.requestBrowserManifest).toHaveBeenCalled();

    // A folder the browser refuses to read has to say so, not fail silently.
    const blocked = {
      isFile: false,
      isDirectory: true,
      name: 'Blocked',
      fullPath: '/Blocked',
      createReader: () => { throw new Error('blocked'); },
    };
    fireEvent.drop(tree, { dataTransfer: { items: [{ webkitGetAsEntry: () => blocked }], types: ['Files'] } });
    await screen.findByText(/Could not read Blocked/);
  });

  it('searches the folder tree with the folder filter', async () => {
    vi.stubGlobal('fetch', vi.fn(async () => Promise.reject(new Error('offline'))));
    render(<BrowserWorkspace />);
    fireEvent(window, new CustomEvent('mpc:browser-manifest', {
      detail: {
        manifest: {
          summary: {},
          compartments: [
            { id: 'c1', kind: 'drums', group: 'Kick bank', name: 'Kit Kicks', count: 3 },
            { id: 'c2', kind: 'rompler', group: 'Synth', name: 'Tags', count: 2 },
          ],
        },
      },
    }));
    await screen.findByText('Kit Kicks');
    fireEvent.change(screen.getByPlaceholderText('search folders'), { target: { value: 'synth' } });
    await waitFor(() => expect(screen.queryByText('Kit Kicks')).toBeNull());
    expect(screen.getByText('Tags')).toBeTruthy();

    fireEvent.change(screen.getByPlaceholderText('search folders'), { target: { value: 'nothing' } });
    await screen.findByText(/No bank folders yet/);
  });

  it('collapses and expands folder groups', async () => {
    vi.stubGlobal('fetch', vi.fn(async () => Promise.reject(new Error('offline'))));
    render(<BrowserWorkspace />);
    fireEvent(window, new CustomEvent('mpc:browser-manifest', {
      detail: { manifest: { summary: {}, compartments: [{ id: 'c1', kind: 'drums', group: 'Kick bank', name: 'Kit Kicks', count: 3 }] } },
    }));
    const group = await screen.findByText('Kick bank');
    fireEvent.click(group);
    await waitFor(() => expect(screen.queryByText('Kit Kicks')).toBeNull());
    fireEvent.click(screen.getByText('Kick bank'));
    await screen.findByText('Kit Kicks');
  });

  it('picks up a queued browser query from a step row', async () => {
    sessionStorage.setItem('mpc-browser-q', 'kick');
    render(<BrowserWorkspace />);
    expect((screen.getByPlaceholderText('filter files...') as HTMLInputElement).value).toBe('kick');
    await waitFor(() => expect(sessionStorage.getItem('mpc-browser-q')).toBeNull());
  });

  it('copies song-bank paths without the async clipboard', async () => {
    const exec = vi.fn();
    Object.defineProperty(document, 'execCommand', { configurable: true, value: exec });
    delete (navigator as unknown as { clipboard?: unknown }).clipboard;
    try {
      const songs = {
        summary: { bankRoot: 'E:/Soundbanks' },
        compartments: [
          { id: 'sm', kind: 'songs', group: 'Music', name: 'Song Music', count: 1 },
          { id: 'sb', kind: 'songs', group: 'Songbank', name: 'Song Bank', count: 1 },
        ],
      };
      vi.stubGlobal('fetch', vi.fn(async (url: string) => ({
        ok: true,
        json: async () => String(url).includes('compartments')
          ? { id: 'sm', kind: 'songs', group: 'Music', name: 'Song Music', count: 1, items: [{ n: 'One', p: 'one.mid' }] }
          : songs,
      })));
      render(<BrowserWorkspace />);
      fireEvent(window, new CustomEvent('mpc:browser-manifest', { detail: { manifest: songs } }));

      fireEvent.click(await screen.findByText('Song Music'));
      fireEvent.click(await screen.findByText('One'));
      fireEvent.click(screen.getByText('Path'));
      expect(exec).toHaveBeenCalledWith('copy');
      // The fallback textarea must not be left behind in the document.
      expect(document.querySelector('textarea')).toBeNull();

      // The songbank group resolves against E:\\music instead of the Music folder.
      fireEvent.click(screen.getByText('Song Bank'));
      fireEvent.click(await screen.findByText('One'));
      fireEvent.click(screen.getByText('Path'));
      expect(exec).toHaveBeenCalledTimes(2);
    } finally {
      delete (document as unknown as { execCommand?: unknown }).execCommand;
    }
  });

  it('refreshes a sparse manifest in dev, sorts folders and reports a failed folder', async () => {
    const full = {
      summary: { bankRoot: 'E:/Soundbanks' },
      compartments: [
        { id: 'd3', kind: 'drums', group: 'Alpha bank', name: 'A kit 2', count: 1 },
        { id: 'd2', kind: 'drums', group: 'Zeta bank', name: 'Z kit', count: 1 },
        { id: 'd1', kind: 'drums', group: 'Alpha bank', name: 'A kit', count: 3 },
        { id: 'r1', kind: 'rompler', group: 'Synth', name: 'Bass', count: 3 },
      ],
    };
    const fetchMock = vi.fn(async (url: string) => {
      if (String(url).includes('manifest.json')) return { ok: true, json: async () => full };
      if (String(url).includes('compartments/r1')) return { ok: false, status: 404, json: async () => ({}) };
      return {
        ok: true,
        json: async () => ({
          id: 'd1', kind: 'drums', group: 'Alpha bank', name: 'A kit', count: 3,
          items: [
            { n: 'Hat Clap', p: 'hats/clap.wav', k: 'hat_closed' },
            { n: 'Loop A', p: 'loops/a.wav' },
            { n: 'Bare', p: 'bare.wav' },
          ],
        }),
      };
    });
    vi.stubGlobal('fetch', fetchMock);

    render(<BrowserWorkspace />);
    // The bridge outside the plugin sends no manifest, so the dev preview reads
    // the kit server's own manifest instead of showing an empty browser.
    fireEvent(window, new CustomEvent('mpc:browser-manifest', { detail: { manifest: { summary: {}, compartments: [] } } }));
    expect(await screen.findByTitle('Z kit')).toBeTruthy();
    expect(fetchMock).toHaveBeenCalledWith('/kit/Index/manifest.json');

    // Kinds, groups and compartments all render in sorted order.
    const text = document.body.textContent ?? '';
    expect(text.indexOf('Alpha bank')).toBeLessThan(text.indexOf('Zeta bank'));
    expect(text.indexOf('A kit')).toBeLessThan(text.indexOf('A kit 2'));

    fireEvent.click(screen.getByTitle('A kit'));
    await screen.findByText('Hat Clap');
    // Missing voice tags fall back to the format, then the directory.
    const slots = screen.getByLabelText('filter by slot') as HTMLSelectElement;
    const slotNames = Array.from(slots.options).map((o) => o.value);
    expect(slotNames).toContain('hat closed');
    expect(slotNames).toContain('loops');
    expect(slotNames).toContain('samples');

    fireEvent.click(screen.getByTitle('Bass'));
    expect(await screen.findByText(/Could not load this folder/)).toBeTruthy();
  });

  it('selects a range, drags the selection and edits the kit', async () => {
    await openCompartment();

    fireEvent.click(screen.getByText('Kick A'));
    fireEvent.click(screen.getByText('Snare A'), { shiftKey: true });
    expect(screen.getByText('3 sel')).toBeTruthy();

    // Dragging a selected row carries the whole selection, not just that row.
    const dataTransfer = { setData: vi.fn(), effectAllowed: 'none' };
    const row = screen.getByText('Kick A').closest('div[class*="cursor-grab"]') as HTMLElement;
    fireEvent.dragStart(row, { dataTransfer });
    const multi = dataTransfer.setData.mock.calls.find(([type]) => type === 'application/x-mpc-sample-paths')?.[1] as string;
    expect(JSON.parse(multi)).toHaveLength(3);
    expect(dataTransfer.setData).toHaveBeenCalledWith(
      'application/x-mpc-sample-path',
      expect.stringContaining('a.wav'),
    );

    fireEvent.click(screen.getAllByTitle('Add to kit slot')[0]);
    expect(screen.getByText(/Added Kick A to kit slot 1/)).toBeTruthy();
    fireEvent.click(screen.getByTitle('16-pad kit and program tools'));

    const layerRow = Array.from(document.querySelectorAll('div[title]'))
      .find((el) => el.getAttribute('title')?.endsWith('a.wav')) as HTMLElement | undefined;
    expect(layerRow).toBeTruthy();
    // The trash button sits beside the titled label, not inside it.
    fireEvent.click(layerRow?.parentElement?.querySelector('button') as HTMLButtonElement);
    await waitFor(() => expect(
      Array.from(document.querySelectorAll('div[title]')).some((el) => el.getAttribute('title')?.endsWith('a.wav')),
    ).toBe(false));

    const base = screen.getByLabelText('kit server base url') as HTMLInputElement;
    fireEvent.change(base, { target: { value: 'http://localhost:9999' } });
    expect(base.value).toBe('http://localhost:9999');

    const slots = screen.getAllByTitle('Click to select. Drop sample(s) here to load/append.');
    fireEvent.click(slots[1]);
    expect(slots[1].className).toContain('bg-[var(--mpc-accent)]/10');
  });

  it('reports a full bank when every pad already holds a slice', async () => {
    await openCompartment();
    const snap = getState();
    // A slice on every pad in bank A is what a loaded program leaves behind.
    act(() => {
      applyEvent({
        type: 'SNAPSHOT',
        params: snap.params,
        transport: snap.transport,
        project: snap.project,
        sample: snap.sample,
        slices: snap.slices,
        pads: snap.pads.map((pad) => ({ ...pad, sliceIndex: pad.pad < 16 ? 0 : null })),
        memory: snap.memory,
        sequencer: snap.sequencer,
        mixer: snap.mixer,
        midi: snap.midi,
      });
    });

    fireEvent.click(screen.getByText('Kick A'));
    fireEvent.click(screen.getByText('Next Empty'));
    expect(screen.getByText('No empty pad in bank A')).toBeTruthy();
  });
});
