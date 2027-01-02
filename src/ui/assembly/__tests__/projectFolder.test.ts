import {
  FolderPermissionError, MAX_FOLDER_FILES, folderPickerAvailable, folderRoot, obsoletePaths, pickAndReadFolder,
  readFolder, removeObsolete, writeChanged,
} from '../projectFolder';
import type { FolderDirectory, FolderFile } from '../projectFolder';

/** A fake directory handle over a map of path -> content that records every write. */
class FakeDirectory implements FolderDirectory {
  kind = 'directory' as const;
  writes: string[] = [];
  removed: string[] = [];
  permission: PermissionState = 'granted';
  queryAnswer: PermissionState | null = null;
  asked: string[] = [];
  constructor(public name: string, private files: Map<string, string | Uint8Array>, private prefix = '', private root: FakeDirectory | null = null) {}
  private get top(): FakeDirectory { return this.root ?? this; }
  async *values(): AsyncIterable<FolderFile | FolderDirectory> {
    const seen = new Set<string>();
    for (const path of [...this.files.keys()]) {
      if (!path.startsWith(this.prefix)) continue;
      const rest = path.slice(this.prefix.length);
      const slash = rest.indexOf('/');
      if (slash < 0) {
        yield this.fileHandle(rest, path);
      } else {
        const dir = rest.slice(0, slash);
        if (seen.has(dir)) continue;
        seen.add(dir);
        yield new FakeDirectory(dir, this.files, `${this.prefix}${dir}/`, this.top);
      }
    }
  }
  private fileHandle(name: string, path: string): FolderFile {
    const top = this.top;
    const files = this.files;
    return {
      kind: 'file',
      name,
      getFile: async () => {
        const data = files.get(path)!;
        return {
          name,
          text: async () => (typeof data === 'string' ? data : new TextDecoder().decode(data)),
          arrayBuffer: async () => (typeof data === 'string' ? new TextEncoder().encode(data) : data).slice().buffer as ArrayBuffer,
        };
      },
      createWritable: async () => ({
        write: async (data) => { files.set(path, data); top.writes.push(path); },
        close: async () => undefined,
      }),
    };
  }
  async getDirectoryHandle(name: string, options?: { create?: boolean }): Promise<FolderDirectory> {
    const prefix = `${this.prefix}${name}/`;
    const exists = [...this.files.keys()].some((p) => p.startsWith(prefix));
    if (!exists && !options?.create) throw Object.assign(new Error('missing'), { name: 'NotFoundError' });
    return new FakeDirectory(name, this.files, prefix, this.top);
  }
  async getFileHandle(name: string, options?: { create?: boolean }): Promise<FolderFile> {
    const path = `${this.prefix}${name}`;
    if (!this.files.has(path) && !options?.create) throw Object.assign(new Error('missing'), { name: 'NotFoundError' });
    return this.fileHandle(name, path);
  }
  async removeEntry(name: string): Promise<void> {
    const path = `${this.prefix}${name}`;
    if (!this.files.delete(path)) throw Object.assign(new Error('missing'), { name: 'NotFoundError' });
    this.top.removed.push(path);
  }
  async queryPermission(): Promise<PermissionState> { return this.top.queryAnswer ?? this.top.permission; }
  async requestPermission(d: { mode: string }): Promise<PermissionState> { this.top.asked.push(d.mode); return this.top.permission; }
  get contents() { return this.files; }
}

const sample = () => new Map<string, string | Uint8Array>([
  ['plant.bcasm.json', '{"asm":1}'],
  ['parts/plate.json', '{"plate":1}'],
  ['parts/sub/plate.json', '{"other plate":1}'],
  ['notes.txt', 'ignored'],
  ['.git/config.json', '{"git":1}'],
  ['node_modules/x.json', '{}'],
  ['cad/body.step', 'ISO-10303-21;'],
  ['cad/mesh.stl', new Uint8Array([1, 2, 3])],
]);

