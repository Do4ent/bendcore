# bendcore_assembly_wasm: the assembly document (bendcore_assembly_document with undo/redo,
# mates, solver, interference, BOM, exploded views, STEP) and the fastener library
# (bendcore_fasteners) as an ES6 WebAssembly module for the assembly UI (docs/ui/ASSEMBLY_UI.md).
# Included from cmake/wasm_kernel.cmake (Emscripten only).
#
# Output directory ${CMAKE_BINARY_DIR}/wasm_assembly:
#   bendcore_assembly.mjs / bendcore_assembly.wasm   Emscripten glue (MODULARIZE, EXPORT_ES6) and binary
#   bendcore_assembly_api.mjs / .d.mts              JS API: documents by handle, KernelError
#   bendcore_kernel_api.mjs / .d.mts                shared helpers (KernelError, faceOfTriangle)

if(NOT EMSCRIPTEN)
  return()
endif()
if(NOT TARGET bendcore_generators)
  message(WARNING "cmake/wasm_assembly.cmake: bendcore_generators is not defined - bendcore_assembly_wasm skipped")
  return()
endif()
if(NOT TARGET bendcore_tolerance_chains)
  message(WARNING "cmake/wasm_assembly.cmake: bendcore_tolerance_chains is not defined - bendcore_assembly_wasm skipped")
  return()
endif()
if(NOT TARGET bendcore_fasteners)
  message(WARNING "cmake/wasm_assembly.cmake: bendcore_fasteners is not defined - bendcore_assembly_wasm skipped")
  return()
endif()

set(BENDCORE_WASM_ASSEMBLY_ROOT "${CMAKE_CURRENT_LIST_DIR}/..")
set(BENDCORE_WASM_ASSEMBLY_OUT "${CMAKE_BINARY_DIR}/wasm_assembly")
# O3 (stage F6c): the booleans, integrals and BRepCheck of the generators are computation, and -Oz (wasm-opt for size)
# made the gear pair 12 % slower (default pair, m2 z20/40, helical, worm: 0.84-0.92 of the -Oz time, interleaved
# in one process) for a .wasm 8.7 % larger (53.4 against 49.1 MB, docs/assembly/GENERATORS.md, "Скорость построения").
# An existing build directory keeps the cached value: configure with -DBENDCORE_WASM_ASSEMBLY_OPT=O3.
set(BENDCORE_WASM_ASSEMBLY_OPT "O3" CACHE STRING "Optimisation level of bendcore_assembly_wasm (O2, O3, Os, Oz)")

add_executable(bendcore_assembly_wasm ${BENDCORE_WASM_ASSEMBLY_ROOT}/src/wasm/assembly_bindings.cpp)
target_link_libraries(bendcore_assembly_wasm PRIVATE bendcore_harness bendcore_tolerance_chains bendcore_piping bendcore_generators bendcore_fasteners bendcore_kernel_analysis)  # IGES/3MF, mass, docs/ui/DATA_EXCHANGE.md
target_compile_options(bendcore_assembly_wasm PRIVATE -${BENDCORE_WASM_ASSEMBLY_OPT})
set_target_properties(bendcore_assembly_wasm PROPERTIES
  OUTPUT_NAME bendcore_assembly
  SUFFIX ".mjs"
  RUNTIME_OUTPUT_DIRECTORY "${BENDCORE_WASM_ASSEMBLY_OUT}")
# Booleans of the interference check and of part documents recurse deeply: 8 MB stack.
bendcore_wasm_module_threads(bendcore_assembly_wasm)
target_link_options(bendcore_assembly_wasm PRIVATE
  -lembind --no-entry -${BENDCORE_WASM_ASSEMBLY_OPT}
  -sMODULARIZE=1 -sEXPORT_ES6=1 -sEXPORT_NAME=createBendcoreAssembly
  -sENVIRONMENT=web,node -sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=128MB
  -sSTACK_SIZE=8MB -sNO_EXIT_RUNTIME=1)

