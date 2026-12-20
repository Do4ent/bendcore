# Проверка файлов экспорта (PDF, DXF, SVG) независимыми программами: ezdxf, GDAL/OGR, LibreCAD,
# Inkscape, MuPDF, Ghostscript, qpdf, pypdf, pdfminer, pdfium, poppler, rsvg-convert.
# Тест qa_export_interop: qa_export_sheets выпускает файлы из закоммиченного комплекта
# examples/gearbox, tests/qa/check_export_interop.py читает их программами и сверяет длины
# отрезков рамки в мм. Программы нет — соответствующая проверка пропускается с причиной;
# если нет ни одной — код выхода 77 (SKIP_RETURN_CODE), тест пропущен целиком.
if(NOT TARGET bendcore_gearbox_example OR EMSCRIPTEN)
  message(STATUS "qa: проверка экспорта в сторонних программах не зарегистрирована (нет bendcore_gearbox_example)")
  return()
endif()
find_program(BENDCORE_QA_PYTHON NAMES python3 python)
if(NOT BENDCORE_QA_PYTHON)
  message(STATUS "qa: python3 не найден - qa_export_interop не зарегистрирован")
  return()
endif()
add_executable(qa_export_sheets tests/qa/export_sheets.cpp)
target_link_libraries(qa_export_sheets PRIVATE bendcore_gearbox_example)
set(_interop_out "${CMAKE_CURRENT_BINARY_DIR}/qa_export_interop_out")
add_test(NAME qa_export_interop_generate
  COMMAND qa_export_sheets ${CMAKE_CURRENT_SOURCE_DIR}/examples/gearbox ${_interop_out})
set_tests_properties(qa_export_interop_generate PROPERTIES FIXTURES_SETUP qa_export_files TIMEOUT 900)
add_test(NAME qa_export_interop
  COMMAND ${BENDCORE_QA_PYTHON} -I ${CMAKE_CURRENT_SOURCE_DIR}/tests/qa/check_export_interop.py ${_interop_out})
set_tests_properties(qa_export_interop PROPERTIES FIXTURES_REQUIRED qa_export_files
  SKIP_RETURN_CODE 77 TIMEOUT 900)
