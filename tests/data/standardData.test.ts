// data/standards and data/materials against their schemas (docs/assembly/STANDARD_DATA.md): the same
// check as the ctest standard_data_schema, so that a JSON edit is caught without a C++ build.

import { execFileSync } from 'child_process';
import * as path from 'path';

describe('standard tables and materials', () => {
  it('pass their JSON schemas and uniqueness rules', () => {
    const script = path.join(__dirname, '..', '..', 'scripts', 'check_standard_data.py');
    const out = execFileSync('python3', [script], { encoding: 'utf-8' });
    expect(out.trim().split('\n').pop()).toBe('OK');
  });

  it('checks the rows of springPosition tables and the library tables (a wrong tableId or variable is refused)', () => {
    const script = path.join(__dirname, '..', '..', 'scripts', 'check_standard_data.py');
    const code = `
import importlib.util, json, sys
spec = importlib.util.spec_from_file_location("check_standard_data", ${JSON.stringify(script)})
m = importlib.util.module_from_spec(spec)
spec.loader.exec_module(m)
table = {"format": "bendcore-library-table", "formatVersion": 1, "tableId": "library/A.part.json",
         "rows": [{"designation": "x", "values": {"D": 1}, "verification": {"verified": False, "verifiedBy": None, "verifiedAt": None, "clause": None}}]}
def errors(**changes):
    m.errors.clear()
    t = json.loads(json.dumps(table))
    t.update(changes)
    m.check_library_table(t, "t", {"D"}, "library/A.part.json")
    return len(m.errors)
out = {
    "good": errors(),
    "wrongTableId": errors(tableId="library/B.part.json"),
    "badTableId": errors(tableId="o-ring"),
    "wrongFormat": errors(format="bendcore-standard-table"),
    "unknownVariable": errors(rows=[dict(table["rows"][0], values={"width": 1})]),
    "consistentSpring": len(m.spring_position_issues({"values": {"F3": 80, "d": 2, "D1": 20, "c1": 26.9, "s3": 2.97}})),
    "wrongC1": len(m.spring_position_issues({"values": {"F3": 80, "d": 2, "D1": 20, "c1": 263.9, "s3": 0.3}})),
}
print(json.dumps(out))
`;
    const out = JSON.parse(execFileSync('python3', ['-I', '-c', code], { encoding: 'utf-8' }));
    expect(out.good).toBe(0);
    expect(out.wrongTableId).toBeGreaterThan(0);
    expect(out.badTableId).toBeGreaterThan(0);
    expect(out.wrongFormat).toBeGreaterThan(0);
    expect(out.unknownVariable).toBeGreaterThan(0);
    expect(out.consistentSpring).toBe(0);
    expect(out.wrongC1).toBe(1);
  });
});
