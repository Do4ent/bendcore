#!/usr/bin/env bash
# Regenerates docs/qa/STANDARD_TABLES_CHECKLIST.md from the standard tables in code.
# Usage: scripts/gen_standard_checklist.sh [build directory with OCCT, default build-occt]
set -euo pipefail
cd "$(dirname "$0")/.."
build="${1:-build-occt}"
cmake --build "$build" --target bendcore_standard_checklist >/dev/null
"$build/bendcore_standard_checklist" > docs/qa/STANDARD_TABLES_CHECKLIST.md
tail -1 docs/qa/STANDARD_TABLES_CHECKLIST.md
