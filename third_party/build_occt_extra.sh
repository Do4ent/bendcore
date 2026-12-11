#!/usr/bin/env bash
# Adds the toolkits TKRWMesh, TKDEGLTF and TKDEOBJ (glTF 2.0 and Wavefront OBJ writers) to an
# EXISTING Open CASCADE 8.0.1 install made by build_occt.sh / build_occt_wasm.sh, without
# rebuilding the other 29 toolkits (a full rebuild is 5000+ translation units, ~1 hour; these
# three are ~110 files, a few minutes).
#
# The result is the same as a full build with the three toolkits in third_party/occt_toolkits.txt
# (build_occt.sh and build_occt_wasm.sh now do exactly that, with -DUSE_RAPIDJSON=ON): the same
# sources, the same flags as in the OCCT build (taken from the existing build.ninja flags:
# -O3 -DNDEBUG -std=gnu++20 -fexceptions -fPIC -DOCCT_NO_PLUGINS -DOCC_CONVERT_SIGNALS, and
# -pthread for the multithreaded WebAssembly build), plus -DHAVE_RAPIDJSON for the glTF writer.
# The script only ADDS files to the install (libTKRWMesh.a, libTKDEGLTF.a, libTKDEOBJ.a and the
# headers of their packages); it never changes or removes an existing one.
#
# Usage:  third_party/build_occt_extra.sh native  [install-dir]
#         third_party/build_occt_extra.sh wasm    [install-dir]    (Emscripten, single thread)
#         third_party/build_occt_extra.sh wasm-mt [install-dir]    (Emscripten, -pthread)
# Default install dirs (next to this script): occt-install-checked, occt-install-wasm-checked,
# occt-install-wasm-mt. Environment: OCCT_SOURCE (default third_party/occt-8.0.1), OCCT_JOBS
# (default 2), EMSDK (default /root/emsdk), OCCT_CXX_STANDARD (c++20 by default; must match the
# install: see bendcore_occt_build.txt), OCCT_RELEASE_CHECKS (1: keep Standard_*_Raise_if checks,
# as in the install; read from bendcore_occt_build.txt when present).
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
MODE="${1:-}"
OCCT_SOURCE="${OCCT_SOURCE:-$ROOT/occt-8.0.1}"
JOBS="${OCCT_JOBS:-2}"
EMSDK="${EMSDK:-/root/emsdk}"
RAPIDJSON_INC="$ROOT/rapidjson/include"
TOOLKITS=(TKRWMesh TKDEGLTF TKDEOBJ)

die() { echo "ERROR: $*" >&2; exit 1; }

case "$MODE" in
  native)  INSTALL="${2:-$ROOT/occt-install-checked}" ;;
  wasm)    INSTALL="${2:-$ROOT/occt-install-wasm-checked}" ;;
  wasm-mt) INSTALL="${2:-$ROOT/occt-install-wasm-mt}" ;;
  *) die "usage: $0 native|wasm|wasm-mt [install-dir]" ;;
esac
[[ -d "$INSTALL/include/opencascade" ]] || die "no OCCT install at $INSTALL"
[[ -f "$OCCT_SOURCE/CMakeLists.txt" ]] || die "OCCT sources not found at $OCCT_SOURCE (set OCCT_SOURCE)"
[[ -f "$RAPIDJSON_INC/rapidjson/document.h" ]] || die "RapidJSON not found at $RAPIDJSON_INC"

CXX_STD="gnu++20"
CHECKS_FLAGS=""
if [[ -f "$INSTALL/bendcore_occt_build.txt" ]]; then
  grep -q 'cxx=C++17' "$INSTALL/bendcore_occt_build.txt" && CXX_STD="gnu++17"
  grep -q 'release_checks=0' "$INSTALL/bendcore_occt_build.txt" && CHECKS_FLAGS="-DNo_Exception"
fi

case "$MODE" in
  native)
    CXX=g++; AR=ar
    FLAGS=(-fexceptions -fPIC -O3 -DNDEBUG "-std=$CXX_STD" -DOCCT_NO_PLUGINS -DOCC_CONVERT_SIGNALS)
    ;;
  wasm|wasm-mt)
    if ! command -v em++ >/dev/null 2>&1; then
      [[ -f "$EMSDK/emsdk_env.sh" ]] || die "emsdk not found at $EMSDK (set EMSDK)"
      # shellcheck disable=SC1091
      source "$EMSDK/emsdk_env.sh" >/dev/null 2>&1
    fi
    CXX=em++; AR=emar
    FLAGS=(-fexceptions -fPIC -O3 -DNDEBUG "-std=$CXX_STD" -DOCCT_NO_PLUGINS -DOCC_CONVERT_SIGNALS)
    [[ "$MODE" == "wasm-mt" ]] && FLAGS+=(-pthread)
    ;;
esac
[[ -n "$CHECKS_FLAGS" ]] && FLAGS+=("$CHECKS_FLAGS")
FLAGS+=(-DHAVE_RAPIDJSON -w)

WORK="$(mktemp -d "${TMPDIR:-/tmp}/occt-extra.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT
INC_DIR="$INSTALL/include/opencascade"

for tk in "${TOOLKITS[@]}"; do
  tkdir="$(find "$OCCT_SOURCE/src/DataExchange" -maxdepth 1 -type d -name "$tk")"
  [[ -n "$tkdir" ]] || die "$tk not found in $OCCT_SOURCE/src/DataExchange"
  mapfile -t pkgdirs < <(find "$tkdir" -mindepth 1 -maxdepth 1 -type d ! -name GTests | sort)
  incs=(-I"$INC_DIR" -I"$RAPIDJSON_INC")
  for p in "${pkgdirs[@]}"; do incs+=(-I"$p"); done
  # Headers of the toolkit's packages go next to the other OCCT headers (additive only).
  for p in "${pkgdirs[@]}"; do
    find "$p" -maxdepth 1 \( -name '*.hxx' -o -name '*.lxx' -o -name '*.gxx' -o -name '*.pxx' \) -exec cp --update=none {} "$INC_DIR/" \;
  done
  objdir="$WORK/$tk"; mkdir -p "$objdir"
  mapfile -t sources < <(find "${pkgdirs[@]}" -maxdepth 1 -name '*.cxx' | sort)
  echo "[$MODE] $tk: ${#sources[@]} files, $JOBS jobs"
  printf '%s\n' "${sources[@]}" | xargs -P "$JOBS" -I{} bash -c '
      src="$1"; shift; out="'"$objdir"'/$(basename "$src" .cxx).o"
      "$@" -c "$src" -o "$out" || { echo "FAILED: $src" >&2; exit 255; }' _ {} \
      "$CXX" "${FLAGS[@]}" "${incs[@]}"
  rm -f "$INSTALL/lib/lib$tk.a.tmp"
  "$AR" rcs "$INSTALL/lib/lib$tk.a.tmp" "$objdir"/*.o
  mv "$INSTALL/lib/lib$tk.a.tmp" "$INSTALL/lib/lib$tk.a"
  echo "[$MODE] installed $INSTALL/lib/lib$tk.a ($(stat -c %s "$INSTALL/lib/lib$tk.a") bytes)"
done
echo "extra toolkits: ${TOOLKITS[*]} ($MODE, $CXX_STD) added to $INSTALL" >>"$INSTALL/bendcore_occt_build.txt"
echo "Done."
