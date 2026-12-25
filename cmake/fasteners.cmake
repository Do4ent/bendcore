# Библиотека стандартных изделий ГОСТ/ISO (docs/assembly/FASTENERS.md): крепёж, подшипники
# качения ГОСТ 8338, 8328, 27365, шпонки ГОСТ 23360 — таблицы размеров, модели OCCT, свойства для BOM,
# именованные грани и атрибуты, постановка пакета крепежа в отверстия.
# Подключается из корневого CMakeLists.txt после cmake/assembly_document.cmake.

foreach(_dep bendcore_assembly_document bendcore_modeling_document bendcore_kernel)
  if(NOT TARGET ${_dep})
    message(WARNING "bendcore_fasteners: ${_dep} is not defined - module skipped")
    return()
  endif()
endforeach()

set(BENDCORE_FASTENERS_ROOT "${CMAKE_CURRENT_LIST_DIR}/..")

add_library(bendcore_fasteners STATIC
  ${BENDCORE_FASTENERS_ROOT}/src/assembly_v2/fasteners/tables.cpp
  ${BENDCORE_FASTENERS_ROOT}/src/assembly_v2/fasteners/models.cpp
  ${BENDCORE_FASTENERS_ROOT}/src/assembly_v2/fasteners/placement.cpp
  ${BENDCORE_FASTENERS_ROOT}/src/assembly_v2/fasteners/bearings.cpp
  ${BENDCORE_FASTENERS_ROOT}/src/assembly_v2/fasteners/roller_bearings.cpp
  ${BENDCORE_FASTENERS_ROOT}/src/assembly_v2/fasteners/standard_parts.cpp
  ${BENDCORE_FASTENERS_ROOT}/src/assembly_v2/fasteners/hardware.cpp
  ${BENDCORE_FASTENERS_ROOT}/src/assembly_v2/fasteners/springs.cpp
  ${BENDCORE_FASTENERS_ROOT}/src/assembly_v2/fasteners/shaft_connections.cpp
  ${BENDCORE_FASTENERS_ROOT}/src/assembly_v2/fasteners/keys.cpp
  ${BENDCORE_FASTENERS_ROOT}/src/assembly_v2/fasteners/smart.cpp
  ${BENDCORE_FASTENERS_ROOT}/src/assembly_v2/fasteners/standard_update.cpp
  ${BENDCORE_FASTENERS_ROOT}/src/assembly_v2/fasteners/library_table.cpp
  ${BENDCORE_FASTENERS_ROOT}/src/assembly_v2/data/standard_data.cpp)
include(${CMAKE_CURRENT_LIST_DIR}/assembly_standard_data.cmake)
bendcore_embed_data(bendcore_fasteners data/standards standard_table.schema.json standardTables)
target_compile_features(bendcore_fasteners PUBLIC cxx_std_20)
target_include_directories(bendcore_fasteners PUBLIC "${BENDCORE_FASTENERS_ROOT}/include")
target_link_libraries(bendcore_fasteners PUBLIC bendcore_assembly_document bendcore_kernel_analysis)
target_include_directories(bendcore_fasteners SYSTEM PRIVATE "${BENDCORE_FASTENERS_ROOT}/third_party")

find_package(GTest QUIET)
if(NOT GTest_FOUND)
  message(WARNING "bendcore_fasteners: GoogleTest not found - tests are not built")
  return()
endif()

foreach(_t models placement mirror smart)
  add_executable(test_fasteners_${_t} ${BENDCORE_FASTENERS_ROOT}/tests/assembly_v2/test_fasteners_${_t}.cpp)
  target_link_libraries(test_fasteners_${_t} PRIVATE bendcore_fasteners GTest::gtest GTest::gtest_main)
  bendcore_add_test(fasteners_${_t} test_fasteners_${_t})
endforeach()

add_executable(test_standard_parts ${BENDCORE_FASTENERS_ROOT}/tests/assembly_v2/test_standard_parts.cpp)
target_link_libraries(test_standard_parts PRIVATE bendcore_fasteners GTest::gtest GTest::gtest_main)
bendcore_add_test(fasteners_standard_parts test_standard_parts)

add_executable(test_roller_bearings ${BENDCORE_FASTENERS_ROOT}/tests/assembly_v2/test_roller_bearings.cpp)
target_link_libraries(test_roller_bearings PRIVATE bendcore_fasteners GTest::gtest GTest::gtest_main)
bendcore_add_test(fasteners_roller_bearings test_roller_bearings)

add_executable(test_standard_parts_level2 ${BENDCORE_FASTENERS_ROOT}/tests/assembly_v2/test_standard_parts_level2.cpp)
target_link_libraries(test_standard_parts_level2 PRIVATE bendcore_fasteners GTest::gtest GTest::gtest_main)
bendcore_add_test(fasteners_standard_parts_level2 test_standard_parts_level2)

add_executable(test_standard_parts_d1b ${BENDCORE_FASTENERS_ROOT}/tests/assembly_v2/test_standard_parts_d1b.cpp)
target_link_libraries(test_standard_parts_d1b PRIVATE bendcore_fasteners GTest::gtest GTest::gtest_main)
bendcore_add_test(fasteners_standard_parts_d1b test_standard_parts_d1b)

# Чек-лист сверки таблиц (docs/qa/STANDARD_TABLES_CHECKLIST.md) и проверка, что он соответствует коду.
add_executable(bendcore_standard_checklist ${BENDCORE_FASTENERS_ROOT}/src/assembly_v2/fasteners/checklist_tool.cpp)
target_link_libraries(bendcore_standard_checklist PRIVATE bendcore_fasteners)
add_test(NAME fasteners_checklist_current
  COMMAND ${CMAKE_COMMAND} -DTOOL=$<TARGET_FILE:bendcore_standard_checklist>
          -DDOC=${BENDCORE_FASTENERS_ROOT}/docs/qa/STANDARD_TABLES_CHECKLIST.md
          -P ${BENDCORE_FASTENERS_ROOT}/scripts/check_standard_checklist.cmake)

# F5a: standard data — loading over the built-in tables, massKg, update of inserted parts.
add_executable(test_standard_data ${BENDCORE_FASTENERS_ROOT}/tests/assembly_v2/test_standard_data.cpp)
target_link_libraries(test_standard_data PRIVATE bendcore_fasteners GTest::gtest GTest::gtest_main)
target_include_directories(test_standard_data SYSTEM PRIVATE "${BENDCORE_FASTENERS_ROOT}/third_party")
target_compile_definitions(test_standard_data PRIVATE BENDCORE_SOURCE_DIR="${BENDCORE_FASTENERS_ROOT}")
bendcore_add_test(fasteners_standard_data test_standard_data)

# F5b: size tables of the user library, the library file in a project set.
add_executable(test_library_table ${BENDCORE_FASTENERS_ROOT}/tests/assembly_v2/test_library_table.cpp)
target_link_libraries(test_library_table PRIVATE bendcore_fasteners GTest::gtest GTest::gtest_main)
target_include_directories(test_library_table SYSTEM PRIVATE "${BENDCORE_FASTENERS_ROOT}/third_party")
target_compile_definitions(test_library_table PRIVATE BENDCORE_SOURCE_DIR="${BENDCORE_FASTENERS_ROOT}")
bendcore_add_test(fasteners_library_table test_library_table)

find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
  add_test(NAME standard_data_schema
    COMMAND ${Python3_EXECUTABLE} ${BENDCORE_FASTENERS_ROOT}/scripts/check_standard_data.py)
else()
  message(WARNING "Python 3 not found - the test standard_data_schema is not registered")
endif()
