# bendcore_kernel_wasm: the CAD kernel (bendcore_kernel) as an ES6 WebAssembly module for the
# browser viewport (docs/ui/KERNEL_VIEWPORT.md). Included from the BENDCORE_WITH_OCCT block of
# the root CMakeLists.txt after cmake/kernel_core.cmake; only meaningful under Emscripten with
# BENDCORE_OCCT_DIR pointing to the WASM OCCT install (third_party/build_occt_wasm.sh).
#
# Output directory ${CMAKE_BINARY_DIR}/wasm_kernel:
#   bendcore_kernel.mjs / bendcore_kernel.wasm  Emscripten glue (MODULARIZE, EXPORT_ES6) and binary
#   bendcore_kernel_api.mjs / .d.mts           JS API: handles, typed arrays, KernelError

if(NOT EMSCRIPTEN)
  return()
endif()
if(NOT TARGET bendcore_kernel)
  message(FATAL_ERROR "cmake/wasm_kernel.cmake needs bendcore_kernel (cmake/kernel_core.cmake)")
endif()

set(BENDCORE_WASM_KERNEL_ROOT "${CMAKE_CURRENT_LIST_DIR}/..")

# Threads of a module (src/wasm/wasm_threads.hpp; docs/ui/APP_SHELL.md, «Многопоточность»): every
# module gets wasm_threads.cpp (1 thread without pthreads). With BENDCORE_WASM_THREADS=ON the
# root CMakeLists.txt compiles and links everything with -pthread; here the module gets the
# pre-js that fixes its thread count (factory option bendcoreThreads) and a worker pool of that
# size loaded before the module starts. A pthread_create beyond the pool fails (STRICT=2)
# instead of waiting for the event loop, which a blocked caller never returns to.
# ALLOW_MEMORY_GROWTH with shared memory needs a declared maximum.
#
# Allocator of the modules with pthreads (docs/ui/APP_SHELL.md, «Многопоточность»): OCCT
# allocates through plain malloc (MMGT_OPT=0), and Emscripten's default dlmalloc serialises every
# malloc/free of all threads on one lock, so threads waited on it instead of computing.
# BENDCORE_WASM_MALLOC=mimalloc (default) links Emscripten's mimalloc (per-thread heaps);
# BENDCORE_WASM_MALLOC=dlmalloc keeps Emscripten's default, for comparison. mimalloc holds more
# memory than dlmalloc (arenas are never returned; a 122 MiB STEP needs ≈ 2 GiB of module memory
# against 0.6 GiB), so its modules may grow to 4 GB (the wasm32 maximum); dlmalloc keeps 2 GB as
# the modules without threads.
set(BENDCORE_WASM_MALLOC "mimalloc" CACHE STRING "malloc of the WASM modules with pthreads: mimalloc (default) or dlmalloc")
set_property(CACHE BENDCORE_WASM_MALLOC PROPERTY STRINGS dlmalloc mimalloc)
if(NOT BENDCORE_WASM_MALLOC MATCHES "^(dlmalloc|mimalloc)$")
  message(FATAL_ERROR "BENDCORE_WASM_MALLOC must be dlmalloc or mimalloc, not '${BENDCORE_WASM_MALLOC}'")
endif()
set(BENDCORE_WASM_MALLOC_FLAG "-sMALLOC=${BENDCORE_WASM_MALLOC}")
if(BENDCORE_WASM_MALLOC STREQUAL "mimalloc")
  set(BENDCORE_WASM_THREADS_MAX_MEMORY 4GB)
else()
  set(BENDCORE_WASM_THREADS_MAX_MEMORY 2GB)
endif()
function(bendcore_wasm_module_threads target)
  target_sources(${target} PRIVATE ${BENDCORE_WASM_KERNEL_ROOT}/src/wasm/wasm_threads.cpp)
  if(BENDCORE_WASM_THREADS)
    target_link_options(${target} PRIVATE
      --pre-js ${BENDCORE_WASM_KERNEL_ROOT}/src/wasm/wasm_threads_pre.js
      -sPTHREAD_POOL_SIZE=bendcorePthreadPoolSize -sPTHREAD_POOL_SIZE_STRICT=2
      -sMAXIMUM_MEMORY=${BENDCORE_WASM_THREADS_MAX_MEMORY} ${BENDCORE_WASM_MALLOC_FLAG})
    if(BENDCORE_WASM_MALLOC STREQUAL "mimalloc")
      # mimalloc has no mallinfo(); wasm_threads.cpp provides it (kernel info(), OSD_MemInfo).
      target_compile_definitions(${target} PRIVATE BENDCORE_WASM_MIMALLOC=1)
    endif()
    set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS
      ${BENDCORE_WASM_KERNEL_ROOT}/src/wasm/wasm_threads_pre.js)
  endif()
