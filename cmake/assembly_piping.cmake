# Pipelines of the assembly (docs/assembly/PIPING.md): routes, pipes and fittings, bending table,
# specification. Included from the root CMakeLists.txt after cmake/fasteners.cmake.

foreach(_dep bendcore_assembly_document bendcore_modeling_document bendcore_core bendcore_fasteners)
  if(NOT TARGET ${_dep})
    message(WARNING "bendcore_piping: ${_dep} is not defined - module skipped")
    return()
  endif()
endforeach()

set(BENDCORE_PIPING_ROOT "${CMAKE_CURRENT_LIST_DIR}/..")

add_library(bendcore_piping STATIC
  ${BENDCORE_PIPING_ROOT}/src/assembly_v2/piping/tables.cpp
  ${BENDCORE_PIPING_ROOT}/src/assembly_v2/piping/route.cpp
  ${BENDCORE_PIPING_ROOT}/src/assembly_v2/piping/build.cpp
  ${BENDCORE_PIPING_ROOT}/src/assembly_v2/piping/trace.cpp)
target_compile_features(bendcore_piping PUBLIC cxx_std_20)
target_include_directories(bendcore_piping PUBLIC "${BENDCORE_PIPING_ROOT}/include")
target_include_directories(bendcore_piping SYSTEM PRIVATE "${BENDCORE_PIPING_ROOT}/third_party")
target_link_libraries(bendcore_piping PUBLIC bendcore_assembly_document bendcore_core)
# The checklist of the standard tables prints the pipeline tables too.
if(TARGET bendcore_standard_checklist)
  target_link_libraries(bendcore_standard_checklist PRIVATE bendcore_piping)
endif()

find_package(GTest QUIET)
if(NOT GTest_FOUND)
  message(WARNING "bendcore_piping: GoogleTest not found - tests are not built")
  return()
endif()

add_executable(test_piping ${BENDCORE_PIPING_ROOT}/tests/assembly_v2/test_piping.cpp)
target_link_libraries(test_piping PRIVATE bendcore_piping GTest::gtest GTest::gtest_main)
if(TARGET bendcore_drawing_annotations)
  target_link_libraries(test_piping PRIVATE bendcore_drawing_annotations)
endif()
bendcore_add_test(piping test_piping)
