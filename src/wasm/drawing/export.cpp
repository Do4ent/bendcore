// Drawing WebAssembly module: export (docs/ui/DRAWING_UI.md).

#include "drawing_internal.hpp"

namespace dw {

val bytesResult(const std::string& bytes) {
    val out = val::object();
    out.set("ok", true);
    val view(emscripten::typed_memory_view(bytes.size(), reinterpret_cast<const unsigned char*>(bytes.data())));
    out.set("value", view.call<val>("slice"));  // copy out of the module memory
    return out;
}

val bytesFailure(const std::string& text) { return val::global("JSON").call<val>("parse", text); }

// PDF of all drawing sheets and, for an assembly, the specification sheets after them.
val exportPdf(std::uint32_t handle, std::string optsText) {
    return exported([&]() -> std::string {
        Session& s = session(handle);
        const json opts = optsText.empty() ? json::object() : parseArg(optsText, "options");
        std::vector<dv::Drawing> drawings = renderAll(s);
        std::optional<an::SpecDocument> spec;
        if (s.spec && boolOr(opts, "specification", true)) spec = take(s.spec->render(&requireFont()));
        std::vector<const dv::Drawing*> pages;
        for (const auto& d : drawings) pages.push_back(&d);
        if (spec)
            for (const auto& d : spec->sheets) pages.push_back(&d);
        dv::PdfOptions po;
        po.font = &requireFont();
        po.title = s.doc.computedSheets().front().title.designation;
        return take(dv::writePdfPages(pages, po));
    });
}

val exportSheet(std::uint32_t handle, std::string sheetId, std::string format) {
    return exported([&]() -> std::string {
        Session& s = session(handle);
        const std::size_t si = sheetIndex(s, sheetId);
        std::vector<dv::Drawing> drawings = renderAll(s);
        if (format == "dxf") return take(dv::writeDxf(drawings[si]));
        if (format == "svg") {
            dv::SvgOptions so;
            so.font = &requireFont();
            return take(dv::writeSvg(drawings[si], so));
        }
        if (format == "pdf") {
            dv::PdfOptions po;
            po.font = &requireFont();
            return take(dv::writePdf(drawings[si], po));
        }
        throw InputError("sheet export format must be 'pdf', 'dxf' or 'svg'");
    });
}

void register_export() {
    emscripten::function("exportPdf", &exportPdf);
    emscripten::function("exportSheet", &exportSheet);
}

}  // namespace dw
