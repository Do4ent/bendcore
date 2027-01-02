#!/usr/bin/env bash
# Приёмка ветки после слияния (docs/PROJECT_PROCESS.md, разделы 6–7): полный прогон, который
# ролевые агенты не делают сами. Требует настроенных build-occt (native, OCCT) и
# build-wasm-all (Emscripten, docs/ui/APP_SHELL.md) в корне репозитория. Если настроен
# build-wasm-mt (BENDCORE_WASM_THREADS=ON, docs/ui/APP_SHELL.md «Сборка»), он тоже собирается, и
# Playwright проходит дважды: однопоточные модули (BENDCORE_WASM_MT=off) и выбор страницы по
# умолчанию — модули -mt при изоляции (docs/PROJECT_LOG.md, 2026-12-06).
#
#   bash scripts/accept_branch.sh            # всё
#   BENDCORE_ACCEPT_SKIP_E2E=1 bash ...      # без Playwright
#   BENDCORE_ACCEPT_PART=checks bash ...     # всё, кроме Playwright (то же, что SKIP_E2E=1)
#   BENDCORE_ACCEPT_PART=e2e-st bash ...     # сборки (инкрементально) и Playwright st
#   BENDCORE_ACCEPT_PART=e2e-mt bash ...     # сборки (инкрементально) и Playwright mt
# Полный прогон длится 2–2,5 ч и не укладывается в предел одной фоновой задачи (2 ч): его делят
# на три запуска checks, e2e-st, e2e-mt; итог — сумма их кодов возврата.
#
# Код возврата — число упавших шагов (0 — ветка принимается).
set -u
cd "$(dirname "$0")/.."

# Без настроенных каталогов сборки все шаги WASM и Playwright падают на отсутствующих модулях и
# занимают часы по таймаутам: прерываемся сразу с указанием команды настройки.
for d in build-occt build-wasm-all; do
  if [ ! -f "$d/build.ninja" ]; then
    echo "accept_branch: нет $d/build.ninja — настройте сборку (docs/ui/APP_SHELL.md, «Сборка»)" >&2
    exit 1
  fi
done

PART="${BENDCORE_ACCEPT_PART:-all}"
case "$PART" in
  all|checks|e2e-st|e2e-mt) ;;
  *) echo "accept_branch: BENDCORE_ACCEPT_PART=$PART — ожидается all, checks, e2e-st или e2e-mt" >&2; exit 1 ;;
esac
[ "$PART" = checks ] && BENDCORE_ACCEPT_SKIP_E2E=1

failures=0
step() {
  local name="$1"; shift
  # В частях e2e-* выполняются только сборки (нужны свежие модули) и шаги Playwright.
  case "$PART" in
    e2e-*) case "$name" in e2e*|*build*) ;; *) return 0 ;; esac ;;
  esac
  echo "== $name"
  if "$@"; then echo "   ok"; else echo "   FAILED: $name"; failures=$((failures + 1)); fi
}

native_build() { cmake --build build-occt -j2 >/dev/null; }
native_tests() { ctest --test-dir build-occt -E 'wasm|performance|stress|fuzz' -j2 --output-on-failure | tail -3; }
stress_tests() { ctest --test-dir build-occt -j1 -R 'performance|stress|fuzz' --output-on-failure | tail -3; }
# Все node-тесты WASM, зарегистрированные в cmake/wasm_*.cmake (tests/wasm/*.test.mjs), — в st и mt.
# Шаги «node …» ниже выводят числа по отдельным наборам; этот шаг ловит наборы, не перечисленные там.
wasm_ctest() { ctest --test-dir "$1" -R '^wasm_' -E 'performance|stress|fuzz' -j2 --output-on-failure | tail -3; }
no_stubs() { bash scripts/check_no_stubs.sh | tail -1; }

wasm_build() {
  # shellcheck disable=SC1091
  source /root/emsdk/emsdk_env.sh >/dev/null 2>&1
  cmake --build build-wasm-all -j2 --target bendcore_kernel_wasm bendcore_modeling_wasm \
    bendcore_assembly_wasm bendcore_drawing_wasm >/dev/null
}
wasm_mt_build() {
  # shellcheck disable=SC1091
  source /root/emsdk/emsdk_env.sh >/dev/null 2>&1
  cmake --build build-wasm-mt -j2 --target bendcore_kernel_wasm bendcore_modeling_wasm \
    bendcore_assembly_wasm bendcore_drawing_wasm >/dev/null
}

# Node-тесты WASM: каталог модуля передаётся аргументом --module. Тест, который ничего не
# проверил (pass 0), считается упавшим — так ловится неверный каталог.
node_test() {
  local out pass fail
  out=$(node "$@" 2>&1)
  pass=$(printf '%s\n' "$out" | sed -n 's/^# pass \([0-9]*\)$/\1/p' | tail -1)
  fail=$(printf '%s\n' "$out" | sed -n 's/^# fail \([0-9]*\)$/\1/p' | tail -1)
  echo "   pass ${pass:-?} fail ${fail:-?}"
  [ "${fail:-1}" = "0" ] && [ "${pass:-0}" -gt 0 ]
}

