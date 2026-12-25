/**
 * User part library of the assembly page (docs/ui/ASSEMBLY_UI.md, «Пользовательская библиотека»):
 * part documents with a configuration table (the sizes) and mate references, kept in the browser
 * storage. The parts are checked by the kernel (describeLibraryPart) before they are added; an
 * assembly refers to a library part by its source name, so the sources are registered in the module
 * before a document is loaded.
 */
import type { LibraryPartDescription } from '../../wasm/bendcore_assembly_api.mjs';

export const LIBRARY_STORAGE_KEY = 'bendcore.userLibrary.v1';
/** Format of the library file (docs/assembly/FASTENERS.md, 18.1); a data file of a project set. */
export const LIBRARY_FORMAT = 'bendcore-library';
export const LIBRARY_FILE_NAME = 'library.bclib.json';
/** Format of the size table of a library part (data/library/schema/library_table.schema.json). */
export const LIBRARY_TABLE_FORMAT = 'bendcore-library-table';
const SOURCE_PATTERN = /^library\/[^#]+\.part\.json$/;

export interface LibraryItem {
  /** Source name of the part in assemblies: "library/<title>.part.json". */
  source: string;
  title: string;
  /** Part document JSON. */
  text: string;
  sizes: LibraryPartDescription['configurations'];
  mateReferences: string[];
  /** Size table (bendcore-library-table) the text was completed with; kept for the export. */
  table?: Record<string, unknown>;
}

/** An item of the library file. */
export interface LibraryFileItem {
  source: string;
  /** Part document JSON; with a `table` it needs no configuration table of its own. */
  text: string;
  table?: Record<string, unknown>;
}

export interface LibraryFile {
  format: typeof LIBRARY_FORMAT;
  formatVersion: 1;
  items: LibraryFileItem[];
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

/** Kernel functions the import needs (AssemblyKernel). */
export interface LibraryKernel {
  describeLibraryPart(text: string): Promise<LibraryPartDescription> | LibraryPartDescription;
  applyLibraryTable(text: string, table: string, source: string): Promise<string> | string;
}

export interface LibraryImportReport {
  /** Sources added to the library. */
  added: string[];
  /** Sources whose item was replaced by the file's item (option `replace`). */
  replaced: string[];
  /** Name conflicts: the library has another item under the source; kept or replaced as the option says. */
  conflicts: string[];
  /** Items the kernel refused (or the file has damaged): source and reason. */
  failed: { source: string; message: string; code?: string }[];
}

/** The library as the text of a library file (format "bendcore-library"). */
export function exportLibrary(items: readonly LibraryItem[]): string {
  const file: LibraryFile = {
    format: LIBRARY_FORMAT,
    formatVersion: 1,
    items: items.map((x) => ({ source: x.source, text: x.text, ...(x.table ? { table: x.table } : {}) })),
  };
  return JSON.stringify(file);
}

/** True for the text of a library file (without parsing the items). */
export function isLibraryFile(text: string): boolean {
  try {
    const data: unknown = JSON.parse(text);
    return !!data && typeof data === 'object' && (data as { format?: unknown }).format === LIBRARY_FORMAT;
  } catch {
    return false;
  }
}

/** The items of a library file; throws an Error naming the violation. Items are not checked by the kernel here. */
export function parseLibraryFile(text: string): LibraryFileItem[] {
  let data: unknown;
  try {
    data = JSON.parse(text);
  } catch {
    throw new Error('library file: not a JSON document');
  }
  const file = data as Partial<LibraryFile> | null;
  if (!file || typeof file !== 'object' || file.format !== LIBRARY_FORMAT) throw new Error(`library file: format must be "${LIBRARY_FORMAT}"`);
  if (file.formatVersion !== 1) throw new Error('library file: formatVersion must be 1');
  if (!Array.isArray(file.items)) throw new Error('library file: items must be an array');
  const seen = new Set<string>();
  return file.items.map((raw, i) => {
    const item = raw as Partial<LibraryFileItem> | null;
    if (!item || typeof item !== 'object') throw new Error(`library file: item ${i} is not an object`);
    if (typeof item.source !== 'string' || !SOURCE_PATTERN.test(item.source)) throw new Error(`library file: item ${i} has no source of the form library/<name>.part.json`);
    if (seen.has(item.source)) throw new Error(`library file: the source "${item.source}" is used twice`);
    seen.add(item.source);
    if (typeof item.text !== 'string' || item.text.length < 2) throw new Error(`library file: item "${item.source}" has no part text`);
    if (item.table !== undefined && (item.table === null || typeof item.table !== 'object' || Array.isArray(item.table)))
      throw new Error(`library file: the table of "${item.source}" must be an object`);
    return { source: item.source, text: item.text, ...(item.table ? { table: item.table } : {}) };
  });
}

/**
 * Items of a library file checked by the kernel, one by one: a table is applied first (unknown variable,
 * another tableId, a size that does not rebuild are errors of that item), then describeLibraryPart.
 * A source the library already has with another content is a conflict: the library keeps its item unless
 * `replace`. Items with the same source and content are not conflicts. Returns the new library and the report.
 */
export async function importLibrary(
  text: string,
  existing: readonly LibraryItem[],
  kernel: LibraryKernel,
  options: { replace?: boolean } = {},
): Promise<{ items: LibraryItem[]; report: LibraryImportReport }> {
  const report: LibraryImportReport = { added: [], replaced: [], conflicts: [], failed: [] };
  const incoming = parseLibraryFile(text);
  let items = [...existing];
  for (const raw of incoming) {
    try {
      const partText = raw.table ? await kernel.applyLibraryTable(raw.text, JSON.stringify(raw.table), raw.source) : raw.text;
      const description = await kernel.describeLibraryPart(partText);
      const stem = raw.source.replace(/^library\//, '').replace(/\.part\.json$/, '');
      const item: LibraryItem = {
        source: raw.source,
        title: description.name || description.designation || stem,
        text: partText,
        sizes: description.configurations,
        mateReferences: description.mateReferences,
        ...(raw.table ? { table: raw.table } : {}),
      };
      const have = items.find((x) => x.source === item.source);
      if (have && have.text === item.text) continue;
      if (have) {
        report.conflicts.push(item.source);
        if (!options.replace) continue;
        report.replaced.push(item.source);
      } else {
        report.added.push(item.source);
      }
      items = [...items.filter((x) => x.source !== item.source), item];
    } catch (e) {
      const code = e && typeof e === 'object' && 'code' in e ? String((e as { code: unknown }).code) : undefined;
      report.failed.push({ source: raw.source, message: e instanceof Error ? e.message : String(e), ...(code ? { code } : {}) });
    }
  }
  items.sort((a, b) => a.title.localeCompare(b.title));
  return { items, report };
}

/** Stores the whole library; throws when the storage refuses it (quota). */
export function writeLibrary(storage: LibraryStorage | null, items: readonly LibraryItem[]): void {
  storage?.setItem(LIBRARY_STORAGE_KEY, JSON.stringify(items));
}

/**
 * Source texts of the items of a library file of a project set (a table is applied first), for registering
 * them in the module before the assembly is loaded. Throws an Error naming the damaged item.
 */
export async function libraryFileSources(
  text: string,
  kernel: Pick<LibraryKernel, 'applyLibraryTable'>,
): Promise<{ source: string; text: string }[]> {
  const out: { source: string; text: string }[] = [];
  for (const item of parseLibraryFile(text))
    out.push({ source: item.source, text: item.table ? await kernel.applyLibraryTable(item.text, JSON.stringify(item.table), item.source) : item.text });
  return out;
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
