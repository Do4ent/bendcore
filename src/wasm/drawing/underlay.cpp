// Drawing WebAssembly module: underlay (docs/ui/DRAWING_UI.md).

#include "drawing_internal.hpp"

namespace dw {

// addUnderlay(sheet, bytes of a DXF file, {id?, source?, unitMm?, layers?: [names], tolerance?,
// position?: [x, y], scale?}) -> {id, counts, skipped, dxfWarnings, underlay}. Without a position
// the DXF bounds, multiplied by scale, are centred in the frame of the sheet.
std::string addUnderlay(std::uint32_t handle, std::string sheetId, std::string bytes, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = text.empty() ? json::object() : parseArg(text, "underlay");
        dd::UnderlayImportOptions o;
        o.id = strOr(j, "id");
        if (o.id.empty()) o.id = freshId(s.doc, "U");
        o.source = strOr(j, "source");
        if (j.contains("unitMm") && !j.at("unitMm").is_null()) o.unitMm = numOr(j, "unitMm", 1.0);
        if (j.contains("layers") && !j.at("layers").is_null()) {
            if (!j.at("layers").is_array()) throw InputError("layers must be an array of layer names");
            for (const json& l : j.at("layers")) {
                if (!l.is_string()) throw InputError("layers must be an array of layer names");
                o.layers.insert(l.get<std::string>());
            }
        }
        o.tolerance = numOr(j, "tolerance", o.tolerance);
        dd::UnderlayImport imp = take(dd::underlayFromDxf(bytes, o));
        const double scale = numOr(j, "scale", 1.0);
        if (!(scale > 0)) throw InputError("scale must be positive");
        return transaction(s, "addUnderlay", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            for (const auto& u : sd.underlays)
                if (u.id == o.id) throw InputError("underlay '" + o.id + "' already exists on sheet '" + sheetId + "'");
            dd::UnderlayItem item = std::move(imp.item);
            item.scale = scale;
            if (j.contains("position") && !j.at("position").is_null()) {
                item.position = point2From(j.at("position"), "position");
            } else if (imp.bounds) {
                const dd::ComputedSheet& cs = computedSheetOf(s, sheetId);
                const double m = s.doc.settings().sheetStyle == dd::SheetStyle::Iso7200 ? 10.0 : 5.0;
                item.position = dd::centeredUnderlayPosition(*imp.bounds, scale,
                                                             {20.0, m, cs.sheet.widthMm - m, cs.sheet.heightMm - m});
            }
            json out = {{"id", item.id}, {"counts", imp.counts}, {"skipped", imp.skipped},
                        {"dxfWarnings", imp.warnings}, {"underlay", underlayJson(item)}};
            sd.underlays.push_back(std::move(item));
            return out;
        });
    });
}

// setUnderlay(sheet, id, {position?: [x, y], scale?, source?}) -> {underlay}.
std::string setUnderlay(std::uint32_t handle, std::string sheetId, std::string id, std::string text) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        const json j = parseArg(text, "underlay");
        return transaction(s, "setUnderlay", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            for (dd::UnderlayItem& u : sd.underlays) {
                if (u.id != id) continue;
                if (j.contains("position")) u.position = point2From(need(j, "position"), "position");
                if (j.contains("scale")) {
                    u.scale = numOr(j, "scale", u.scale);
                    if (!(u.scale > 0)) throw InputError("scale must be positive");
                }
                if (j.contains("source")) u.source = strOr(j, "source");
                return {{"underlay", underlayJson(u)}};
            }
            throw InputError("unknown underlay '" + id + "' on sheet '" + sheetId + "'");
        });
    });
}

std::string removeUnderlay(std::uint32_t handle, std::string sheetId, std::string id) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        return transaction(s, "removeUnderlay", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            if (std::erase_if(sd.underlays, [&](const auto& u) { return u.id == id; }) == 0)
                throw InputError("unknown underlay '" + id + "' on sheet '" + sheetId + "'");
            return nullptr;
        });
    });
}

// Dimension label dragged to the sheet point (x, y): new offset/text shift, or the leader angle
// of a radius/diameter (annotations::moveDimensionTo).
std::string moveDimension(std::uint32_t handle, std::string sheetId, std::string id, double x, double y) {
    return guarded([&]() -> json {
        Session& s = session(handle);
        if (!std::isfinite(x) || !std::isfinite(y)) throw InputError("dimension position must be finite");
        return transaction(s, "moveDimension", [&]() -> json {
            dd::SheetDef& sd = sheetOf(s, sheetId);
            for (auto& d : sd.dimensions) {
                if (d.id != id) continue;
                if (!s.shown) throw InputError("drawing: the session has no model snapshot");
                // A dimension of a chain/baseline group moves the whole group (DrawingDocument::moveDimension).
                take(s.doc.moveDimension(*s.shown, sheetId, id, {x, y}));
                return {{"offset", d.def.offset}, {"textShift", d.def.textShift}, {"leaderAngle", d.def.leaderAngleDeg}};
            }
            throw InputError("unknown dimension '" + id + "'");
        });
    });
}

void register_underlay() {
    emscripten::function("addUnderlay", &addUnderlay);
    emscripten::function("setUnderlay", &setUnderlay);
    emscripten::function("removeUnderlay", &removeUnderlay);
    emscripten::function("moveDimension", &moveDimension);
}

}  // namespace dw
