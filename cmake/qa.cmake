# Инженер качества (docs/PROJECT_PROCESS.md, разделы 2 и 5): проверка заглушек,
# корпус STEP и регрессия импорта. Подключается из корневого CMakeLists.txt
# внутри if(BENDCORE_WITH_OCCT) — переменные BENDCORE_OCCT_DIR и BENDCORE_OCCT_LIBS заданы там.

# --- Проверка «никаких заглушек» --------------------------------------------------------
find_program(BENDCORE_BASH bash)
find_program(BENDCORE_PERL perl)
find_program(BENDCORE_GIT git)
if(BENDCORE_BASH AND BENDCORE_PERL AND BENDCORE_GIT AND NOT EMSCRIPTEN)
  # Самотест скрипта на фикстурах tests/qa/fixtures (нарушения, законный код, режим --diff).
  add_test(NAME qa_check_no_stubs_selftest
    COMMAND ${BENDCORE_BASH} ${CMAKE_CURRENT_SOURCE_DIR}/tests/qa/test_check_no_stubs.sh)
  # Полная проверка каталогов нового кода (src/kernel, src/modeling, ...).
  add_test(NAME qa_check_no_stubs_tree
    COMMAND ${BENDCORE_BASH} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_no_stubs.sh
            --root ${CMAKE_CURRENT_SOURCE_DIR})
else()
  message(STATUS "qa: bash/perl/git не найдены — тесты check_no_stubs не зарегистрированы")
endif()

# --- Корпус STEP ----------------------------------------------------------------------
# Генератор моделей с аналитически известными величинами (реальная программа на OCCT).
add_executable(generate_corpus tests/corpus/generate_corpus.cpp)
target_compile_features(generate_corpus PRIVATE cxx_std_20)
target_include_directories(generate_corpus SYSTEM PRIVATE
  "${BENDCORE_OCCT_DIR}/include/opencascade" "${CMAKE_CURRENT_SOURCE_DIR}/third_party")
target_link_libraries(generate_corpus PRIVATE
  -Wl,--start-group ${BENDCORE_OCCT_LIBS} -Wl,--end-group pthread dl m)

# Регрессия импорта: читатель bendcore_import (src/step_reader.cpp) против манифеста.
if(TARGET bendcore_import)
  add_executable(test_step_corpus tests/corpus/test_step_corpus.cpp)
  target_compile_features(test_step_corpus PRIVATE cxx_std_20)
  target_include_directories(test_step_corpus SYSTEM PRIVATE
    "${BENDCORE_OCCT_DIR}/include/opencascade" "${CMAKE_CURRENT_SOURCE_DIR}/third_party")
  target_link_libraries(test_step_corpus PRIVATE bendcore_import)

  # 1) Закоммиченный корпус tests/corpus/generated: ловит изменения читателя и OCCT
  #    на неизменных файлах.
  add_test(NAME corpus_step_committed
    COMMAND test_step_corpus ${CMAKE_CURRENT_SOURCE_DIR}/tests/corpus/generated)

  # 2) Свежий корпус: генерация текущим писателем OCCT и импорт (цикл запись -> чтение).
  set(_qa_fresh "${CMAKE_CURRENT_BINARY_DIR}/corpus-fresh")
  add_test(NAME corpus_generate COMMAND generate_corpus ${_qa_fresh})
  set_tests_properties(corpus_generate PROPERTIES FIXTURES_SETUP corpus_fresh)
  add_test(NAME corpus_step_fresh COMMAND test_step_corpus ${_qa_fresh})
  set_tests_properties(corpus_step_fresh PROPERTIES FIXTURES_REQUIRED corpus_fresh)

else()
  message(STATUS "qa: цели bendcore_import нет — test_step_corpus не собирается")
endif()

# --- Внешний корпус STEP сторонних CAD (tests/corpus/external, docs/qa/CORPUS_EXTERNAL.md) ---
# Эталон — данные самих файлов (структура, validation properties), извлечённые независимо от
# OCCT скриптом step_extract.py. Файлы с подтверждённой лицензией лежат в git (набор
# corpus_external_committed), остальные скачивает fetch.py в кэш вне git (corpus_external_fetched;
# без сети тест пропускается с причиной, код 77).
set(_qa_ext "${CMAKE_CURRENT_SOURCE_DIR}/tests/corpus/external")
if(TARGET bendcore_kernel_xcaf AND TARGET bendcore_kernel_analysis AND EXISTS "${_qa_ext}/corpus.json")
  add_executable(test_step_external tests/corpus/test_step_external.cpp)
  target_compile_features(test_step_external PRIVATE cxx_std_20)
  target_include_directories(test_step_external SYSTEM PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/third_party")
  target_link_libraries(test_step_external PRIVATE bendcore_kernel_xcaf bendcore_kernel_analysis)
  set(_qa_ext_args --corpus ${_qa_ext}/corpus.json --known ${_qa_ext}/known_issues.json)
  add_test(NAME corpus_external_committed COMMAND test_step_external ${_qa_ext_args} --set committed)
  set_tests_properties(corpus_external_committed PROPERTIES TIMEOUT 900)
  find_program(BENDCORE_QA_PYTHON NAMES python3)
  if(BENDCORE_QA_PYTHON AND NOT EMSCRIPTEN)
    add_test(NAME corpus_external_fetch
      COMMAND ${BENDCORE_QA_PYTHON} -I ${_qa_ext}/fetch.py sync --best-effort)
    set_tests_properties(corpus_external_fetch PROPERTIES FIXTURES_SETUP corpus_external_cache TIMEOUT 900)
    add_test(NAME corpus_external_fetched COMMAND test_step_external ${_qa_ext_args} --set fetched)
    set_tests_properties(corpus_external_fetched PROPERTIES FIXTURES_REQUIRED corpus_external_cache
      SKIP_RETURN_CODE 77 TIMEOUT 1800)
    # Независимый разбор текста STEP: самопроверка на аналитических примерах и соответствие
    # corpus.json свежему разбору файлов, которые есть локально.
    add_test(NAME corpus_external_extract_selftest
      COMMAND ${BENDCORE_QA_PYTHON} -I ${CMAKE_CURRENT_SOURCE_DIR}/tests/qa/test_step_extract.py)
  endif()
endif()

# WASM-подмножество внешнего корпуса (файлы из git) под node: регистрируется в сборке Emscripten,
# каталог модуля ядра — wasm_kernel в каталоге сборки (cmake/wasm_kernel.cmake).
if(EMSCRIPTEN AND BENDCORE_NODE AND EXISTS "${_qa_ext}/corpus.json")
  add_test(NAME wasm_kernel_external
    COMMAND ${BENDCORE_NODE} "${_qa_ext}/kernel_external.test.mjs"
            --module "${CMAKE_BINARY_DIR}/wasm_kernel" --set committed)
  set_tests_properties(wasm_kernel_external PROPERTIES TIMEOUT 600)
endif()

# --- Нагрузочные тесты и fuzz-проверка загрузчиков (фаза 5, docs/qa/PERFORMANCE.md, QA.md) ---
include(${CMAKE_CURRENT_LIST_DIR}/qa_stress.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/qa_fuzz.cmake)

# --- Проверка экспорта в сторонних программах (docs/qa/QA.md, «Сторонние программы») ---
include(${CMAKE_CURRENT_LIST_DIR}/qa_interop.cmake)
