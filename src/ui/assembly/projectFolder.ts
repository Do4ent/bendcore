/**
 * Project folder through the File System Access API (docs/assembly/EXCHANGE.md, section "Project
 * folder"): the folder is read recursively into the file set of the project panel and the changed
 * files are written back in place. Without the API the panel keeps the file picker and the
 * downloads. A file removed from the set (renamed) is never deleted on its own: the panel offers
 * the removal and asks for a confirmation first.
 */

import type { ProjectFile, ProjectInspection } from '../../wasm/bendcore_assembly_api.mjs';

/** The part of FileSystemFileHandle the module uses. */
export interface FolderFile {
  kind: 'file';
  name: string;
  getFile(): Promise<{ name: string; text(): Promise<string>; arrayBuffer(): Promise<ArrayBuffer> }>;
  createWritable(): Promise<{ write(data: string | Uint8Array): Promise<void>; close(): Promise<void> }>;
}

/** The part of FileSystemDirectoryHandle the module uses. */
export interface FolderDirectory {
  kind: 'directory';
  name: string;
  values(): AsyncIterable<FolderFile | FolderDirectory>;
  getDirectoryHandle(name: string, options?: { create?: boolean }): Promise<FolderDirectory>;
  getFileHandle(name: string, options?: { create?: boolean }): Promise<FolderFile>;
  removeEntry(name: string): Promise<void>;
  queryPermission?(descriptor: { mode: 'read' | 'readwrite' }): Promise<PermissionState>;
  requestPermission?(descriptor: { mode: 'read' | 'readwrite' }): Promise<PermissionState>;
}

/** The folder is open: its handle and the paths that were read from it. */
export interface OpenedFolder {
  handle: FolderDirectory;
  paths: string[];
}

/** The permission was refused by the user (or the browser). */
export class FolderPermissionError extends Error {
  constructor(public readonly mode: 'read' | 'readwrite') {
    super(`permission '${mode}' for the project folder was refused`);
    this.name = 'FolderPermissionError';
  }
}

type PickerWindow = { showDirectoryPicker?: (options?: { mode?: 'read' | 'readwrite' }) => Promise<FolderDirectory> };

/** True when the browser offers the directory picker. */
export function folderPickerAvailable(host: object = window): boolean {
  return 'showDirectoryPicker' in host;
}

/** Folders skipped on reading: version control and package caches hold no project files. */
const SKIPPED_DIRECTORIES = new Set(['.git', '.svn', '.hg', 'node_modules']);
/** Extensions of project files: documents, data and the geometry formats the set refers to. */
const PROJECT_FILE = /\.(json|step|stp|iges|igs|brep|stl|svg|dxf)$/i;
const TEXT_FILE = /\.(json|step|stp|iges|igs|svg|dxf)$/i;
/** Upper limit of the files read at once; a larger folder is refused instead of being cut. */
export const MAX_FOLDER_FILES = 2000;

export function isProjectFileName(name: string): boolean {
  return PROJECT_FILE.test(name);
}

async function ensurePermission(handle: FolderDirectory, mode: 'read' | 'readwrite'): Promise<void> {
  if (!handle.queryPermission && !handle.requestPermission) return;
  if (handle.queryPermission && (await handle.queryPermission({ mode })) === 'granted') return;
  if (handle.requestPermission && (await handle.requestPermission({ mode })) === 'granted') return;
  throw new FolderPermissionError(mode);
}

async function readInto(dir: FolderDirectory, prefix: string, out: ProjectFile[]): Promise<void> {
  const entries: (FolderFile | FolderDirectory)[] = [];
  for await (const entry of dir.values()) entries.push(entry);
  entries.sort((a, b) => (a.name < b.name ? -1 : a.name > b.name ? 1 : 0));
  for (const entry of entries) {
    if (entry.kind === 'directory') {
      if (!SKIPPED_DIRECTORIES.has(entry.name) && !entry.name.startsWith('.')) await readInto(entry, `${prefix}${entry.name}/`, out);
      continue;
    }
    if (!PROJECT_FILE.test(entry.name)) continue;
    if (out.length >= MAX_FOLDER_FILES) throw new Error(`the folder holds more than ${MAX_FOLDER_FILES} project files`);
    const file = await entry.getFile();
    out.push({
      path: `${prefix}${entry.name}`,
      data: TEXT_FILE.test(entry.name) ? await file.text() : new Uint8Array(await file.arrayBuffer()),
    });
  }
}

