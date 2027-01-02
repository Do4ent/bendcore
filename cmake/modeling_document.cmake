# bendcore_modeling_document: part document (feature tree, expressions, JSON) and topological
# naming (docs/modeling/PART_DOCUMENT.md, docs/modeling/TOPOLOGICAL_NAMING.md).
# Included from the BENDCORE_WITH_OCCT block of the root CMakeLists.txt.

if(NOT TARGET bendcore_kernel OR NOT TARGET bendcore_modeling_sketch OR NOT TARGET bendcore_modeling_sketch3d OR NOT TARGET bendcore_modeling_features)
  message(WARNING "bendcore_modeling_document: bendcore_kernel, bendcore_modeling_sketch or "
                  "bendcore_modeling_features is not defined - module skipped")
  return()
endif()

set(BENDCORE_MODELING_DOC_ROOT "${CMAKE_CURRENT_LIST_DIR}/..")

add_library(bendcore_modeling_document STATIC
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/naming/signature.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/naming/element_map.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/document/part_document.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/document/parametrics.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/document/serialization.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/document/transactions.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/document/sketch_features.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/document/sketch_system.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/document/sketch_blocks.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/document/sketch_equation.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/document/part_features.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/document/advanced_features.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/document/pattern_features.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/document/curve_features.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/document/wrap_features.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/document/mold_features.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/document/sketch3d_features.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/document/frame_features.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/document/mesh_features.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/document/weldment_features.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/document/hole_features.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/document/body_features.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/document/derived_parts.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/document/sheet_feature_common.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/document/sheet_metal_features.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/document/sheet_metal_tab.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/document/sheet_metal_corners.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/document/configuration_table.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/document/configuration_xlsx.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/document/configurations.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/document/reference_meshes.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/document/surface_bodies.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/document/surface_features.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/document/direct_edit_features.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/document/direct_edit_document.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/document/saved_views.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/document/mate_references.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/document/external_references.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/document/publications.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/document/analyses.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/src/modeling/document/pmi_export.cpp)
target_compile_features(bendcore_modeling_document PUBLIC cxx_std_20)
target_include_directories(bendcore_modeling_document PUBLIC "${BENDCORE_MODELING_DOC_ROOT}/include")
target_include_directories(bendcore_modeling_document PRIVATE "${BENDCORE_MODELING_DOC_ROOT}/third_party")
# Expressions: bendcore_formula (src/formula.cpp, tested by tests/formula/test_formula_level2.cpp).
# Operations: bendcore_modeling_features; sketches and datums: bendcore_modeling_sketch.
target_link_libraries(bendcore_modeling_document PUBLIC bendcore_kernel bendcore_modeling_sketch bendcore_modeling_sketch3d
  bendcore_modeling_features PRIVATE bendcore_formula)
# Material column of the configuration table: ids of kernel::builtInMaterials(); reference
# meshes (kernel/reference_mesh.hpp is part of the public header part_document.hpp).
target_link_libraries(bendcore_modeling_document PUBLIC bendcore_kernel_analysis)
# Geometry analyses of the part (B6).
target_link_libraries(bendcore_modeling_document PUBLIC bendcore_modeling_analysis)
# ImportBody reads STEP, IGES and BRep files (direct editing of imported bodies, B5).
target_link_libraries(bendcore_modeling_document PUBLIC bendcore_kernel_xcaf)

find_package(GTest QUIET)
if(NOT GTest_FOUND)
  message(WARNING "bendcore_modeling_document: GoogleTest not found - tests/modeling are not built")
  return()
endif()

foreach(_t naming tree io survival sketch sketch2 sketch_blocks sketch_equation reference_parts advanced multibody gear datum configurations reference_mesh properties saved_views mate_references external_references dressup2 sheet_metal sheet_metal_sm1 sheet_metal_sm2 base2 holes parametrics xlsx patterns2 bodies2 loft2 curves2 surfaces surfaces2 analysis2 sketch3d direct_edit text_wrap frame mold mesh_body weldments)
  add_executable(test_modeling_document_${_t}
    ${BENDCORE_MODELING_DOC_ROOT}/tests/modeling/test_modeling_document_${_t}.cpp)
  target_include_directories(test_modeling_document_${_t} PRIVATE "${BENDCORE_MODELING_DOC_ROOT}/third_party")
  target_link_libraries(test_modeling_document_${_t} PRIVATE bendcore_modeling_document GTest::gtest GTest::gtest_main)
  bendcore_add_test(modeling_document_${_t} test_modeling_document_${_t})
endforeach()

# Table of configurations in XLSX: fixtures (a file of another program, a reader script).
target_compile_definitions(test_modeling_document_xlsx PRIVATE
  BENDCORE_XLSX_FIXTURES="${BENDCORE_MODELING_DOC_ROOT}/tests/modeling/fixtures")

# Reference parts (docs/modeling/REFERENCE_PARTS.md): phase 1 and phase 2 parts in their own source files
# (shared with the drawing kits, cmake/drawing_document.cmake);
# mass through the kernel mass properties, STEP files in tests/corpus/reference_parts/.
target_sources(test_modeling_document_reference_parts PRIVATE
  ${BENDCORE_MODELING_DOC_ROOT}/tests/modeling/reference_parts_phase1.cpp
  ${BENDCORE_MODELING_DOC_ROOT}/tests/modeling/reference_parts_phase2.cpp)
target_link_libraries(test_modeling_document_reference_parts PRIVATE bendcore_kernel_analysis)
target_compile_definitions(test_modeling_document_reference_parts PRIVATE
  BENDCORE_REFERENCE_PARTS_DIR="${BENDCORE_MODELING_DOC_ROOT}/tests/corpus/reference_parts")
