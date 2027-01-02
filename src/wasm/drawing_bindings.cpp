// WebAssembly module of the drawing document (bendcore_drawing_wasm, docs/ui/DRAWING_UI.md).
//
// A drawing session holds the model document (a part document rebuilt from its JSON, or an
// assembly document with embedded geometry), the drawing document
// (bendcore::drawing_v2::document::DrawingDocument), the specification document of an assembly
// and a view cache. Sessions live in a registry and are addressed from JS by an integer handle.
//
// Arguments and results cross the boundary as JSON text: every entry point takes JSON strings
// and returns {"ok":true,"value":...} or {"ok":false,"code":...,"message":...} with the kernel
// ErrorCode; binary exports return a JS object {ok, value: Uint8Array}. The ES wrapper
// (bendcore_drawing_api.mjs) parses the text and throws KernelError on failure.
//
// Every edit of the drawing is a transaction: the sheet definitions are copied, the edit is
// applied and the document is updated against the model snapshot the drawing currently shows;
// if the update fails, the copy is restored and the error is returned. Changing the model (a
// part variable) does not touch the drawing: updateFromModel() takes a fresh snapshot and
// returns the update report (changed and dangling dimensions).
//
// Text needs a TrueType font (metrics for dimensions and title block, embedding into PDF). The
// module has no file system: JS passes the bytes of the font file with setFont() before the
// first session is created (docs/ui/DRAWING_UI.md, section "Font").

#include "drawing/drawing_internal.hpp"

EMSCRIPTEN_BINDINGS(bendcore_drawing) {
    dw::register_entry_points();
    dw::register_creation();
    dw::register_sheets();
    dw::register_settings();
    dw::register_views();
    dw::register_annotations();
    dw::register_picture();
    dw::register_sections();
    dw::register_underlay();
    dw::register_dimensions_edit();
    dw::register_tables();
    dw::register_free_tables();
    dw::register_center_items();
    dw::register_section_hatches();
    dw::register_sheet_shapes();
    dw::register_model_items();
    dw::register_history();
    dw::register_specification();
    dw::register_export();
}
