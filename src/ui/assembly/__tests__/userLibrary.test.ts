import { addToLibrary, libraryItem, librarySource, readLibrary, removeFromLibrary, type LibraryStorage } from '../userLibrary';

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
