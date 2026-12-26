# Dimension chains of an assembly (docs/assembly/TOLERANCE_CHAINS.md). Included from the root CMakeLists.txt
# after cmake/drawing_annotations.cmake (ISO 286 deviations and drawing tables).

foreach(_dep bendcore_assembly_document bendcore_modeling_document bendcore_drawing_annotations)
  if(NOT TARGET ${_dep})
    message(STATUS "bendcore_tolerance_chains skipped: ${_dep} is not defined")
    return()
  endif()
endforeach()

set(BENDCORE_TOLERANCE_ROOT "${CMAKE_CURRENT_LIST_DIR}/..")

add_library(bendcore_tolerance_chains STATIC
  ${BENDCORE_TOLERANCE_ROOT}/src/assembly_v2/tolerance_chains/calc.cpp
  ${BENDCORE_TOLERANCE_ROOT}/src/assembly_v2/tolerance_chains/planar.cpp
  ${BENDCORE_TOLERANCE_ROOT}/src/assembly_v2/tolerance_chains/distribute.cpp
  ${BENDCORE_TOLERANCE_ROOT}/src/assembly_v2/tolerance_chains/model.cpp
  ${BENDCORE_TOLERANCE_ROOT}/src/assembly_v2/tolerance_chains/report.cpp)
target_compile_features(bendcore_tolerance_chains PUBLIC cxx_std_20)
target_include_directories(bendcore_tolerance_chains PUBLIC "${BENDCORE_TOLERANCE_ROOT}/include")
target_link_libraries(bendcore_tolerance_chains PUBLIC
  bendcore_assembly_document bendcore_modeling_document bendcore_drawing_annotations)

find_package(GTest QUIET)
if(NOT GTest_FOUND)
  message(STATUS "GTest not found - tolerance chain tests skipped")
  return()
endif()

add_executable(test_tolerance_chains ${BENDCORE_TOLERANCE_ROOT}/tests/assembly_v2/test_tolerance_chains.cpp)
target_compile_definitions(test_tolerance_chains PRIVATE BENDCORE_ASSEMBLY_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/tolerance_tmp")
target_link_libraries(test_tolerance_chains PRIVATE bendcore_tolerance_chains GTest::gtest GTest::gtest_main)
bendcore_add_test(tolerance_chains test_tolerance_chains)
# The component operations rewrite the paths of the dimension chains (F10): their test evaluates a chain.
if(TARGET test_assembly_document_component_ops)
  target_link_libraries(test_assembly_document_component_ops PRIVATE bendcore_tolerance_chains)
endif()
