# Cables and harnesses of the assembly (docs/assembly/HARNESS.md): connectors, wires, routed bundles,
# connection table and flat development. Included from the root CMakeLists.txt after cmake/assembly_piping.cmake.

foreach(_dep bendcore_piping bendcore_drawing_v2)
  if(NOT TARGET ${_dep})
    message(WARNING "bendcore_harness: ${_dep} is not defined - module skipped")
    return()
  endif()
endforeach()

set(BENDCORE_HARNESS_ROOT "${CMAKE_CURRENT_LIST_DIR}/..")

add_library(bendcore_harness STATIC
  ${BENDCORE_HARNESS_ROOT}/src/assembly_v2/harness/tables.cpp
  ${BENDCORE_HARNESS_ROOT}/src/assembly_v2/harness/plan.cpp
  ${BENDCORE_HARNESS_ROOT}/src/assembly_v2/harness/flat.cpp
  ${BENDCORE_HARNESS_ROOT}/src/assembly_v2/harness/build.cpp)
target_compile_features(bendcore_harness PUBLIC cxx_std_20)
target_include_directories(bendcore_harness PUBLIC "${BENDCORE_HARNESS_ROOT}/include")
target_include_directories(bendcore_harness SYSTEM PRIVATE "${BENDCORE_HARNESS_ROOT}/third_party")
target_link_libraries(bendcore_harness PUBLIC bendcore_piping PRIVATE bendcore_drawing_v2)
# The checklist of the standard tables prints the wire table too.
if(TARGET bendcore_standard_checklist)
  target_link_libraries(bendcore_standard_checklist PRIVATE bendcore_harness)
endif()

find_package(GTest QUIET)
if(NOT GTest_FOUND)
  message(WARNING "bendcore_harness: GoogleTest not found - tests are not built")
  return()
endif()

add_executable(test_harness ${BENDCORE_HARNESS_ROOT}/tests/assembly_v2/test_harness.cpp)
target_link_libraries(test_harness PRIVATE bendcore_harness GTest::gtest GTest::gtest_main)
if(TARGET bendcore_dxf)
  target_link_libraries(test_harness PRIVATE bendcore_dxf)
endif()
bendcore_add_test(harness test_harness)