W=build-wasm-all
step "native build" native_build
step "native ctest" native_tests
step "stress/fuzz -j1" stress_tests
step "check_no_stubs" no_stubs
step "wasm build" wasm_build
MT=build-wasm-mt
[ -f $MT/build.ninja ] && step "wasm -mt build" wasm_mt_build
step "node kernel" node_test tests/wasm/kernel_corpus.test.mjs --module $W/wasm_kernel
step "node modeling" node_test tests/wasm/modeling_document.test.mjs --module $W/wasm_modeling
step "node sketch" node_test tests/wasm/sketch_editor.test.mjs --module $W/wasm_modeling
step "node assembly" node_test tests/wasm/assembly_document.test.mjs --module $W/wasm_assembly \
  --modeling-module $W/wasm_modeling
step "node exchange" node_test tests/wasm/exchange.test.mjs --kernel $W/wasm_kernel \
  --modeling $W/wasm_modeling --assembly $W/wasm_assembly
step "node drawing" node_test tests/wasm/drawing_document.test.mjs --module $W/wasm_drawing \
  --assembly-module $W/wasm_assembly
step "node viewport tools" node_test tests/wasm/viewport_tools.test.mjs --modeling $W/wasm_modeling \
  --kernel $W/wasm_kernel --assembly $W/wasm_assembly
step "node dxf sketch" node_test tests/wasm/dxf_sketch.test.mjs --module $W/wasm_modeling
step "node part configurations" node_test tests/wasm/part_configurations.test.mjs --module $W/wasm_modeling
step "node assembly configurations" node_test tests/wasm/assembly_configurations.test.mjs --module $W/wasm_assembly
step "node assembly analysis" node_test tests/wasm/assembly_analysis.test.mjs --module $W/wasm_assembly
step "node assembly compare sensors" node_test tests/wasm/assembly_compare_sensors.test.mjs --module $W/wasm_assembly
step "node assembly design table" node_test tests/wasm/assembly_design_table.test.mjs --module $W/wasm_assembly
step "node reference mesh" node_test tests/wasm/reference_mesh.test.mjs --modeling $W/wasm_modeling \
  --assembly $W/wasm_assembly
step "node selection data" node_test tests/wasm/selection_data.test.mjs --modeling $W/wasm_modeling \
  --kernel $W/wasm_kernel --assembly $W/wasm_assembly
step "node part properties" node_test tests/wasm/part_properties.test.mjs --modeling $W/wasm_modeling \
  --assembly $W/wasm_assembly --drawing $W/wasm_drawing
step "node saved views" node_test tests/wasm/saved_views.test.mjs --modeling $W/wasm_modeling \
  --assembly $W/wasm_assembly
step "node mate references" node_test tests/wasm/mate_references.test.mjs --modeling $W/wasm_modeling \
  --assembly $W/wasm_assembly
step "wasm ctest st" wasm_ctest build-wasm-all
step "wasm ctest mt" wasm_ctest build-wasm-mt
step "tsc" npx tsc --noEmit -p .
step "jest" bash -c 'npx jest 2>&1 | grep -E "^Tests:"; exit ${PIPESTATUS[0]}'

if [ "${BENDCORE_ACCEPT_SKIP_E2E:-0}" != "1" ]; then
  export PLAYWRIGHT_CHROMIUM_EXECUTABLE="${PLAYWRIGHT_CHROMIUM_EXECUTABLE:-/opt/pw-browsers/chromium-1243/chrome-linux64/chrome}"
  export BENDCORE_KERNEL_WASM_DIR=$W/wasm_kernel BENDCORE_MODELING_WASM_DIR=$W/wasm_modeling \
    BENDCORE_ASSEMBLY_WASM_DIR=$W/wasm_assembly BENDCORE_DRAWING_WASM_DIR=$W/wasm_drawing
  # Первый проход — однопоточные модули; второй (если собран build-wasm-mt) — как страница
  # по умолчанию, с модулями -mt.
  modes="st"; [ -f $MT/build.ninja ] && modes="st mt"
  [ "$PART" = e2e-st ] && modes="st"
  if [ "$PART" = e2e-mt ]; then
    [ -f $MT/build.ninja ] || { echo "accept_branch: нет $MT/build.ninja для e2e-mt" >&2; exit 1; }
    modes="mt"
  fi
  for mode in $modes; do
    if [ "$mode" = st ]; then export BENDCORE_WASM_MT=off; sfx=""; else unset BENDCORE_WASM_MT; sfx=" (-mt)"; fi
    for suite in app drawing assembly modeling kernel; do
      # The full Playwright output goes to test-results/accept-e2e-<suite>-<mode>.log, so a failure
      # keeps the test name and the error; the summary line goes to this script's output.
      step "e2e $suite$sfx" bash -c "mkdir -p test-results; npm run -s test:e2e:$suite -- --trace off > test-results/accept-e2e-$suite-$mode.log 2>&1; rc=\$?; grep -E ' passed| failed| flaky|✘' test-results/accept-e2e-$suite-$mode.log; exit \$rc"
    done
  done
fi

echo "== failed steps: $failures"
exit "$failures"
