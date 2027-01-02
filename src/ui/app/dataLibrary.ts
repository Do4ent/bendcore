// The user's own materials and standard tables, and the data files of the open project
// (docs/assembly/STANDARD_DATA.md). The user level lives in the browser storage; the project level
// is read from the files of the project set and lives as long as that set is open. Every new WASM
// worker (also after a recovery) gets both through applyDataLibraries.

export type DataLevel = 'user' | 'project';

/** A material as written in a 'bendcore-materials' document (docs/kernel/ANALYSIS.md). */
export interface MaterialRecord {
  id: string;
  name: string;
  category: string;
  density_kg_m3: number;
  young_modulus_mpa?: number;
  poisson_ratio?: number;
  yield_strength_mpa?: number;
  thermal_conductivity_w_mk?: number;
  color: string;
  source: string;
  verified: boolean;
  designation?: string;
  standard?: string;
  edition?: string;
  version?: number;
}

const MATERIALS_KEY = 'bendcore.userMaterials';
const TABLES_KEY = 'bendcore.userStandardTables';

export interface DataStorage {
  getItem(key: string): string | null;
  setItem(key: string, value: string): void;
}

function storage(): DataStorage | null {
  try {
    return typeof window === 'undefined' ? null : window.localStorage;
  } catch {
    return null;
  }
}

export function materialsDocument(materials: readonly MaterialRecord[]): string {
  return JSON.stringify({ format: 'bendcore-materials', version: 2, materials }, null, 2);
}

/** The materials of a 'bendcore-materials' document or material set; [] for anything else. */
export function materialsOfDocument(text: string): MaterialRecord[] {
  try {
    const doc = JSON.parse(text) as { format?: string; materials?: MaterialRecord[] };
    const known = doc.format === 'bendcore-materials' || doc.format === 'bendcore-material-set';
    return known && Array.isArray(doc.materials) ? doc.materials : [];
  } catch {
    return [];
  }
}

/** `added` over `base` by id. */
export function mergeMaterials(base: readonly MaterialRecord[], added: readonly MaterialRecord[]): MaterialRecord[] {
  const out = new Map(base.map((m) => [m.id, m]));
  for (const m of added) out.set(m.id, m);
  return [...out.values()];
}

export function readUserMaterials(store: DataStorage | null = storage()): MaterialRecord[] {
  return materialsOfDocument(store?.getItem(MATERIALS_KEY) ?? '');
}

export function writeUserMaterials(materials: readonly MaterialRecord[], store: DataStorage | null = storage()): void {
  store?.setItem(MATERIALS_KEY, materialsDocument(materials));
}

export function readUserTables(store: DataStorage | null = storage()): string[] {
  try {
    const list = JSON.parse(store?.getItem(TABLES_KEY) ?? '[]') as unknown;
    return Array.isArray(list) ? list.filter((t): t is string => typeof t === 'string') : [];
  } catch {
    return [];
  }
}

const tableIdOf = (text: string): string => {
  try {
    return String((JSON.parse(text) as { tableId?: unknown }).tableId ?? '');
  } catch {
    return '';
  }
};

/** Keeps one table of the user per tableId. */
export function storeUserTable(text: string, store: DataStorage | null = storage()): void {
  const id = tableIdOf(text);
  store?.setItem(TABLES_KEY, JSON.stringify([...readUserTables(store).filter((t) => tableIdOf(t) !== id), text]));
}

export function clearUserTables(store: DataStorage | null = storage()): void {
  store?.setItem(TABLES_KEY, '[]');
}

// ------------------------------------------------------------------ project data

let projectMaterials: MaterialRecord[] = [];
let projectTables: string[] = [];

/** Takes the data files of a project set (materials and standard tables; other files are skipped). */
export function setProjectData(files: readonly { path: string; data: string | Uint8Array }[]): void {
  projectMaterials = [];
  projectTables = [];
  for (const f of files) {
    if (!f.path.toLowerCase().endsWith('.json')) continue;
    const text = typeof f.data === 'string' ? f.data : new TextDecoder().decode(f.data);
    projectMaterials = mergeMaterials(projectMaterials, materialsOfDocument(text));
    if (text.includes('"bendcore-standard-table"') && tableIdOf(text)) projectTables.push(text);
  }
}

export function clearProjectData(): void {
  projectMaterials = [];
  projectTables = [];
}

// ------------------------------------------------------------------ the kernel

/** The calls of a module (through its worker: every call returns a promise). */
export interface DataTarget {
  loadMaterials(level: DataLevel, text: string): unknown;
  loadStandardTable?: (level: DataLevel, text: string) => unknown;
  clearStandardTables?: (level: DataLevel) => unknown;
}

/**
 * Loads both levels into a module; a level without data is cleared. `tables` = false for modules
 * without standard tables. Returns the problems of the files that were not loaded.
 */
export async function applyDataLibraries(target: DataTarget, tables = false): Promise<string[]> {
  const problems: string[] = [];
  const levels: [DataLevel, MaterialRecord[], string[]][] = [
    ['user', readUserMaterials(), readUserTables()],
    ['project', projectMaterials, projectTables],
  ];
  for (const [level, materials, tableTexts] of levels) {
    try {
      await target.loadMaterials(level, materials.length ? materialsDocument(materials) : '');
    } catch (e) {
      problems.push((e as Error).message);
    }
    if (!tables) continue;
    try {
      await target.clearStandardTables!(level);
      for (const text of tableTexts) {
        const report = (await target.loadStandardTable!(level, text)) as { ok: boolean; errors: string[] };
        if (!report.ok) problems.push(...report.errors);
      }
    } catch (e) {
      problems.push((e as Error).message);
    }
  }
  return problems;
}
