# F5a: data/standards and data/materials are compiled into the program (native and WASM), so that no
# file is read at run time (docs/assembly/STANDARD_DATA.md). A changed or added JSON file rebuilds the
# generated source.
include_guard(GLOBAL)

set(BENDCORE_STANDARD_DATA_ROOT "${CMAKE_CURRENT_LIST_DIR}/..")

# Adds to `target` the generated source with bendcore::embedded::<function>() over <folder>/*.json.
function(bendcore_embed_data target folder schema function)
  file(GLOB documents CONFIGURE_DEPENDS "${BENDCORE_STANDARD_DATA_ROOT}/${folder}/*.json")
  list(SORT documents)
  set(out "${CMAKE_CURRENT_BINARY_DIR}/generated/${function}.cpp")
  string(REPLACE ";" "|" joined "${documents}")
  set(schema_path "${BENDCORE_STANDARD_DATA_ROOT}/${folder}/schema/${schema}")
  add_custom_command(OUTPUT "${out}"
    COMMAND ${CMAKE_COMMAND} "-DOUT=${out}" "-DFUNCTION=${function}" "-DSCHEMA=${schema_path}" "-DFILES=${joined}"
            -P "${BENDCORE_STANDARD_DATA_ROOT}/scripts/embed_data.cmake"
    DEPENDS ${documents} "${schema_path}" "${BENDCORE_STANDARD_DATA_ROOT}/scripts/embed_data.cmake"
    VERBATIM)
  target_sources(${target} PRIVATE "${out}")
endfunction()
