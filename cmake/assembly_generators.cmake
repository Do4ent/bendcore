# Engineering generators of the assembly (docs/assembly/GENERATORS.md): shaft, V-belt and chain
# drives, spring, bolted joint, gear pairs. Included from the root CMakeLists.txt after cmake/fasteners.cmake.

if(NOT TARGET bendcore_fasteners)
  message(WARNING "bendcore_generators: bendcore_fasteners is not defined - module skipped")
  return()
endif()

set(BENDCORE_GENERATORS_ROOT "${CMAKE_CURRENT_LIST_DIR}/..")

add_library(bendcore_generators STATIC
  ${BENDCORE_GENERATORS_ROOT}/src/assembly_v2/generators/params.cpp
  ${BENDCORE_GENERATORS_ROOT}/src/assembly_v2/generators/shaft.cpp
  ${BENDCORE_GENERATORS_ROOT}/src/assembly_v2/generators/vbelt.cpp
  ${BENDCORE_GENERATORS_ROOT}/src/assembly_v2/generators/chain.cpp
  ${BENDCORE_GENERATORS_ROOT}/src/assembly_v2/generators/spring.cpp
  ${BENDCORE_GENERATORS_ROOT}/src/assembly_v2/generators/bolt.cpp
  ${BENDCORE_GENERATORS_ROOT}/src/assembly_v2/generators/gears.cpp
  ${BENDCORE_GENERATORS_ROOT}/src/assembly_v2/generators/ownership.cpp
  ${BENDCORE_GENERATORS_ROOT}/src/assembly_v2/generators/build.cpp)
target_compile_features(bendcore_generators PUBLIC cxx_std_20)
target_include_directories(bendcore_generators PUBLIC "${BENDCORE_GENERATORS_ROOT}/include")
target_include_directories(bendcore_generators SYSTEM PRIVATE "${BENDCORE_GENERATORS_ROOT}/third_party")
target_link_libraries(bendcore_generators PUBLIC bendcore_fasteners)

find_package(GTest QUIET)
if(NOT GTest_FOUND)
  message(WARNING "bendcore_generators: GoogleTest not found - tests are not built")
  return()
endif()

foreach(_t calc models)
  add_executable(test_generators_${_t} ${BENDCORE_GENERATORS_ROOT}/tests/assembly_v2/test_generators_${_t}.cpp)
  target_link_libraries(test_generators_${_t} PRIVATE bendcore_generators GTest::gtest GTest::gtest_main)
  target_include_directories(test_generators_${_t} SYSTEM PRIVATE "${BENDCORE_GENERATORS_ROOT}/third_party")
  bendcore_add_test(generators_${_t} test_generators_${_t})
endforeach()
# Records written by older formats (an assembly file of the worm drive as format v34 wrote it).
target_compile_definitions(test_generators_models PRIVATE
  BENDCORE_GENERATORS_GOLDEN="${BENDCORE_GENERATORS_ROOT}/tests/assembly_v2/golden")