/** Reads the project files of the folder recursively; the paths are relative to the folder. */
export async function readFolder(handle: FolderDirectory): Promise<{ folder: OpenedFolder; files: ProjectFile[] }> {
  await ensurePermission(handle, 'read');
  const files: ProjectFile[] = [];
  await readInto(handle, '', files);
  return { folder: { handle, paths: files.map((f) => f.path) }, files };
}

/** Asks for the folder (the browser's dialog) and reads it. */
export async function pickAndReadFolder(host: PickerWindow = window as PickerWindow): Promise<{ folder: OpenedFolder; files: ProjectFile[] } | null> {
  if (!host.showDirectoryPicker) throw new Error('the directory picker is not available');
  let handle: FolderDirectory;
  try {
    handle = await host.showDirectoryPicker({ mode: 'readwrite' });
  } catch (e) {
    if ((e as { name?: string } | null)?.name === 'AbortError') return null;
    throw e;
  }
  return readFolder(handle);
}

async function directoryOf(root: FolderDirectory, segments: string[], create: boolean): Promise<FolderDirectory> {
  let dir = root;
  for (const s of segments) dir = await dir.getDirectoryHandle(s, { create });
  return dir;
}

/** Writes the files of `paths` (the changed ones) into the folder and returns the written paths. */
export async function writeChanged(folder: OpenedFolder, files: ProjectFile[], paths: string[]): Promise<string[]> {
  await ensurePermission(folder.handle, 'readwrite');
  const written: string[] = [];
  for (const f of files) {
    if (!paths.includes(f.path)) continue;
    const segments = f.path.split('/');
    const name = segments.pop()!;
    const dir = await directoryOf(folder.handle, segments, true);
    const handle = await dir.getFileHandle(name, { create: true });
    const stream = await handle.createWritable();
    await stream.write(f.data);
    await stream.close();
    written.push(f.path);
  }
  folder.paths = [...new Set([...folder.paths, ...written])];
  return written;
}

/** Files read from the folder that the set no longer holds (renamed or replaced). */
export function obsoletePaths(folder: OpenedFolder, files: ProjectFile[]): string[] {
  const now = new Set(files.map((f) => f.path));
  return folder.paths.filter((p) => !now.has(p));
}

/** Removes the files from the folder; the caller has asked the user first. */
export async function removeObsolete(folder: OpenedFolder, paths: string[]): Promise<string[]> {
  await ensurePermission(folder.handle, 'readwrite');
  const removed: string[] = [];
  for (const p of paths) {
    const segments = p.split('/');
    const name = segments.pop()!;
    try {
      const dir = await directoryOf(folder.handle, segments, false);
      await dir.removeEntry(name);
      removed.push(p);
    } catch (e) {
      if ((e as { name?: string } | null)?.name !== 'NotFoundError') throw e;
      removed.push(p);
    }
  }
  folder.paths = folder.paths.filter((p) => !removed.includes(p));
  return removed;
}

/**
 * The assembly file the folder opens: an assembly no other file refers to as a subassembly; of
 * several, the first by path. Null when the folder holds no assembly.
 */
export function folderRoot(inspection: ProjectInspection): string | null {
  const assemblies = inspection.files.filter((f) => f.kind === 'assembly').map((f) => f.path).sort();
  const referenced = new Set(inspection.references.filter((r) => r.kind === 'subassembly').map((r) => r.target));
  return assemblies.find((p) => !referenced.has(p)) ?? assemblies[0] ?? null;
}