endfunction()
set(BENDCORE_WASM_KERNEL_OUT "${CMAKE_BINARY_DIR}/wasm_kernel")
# Link-time optimisation level of the module: Oz (smallest) by default, O2/O3 for speed.
set(BENDCORE_WASM_KERNEL_OPT "Oz" CACHE STRING "Optimisation level of bendcore_kernel_wasm (O2, O3, Os, Oz)")

add_executable(bendcore_kernel_wasm ${BENDCORE_WASM_KERNEL_ROOT}/src/wasm/kernel_bindings.cpp)
# STEP/IGES with structure (xcaf) and STL/3MF, mass properties (analysis), docs/ui/DATA_EXCHANGE.md.
target_link_libraries(bendcore_kernel_wasm PRIVATE bendcore_kernel bendcore_kernel_xcaf bendcore_kernel_analysis)
target_compile_options(bendcore_kernel_wasm PRIVATE -${BENDCORE_WASM_KERNEL_OPT})
bendcore_wasm_module_threads(bendcore_kernel_wasm)
set_target_properties(bendcore_kernel_wasm PROPERTIES
  OUTPUT_NAME bendcore_kernel
  SUFFIX ".mjs"
  RUNTIME_OUTPUT_DIRECTORY "${BENDCORE_WASM_KERNEL_OUT}")
target_link_options(bendcore_kernel_wasm PRIVATE
  -lembind --no-entry -${BENDCORE_WASM_KERNEL_OPT}
  -sMODULARIZE=1 -sEXPORT_ES6=1 -sEXPORT_NAME=createBendcoreKernel
  -sENVIRONMENT=web,node -sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=64MB
  -sSTACK_SIZE=4MB -sNO_EXIT_RUNTIME=1)

# The JS API sits next to the glue so that both the browser page and node import it from one place.
add_custom_command(TARGET bendcore_kernel_wasm POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
          "${BENDCORE_WASM_KERNEL_ROOT}/src/wasm/bendcore_kernel_api.mjs"
          "${BENDCORE_WASM_KERNEL_ROOT}/src/wasm/bendcore_kernel_api.d.mts"
          "${BENDCORE_WASM_KERNEL_OUT}/"
  VERBATIM)

# Corpus check under node: volumes, areas, bounding boxes, face counts and types against the
# formulas in tests/corpus/generated/manifest.json, plus tessellation invariants and errors.
if(BENDCORE_NODE)
  add_test(NAME wasm_kernel_corpus
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_KERNEL_ROOT}/tests/wasm/kernel_corpus.test.mjs"
            --module "${BENDCORE_WASM_KERNEL_OUT}"
            --corpus "${BENDCORE_WASM_KERNEL_ROOT}/tests/corpus/generated")
  set_tests_properties(wasm_kernel_corpus PROPERTIES TIMEOUT 300)
else()
  message(STATUS "node not found - wasm_kernel_corpus test skipped")
endif()

# Part document module (bendcore_modeling_wasm, docs/ui/PART_MODELING_UI.md).
include(${CMAKE_CURRENT_LIST_DIR}/wasm_modeling.cmake OPTIONAL)
include(${CMAKE_CURRENT_LIST_DIR}/wasm_assembly.cmake OPTIONAL)
include(${CMAKE_CURRENT_LIST_DIR}/wasm_drawing.cmake OPTIONAL)  # bendcore_drawing_wasm, docs/ui/DRAWING_UI.md

# Data exchange across the three modules (docs/ui/DATA_EXCHANGE.md): STEP/IGES round trips,
# STL/3MF read back by independent readers, mass properties, IGES corpus.
if(BENDCORE_NODE AND TARGET bendcore_modeling_wasm AND TARGET bendcore_assembly_wasm)
  add_test(NAME wasm_exchange
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_KERNEL_ROOT}/tests/wasm/exchange.test.mjs"
            --kernel "${BENDCORE_WASM_KERNEL_OUT}"
            --modeling "${CMAKE_BINARY_DIR}/wasm_modeling"
            --assembly "${CMAKE_BINARY_DIR}/wasm_assembly"
            --corpus "${BENDCORE_WASM_KERNEL_ROOT}/tests/corpus/generated")
  set_tests_properties(wasm_exchange PROPERTIES TIMEOUT 600)
endif()

# The JS API files are copied by the POST_BUILD step above, which runs only when the module
# relinks: make a change of any of them relink the module, so an edited API never stays stale
# in the build directory.
file(GLOB bendcore_kernel_wasm_api_files "${BENDCORE_WASM_KERNEL_ROOT}/src/wasm/*_api.mjs" "${BENDCORE_WASM_KERNEL_ROOT}/src/wasm/*_api.d.mts")
set_property(TARGET bendcore_kernel_wasm APPEND PROPERTY LINK_DEPENDS ${bendcore_kernel_wasm_api_files})
