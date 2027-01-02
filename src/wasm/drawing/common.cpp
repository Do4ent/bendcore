// Drawing WebAssembly module: common (docs/ui/DRAWING_UI.md).

#include "drawing_internal.hpp"

namespace dw {

[[noreturn]] void raise(const k::Error& e) { throw KernelFailure{e}; }

std::string okText(const json& value) { return json{{"ok", true}, {"value", value}}.dump(); }

std::string failText(const std::string& code, const std::string& message) {
    return json{{"ok", false}, {"code", code}, {"message", message}}.dump();
}

json parseArg(const std::string& text, const char* what) {
    try {
        return json::parse(text);
    } catch (const json::parse_error& e) {
        throw InputError(std::string(what) + ": not JSON: " + e.what());
    }
}

const std::shared_ptr<const m::FeatureRegistry>& registry() {
    static const std::shared_ptr<const m::FeatureRegistry> r = m::partRegistry();
    return r;
}

std::optional<dv::TrueTypeFont>& font() {
    static std::optional<dv::TrueTypeFont> f;
    return f;
}

const dv::TrueTypeFont& requireFont() {
    if (!font()) raise({k::ErrorCode::InvalidInput, "drawing: no font - call setFont() with the bytes of a TrueType font first"});
    return *font();
}

}  // namespace dw
