# bendcore_modeling_sketch3d: решатель связей 3D-эскиза на Eigen (docs/modeling/SKETCH3D.md, этап B2b).
# От OCCT не зависит. Подключается из корневого CMakeLists.txt внутри BENDCORE_WITH_OCCT.

set(BENDCORE_MODELING_SKETCH3D_ROOT "${CMAKE_CURRENT_LIST_DIR}/..")

add_library(bendcore_modeling_sketch3d STATIC
  ${BENDCORE_MODELING_SKETCH3D_ROOT}/src/modeling/sketch3d/solver.cpp)
target_compile_features(bendcore_modeling_sketch3d PUBLIC cxx_std_20)
target_include_directories(bendcore_modeling_sketch3d PUBLIC "${BENDCORE_MODELING_SKETCH3D_ROOT}/include")
target_link_libraries(bendcore_modeling_sketch3d PUBLIC bendcore_eigen)

find_package(GTest QUIET)
if(GTest_FOUND)
  add_executable(test_modeling_sketch3d_solver
    ${BENDCORE_MODELING_SKETCH3D_ROOT}/tests/modeling/test_modeling_sketch3d_solver.cpp)
  target_link_libraries(test_modeling_sketch3d_solver PRIVATE bendcore_modeling_sketch3d GTest::gtest GTest::gtest_main)
  bendcore_add_test(modeling_sketch3d_solver test_modeling_sketch3d_solver)
endif()
