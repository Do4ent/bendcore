// Roughness signs on edges (GOST 2.309).

#include "edge_placement.hpp"

namespace bendcore::drawing_v2::document::items {
using namespace ser;

namespace {

void toJson(const SheetDef& s, json& js) {
    json rs = json::array();
    for (const RoughnessItem& r : s.roughness)
        rs.push_back({{"id", r.id}, {"view", r.view}, {"edge", refJson(r.edge)}, {"at", r.at}, {"spec", roughJson(r.spec)}});
    js["roughness"] = std::move(rs);
}

void fromJson(const json& js, SheetDef& s, int version) {
    if (js.contains("roughness")) {
        for (const json& jr : js.at("roughness")) {
            RoughnessItem r;
            r.id = str(jr, "id");
            r.view = str(jr, "view");
            if (version == 1) {
                r.edge.name = str(jr, "edge");
                r.edge.kind = modeling::ElementKind::Edge;
            } else {
                r.edge = refFrom(field(jr, "edge"));
            }
            r.at = num(jr, "at", 0.5);
            r.spec = roughFrom(field(jr, "spec"));
            s.roughness.push_back(std::move(r));
        }
    }
}

Status validate(const SheetDef& s, ValidateEnv& env) {
    auto& seen = env.views;
    auto& annIds = env.annotationIds;
    for (const RoughnessItem& r : s.roughness) {
        if (r.id.empty() || !annIds.insert(r.id).second) return invalid("drawing: empty or duplicate annotation id '" + r.id + "'");
        if (!seen.count(r.view)) return invalid("drawing: roughness '" + r.id + "' refers to unknown view '" + r.view + "'");
        if (r.edge.kind != modeling::ElementKind::Edge) return invalid("drawing: roughness '" + r.id + "' must reference an edge");
    }
    return okStatus();
}

Status resolve(UpdateCtx& u, SheetCtx& c) {
    SheetDef& sd = c.sd;
    ComputedSheet& cs = c.cs;
    auto& indexOf = c.indexOf;
    UpdateReport& report = u.report;
    annotations::AnnotationStyle& style = u.style;
    const ModelBinding& binding = u.binding;
    // 6. Знаки шероховатости на изображениях рёбер.
    for (RoughnessItem& ri : sd.roughness) {
        const ComputedView& cv = cs.views[indexOf.at(ri.view)];
        ModelRef ref;
        ref.kind = annotations::RefKind::Edge;
        ref.persistent = ri.edge;
        auto rb = annotations::rebindRef(ref, binding);
        std::optional<LinePick> best;
        if (rb.ok) {
            for (const ViewEdge& e : cv.sheetView.view.edges) {
                if (e.visibility != Visibility::Visible || !e.edgeIndex || *e.edgeIndex != ref.index) continue;
                if (auto p = straightPiece(e.curve); p && (!best || p->length > best->length)) best = p;
            }
        }
        if (!rb.ok || !best) {
            report.dangling.push_back(sd.id + "/" + ri.id + ": " +
                                      (rb.ok ? "edge is not shown as a straight visible line in view '" + ri.view + "'"
                                             : "reference is broken: " + rb.detail));
            cs.roughness.emplace_back(std::nullopt);
            continue;
        }
        ri.edge = ref.persistent;
        Point2 a = cv.sheetView.toSheet(best->a), b = cv.sheetView.toSheet(best->b);
        // Знак — с левой стороны направления линии; сторона выбирается наружу от центра вида.
        const Box2 vb = cv.sheetView.sheetBounds();
        const Point2 c{0.5 * (vb.minX + vb.maxX), 0.5 * (vb.minY + vb.maxY)};
        const Point2 mid{0.5 * (a.x + b.x), 0.5 * (a.y + b.y)};
        const double leftX = -(b.y - a.y), leftY = b.x - a.x;
        if (leftX * (mid.x - c.x) + leftY * (mid.y - c.y) < 0) std::swap(a, b);
        const double t = std::clamp(ri.at, 0.0, 1.0);
        const Point2 tip{a.x + t * (b.x - a.x), a.y + t * (b.y - a.y)};
        const double ang = std::atan2(b.y - a.y, b.x - a.x) * 180.0 / 3.14159265358979323846;
        // Знак, параметр которого читался бы «вверх ногами» (линия, обращённая наружу вниз или
        // влево вниз), ставится на полке линии-выноски со стрелкой на линии поверхности
        // (ГОСТ 2.309, ГОСТ 2.316).
        const bool readable = ang > -90.0 + 1e-9 && ang <= 90.0 + 1e-9;
        if (readable) {
            auto sign = annotations::roughnessSign(tip, ang, ri.spec, style);
            if (!sign) return Error{sign.error().code, "sheet '" + sd.id + "', roughness '" + ri.id + "': " + sign.error().message};
            cs.roughness.emplace_back(std::move(sign).value());
        } else {
            const double len = std::hypot(leftX, leftY);
            const double nx = leftX / len * (leftX * (mid.x - c.x) + leftY * (mid.y - c.y) < 0 ? -1.0 : 1.0);
            const double ny = leftY / len * (leftX * (mid.x - c.x) + leftY * (mid.y - c.y) < 0 ? -1.0 : 1.0);
            // Выноска наружу на 10 мм и вбок под 45°, полка вправо длиной 2,5·H знака.
            const double out = 10.0;
            const Point2 knee{tip.x + out * nx + out * 0.7, tip.y + out * ny};
            const double shelf = 2.5 * ri.spec.heightFactor * style.textHeight;
            auto lead = annotations::frameLeader({knee, tip}, style);
            if (!lead) return lead.error();
            annotations::SymbolGeometry g = std::move(lead).value();
            g.lines.push_back({knee, {knee.x + shelf, knee.y}});
            auto sign = annotations::roughnessSign({knee.x + 0.3 * shelf, knee.y}, 0.0, ri.spec, style);
            if (!sign) return Error{sign.error().code, "sheet '" + sd.id + "', roughness '" + ri.id + "': " + sign.error().message};
            g.append(sign.value());
            cs.roughness.emplace_back(std::move(g));
        }
    }
    return std::monostate{};
}

Status render(RenderEnv& e) {
    Drawing& d = e.d;
    const ComputedSheet& cs = e.cs;
    const annotations::AnnotationStyle& style = e.style;
    for (const auto& g : cs.roughness) {
        if (!g) continue;
        if (auto st = annotations::renderSymbol(d, *g, style); !st) return st.error();
    }
    return std::monostate{};
}

void collectIds(const SheetDef& s, std::vector<std::string>& ids) {
    for (const auto& item : s.roughness) ids.push_back(item.id);
}

std::size_t eraseByView(SheetDef& s, const std::set<std::string>& views) {
    return std::erase_if(s.roughness, [&](const auto& item) { return views.count(item.view) > 0; });
}

std::size_t eraseById(SheetDef& s, const std::string& id) {
    return std::erase_if(s.roughness, [&](const auto& item) { return item.id == id; });
}

}  // namespace

extern const SheetItemKind roughnessKind;
const SheetItemKind roughnessKind = {
    "roughness", toJson, fromJson, validate,
    ResolveStage::Marks, 0, resolve,
    RenderSlot::Marks, 2, render,
    collectIds,
    eraseByView,
    eraseById};

}  // namespace bendcore::drawing_v2::document::items
