import {
  addToLibrary,
  exportLibrary,
  importLibrary,
  isLibraryFile,
  libraryFileSources,
  libraryItem,
  librarySource,
  parseLibraryFile,
  readLibrary,
  removeFromLibrary,
  type LibraryKernel,
  type LibraryStorage,
} from '../userLibrary';

function memory(): LibraryStorage & { values: Map<string, string> } {
  const values = new Map<string, string>();
  return {
    values,
    getItem: (k) => values.get(k) ?? null,
    setItem: (k, v) => void values.set(k, v),
  };
}

const description = {
  name: 'Брусок',
  designation: 'РЦ.080.00.010',
  configurations: [{ designation: '-01', fullDesignation: 'РЦ.080.00.010-01', name: 'Большой' }],
  mateReferences: ['Ось'],
};

describe('user part library', () => {
  it('keeps items by source, replaces the same source and survives a reload', () => {
    const storage = memory();
    const first = libraryItem('block.bcpart.json', '{"a":1}', description);
    expect(first.title).toBe('Брусок');
    expect(first.source).toBe('library/Брусок.part.json');
    let items = addToLibrary(storage, [], first);
    items = addToLibrary(storage, items, { ...first, text: '{"a":2}' });
    expect(items).toHaveLength(1);
    expect(readLibrary(storage)).toEqual(items);
    expect(removeFromLibrary(storage, items, first.source)).toEqual([]);
    expect(readLibrary(storage)).toEqual([]);
  });

  it('takes the title from the designation or the file name and drops "#" from the source', () => {
    expect(libraryItem('x.json', '{}', { ...description, name: '' }).title).toBe('РЦ.080.00.010');
    expect(libraryItem('x.bcpart.json', '{}', { ...description, name: '', designation: '' }).title).toBe('x');
    expect(librarySource('a#b')).toBe('library/a_b.part.json');
  });

  it('ignores a damaged or missing storage', () => {
    const storage = memory();
    storage.setItem('bendcore.userLibrary.v1', '{broken');
    expect(readLibrary(storage)).toEqual([]);
    expect(readLibrary(null)).toEqual([]);
  });
});

const table = { format: 'bendcore-library-table', formatVersion: 1, tableId: 'library/Шайба.part.json', rows: [{ designation: 'Ш6', values: { D: 12 } }] };

/** A kernel whose answers follow the part text: "bad" fails the check, a table adds its sizes. */
function fakeKernel(): LibraryKernel & { applied: string[] } {
  const applied: string[] = [];
  return {
    applied,
    applyLibraryTable: (text, tableText, source) => {
      applied.push(source);
      if (!tableText.includes(source)) return Promise.reject(Object.assign(new Error('tableId is not the source'), { code: 'InvalidInput' }));
      return text.endsWith('+table') ? text : `${text}+table`;
    },
    describeLibraryPart: (text) => {
      if (text.startsWith('bad')) return Promise.reject(Object.assign(new Error('a library part needs a configuration table (the sizes)'), { code: 'InvalidInput' }));
      return Promise.resolve({
        name: text.startsWith('washer') ? 'Шайба' : 'Брусок',
        designation: '',
        configurations: [{ designation: 'Ш6', fullDesignation: 'Ш6', name: 'Шайба 6' }],
        mateReferences: ['Ось'],
      });
    },
  };
}

