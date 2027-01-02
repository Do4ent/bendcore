# Документ сборки на геометрии OCCT (docs/assembly/ASSEMBLY_DOCUMENT.md): компоненты,
# сопряжения по граням/рёбрам/вершинам, пересечения, массивы, BOM, разнесённый вид, STEP.
# Подключается из корневого CMakeLists.txt после cmake/assembly.cmake внутри BENDCORE_WITH_OCCT.

foreach(_dep bendcore_assembly_v2 bendcore_kernel bendcore_kernel_healing bendcore_kernel_xcaf
             bendcore_modeling_document)
  if(NOT TARGET ${_dep})
    message(WARNING "bendcore_assembly_document: ${_dep} is not defined - module skipped")
    return()
  endif()
endforeach()

set(BENDCORE_ASSEMBLY_DOC_ROOT "${CMAKE_CURRENT_LIST_DIR}/..")

add_library(bendcore_assembly_document STATIC
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/occt_entities.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/assembly_document.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/patterns.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/patterns_level2.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/curve_path.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/guides.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/mirror.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/component_ops.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/exchange.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/frames.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/interference.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/bom.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/serialization.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/subassembly_edit.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/configurations.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/history.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/reference_meshes.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/saved_views.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/explode.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/mate_assist.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/in_context.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/adaptive.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/skeleton.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/layout.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/cylinders.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/analysis.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/compare.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/sensors.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/visualization.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/collision.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/motion_document.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/motion.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/geometry_cache.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/visibility.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/simplify.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/assembly_features.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/hole_series.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/generator_records.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/interop.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/project.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/pipe_route_records.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/harness_records.cpp
  ${BENDCORE_ASSEMBLY_DOC_ROOT}/src/assembly_v2/document/tolerance_chain_records.cpp)
target_compile_features(bendcore_assembly_document PUBLIC cxx_std_20)
target_include_directories(bendcore_assembly_document PUBLIC "${BENDCORE_ASSEMBLY_DOC_ROOT}/include")
# nlohmann/json — только для собственного формата документа (serialization.cpp).
target_include_directories(bendcore_assembly_document SYSTEM PRIVATE "${BENDCORE_ASSEMBLY_DOC_ROOT}/third_party")
target_link_libraries(bendcore_assembly_document PUBLIC
  bendcore_assembly_v2 bendcore_modeling_document bendcore_kernel_xcaf bendcore_kernel_healing bendcore_kernel)
# Law of a motor as an expression of the time (motion study): the expression engine of the part document.
target_link_libraries(bendcore_assembly_document PUBLIC bendcore_formula)
# Плотность материала исполнения детали (kernel::builtInMaterials) — exchange.cpp.
target_link_libraries(bendcore_assembly_document PUBLIC bendcore_kernel_analysis)

find_package(GTest QUIET)
if(NOT GTest_FOUND)
  message(WARNING "bendcore_assembly_document: GoogleTest not found - tests are not built")
  return()
endif()

foreach(_t mates_level2 mate_assist patterns interference bom exchange io history configurations assembly_configurations reference_mesh part_properties pattern_mates patterns_level2 saved_views flexible analysis analysis_performance compare sensors visualization subassembly_edit mates_mechanical collision collision_performance component_ops in_context explode motion adaptive skeleton lightweight simplify large_performance features interop)
  add_executable(test_assembly_document_${_t}
    ${BENDCORE_ASSEMBLY_DOC_ROOT}/tests/assembly_v2/test_assembly_document_${_t}.cpp)
  target_link_libraries(test_assembly_document_${_t} PRIVATE bendcore_assembly_document GTest::gtest GTest::gtest_main)
  target_compile_definitions(test_assembly_document_${_t} PRIVATE
    BENDCORE_ASSEMBLY_TEST_TMP="${CMAKE_CURRENT_BINARY_DIR}/assembly_document_tmp")
  bendcore_add_test(assembly_document_${_t} test_assembly_document_${_t})
endforeach()
# The fastener rule of the simplification uses the fastener library (defined after this file).
target_link_libraries(test_assembly_document_simplify PRIVATE bendcore_fasteners)
# Корпус STEP/IGES (tests/corpus/generated) — побайтно одинаковый текст встроенного BRep.
target_compile_definitions(test_assembly_document_io PRIVATE
  BENDCORE_ASSEMBLY_CORPUS="${BENDCORE_ASSEMBLY_DOC_ROOT}/tests/corpus/generated")
# nlohmann/json (MIT) — разбор сохранённого файла в тесте формата.
target_include_directories(test_assembly_document_io SYSTEM PRIVATE "${BENDCORE_ASSEMBLY_DOC_ROOT}/third_party")
target_include_directories(test_assembly_document_saved_views SYSTEM PRIVATE "${BENDCORE_ASSEMBLY_DOC_ROOT}/third_party")
target_include_directories(test_assembly_document_analysis SYSTEM PRIVATE "${BENDCORE_ASSEMBLY_DOC_ROOT}/third_party")
target_include_directories(test_assembly_document_sensors SYSTEM PRIVATE "${BENDCORE_ASSEMBLY_DOC_ROOT}/third_party")
target_include_directories(test_assembly_document_in_context SYSTEM PRIVATE "${BENDCORE_ASSEMBLY_DOC_ROOT}/third_party")
target_include_directories(test_assembly_document_adaptive SYSTEM PRIVATE "${BENDCORE_ASSEMBLY_DOC_ROOT}/third_party")
target_include_directories(test_assembly_document_assembly_configurations SYSTEM PRIVATE "${BENDCORE_ASSEMBLY_DOC_ROOT}/third_party")
target_include_directories(test_assembly_document_skeleton SYSTEM PRIVATE "${BENDCORE_ASSEMBLY_DOC_ROOT}/third_party")
target_include_directories(test_assembly_document_collision SYSTEM PRIVATE "${BENDCORE_ASSEMBLY_DOC_ROOT}/third_party")
target_include_directories(test_assembly_document_motion SYSTEM PRIVATE "${BENDCORE_ASSEMBLY_DOC_ROOT}/third_party")
