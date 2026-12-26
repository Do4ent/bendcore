#pragma once

// Lines of a conventional/simplified symbol (fasteners, springs): sheet coordinates, line type and layer.
// A symbol is a list of such lines; renderSymbolLines adds them to a drawing.

#include <bendcore/drawing_v2/model.hpp>
#include <bendcore/drawing_v2/view_sheet.hpp>

#include <string>
#include <variant>
#include <vector>

namespace bendcore::drawing_v2::annotations {

struct SymbolLine {
    std::variant<LineSeg, Arc, Circle> curve;  // sheet coordinates, mm
    LineType lineType = LineType::SolidThick;
    std::string layer;
};

inline Status renderSymbolLines(Drawing& drawing, const std::vector<SymbolLine>& lines,
                                const views::RenderOptions& options = {}) {
    if (auto st = views::ensureViewLayers(drawing, options); !st) return st;
    for (const SymbolLine& l : lines) {
        Geometry g = std::visit([](const auto& c) { return Geometry(c); }, l.curve);
        if (auto st = drawing.add(Entity{g, l.layer, l.lineType}); !st) return st;
    }
    return okStatus();
}

}  // namespace bendcore::drawing_v2::annotations