describe('library file', () => {
  it('exports, clears the storage and imports the same items; the table is kept', async () => {
    const kernel = fakeKernel();
    const storage = memory();
    const washer = { source: 'library/Шайба.part.json', text: 'washer', table };
    const block = { source: 'library/Брусок.part.json', text: 'block' };
    const first = await importLibrary(JSON.stringify({ format: 'bendcore-library', formatVersion: 1, items: [washer, block] }), [], kernel);
    expect(first.report).toEqual({ added: ['library/Шайба.part.json', 'library/Брусок.part.json'], replaced: [], conflicts: [], failed: [] });
    const stored = first.items.find((x) => x.source === washer.source)!;
    expect(stored.text).toBe('washer+table');
    expect(stored.table).toEqual(table);
    let items = first.items;
    storage.setItem('bendcore.userLibrary.v1', JSON.stringify(items));
    const text = exportLibrary(items);
    expect(isLibraryFile(text)).toBe(true);
    expect(parseLibraryFile(text).map((x) => x.source)).toEqual(['library/Брусок.part.json', 'library/Шайба.part.json']);
    // The storage is cleared, the file is imported back.
    storage.values.clear();
    expect(readLibrary(storage)).toEqual([]);
    const back = await importLibrary(text, [], kernel);
    expect(back.report.failed).toEqual([]);
    expect(back.report.added).toHaveLength(2);
    expect(back.items).toEqual(items);
    // Importing it again changes nothing and reports no conflict.
    const again = await importLibrary(text, back.items, kernel);
    expect(again.report).toEqual({ added: [], replaced: [], conflicts: [], failed: [] });
    items = again.items;
    expect(items).toEqual(back.items);
  });

  it('reports a name conflict and keeps the library item unless the replacement is asked for', async () => {
    const kernel = fakeKernel();
    const have = libraryItem('block.bcpart.json', 'block', description);
    const file = JSON.stringify({ format: 'bendcore-library', formatVersion: 1, items: [{ source: have.source, text: 'block-2' }] });
    const kept = await importLibrary(file, [have], kernel);
    expect(kept.report.conflicts).toEqual([have.source]);
    expect(kept.report.replaced).toEqual([]);
    expect(kept.items).toEqual([have]);
    const replaced = await importLibrary(file, [have], kernel, { replace: true });
    expect(replaced.report.conflicts).toEqual([have.source]);
    expect(replaced.report.replaced).toEqual([have.source]);
    expect(replaced.items[0].text).toBe('block-2');
  });

  it('refuses a part the kernel refuses and a table of another part, naming the item', async () => {
    const kernel = fakeKernel();
    const file = JSON.stringify({
      format: 'bendcore-library',
      formatVersion: 1,
      items: [
        { source: 'library/Плохая.part.json', text: 'bad part' },
        { source: 'library/Втулка.part.json', text: 'washer', table },
        { source: 'library/Шайба.part.json', text: 'washer', table },
      ],
    });
    const { items, report } = await importLibrary(file, [], kernel);
    expect(report.added).toEqual(['library/Шайба.part.json']);
    expect(report.failed.map((f) => f.source)).toEqual(['library/Плохая.part.json', 'library/Втулка.part.json']);
    expect(report.failed[0].message).toMatch(/configuration table/);
    expect(report.failed[1].code).toBe('InvalidInput');
    expect(items.map((x) => x.source)).toEqual(['library/Шайба.part.json']);
  });

  it('rejects a damaged file as a whole', () => {
    expect(() => parseLibraryFile('{')).toThrow(/not a JSON/);
    expect(() => parseLibraryFile('{"format":"bendcore-standard-table"}')).toThrow(/format/);
    expect(() => parseLibraryFile('{"format":"bendcore-library","formatVersion":2,"items":[]}')).toThrow(/formatVersion/);
    expect(() => parseLibraryFile('{"format":"bendcore-library","formatVersion":1,"items":[{"source":"x.json","text":"{}"}]}')).toThrow(/source/);
    const twice = { source: 'library/A.part.json', text: '{}' };
    expect(() => parseLibraryFile(JSON.stringify({ format: 'bendcore-library', formatVersion: 1, items: [twice, twice] }))).toThrow(/twice/);
    expect(isLibraryFile('{"format":"bendcore-library-table"}')).toBe(false);
    expect(isLibraryFile('nope')).toBe(false);
  });

  it('gives the sources of the items of a project library file with their tables applied', async () => {
    const kernel = fakeKernel();
    const file = JSON.stringify({
      format: 'bendcore-library',
      formatVersion: 1,
      items: [{ source: 'library/Брусок.part.json', text: 'block' }, { source: 'library/Шайба.part.json', text: 'washer', table }],
    });
    expect(await libraryFileSources(file, kernel)).toEqual([
      { source: 'library/Брусок.part.json', text: 'block' },
      { source: 'library/Шайба.part.json', text: 'washer+table' },
    ]);
    expect(kernel.applied).toEqual(['library/Шайба.part.json']);
  });
});
