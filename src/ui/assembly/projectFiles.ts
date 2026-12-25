/**
 * The project file set of the assembly page (docs/assembly/EXCHANGE.md): which documents go into
 * the set the reference manager and the packaging work on, and helpers for picked files.
 */

import type { DefinitionInfo, ProjectFile, ProjectPackOptions } from '../../wasm/bendcore_assembly_api.mjs';
import { LIBRARY_FILE_NAME } from './userLibrary';

export interface PartSourceText {
  definition: number;
  name: string;
  text: string;
}

export type Binding = NonNullable<ProjectPackOptions['bindings']>[number];

export interface GatheredProject {
  root: string;
  files: ProjectFile[];
  /** Parts stored in the assembly whose document file is in the set: the packaging links them. */
  bindings: Binding[];
}

const sourcePath = (source: string): string => source.split('#')[0];

/** A file name as a path of the set: no separators or '#'. */
export function fileNameOf(name: string): string {
  return name.replace(/[\\/#]/g, '_') || 'file';
}

export function rootFileName(assemblyName: string): string {
  return `${fileNameOf(assemblyName || 'assembly')}.bcasm.json`;
}

/**
 * The open assembly with the documents the editor knows: registered sources of its definitions
 * and the part files inserted by hand. `added` (files chosen by the user) replaces files of the
 * same path. `library` (the text of the library file, exportLibrary) goes into the set as
 * LIBRARY_FILE_NAME, a data file the packaging takes with the project (docs/assembly/FASTENERS.md, 18.4).
 */
export function gatherProject(
  assemblyName: string,
  text: string,
  definitions: DefinitionInfo[],
  parts: PartSourceText[],
  added: ProjectFile[],
  library: string | null = null,
): GatheredProject {
  const root = rootFileName(assemblyName);
  const files = new Map<string, ProjectFile['data']>([[root, text]]);
  const bindings: Binding[] = [];
  for (const d of definitions) {
    if (d.external && !d.source) continue;
    if (d.kind === 'assembly') {
      if (d.source && d.assemblySource) files.set(sourcePath(d.source), d.assemblySource);
      continue;
    }
    if (d.source) {
      const registered = d.partSource ?? parts.find((p) => p.definition === d.id)?.text;
      if (registered) files.set(sourcePath(d.source), registered);
      continue;
    }
    const part = parts.find((p) => p.definition === d.id);
    if (!part || d.external) continue;
    const name = fileNameOf(part.name);
    let path = name;
    for (let n = 2; files.has(path) && files.get(path) !== part.text; n += 1) path = name.replace(/(\.[^.]*)*$/, ` (${n})$&`);
    files.set(path, part.text);
    bindings.push({ assembly: root, definition: d.id, file: path });
  }
  if (library) files.set(LIBRARY_FILE_NAME, library);
  for (const f of added) files.set(f.path, f.data);
  return { root, files: [...files].map(([path, data]) => ({ path, data })), bindings };
}

/** Path of a picked file: inside a chosen folder the path below it, else the name. */
export function pickedPath(file: { name: string; webkitRelativePath?: string }): string {
  const relative = file.webkitRelativePath ?? '';
  const slash = relative.indexOf('/');
  return slash >= 0 ? relative.slice(slash + 1) : file.name;
}

const TEXT_FILE = /\.(json|step|stp|iges|igs)$/i;

export async function readProjectFiles(list: ArrayLike<File>): Promise<ProjectFile[]> {
  return Promise.all(
    Array.from(list).map(async (f) => ({
      path: pickedPath(f),
      data: TEXT_FILE.test(f.name) ? await f.text() : new Uint8Array(await f.arrayBuffer()),
    })),
  );
}

/** The main file of a STEP set is the one that names the external files. */
export function stepSetMain(files: ProjectFile[]): string | null {
  const step = files.filter((f) => /\.(step|stp)$/i.test(f.path));
  const main = step.find((f) => typeof f.data === 'string' && f.data.includes('DOCUMENT_FILE('));
  return (main ?? step[0])?.path ?? null;
}
