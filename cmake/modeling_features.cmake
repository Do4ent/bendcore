# bendcore_modeling_features: операции детали над OCCT (docs/modeling/FEATURES.md).
# Подключается из корневого CMakeLists.txt внутри if(BENDCORE_WITH_OCCT) после kernel_core и
# kernel_healing.

set(BENDCORE_MODELING_FEATURES_ROOT "${CMAKE_CURRENT_LIST_DIR}/..")

add_library(bendcore_modeling_features STATIC
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/feature_common.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/extrude.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/revolve.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/hole.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/hole_profiles.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/hole_standards.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/frame_profiles.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/frame.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/mesh_body.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/mesh_segment.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/weldments.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/thread_standards.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/dress_up.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/fillet_shapes.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/pattern.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/pattern_level2.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/feature_table.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/sweep.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/loft_network.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/loft_level2.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/boundary.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/surface.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/surface_edit.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/surface_ops.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/surface_trim.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/surface_ruled.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/surface_mid.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/curves.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/modeled_thread.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/rib.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/thread.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/gear.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/bodies.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/body_ops.cpp
  # Прямое редактирование (docs/modeling/DIRECT_EDIT.md)
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/direct_edit_common.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/direct_edit.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/direct_edit_recognize.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/direct_edit_dimension.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/text_wrap.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/mold.cpp
  # Листовой металл (docs/modeling/SHEET_METAL.md)
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/sheet_metal/params.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/sheet_metal/sheet_common.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/sheet_metal/analysis.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/sheet_metal/unfold.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/sheet_metal/flanges.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/sheet_metal/bends.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/sheet_metal/cuts.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/sheet_metal/forms.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/sheet_metal/tab.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/sheet_metal/corner_ops.cpp
  ${BENDCORE_MODELING_FEATURES_ROOT}/src/modeling/features/sheet_metal/export.cpp)
target_compile_features(bendcore_modeling_features PUBLIC cxx_std_20)
target_include_directories(bendcore_modeling_features PUBLIC "${BENDCORE_MODELING_FEATURES_ROOT}/include")
target_link_libraries(bendcore_modeling_features PUBLIC bendcore_kernel bendcore_kernel_healing bendcore_modeling_analysis)

if(TARGET bendcore_kernel_analysis)
  target_link_libraries(bendcore_modeling_features PUBLIC bendcore_kernel_analysis)
endif()

find_package(GTest QUIET)
if(GTest_FOUND)
  foreach(features_test extrude extrude2 revolve revolve2 sweep2 loft2 boundary surface surface2 hole dressup dressup2 pattern pattern2 history sweep loft rib thread holes bodies bodies2 gear sheet_metal sheet_metal_ops sheet_metal_fix curves direct_edit text_wrap frame mold mesh_body weldments)
    add_executable(test_modeling_features_${features_test}
      ${BENDCORE_MODELING_FEATURES_ROOT}/tests/modeling/test_modeling_features_${features_test}.cpp)
    target_include_directories(test_modeling_features_${features_test} PRIVATE
      ${BENDCORE_MODELING_FEATURES_ROOT}/tests/modeling)
    target_link_libraries(test_modeling_features_${features_test} PRIVATE
      bendcore_modeling_features GTest::gtest GTest::gtest_main)
    bendcore_add_test(modeling_features_${features_test} test_modeling_features_${features_test})
  endforeach()
else()
  message(STATUS "GTest not found - bendcore_modeling_features tests skipped")
endif()
