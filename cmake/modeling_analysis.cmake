# bendcore_modeling_analysis: geometry analysis of a part (draft, thickness, curvature, check,
# comparison, undercuts; docs/modeling/ANALYSIS_LEVEL2.md). Reads shapes, changes nothing.
# Included from the BENDCORE_WITH_OCCT block of the root CMakeLists.txt before modeling_document.

if(NOT TARGET bendcore_kernel)
  message(WARNING "bendcore_modeling_analysis: bendcore_kernel is not defined - module skipped")
  return()
endif()

set(BENDCORE_MODELING_ANALYSIS_ROOT "${CMAKE_CURRENT_LIST_DIR}/..")

add_library(bendcore_modeling_analysis STATIC
  ${BENDCORE_MODELING_ANALYSIS_ROOT}/src/modeling/analysis/analysis_common.cpp
  ${BENDCORE_MODELING_ANALYSIS_ROOT}/src/modeling/analysis/draft.cpp
  ${BENDCORE_MODELING_ANALYSIS_ROOT}/src/modeling/analysis/thickness.cpp
  ${BENDCORE_MODELING_ANALYSIS_ROOT}/src/modeling/analysis/curvature.cpp
  ${BENDCORE_MODELING_ANALYSIS_ROOT}/src/modeling/analysis/check.cpp
  ${BENDCORE_MODELING_ANALYSIS_ROOT}/src/modeling/analysis/compare.cpp
  ${BENDCORE_MODELING_ANALYSIS_ROOT}/src/modeling/analysis/undercut.cpp)
target_compile_features(bendcore_modeling_analysis PUBLIC cxx_std_20)
target_include_directories(bendcore_modeling_analysis PUBLIC "${BENDCORE_MODELING_ANALYSIS_ROOT}/include")
target_link_libraries(bendcore_modeling_analysis PUBLIC bendcore_kernel)

find_package(GTest QUIET)
if(GTest_FOUND)
  add_executable(test_modeling_analysis
    ${BENDCORE_MODELING_ANALYSIS_ROOT}/tests/modeling/test_modeling_analysis.cpp)
  target_link_libraries(test_modeling_analysis PRIVATE bendcore_modeling_analysis GTest::gtest GTest::gtest_main)
  bendcore_add_test(modeling_analysis test_modeling_analysis)
endif()
