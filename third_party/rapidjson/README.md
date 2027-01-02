# RapidJSON (vendored, header-only)

Tencent/rapidjson, commit 297637bc0a0f00dc504dbc1a47ebdaa577f8ae19 (master of 2026-11-03),
directory `include/rapidjson` only (the `bin/jsonchecker` tests under the JSON licence are not
copied). Licence: MIT (`LICENSE.txt`); `include/rapidjson/msinttypes` is BSD-3-Clause.

Why: Open CASCADE writes glTF through `RWGltf_CafWriter`, which is compiled only with
RapidJSON (`HAVE_RAPIDJSON`). Used by `third_party/build_occt.sh`, `third_party/build_occt_wasm.sh`
and `third_party/build_occt_extra.sh` for the toolkits TKRWMesh, TKDEGLTF and TKDEOBJ
(docs/kernel/OCCT_BUILD.md, docs/modeling/EXCHANGE_LEVEL2.md). bendcore itself does not include it.
