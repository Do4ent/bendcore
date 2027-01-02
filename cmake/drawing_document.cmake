# Документ чертежа: ссылка на модель, листы, виды, аннотации, обновление, формат файла,
# спецификация как отдельный документ, экспорт комплекта (docs/drawing/DRAWING_DOCUMENT.md).
# Подключается из блока BENDCORE_WITH_OCCT корневого CMakeLists.txt после drawing_annotations.cmake.

foreach(_dep bendcore_drawing_annotations bendcore_modeling_document bendcore_assembly_document)
  if(NOT TARGET ${_dep})
    message(STATUS "bendcore_drawing_document skipped: ${_dep} is not defined")
    return()
  endif()
endforeach()

# The kinds of sheet elements: one file each in items/ (docs/drawing/DRAWING_DOCUMENT.md).
file(GLOB _drawing_document_items CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/drawing_v2/document/items/*.cpp")

add_library(bendcore_drawing_document STATIC
  src/drawing_v2/document/model_snapshot.cpp
  src/drawing_v2/document/drawing_document.cpp
  src/drawing_v2/document/document_update.cpp
  src/drawing_v2/document/document_views.cpp
  src/drawing_v2/document/document_layout.cpp
  src/drawing_v2/document/document_annotations.cpp
  src/drawing_v2/document/document_render.cpp
  src/drawing_v2/document/document_validate.cpp
  src/drawing_v2/document/group_drawing.cpp
  src/drawing_v2/document/serialization.cpp
  src/drawing_v2/document/serialization_views.cpp
  src/drawing_v2/document/serialization_items.cpp
  src/drawing_v2/document/specification_document.cpp
  src/drawing_v2/document/section_rules.cpp
  src/drawing_v2/document/history.cpp
  src/drawing_v2/document/reference_dimension_item.cpp
  src/drawing_v2/document/model_items.cpp
  src/drawing_v2/document/model_transfer.cpp
  src/drawing_v2/document/autodimension.cpp
  src/drawing_v2/document/completeness.cpp
  src/drawing_v2/document/underlay.cpp
  ${_drawing_document_items}
)
target_include_directories(bendcore_drawing_document PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
# nlohmann/json (MIT) — только для формата файла (serialization.cpp).
target_include_directories(bendcore_drawing_document PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
target_link_libraries(bendcore_drawing_document PUBLIC bendcore_drawing_annotations)
# Thread data of the standard fasteners of an assembly (fasteners::fastenerSpecOf, makeFastener) for the outline images.
if(TARGET bendcore_fasteners)
  target_link_libraries(bendcore_drawing_document PRIVATE bendcore_fasteners)
  target_compile_definitions(bendcore_drawing_document PRIVATE BENDCORE_DRAWING_WITH_FASTENERS=1)
endif()
# Подложка листа из DXF (underlay.cpp): чтение DXF — bendcore_dxf.
target_link_libraries(bendcore_drawing_document PRIVATE bendcore_dxf)
target_compile_features(bendcore_drawing_document PUBLIC cxx_std_20)
if(NOT MSVC)
  target_compile_options(bendcore_drawing_document PRIVATE -Wall -Wextra)
endif()

find_package(GTest QUIET)
if(NOT GTest_FOUND OR NOT TARGET bendcore_fasteners)
  message(STATUS "drawing_document tests skipped (GTest or bendcore_fasteners missing)")
  return()
endif()

add_executable(test_drawing_document
  tests/drawing_v2/test_support.cpp
  tests/drawing_v2/test_drawing_document_support.cpp
  tests/drawing_v2/test_drawing_document_parts.cpp
  tests/drawing_v2/reference_kit_support.cpp
  tests/drawing_v2/test_drawing_model_items.cpp
  tests/drawing_v2/test_drawing_autodim.cpp
  tests/drawing_v2/test_drawing_model_items_kits.cpp
  tests/drawing_v2/test_drawing_document_reference_kits.cpp
  tests/drawing_v2/test_drawing_document_reference_kits_phase2.cpp
  tests/modeling/reference_parts_phase1.cpp
  tests/modeling/reference_parts_phase2.cpp
  tests/drawing_v2/test_drawing_document_assembly.cpp
  tests/drawing_v2/test_drawing_document_subassembly.cpp
  tests/drawing_v2/test_drawing_document_io.cpp
  tests/drawing_v2/test_drawing_document_migration.cpp
  tests/drawing_v2/test_drawing_document_dimensions_level2.cpp
  tests/drawing_v2/test_drawing_document_level2_items.cpp
  tests/drawing_v2/test_drawing_document_registry.cpp
  tests/drawing_v2/test_drawing_document_manual_centers.cpp
  tests/drawing_v2/test_drawing_document_sections_level2.cpp
  tests/drawing_v2/test_drawing_document_sheet_shapes.cpp
  tests/drawing_v2/test_drawing_document_breaks.cpp
  tests/drawing_v2/test_drawing_document_free_tables.cpp
  tests/drawing_v2/test_drawing_document_sections.cpp
  tests/drawing_v2/test_drawing_gears.cpp
  tests/drawing_v2/test_drawing_assembly_conventions.cpp
  tests/drawing_v2/test_drawing_fasteners.cpp
  tests/drawing_v2/test_drawing_springs.cpp
  tests/drawing_v2/test_drawing_bearings_symbols.cpp
  tests/drawing_v2/test_drawing_assembly_explode.cpp
  tests/drawing_v2/test_drawing_welds.cpp
  tests/drawing_v2/test_drawing_threads.cpp
  tests/drawing_v2/test_drawing_threads_external.cpp
  tests/drawing_v2/test_drawing_sheet_metal.cpp
  tests/drawing_v2/test_drawing_holes.cpp
  tests/drawing_v2/test_drawing_document_layout.cpp
  tests/drawing_v2/test_drawing_document_iso.cpp
  tests/drawing_v2/test_drawing_document_section_dims.cpp
  tests/drawing_v2/test_drawing_document_dim_layout.cpp
  tests/drawing_v2/test_drawing_document_group.cpp
  tests/drawing_v2/test_drawing_document_part_properties.cpp
  tests/drawing_v2/test_drawing_document_materials_zones.cpp
  tests/drawing_v2/test_drawing_document_reference_dims.cpp
  tests/drawing_v2/test_drawing_document_underlay.cpp
  tests/drawing_v2/test_drawing_assembly_features.cpp
)
target_include_directories(test_drawing_document PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests/drawing_v2
                           ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
target_link_libraries(test_drawing_document PRIVATE bendcore_drawing_document bendcore_fasteners
                      GTest::gtest GTest::gtest_main)
set(_drawing_document_out "${CMAKE_CURRENT_BINARY_DIR}/drawing_document_out")
file(MAKE_DIRECTORY "${_drawing_document_out}")
target_include_directories(test_drawing_document PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/drawing_v2/document)
target_compile_definitions(test_drawing_document PRIVATE BENDCORE_DRAWING_V2_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/drawing_v2/fixtures" BENDCORE_DRAWING_V2_OUT="${_drawing_document_out}"
                           BENDCORE_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
foreach(_tool pdftotext pdfinfo)
  string(TOUPPER ${_tool} _up)
  find_program(BENDCORE_${_up}_EXE ${_tool})
  if(BENDCORE_${_up}_EXE)
    target_compile_definitions(test_drawing_document PRIVATE BENDCORE_${_up}="${BENDCORE_${_up}_EXE}")
  endif()
endforeach()
bendcore_add_test(drawing_document test_drawing_document)
set_tests_properties(drawing_document PROPERTIES TIMEOUT 900)
# Determinism of the drawing output (docs/drawing/DETERMINISM.md): the gearbox section B scenario is
# repeated 10 times in one process, every run with a fresh document and view cache; the SVG must be
# byte-identical. Heavy (about 2.5 minutes per run), hence a separate test.
add_test(NAME drawing_determinism_gearbox
         COMMAND test_drawing_document --gtest_filter=DrawingDocumentLayout.GearboxSectionBOutputIsByteIdenticalAcrossRuns)
set_tests_properties(drawing_determinism_gearbox PROPERTIES TIMEOUT 7200
                     ENVIRONMENT "BENDCORE_DETERMINISM_RUNS=10")

find_program(BENDCORE_DOC_PYTHON python3)
if(BENDCORE_DOC_PYTHON)
  execute_process(COMMAND ${BENDCORE_DOC_PYTHON} -c "import ezdxf"
                  RESULT_VARIABLE _ezdxf_doc_rc OUTPUT_QUIET ERROR_QUIET)
  if(_ezdxf_doc_rc EQUAL 0 AND TEST drawing_document)
    set_tests_properties(drawing_document PROPERTIES ENVIRONMENT "BENDCORE_PYTHON_EZDXF=${BENDCORE_DOC_PYTHON}")
  endif()
endif()
