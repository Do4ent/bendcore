# bendcore_modeling_wasm: the part document (bendcore_modeling_document: feature tree, sketches,
# operations, topological naming, undo/redo, JSON) as an ES6 WebAssembly module for the part
# modeling UI (docs/ui/PART_MODELING_UI.md). Included from cmake/wasm_kernel.cmake (Emscripten only).
#
# Output directory ${CMAKE_BINARY_DIR}/wasm_modeling:
#   bendcore_modeling.mjs / bendcore_modeling.wasm   Emscripten glue (MODULARIZE, EXPORT_ES6) and binary
#   bendcore_modeling_api.mjs / .d.mts              JS API: documents by handle, KernelError
#   bendcore_kernel_api.mjs / .d.mts                shared helpers (KernelError, faceOfTriangle)

if(NOT EMSCRIPTEN)
  return()
endif()
if(NOT TARGET bendcore_modeling_document)
  message(WARNING "cmake/wasm_modeling.cmake: bendcore_modeling_document is not defined - "
                  "bendcore_modeling_wasm skipped")
  return()
endif()

set(BENDCORE_WASM_MODELING_ROOT "${CMAKE_CURRENT_LIST_DIR}/..")
set(BENDCORE_WASM_MODELING_OUT "${CMAKE_BINARY_DIR}/wasm_modeling")
set(BENDCORE_WASM_MODELING_OPT "Oz" CACHE STRING "Optimisation level of bendcore_modeling_wasm (O2, O3, Os, Oz)")

# sketch_editor_bindings.cpp: solve and editing tools of the sketch editor (docs/ui/SKETCH_EDITOR.md).
# dxf_sketch_bindings.cpp: DXF import into sketch data (bendcore_dxf, docs/ui/SKETCH_EDITOR.md).
add_executable(bendcore_modeling_wasm
  ${BENDCORE_WASM_MODELING_ROOT}/src/wasm/modeling_bindings.cpp
  ${BENDCORE_WASM_MODELING_ROOT}/src/wasm/sketch_editor_bindings.cpp
  ${BENDCORE_WASM_MODELING_ROOT}/src/wasm/dxf_sketch_bindings.cpp
  ${BENDCORE_WASM_MODELING_ROOT}/src/wasm/analysis_bindings.cpp
  # ISO 286 limit deviations for the PMI of the STEP export: the one self-contained source of
  # the drawing annotations (no link to the drawing library).
  ${BENDCORE_WASM_MODELING_ROOT}/src/drawing_v2/annotations/tolerances.cpp)
target_link_libraries(bendcore_modeling_wasm PRIVATE bendcore_modeling_document bendcore_modeling_analysis bendcore_modeling_sketch bendcore_formula
  bendcore_dxf
  bendcore_kernel_xcaf bendcore_kernel_analysis)  # export and mass properties, docs/ui/DATA_EXCHANGE.md
target_compile_options(bendcore_modeling_wasm PRIVATE -${BENDCORE_WASM_MODELING_OPT})
set_target_properties(bendcore_modeling_wasm PROPERTIES
  OUTPUT_NAME bendcore_modeling
  SUFFIX ".mjs"
  RUNTIME_OUTPUT_DIRECTORY "${BENDCORE_WASM_MODELING_OUT}")
# Booleans, fillets and offsets recurse deeper than STEP reading: 8 MB stack.
bendcore_wasm_module_threads(bendcore_modeling_wasm)
target_link_options(bendcore_modeling_wasm PRIVATE
  -lembind --no-entry -${BENDCORE_WASM_MODELING_OPT}
  -sMODULARIZE=1 -sEXPORT_ES6=1 -sEXPORT_NAME=createBendcoreModeling
  -sENVIRONMENT=web,node -sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=128MB
  -sSTACK_SIZE=8MB -sNO_EXIT_RUNTIME=1)