add_custom_command(TARGET bendcore_assembly_wasm POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
          "${BENDCORE_WASM_ASSEMBLY_ROOT}/src/wasm/bendcore_assembly_api.mjs"
          "${BENDCORE_WASM_ASSEMBLY_ROOT}/src/wasm/bendcore_assembly_api.d.mts"
          "${BENDCORE_WASM_ASSEMBLY_ROOT}/src/wasm/bendcore_kernel_api.mjs"
          "${BENDCORE_WASM_ASSEMBLY_ROOT}/src/wasm/bendcore_kernel_api.d.mts"
          "${BENDCORE_WASM_ASSEMBLY_OUT}/"
  VERBATIM)

# Assembly API under node: shaft in a bushing and a plate with bolts against formulas.
if(BENDCORE_NODE)
  add_test(NAME wasm_assembly_document
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_ASSEMBLY_ROOT}/tests/wasm/assembly_document.test.mjs"
            --module "${BENDCORE_WASM_ASSEMBLY_OUT}")
  set_tests_properties(wasm_assembly_document PROPERTIES TIMEOUT 600)
  # Dimension chains: the hand calculation of a three-link chain (docs/assembly/TOLERANCE_CHAINS.md).
  add_test(NAME wasm_assembly_tolerance_chains
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_ASSEMBLY_ROOT}/tests/wasm/assembly_tolerance_chains.test.mjs"
            --module "${BENDCORE_WASM_ASSEMBLY_OUT}")
  set_tests_properties(wasm_assembly_tolerance_chains PROPERTIES TIMEOUT 300)
  # Flexible subassemblies: the law of motion against the flat assembly and formulas, two
  # occurrences in different positions, the Rigid/Flexible switch, nested exploded steps
  # (docs/assembly/ASSEMBLY_DOCUMENT.md, section 16).
  add_test(NAME wasm_assembly_flexible
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_ASSEMBLY_ROOT}/tests/wasm/assembly_flexible.test.mjs"
            --module "${BENDCORE_WASM_ASSEMBLY_OUT}")
  set_tests_properties(wasm_assembly_flexible PROPERTIES TIMEOUT 300)
  # Editing a subassembly in place, pending files, detection and reload of a changed file
  # (docs/assembly/ASSEMBLY_DOCUMENT.md, section 17).
  add_test(NAME wasm_assembly_subassembly_edit
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_ASSEMBLY_ROOT}/tests/wasm/assembly_subassembly_edit.test.mjs"
            --module "${BENDCORE_WASM_ASSEMBLY_OUT}")
  set_tests_properties(wasm_assembly_subassembly_edit PROPERTIES TIMEOUT 300)
  # Exploded views of level 2 (rotation, radial, automatic, lines, animation), display states and
  # the configuration columns fixation/position/colour with CSV and XLSX (docs/assembly/EXPLODE.md).
  add_test(NAME wasm_assembly_explode
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_ASSEMBLY_ROOT}/tests/wasm/assembly_explode.test.mjs"
            --module "${BENDCORE_WASM_ASSEMBLY_OUT}")
  set_tests_properties(wasm_assembly_explode PROPERTIES TIMEOUT 300)
  # Component configurations: two components of different configurations of one part document,
  # BOM and mass by configuration (docs/assembly/ASSEMBLY_DOCUMENT.md, "Исполнения деталей").
  add_test(NAME wasm_assembly_configurations
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_ASSEMBLY_ROOT}/tests/wasm/assembly_configurations.test.mjs"
            --module "${BENDCORE_WASM_ASSEMBLY_OUT}")
  set_tests_properties(wasm_assembly_configurations PROPERTIES TIMEOUT 300)
  # Level-2 analysis: mass of two levels, purchased item, clearance, coaxiality, interference classes,
  # format v8 (docs/assembly/ANALYSIS.md).
  add_test(NAME wasm_assembly_analysis
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_ASSEMBLY_ROOT}/tests/wasm/assembly_analysis.test.mjs"
            --module "${BENDCORE_WASM_ASSEMBLY_OUT}")
  set_tests_properties(wasm_assembly_analysis PROPERTIES TIMEOUT 600)
  # Level-2 analysis, part 2: comparison of assemblies, colouring, sensors, format v10
  # (docs/assembly/ANALYSIS.md, sections 8-10).
  add_test(NAME wasm_assembly_compare_sensors
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_ASSEMBLY_ROOT}/tests/wasm/assembly_compare_sensors.test.mjs"
            --module "${BENDCORE_WASM_ASSEMBLY_OUT}")
  set_tests_properties(wasm_assembly_compare_sensors PROPERTIES TIMEOUT 600)
  # Collision detection while dragging, stop at the contact, highlight, pushing, settings (format v16)
  # (docs/assembly/COLLISION.md).
  add_test(NAME wasm_assembly_collision
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_ASSEMBLY_ROOT}/tests/wasm/assembly_collision.test.mjs"
            --module "${BENDCORE_WASM_ASSEMBLY_OUT}")
  set_tests_properties(wasm_assembly_collision PROPERTIES TIMEOUT 300)
  # Large assemblies: geometry cache (format v23), lightweight open, levels of detail, exclusion
  # rules, shrinkwrap and the supplier STEP (docs/assembly/LARGE_ASSEMBLIES.md).
  add_test(NAME wasm_assembly_large
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_ASSEMBLY_ROOT}/tests/wasm/assembly_large.test.mjs"
            --module "${BENDCORE_WASM_ASSEMBLY_OUT}")
  set_tests_properties(wasm_assembly_large PROPERTIES TIMEOUT 600)
  # Motion study: motors, laws, samples with velocity and acceleration, collisions along the motion, trajectory
  # as a sketch curve, keyframe animation, format v19 (docs/assembly/MOTION.md).
  add_test(NAME wasm_assembly_motion
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_ASSEMBLY_ROOT}/tests/wasm/assembly_motion.test.mjs"
            --module "${BENDCORE_WASM_ASSEMBLY_OUT}")
  set_tests_properties(wasm_assembly_motion PROPERTIES TIMEOUT 600)
  # Assembly configurations: composition, BOM, DOF, switching, CSV, undo, nested subassembly
  # (docs/assembly/ASSEMBLY_DOCUMENT.md, section 8.2).
  add_test(NAME wasm_assembly_design_table
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_ASSEMBLY_ROOT}/tests/wasm/assembly_design_table.test.mjs"
            --module "${BENDCORE_WASM_ASSEMBLY_OUT}")
  set_tests_properties(wasm_assembly_design_table PROPERTIES TIMEOUT 300)
  # Level-2 patterns (curve, chain, points, table, skip, split) and the mirror component
  # (docs/assembly/ASSEMBLY_DOCUMENT.md, sections 5.1-5.5).
  add_test(NAME wasm_assembly_patterns2
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_ASSEMBLY_ROOT}/tests/wasm/assembly_patterns2.test.mjs"
            --module "${BENDCORE_WASM_ASSEMBLY_OUT}")
  set_tests_properties(wasm_assembly_patterns2 PROPERTIES TIMEOUT 600)
  # Component operations (plan A4b): form / dissolve a subassembly, move between levels, copy with
  # mates, free movement and alignment (docs/assembly/ASSEMBLY_DOCUMENT.md, section 19).
  add_test(NAME wasm_assembly_component_ops
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_ASSEMBLY_ROOT}/tests/wasm/assembly_component_ops.test.mjs"
            --module "${BENDCORE_WASM_ASSEMBLY_OUT}")
  set_tests_properties(wasm_assembly_component_ops PROPERTIES TIMEOUT 600)

  # Adaptive parts and dependency cycles (plan B1b, docs/assembly/IN_CONTEXT.md): the length of a rod between a housing
  # and a plate is the adaptive parameter (volume pi r^2 d, follows the plate), the bounds, file version 18, the cycle message.
  add_test(NAME wasm_assembly_adaptive
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_ASSEMBLY_ROOT}/tests/wasm/assembly_adaptive.test.mjs"
            --module "${BENDCORE_WASM_ASSEMBLY_OUT}")
  set_tests_properties(wasm_assembly_adaptive PROPERTIES TIMEOUT 600)
  # Assembly features, hole series and smart fasteners (B3, docs/assembly/ASSEMBLY_FEATURES.md).
  add_test(NAME wasm_assembly_features
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_ASSEMBLY_ROOT}/tests/wasm/assembly_features.test.mjs"
            --module "${BENDCORE_WASM_ASSEMBLY_OUT}")
  set_tests_properties(wasm_assembly_features PROPERTIES TIMEOUT 600)
  # Skeleton, published geometry, part from the skeleton and layout sketch (B2, docs/assembly/SKELETON.md).
  add_test(NAME wasm_assembly_skeleton
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_ASSEMBLY_ROOT}/tests/wasm/assembly_skeleton.test.mjs"
            --module "${BENDCORE_WASM_ASSEMBLY_OUT}")
  set_tests_properties(wasm_assembly_skeleton PROPERTIES TIMEOUT 600)
  # STEP/IGES insertion and import give the same document text byte for byte (replay of the edit
  # journal after a worker crash, docs/assembly/ASSEMBLY_DOCUMENT.md, section 10, «Встроенный
  # BRep»); in a build with BENDCORE_WASM_THREADS=ON the same test runs the -mt module.
  add_test(NAME wasm_assembly_insert_determinism
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_ASSEMBLY_ROOT}/tests/wasm/assembly_insert_determinism.test.mjs"
            --module "${BENDCORE_WASM_ASSEMBLY_OUT}")
  set_tests_properties(wasm_assembly_insert_determinism PROPERTIES TIMEOUT 600)
  # Standard parts (plan D1a, docs/assembly/FASTENERS.md, sections 10-13): bearings, retaining
  # rings, seals — catalogue, insertion, mass and BOM, mate references, save / load.
  add_test(NAME wasm_assembly_standard_parts
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_ASSEMBLY_ROOT}/tests/wasm/assembly_standard_parts.test.mjs"
            --module "${BENDCORE_WASM_ASSEMBLY_OUT}")
  set_tests_properties(wasm_assembly_standard_parts PROPERTIES TIMEOUT 600)
  # Standard tables and materials as data (F5a, docs/assembly/STANDARD_DATA.md).
  add_test(NAME wasm_assembly_standard_data
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_ASSEMBLY_ROOT}/tests/wasm/assembly_standard_data.test.mjs"
            --module "${BENDCORE_WASM_ASSEMBLY_OUT}")
  set_tests_properties(wasm_assembly_standard_data PROPERTIES TIMEOUT 600)
  # Engineering generators (plan D2a, docs/assembly/GENERATORS.md): calculations against formulas,
  # parts, mates and degrees of freedom, rebuild on a parameter change, format v25.
  add_test(NAME wasm_assembly_generators
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_ASSEMBLY_ROOT}/tests/wasm/assembly_generators.test.mjs"
            --module "${BENDCORE_WASM_ASSEMBLY_OUT}")
  set_tests_properties(wasm_assembly_generators PROPERTIES TIMEOUT 600)
  # Gear pairs (stage F6c): volumes against closed formulas; the time of every case is printed, not asserted.
  add_test(NAME wasm_assembly_generators_timing
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_ASSEMBLY_ROOT}/tests/wasm/assembly_generators_timing.test.mjs"
            --module "${BENDCORE_WASM_ASSEMBLY_OUT}" --runs 1)
  set_tests_properties(wasm_assembly_generators_timing PROPERTIES TIMEOUT 1500)
  # Names, their order and the geometry of the elements of gear parts against the file written before the
  # speed-up (tests/wasm/golden/gear_names_v1.json.gz).
  add_test(NAME wasm_assembly_gear_names
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_ASSEMBLY_ROOT}/tests/wasm/assembly_gear_names.test.mjs"
            --module "${BENDCORE_WASM_ASSEMBLY_OUT}")
  set_tests_properties(wasm_assembly_gear_names PROPERTIES TIMEOUT 1500)
  # Pipelines (plan E1, docs/assembly/PIPING.md): lengths, masses, LRA table, format v28.
  add_test(NAME wasm_assembly_piping
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_ASSEMBLY_ROOT}/tests/wasm/assembly_piping.test.mjs"
            --module "${BENDCORE_WASM_ASSEMBLY_OUT}")
  set_tests_properties(wasm_assembly_piping PROPERTIES TIMEOUT 600)
  # Harnesses (plan E2, docs/assembly/HARNESS.md): lengths, diameter, connection table, format v29.
  add_test(NAME wasm_assembly_harness
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_ASSEMBLY_ROOT}/tests/wasm/assembly_harness.test.mjs"
            --module "${BENDCORE_WASM_ASSEMBLY_OUT}")
  set_tests_properties(wasm_assembly_harness PROPERTIES TIMEOUT 600)
  # Frames in the assembly and lengthwise stock (stage E4, docs/assembly/FRAMES_IN_ASSEMBLY.md).
  add_test(NAME wasm_assembly_frames
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_ASSEMBLY_ROOT}/tests/wasm/assembly_frames.test.mjs"
            --module "${BENDCORE_WASM_ASSEMBLY_OUT}")
  set_tests_properties(wasm_assembly_frames PROPERTIES TIMEOUT 600)
  # Level-2 mates (plan A1a): limit distance / angle with the active set, symmetry, width,
  # oriented angle, rotation lock, format version 6.
  add_test(NAME wasm_assembly_mates_level2
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_ASSEMBLY_ROOT}/tests/wasm/assembly_mates_level2.test.mjs"
            --module "${BENDCORE_WASM_ASSEMBLY_OUT}")
  set_tests_properties(wasm_assembly_mates_level2 PROPERTIES TIMEOUT 300)
  # Mechanical mates (plan A2): screw, rack and pinion, hinge with limits, linear coupling, cam,
  # path; format version 11.
  add_test(NAME wasm_assembly_mechanical
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_ASSEMBLY_ROOT}/tests/wasm/assembly_mechanical.test.mjs"
            --module "${BENDCORE_WASM_ASSEMBLY_OUT}")
  set_tests_properties(wasm_assembly_mechanical PROPERTIES TIMEOUT 300)
  # Exchange of level 2 (plan D3, docs/assembly/EXCHANGE.md): pack and unpack, references, instanced
  # glTF, STEP with external references and by display state.
  add_test(NAME wasm_assembly_exchange_level2
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_ASSEMBLY_ROOT}/tests/wasm/assembly_exchange_level2.test.mjs"
            --module "${BENDCORE_WASM_ASSEMBLY_OUT}")
  set_tests_properties(wasm_assembly_exchange_level2 PROPERTIES TIMEOUT 300)
endif()

# The JS API files are copied by the POST_BUILD step above, which runs only when the module
# relinks: make a change of any of them relink the module, so an edited API never stays stale
# in the build directory.
file(GLOB bendcore_assembly_wasm_api_files "${BENDCORE_WASM_ASSEMBLY_ROOT}/src/wasm/*_api.mjs" "${BENDCORE_WASM_ASSEMBLY_ROOT}/src/wasm/*_api.d.mts")
set_property(TARGET bendcore_assembly_wasm APPEND PROPERTY LINK_DEPENDS ${bendcore_assembly_wasm_api_files})
