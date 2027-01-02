# Frames in an assembly and lengthwise stock (stage E4, docs/assembly/FRAMES_IN_ASSEMBLY.md): the module is part
# of bendcore_assembly_document (frames.cpp); the test also needs the pipelines, generators and specification.
set(BENDCORE_FRAMES_ROOT "${CMAKE_CURRENT_LIST_DIR}/..")

find_package(GTest QUIET)
if(NOT GTest_FOUND OR NOT TARGET bendcore_piping OR NOT TARGET bendcore_generators OR NOT TARGET bendcore_drawing_annotations)
  message(WARNING "bendcore assembly frames: a dependency is not defined - test skipped")
  return()
endif()

add_executable(test_assembly_frames ${BENDCORE_FRAMES_ROOT}/tests/assembly_v2/test_assembly_frames.cpp)
target_link_libraries(test_assembly_frames PRIVATE bendcore_piping bendcore_generators bendcore_drawing_annotations
                      GTest::gtest GTest::gtest_main)
target_include_directories(test_assembly_frames SYSTEM PRIVATE "${BENDCORE_FRAMES_ROOT}/third_party")
bendcore_add_test(assembly_frames test_assembly_frames)
