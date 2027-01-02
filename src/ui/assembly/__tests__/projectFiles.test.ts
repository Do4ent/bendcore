import { gatherProject, pickedPath, stepSetMain } from '../projectFiles';
import type { DefinitionInfo } from '../../../wasm/bendcore_assembly_api.mjs';

const definition = (d: Partial<DefinitionInfo>): DefinitionInfo =>
  ({ id: 1, kind: 'part', source: '', external: false, partSource: null, ...d }) as DefinitionInfo;

describe('project file set', () => {
  test('registered sources keep their path, parts stored in the assembly are bound', () => {
    const g = gatherProject(
      'A/1',
      '{}',
      [
        definition({ id: 1 }),
        definition({ id: 2, source: 'lib.json#-01', partSource: 'L' }),
        definition({ id: 3, kind: 'assembly', source: 'sub.bcasm.json', assemblySource: 'S' }),
        definition({ id: 4 }),
        definition({ id: 5, external: true }),
      ],
      [
        { definition: 1, name: 'p.json', text: 'one' },
        { definition: 4, name: 'p.json', text: 'two' },
        { definition: 5, name: 'x.json', text: 'x' },
      ],
      [{ path: 'sub.bcasm.json', data: 'newer' }],
    );
    expect(g.root).toBe('A_1.bcasm.json');
    expect(g.files.map((f) => `${f.path}=${f.data}`)).toEqual([
      'A_1.bcasm.json={}', 'p.json=one', 'lib.json=L', 'sub.bcasm.json=newer', 'p (2).json=two',
    ]);
    expect(g.bindings).toEqual([
      { assembly: 'A_1.bcasm.json', definition: 1, file: 'p.json' },
      { assembly: 'A_1.bcasm.json', definition: 4, file: 'p (2).json' },
    ]);
  });

  test('the library file goes into the set and an added file of the same path replaces it', () => {
    const g = gatherProject('A', '{}', [], [], [], '{"format":"bendcore-library"}');
    expect(g.files.map((f) => f.path)).toEqual(['A.bcasm.json', 'library.bclib.json']);
    expect(gatherProject('A', '{}', [], [], []).files.map((f) => f.path)).toEqual(['A.bcasm.json']);
    const own = gatherProject('A', '{}', [], [], [{ path: 'library.bclib.json', data: 'mine' }], '{"format":"bendcore-library"}');
    expect(own.files.find((f) => f.path === 'library.bclib.json')?.data).toBe('mine');
  });

  test('a picked folder keeps the path below it; the main STEP file names the others', () => {
    expect(pickedPath({ name: 'a.json', webkitRelativePath: 'proj/parts/a.json' })).toBe('parts/a.json');
    expect(pickedPath({ name: 'a.json' })).toBe('a.json');
    expect(stepSetMain([{ path: 'b.stp', data: 'x' }, { path: 'a.stp', data: "#1=DOCUMENT_FILE('b.stp')" }])).toBe('a.stp');
    expect(stepSetMain([{ path: 'a.json', data: '{}' }])).toBeNull();
  });
});