describe('project folder', () => {
  test('reading is recursive, keeps equal names of subfolders apart and skips service folders and other types', async () => {
    const dir = new FakeDirectory('proj', sample());
    const { folder, files } = await readFolder(dir);
    expect(files.map((f) => f.path)).toEqual([
      'cad/body.step', 'cad/mesh.stl', 'parts/plate.json', 'parts/sub/plate.json', 'plant.bcasm.json',
    ]);
    expect(files.find((f) => f.path === 'parts/plate.json')!.data).toBe('{"plate":1}');
    expect(files.find((f) => f.path === 'parts/sub/plate.json')!.data).toBe('{"other plate":1}');
    // text formats come as strings, the binary STL as bytes
    expect(files.find((f) => f.path === 'cad/body.step')!.data).toBe('ISO-10303-21;');
    expect(Array.from(files.find((f) => f.path === 'cad/mesh.stl')!.data as Uint8Array)).toEqual([1, 2, 3]);
    expect(folder.paths).toEqual(files.map((f) => f.path));
  });

  test('only the changed files are written, with the readwrite permission, folders are created', async () => {
    const dir = new FakeDirectory('proj', sample());
    const { folder, files } = await readFolder(dir);
    dir.queryAnswer = 'prompt';
    dir.asked.length = 0;
    const renamed = files.map((f) => (f.path === 'parts/plate.json' ? { path: 'parts/new/flange.json', data: f.data } : f.path === 'plant.bcasm.json' ? { ...f, data: '{"asm":2}' } : f));
    const written = await writeChanged(folder, renamed, ['parts/new/flange.json', 'plant.bcasm.json']);
    expect(written.sort()).toEqual(['parts/new/flange.json', 'plant.bcasm.json']);
    expect(dir.writes.sort()).toEqual(['parts/new/flange.json', 'plant.bcasm.json']);
    expect(dir.asked).toContain('readwrite');
    expect(dir.contents.get('parts/new/flange.json')).toBe('{"plate":1}');
    // the old file stays until the removal is confirmed
    expect(dir.contents.has('parts/plate.json')).toBe(true);
    expect(obsoletePaths(folder, renamed)).toEqual(['parts/plate.json']);
    expect(await removeObsolete(folder, ['parts/plate.json'])).toEqual(['parts/plate.json']);
    expect(dir.removed).toEqual(['parts/plate.json']);
    expect(obsoletePaths(folder, renamed)).toEqual([]);
  });

  test('a refused permission writes nothing and reports itself', async () => {
    const dir = new FakeDirectory('proj', sample());
    const { folder, files } = await readFolder(dir);
    dir.permission = 'denied';
    await expect(writeChanged(folder, files, ['plant.bcasm.json'])).rejects.toBeInstanceOf(FolderPermissionError);
    expect(dir.writes).toEqual([]);
    await expect(readFolder(dir)).rejects.toBeInstanceOf(FolderPermissionError);
  });

  test('a folder with too many files is refused, not cut', async () => {
    const many = new Map<string, string | Uint8Array>();
    for (let i = 0; i <= MAX_FOLDER_FILES; i += 1) many.set(`f${i}.json`, '{}');
    await expect(readFolder(new FakeDirectory('big', many))).rejects.toThrow(/more than/);
  });

  test('the picker is optional: no API, no buttons; a cancelled dialog is not an error', async () => {
    expect(folderPickerAvailable({})).toBe(false);
    expect(folderPickerAvailable({ showDirectoryPicker: () => undefined })).toBe(true);
    await expect(pickAndReadFolder({})).rejects.toThrow(/not available/);
    const cancel = { showDirectoryPicker: async () => { throw Object.assign(new Error('x'), { name: 'AbortError' }); } };
    expect(await pickAndReadFolder(cancel)).toBeNull();
    const dir = new FakeDirectory('proj', sample());
    const picked = await pickAndReadFolder({ showDirectoryPicker: async () => dir });
    expect(picked!.files).toHaveLength(5);
  });

  test('the root is the assembly nobody includes', () => {
    const inspection = {
      files: [
        { path: 'b.bcasm.json', kind: 'assembly' }, { path: 'a.bcasm.json', kind: 'assembly' }, { path: 'p.json', kind: 'part' },
      ],
      references: [{ from: 'a.bcasm.json', kind: 'subassembly', reference: 'b.bcasm.json', name: '', definition: 1, target: 'b.bcasm.json', missing: false }],
    } as Parameters<typeof folderRoot>[0];
    expect(folderRoot(inspection)).toBe('a.bcasm.json');
    expect(folderRoot({ files: [{ path: 'p.json', kind: 'part' }], references: [] } as Parameters<typeof folderRoot>[0])).toBeNull();
  });
});
