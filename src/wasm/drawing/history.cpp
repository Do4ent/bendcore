// Drawing WebAssembly module: history (docs/ui/DRAWING_UI.md).

#include "drawing_internal.hpp"

namespace dw {

std::string undoEdit(std::uint32_t handle) { return undoRedo(handle, true); }

std::string redoEdit(std::uint32_t handle) { return undoRedo(handle, false); }

void register_history() {
    emscripten::function("undo", &undoEdit);
    emscripten::function("redo", &redoEdit);
}

}  // namespace dw
