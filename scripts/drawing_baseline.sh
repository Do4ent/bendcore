#!/usr/bin/env bash
# Byte-for-byte baseline of the drawing outputs (docs/drawing/SECTIONS_LEVEL2.md, "Baseline").
#
# Runs test_drawing_document from a build directory and writes md5 of the files it exports:
#   kits   the 23 reference kits (kit_* directories: PDF, DXF, SVG) and gearbox_section_b_1to1.svg;
#   full   every file of the whole test_drawing_document run (the gearbox assembly test is left
#          out: it takes about 2.5 minutes and is in "kits").
# Usage: scripts/drawing_baseline.sh <build-dir> <kits|full> <manifest-out> [compare-with-manifest]
# Exit code 0 when the manifest was written (and equals the compared one, if given), 1 otherwise.
set -euo pipefail
# Эталон — только файлы вывода: с BENDCORE_PYTHON_EZDXF тесты пишут ещё *.ezdxf_spec, и список файлов расходится.
unset BENDCORE_PYTHON_EZDXF
B=$(cd "${1:?build directory}" && pwd)
MODE=${2:?kits|full}
OUT=$(realpath -m "${3:?manifest file}")
CMP=${4:+$(realpath "$4")}
DIR="$B/drawing_document_out"
rm -rf "$DIR"
mkdir -p "$DIR"
cd "$B"
case "$MODE" in
  kits) FILTER='DrawingReferenceKits.*:DrawingDocumentLayout.GearboxSectionBAtFullScaleOnFreeSpace' ;;
  full) FILTER='-DrawingDocumentLayout.GearboxSectionBAtFullScaleOnFreeSpace' ;;
  *) echo "mode: kits or full" >&2; exit 2 ;;
esac
./test_drawing_document --gtest_filter="$FILTER" > "$OUT.log" 2>&1 || true
if [ "$MODE" = kits ]; then
  (cd "$DIR" && find . -type f \( -path './kit_*' -o -name gearbox_section_b_1to1.svg \) | LC_ALL=C sort | xargs md5sum) > "$OUT"
else
  (cd "$DIR" && find . -type f | LC_ALL=C sort | xargs md5sum) > "$OUT"
fi
echo "files: $(wc -l < "$OUT"), manifest md5: $(md5sum < "$OUT" | cut -d' ' -f1)"
if [ -n "$CMP" ]; then
  if diff -q "$CMP" "$OUT" > /dev/null; then echo "IDENTICAL to $CMP"; else diff "$CMP" "$OUT" | head -20; exit 1; fi
fi