# Text in sketches (docs/modeling/TEXT_WRAP.md): the module has no file system, the page passes the bytes of a
# TrueType font to registerTextFont(). DejaVu Sans (Bitstream Vera license + public domain changes: redistribution
# allowed) is copied from the build host next to the module together with its license text, as for the drawings.
find_file(BENDCORE_MODELING_FONT_FILE DejaVuSans.ttf
  PATHS /usr/share/fonts/truetype/dejavu /usr/share/fonts/dejavu /usr/share/fonts/TTF
        /usr/local/share/fonts /opt/homebrew/share/fonts
  NO_CMAKE_FIND_ROOT_PATH
  DOC "TrueType font served next to bendcore_modeling_wasm (DejaVu Sans)")
find_file(BENDCORE_MODELING_FONT_LICENSE copyright
  PATHS /usr/share/doc/fonts-dejavu-core /usr/share/doc/fonts-dejavu
  NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH
  DOC "License text of the font (Bitstream Vera / DejaVu)")
if(BENDCORE_MODELING_FONT_FILE)
  add_custom_command(TARGET bendcore_modeling_wasm POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${BENDCORE_MODELING_FONT_FILE}"
            "${BENDCORE_WASM_MODELING_OUT}/DejaVuSans.ttf"
    VERBATIM)
  if(BENDCORE_MODELING_FONT_LICENSE)
    add_custom_command(TARGET bendcore_modeling_wasm POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${BENDCORE_MODELING_FONT_LICENSE}"
              "${BENDCORE_WASM_MODELING_OUT}/DejaVuSans-LICENSE.txt"
      VERBATIM)
  endif()
else()
  message(WARNING "bendcore_modeling_wasm: DejaVuSans.ttf not found - set BENDCORE_MODELING_FONT_FILE; "
                  "texts in sketches need a TrueType font next to the module")
endif()

add_custom_command(TARGET bendcore_modeling_wasm POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
          "${BENDCORE_WASM_MODELING_ROOT}/src/wasm/bendcore_modeling_api.mjs"
          "${BENDCORE_WASM_MODELING_ROOT}/src/wasm/bendcore_modeling_api.d.mts"
          "${BENDCORE_WASM_MODELING_ROOT}/src/wasm/bendcore_kernel_api.mjs"
          "${BENDCORE_WASM_MODELING_ROOT}/src/wasm/bendcore_kernel_api.d.mts"
          "${BENDCORE_WASM_MODELING_OUT}/"
  VERBATIM)

