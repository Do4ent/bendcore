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
});
