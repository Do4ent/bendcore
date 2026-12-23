/**
 * User part library of the assembly page (docs/ui/ASSEMBLY_UI.md, «Пользовательская библиотека»):
 * part documents with a configuration table (the sizes) and mate references, kept in the browser
 * storage. The parts are checked by the kernel (describeLibraryPart) before they are added; an
 * assembly refers to a library part by its source name, so the sources are registered in the module
 * before a document is loaded.
 */
import type { LibraryPartDescription } from '../../wasm/bendcore_assembly_api.mjs';

export const LIBRARY_STORAGE_KEY = 'bendcore.userLibrary.v1';

export interface LibraryItem {
  /** Source name of the part in assemblies: "library/<title>.part.json". */
  source: string;
  title: string;
  /** Part document JSON. */
  text: string;
  sizes: LibraryPartDescription['configurations'];
  mateReferences: string[];
}

export type LibraryStorage = Pick<Storage, 'getItem' | 'setItem'>;

/** localStorage, or null where the browser closes it. */
export function browserStorage(): LibraryStorage | null {
  try {
    return typeof window === 'undefined' ? null : window.localStorage;
  } catch {
    return null;
  }
}

export function librarySource(title: string): string {
  return `library/${title.replace(/#/g, '_')}.part.json`;
}

export function libraryItem(fileName: string, text: string, description: LibraryPartDescription): LibraryItem {
  const stem = fileName.replace(/(\.bcpart)?\.json$/i, '');
  const title = description.name || description.designation || stem;
  return {
    source: librarySource(title),
    title,
    text,
    sizes: description.configurations,
    mateReferences: description.mateReferences,
  };
}

export function readLibrary(storage: LibraryStorage | null): LibraryItem[] {
  const raw = storage?.getItem(LIBRARY_STORAGE_KEY);
  if (!raw) return [];
  try {
    const data: unknown = JSON.parse(raw);
    if (!Array.isArray(data)) return [];
    return data.filter(
      (x): x is LibraryItem =>
        !!x && typeof x.source === 'string' && typeof x.title === 'string' && typeof x.text === 'string' && Array.isArray(x.sizes),
    );
  } catch {
    return [];
  }
}

/** Adds the item (replacing one with the same source); throws when the storage refuses it (quota). */
export function addToLibrary(storage: LibraryStorage | null, items: readonly LibraryItem[], item: LibraryItem): LibraryItem[] {
  const next = [...items.filter((x) => x.source !== item.source), item].sort((a, b) => a.title.localeCompare(b.title));
  storage?.setItem(LIBRARY_STORAGE_KEY, JSON.stringify(next));
  return next;
}

export function removeFromLibrary(storage: LibraryStorage | null, items: readonly LibraryItem[], source: string): LibraryItem[] {
  const next = items.filter((x) => x.source !== source);
  storage?.setItem(LIBRARY_STORAGE_KEY, JSON.stringify(next));
  return next;
}