# Part document API under node: three reference parts (docs/modeling/REFERENCE_PARTS.md) against
# their analytic volumes, undo/redo, save/load, errors.
if(BENDCORE_NODE)
  add_test(NAME wasm_modeling_document
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_MODELING_ROOT}/tests/wasm/modeling_document.test.mjs"
            --module "${BENDCORE_WASM_MODELING_OUT}")
  set_tests_properties(wasm_modeling_document PROPERTIES TIMEOUT 600)
  # Sheet metal SM-1: tab, unfold and fold with a choice of bends, no bends (docs/modeling/SHEET_METAL_SM1.md).
  add_test(NAME wasm_modeling_sheet_sm1
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_MODELING_ROOT}/tests/wasm/modeling_sheet_sm1.test.mjs"
            --module "${BENDCORE_WASM_MODELING_OUT}")
  set_tests_properties(wasm_modeling_sheet_sm1 PROPERTIES TIMEOUT 600)
  # Sheet metal SM-2: rip, insert bends, weld corner (docs/modeling/SHEET_METAL_SM2.md).
  add_test(NAME wasm_modeling_sheet_sm2
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_MODELING_ROOT}/tests/wasm/modeling_sheet_sm2.test.mjs"
            --module "${BENDCORE_WASM_MODELING_OUT}")
  set_tests_properties(wasm_modeling_sheet_sm2 PROPERTIES TIMEOUT 600)
  # Materials of the user and project levels (F5a, docs/kernel/ANALYSIS.md, section 1).
  add_test(NAME wasm_modeling_material_library
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_MODELING_ROOT}/tests/wasm/material_library.test.mjs"
            --module "${BENDCORE_WASM_MODELING_OUT}")
  set_tests_properties(wasm_modeling_material_library PROPERTIES TIMEOUT 600)
  # Fillet, chamfer, shell of level 2 (PART_LEVEL2_PLAN A2): volumes against formulas, v7, errors.
  add_test(NAME wasm_dress_up_level2
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_MODELING_ROOT}/tests/wasm/dress_up_level2.test.mjs"
            --module "${BENDCORE_WASM_MODELING_OUT}")
  set_tests_properties(wasm_dress_up_level2 PROPERTIES TIMEOUT 600)
  # Base operations of level 2 (PART_LEVEL2_PLAN A3): draft both ways, start/end at vertices, revolve to a
  # vertex, twisted sweep against formulas, v10, errors.
  add_test(NAME wasm_base_level2
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_MODELING_ROOT}/tests/wasm/base_level2.test.mjs"
            --module "${BENDCORE_WASM_MODELING_OUT}")
  set_tests_properties(wasm_base_level2 PROPERTIES TIMEOUT 600)
  # Loft of level 2 and the boundary operation (PART_LEVEL2_PLAN B3): guides, end conditions, matched vertices,
  # boundary surface and solid against formulas, v16, errors.
  add_test(NAME wasm_loft_boundary
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_MODELING_ROOT}/tests/wasm/loft_boundary.test.mjs"
            --module "${BENDCORE_WASM_MODELING_OUT}")
  set_tests_properties(wasm_loft_boundary PROPERTIES TIMEOUT 600)
  # Surface modelling (PART_LEVEL2_PLAN B4a): surface bodies, planar, fill, offset, extension, knit, thicken
  # against formulas, visibility, v18, errors.
  add_test(NAME wasm_surfaces
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_MODELING_ROOT}/tests/wasm/surfaces.test.mjs"
            --module "${BENDCORE_WASM_MODELING_OUT}")
  set_tests_properties(wasm_surfaces PROPERTIES TIMEOUT 600)
  # Surface operations, second part (PART_LEVEL2_PLAN B4b): trim, cut, replace face, ruled, delete face, mid surface
  # against formulas, pair preview, v20, errors.
  add_test(NAME wasm_surfaces2
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_MODELING_ROOT}/tests/wasm/surfaces2.test.mjs"
            --module "${BENDCORE_WASM_MODELING_OUT}")
  set_tests_properties(wasm_surfaces2 PROPERTIES TIMEOUT 600)
  # Direct editing (PART_LEVEL2_PLAN B5): imported body, recognised holes, offset of faces, v21.
  add_test(NAME wasm_direct_edit
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_MODELING_ROOT}/tests/wasm/direct_edit.test.mjs"
            --module "${BENDCORE_WASM_MODELING_OUT}")
  set_tests_properties(wasm_direct_edit PROPERTIES TIMEOUT 600)
  # Geometry analysis (PART_LEVEL2_PLAN B6): draft, thickness, curvature, check, comparison, undercut, saved analyses, v19.
  add_test(NAME wasm_analysis_level2
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_MODELING_ROOT}/tests/wasm/analysis_level2.test.mjs"
            --module "${BENDCORE_WASM_MODELING_OUT}")
  set_tests_properties(wasm_analysis_level2 PROPERTIES TIMEOUT 600)
  # Frames (PART_LEVEL2_PLAN C2a): profile library against table masses, cut list, CSV, trim, v23.
  add_test(NAME wasm_frame
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_MODELING_ROOT}/tests/wasm/frame.test.mjs"
            --module "${BENDCORE_WASM_MODELING_OUT}")
  set_tests_properties(wasm_frame PROPERTIES TIMEOUT 600)
  # Mesh to B-rep (PART_LEVEL2_PLAN D2): cube, cylinder, sphere from STL, clip, distances, boolean, v26.
  add_test(NAME wasm_mesh_body
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_MODELING_ROOT}/tests/wasm/mesh_body.test.mjs"
            --module "${BENDCORE_WASM_MODELING_OUT}")
  set_tests_properties(wasm_mesh_body PROPERTIES TIMEOUT 600)
  # Weldments (PART_LEVEL2_PLAN C2b): caps, gusset, plate, welds against formulas, weld list, v24.
  add_test(NAME wasm_weldments
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_MODELING_ROOT}/tests/wasm/weldments.test.mjs"
            --module "${BENDCORE_WASM_MODELING_OUT}")
  set_tests_properties(wasm_weldments PROPERTIES TIMEOUT 600)
  # Hole wizard, stepped hole, cosmetic thread (PART_LEVEL2_PLAN A4): volumes against formulas, v11, errors.
  add_test(NAME wasm_hole_wizard
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_MODELING_ROOT}/tests/wasm/hole_wizard.test.mjs"
            --module "${BENDCORE_WASM_MODELING_OUT}")
  set_tests_properties(wasm_hole_wizard PROPERTIES TIMEOUT 600)
  # Patterns of level 2 (PART_LEVEL2_PLAN A5): curve, sketch points, table + CSV, fill, variational,
  # skip and mirror; volumes against formulas, v13, errors.
  add_test(NAME wasm_patterns_level2
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_MODELING_ROOT}/tests/wasm/patterns_level2.test.mjs"
            --module "${BENDCORE_WASM_MODELING_OUT}")
  set_tests_properties(wasm_patterns_level2 PROPERTIES TIMEOUT 600)
  # Curves of level 2 (PART_LEVEL2_PLAN B2a): helix, curve through points, equation curve, sweep along
  # a helix, spring, modeled thread against formulas, v15, errors.
  add_test(NAME wasm_curves_level2
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_MODELING_ROOT}/tests/wasm/curves_level2.test.mjs"
            --module "${BENDCORE_WASM_MODELING_OUT}")
  set_tests_properties(wasm_curves_level2 PROPERTIES TIMEOUT 1200)
  # Text in the sketch, wrapping and embossing (PART_LEVEL2_PLAN C1): glyph areas, wrapped lengths, relief and
  # engraving volumes against formulas, v22, diagnostics of a missing font and glyph.
  add_test(NAME wasm_text_wrap
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_MODELING_ROOT}/tests/wasm/text_wrap.test.mjs"
            --module "${BENDCORE_WASM_MODELING_OUT}")
  set_tests_properties(wasm_text_wrap PROPERTIES TIMEOUT 600)
  # Injection moulds (PART_LEVEL2_PLAN D1): shrinkage, parting line and surface, split into the matrix and the
  # punch against formulas, v25, check before the split.
  add_test(NAME wasm_molds
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_MODELING_ROOT}/tests/wasm/molds.test.mjs"
            --module "${BENDCORE_WASM_MODELING_OUT}")
  set_tests_properties(wasm_molds PROPERTIES TIMEOUT 600)
  # 3D sketch (PART_LEVEL2_PLAN B2b): box of twelve segments, tetrahedron, attachment to a cylindrical
  # face, diagnostics, sweep along a polyline with rounded corners, v17.
  add_test(NAME wasm_sketch3d
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_MODELING_ROOT}/tests/wasm/sketch3d.test.mjs"
            --module "${BENDCORE_WASM_MODELING_OUT}")
  set_tests_properties(wasm_sketch3d PROPERTIES TIMEOUT 600)
  # Parametrics of level 2 (PART_LEVEL2_PLAN C3): conditions, measure variables, rules, project
  # variables, CSV/XLSX of the configuration table, old files.
  add_test(NAME wasm_parametrics_level2
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_MODELING_ROOT}/tests/wasm/parametrics_level2.test.mjs"
            --module "${BENDCORE_WASM_MODELING_OUT}")
  set_tests_properties(wasm_parametrics_level2 PROPERTIES TIMEOUT 600)
  # Bodies of level 2 (PART_LEVEL2_PLAN A6): split, move, scale, mirror part, derived part, v14.
  add_test(NAME wasm_bodies_level2
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_MODELING_ROOT}/tests/wasm/bodies_level2.test.mjs"
            --module "${BENDCORE_WASM_MODELING_OUT}")
  set_tests_properties(wasm_bodies_level2 PROPERTIES TIMEOUT 600)
  # Sketch editor API (docs/ui/SKETCH_EDITOR.md): definition, reference dimensions, solve, tools.
  add_test(NAME wasm_sketch_editor
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_MODELING_ROOT}/tests/wasm/sketch_editor.test.mjs"
            --module "${BENDCORE_WASM_MODELING_OUT}")
  set_tests_properties(wasm_sketch_editor PROPERTIES TIMEOUT 300)
  # Sketch level 2 (docs/modeling/SKETCH.md): polygon, splines, automatic tools, blocks, derived
  # curves, format version 7 against analytic references.
  add_test(NAME wasm_sketch_level2
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_MODELING_ROOT}/tests/wasm/sketch_level2.test.mjs"
            --module "${BENDCORE_WASM_MODELING_OUT}")
  set_tests_properties(wasm_sketch_level2 PROPERTIES TIMEOUT 300)
  # DXF import into sketch data: files written by bendcore_drawing_v2 and ezdxf (tests/dxf/sketch),
  # layers, units, merging of end points, extrusion volume against the formula.
  add_test(NAME wasm_dxf_sketch
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_MODELING_ROOT}/tests/wasm/dxf_sketch.test.mjs"
            --module "${BENDCORE_WASM_MODELING_OUT}")
  set_tests_properties(wasm_dxf_sketch PROPERTIES TIMEOUT 300)
  # Data exchange of level 2 (PART_LEVEL2_PLAN C4, docs/modeling/EXCHANGE_LEVEL2.md): glTF/GLB, OBJ with
  # colours, 3MF/STL precision, STEP AP242 PMI, read back by independent readers against formulas.
  add_test(NAME wasm_exchange_level2
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_MODELING_ROOT}/tests/wasm/exchange_level2.test.mjs"
            --module "${BENDCORE_WASM_MODELING_OUT}"
            --kernel "${CMAKE_BINARY_DIR}/wasm_kernel")
  set_tests_properties(wasm_exchange_level2 PROPERTIES TIMEOUT 600)
  # Configuration table (docs/modeling/PART_DOCUMENT.md, "Таблица параметров"): block with three
  # configurations against the volume formula, CSV and file round trips, errors.
  add_test(NAME wasm_part_configurations
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_MODELING_ROOT}/tests/wasm/part_configurations.test.mjs"
            --module "${BENDCORE_WASM_MODELING_OUT}")
  set_tests_properties(wasm_part_configurations PROPERTIES TIMEOUT 300)
  # Mate references of the part, automatic mates and mate folders of the assembly (plan A1b,
  # docs/assembly/ASSEMBLY_DOCUMENT.md, section 17): reference mate with coincident axes (1e-9), the
  # degrees of freedom as of a hand-made mate, the edge of a bore, folders, undo, file.
  add_test(NAME wasm_mate_references
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_MODELING_ROOT}/tests/wasm/mate_references.test.mjs"
            --modeling "${BENDCORE_WASM_MODELING_OUT}"
            --assembly "${CMAKE_BINARY_DIR}/wasm_assembly")
  set_tests_properties(wasm_mate_references PROPERTIES TIMEOUT 600)

  # Part in the context of the assembly (plan B1a, docs/assembly/IN_CONTEXT.md): a part built up to the face of
  # another component follows it after the rebuild (length L0 + delta), a frozen link does not, a broken link keeps
  # the last geometry, edit in context, file version 15.
  add_test(NAME wasm_in_context
    COMMAND ${BENDCORE_NODE} "${BENDCORE_WASM_MODELING_ROOT}/tests/wasm/in_context.test.mjs"
            --modeling "${BENDCORE_WASM_MODELING_OUT}"
            --assembly "${CMAKE_BINARY_DIR}/wasm_assembly")
  set_tests_properties(wasm_in_context PROPERTIES TIMEOUT 600)
endif()

# The JS API files are copied by the POST_BUILD step above, which runs only when the module
# relinks: make a change of any of them relink the module, so an edited API never stays stale
# in the build directory.
file(GLOB bendcore_modeling_wasm_api_files "${BENDCORE_WASM_MODELING_ROOT}/src/wasm/*_api.mjs" "${BENDCORE_WASM_MODELING_ROOT}/src/wasm/*_api.d.mts")
set_property(TARGET bendcore_modeling_wasm APPEND PROPERTY LINK_DEPENDS ${bendcore_modeling_wasm_api_files})
