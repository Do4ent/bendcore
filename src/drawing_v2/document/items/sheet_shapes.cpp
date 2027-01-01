// Free geometry of the sheet (format v10, W2-2; docs/drawing/SHEET_GEOMETRY.md): a line, a circle, an arc and a contour drawn by
// the designer with a line type of GOST 2.303 and a layer. A point is free (mm of the sheet, or mm of the model in the plane of a view)
// or bound to the model (a vertex, an end of an edge, the centre of a circle) plus an offset; a bound shape follows the model and
// goes dangling with a reason when the reference is lost.

#include "item_kind.hpp"

#include <cmath>

namespace bendcore::drawing_v2::document {

const char* toString(SheetShapeKind kind) noexcept {
    switch (kind) {
        case SheetShapeKind::Line: return "line";
        case SheetShapeKind::Circle: return "circle";
        case SheetShapeKind::Arc: return "arc";
        case SheetShapeKind::Polyline: return "polyline";
    }
    return "line";
}

namespace items {
using namespace ser;

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kMinSize = 1e-6;  // mm: a shorter line or a smaller radius is a degenerate one

const std::vector<std::pair<SheetShapeKind, const char*>> kShapeKinds = {{SheetShapeKind::Line, "line"},
                                                                         {SheetShapeKind::Circle, "circle"},
                                                                         {SheetShapeKind::Arc, "arc"},
                                                                         {SheetShapeKind::Polyline, "polyline"}};

// The line types a shape may have: the ones that are a stamp on a path (not the wavy, the zigzag and the open line).
const std::vector<std::pair<LineType, const char*>> kShapeLineTypes = {
    {LineType::SolidThick, "solidThick"},       {LineType::SolidThin, "solidThin"},       {LineType::Dashed, "dashed"},
    {LineType::DashDotThin, "dashDotThin"},     {LineType::DashDotThick, "dashDotThick"}, {LineType::DashDotDot, "dashDotDot"}};

bool lineTypeOk(LineType t) {
    for (const auto& [e, n] : kShapeLineTypes)
        if (e == t) return true;
    return false;
}

const char* kDefaultLayer = "GEOMETRY";
constexpr int kDefaultLayerColor = 5;  // ACI blue

bool anchorKindOk(annotations::AnchorKind k) {
    return k == annotations::AnchorKind::Start || k == annotations::AnchorKind::End || k == annotations::AnchorKind::Center ||
           k == annotations::AnchorKind::Point;
}

std::size_t minPoints(const SheetShapeItem& s) {
    switch (s.kind) {
        case SheetShapeKind::Line:
        case SheetShapeKind::Circle: return 2;
        case SheetShapeKind::Arc: return 3;
        case SheetShapeKind::Polyline: return s.closed ? 3 : 2;
    }
    return 2;
}

bool pointCountOk(const SheetShapeItem& s) {
    const std::size_t n = s.points.size();
    switch (s.kind) {
        case SheetShapeKind::Line:
        case SheetShapeKind::Circle: return n == 2;
        case SheetShapeKind::Arc: return n == 3;
        case SheetShapeKind::Polyline: return n >= minPoints(s);
    }
    return false;
}

double dist(const Point2& a, const Point2& b) { return std::hypot(b.x - a.x, b.y - a.y); }

double angleDeg(const Point2& centre, const Point2& p) { return std::atan2(p.y - centre.y, p.x - centre.x) * 180.0 / kPi; }

// Counter-clockwise sweep in degrees from the start ray to the end ray, in [0, 360).
double sweepDeg(double startDeg, double endDeg) {
    double sweep = std::fmod(endDeg - startDeg, 360.0);
    if (sweep < 0) sweep += 360.0;
    return sweep;
}

// What makes the points a degenerate shape (zero length, zero radius, zero sweep); empty when the shape can be drawn.
std::string degenerate(SheetShapeKind kind, const std::vector<Point2>& p) {
    switch (kind) {
        case SheetShapeKind::Line:
            if (dist(p[0], p[1]) < kMinSize) return "the two points coincide (zero length)";
            break;
        case SheetShapeKind::Circle:
            if (dist(p[0], p[1]) < kMinSize) return "the point of the circle coincides with the centre (zero radius)";
            break;
        case SheetShapeKind::Arc:
            if (dist(p[0], p[1]) < kMinSize) return "the start of the arc coincides with the centre (zero radius)";
            if (dist(p[0], p[2]) < kMinSize) return "the end direction of the arc coincides with the centre";
            if (sweepDeg(angleDeg(p[0], p[1]), angleDeg(p[0], p[2])) < 1e-9) return "the arc has zero sweep (the end lies on the ray of the start)";
            break;
        case SheetShapeKind::Polyline: break;
    }
    return {};
}

void toJson(const SheetDef& s, json& js) {
    if (s.sheetShapes.empty()) return;
    json items = json::array();
    for (const SheetShapeItem& h : s.sheetShapes) {
        json pts = json::array();
        for (const ShapePoint& p : h.points) {
            json jp = {{"at", pt(p.at)}};
            if (p.anchor) jp["anchor"] = anchorsJson({*p.anchor}).front();
            pts.push_back(std::move(jp));
        }
        json jh = {{"id", h.id}, {"view", h.view}, {"kind", enumName(h.kind, kShapeKinds)}, {"points", std::move(pts)}};
        if (h.kind == SheetShapeKind::Polyline) jh["closed"] = h.closed;
        jh["lineType"] = enumName(h.lineType, kShapeLineTypes);
        if (!h.layer.empty()) jh["layer"] = h.layer;
        items.push_back(std::move(jh));
    }
    js["sheetShapes"] = std::move(items);
}

void fromJson(const json& js, SheetDef& s, int version) {
    if (!js.contains("sheetShapes")) return;
    if (version < kFmtSheetShapes) fail("sheet shapes need format version " + std::to_string(kFmtSheetShapes));
    if (!js.at("sheetShapes").is_array()) fail("sheetShapes must be an array");
    for (const json& jh : js.at("sheetShapes")) {
        SheetShapeItem h;
        h.id = str(jh, "id");
        h.view = str(jh, "view");
        h.kind = enumValue(field(jh, "kind"), kShapeKinds, "sheet shape kind");
        if (!field(jh, "points").is_array()) fail("the points of a sheet shape must be an array");
        for (const json& jp : jh.at("points")) {
            ShapePoint p;
            p.at = ptFrom(field(jp, "at"));
            if (jp.contains("anchor")) {
                auto as = anchorsFrom(json::array({jp.at("anchor")}), version);
                p.anchor = as.front();
            }
            h.points.push_back(std::move(p));
        }
        h.closed = flag(jh, "closed", false);
        h.lineType = enumValue(field(jh, "lineType"), kShapeLineTypes, "sheet shape line type");
        h.layer = str(jh, "layer");
        s.sheetShapes.push_back(std::move(h));
    }
}

Status validate(const SheetDef& s, ValidateEnv& env) {
    for (const SheetShapeItem& h : s.sheetShapes) {
        if (h.id.empty() || !env.annotationIds.insert(h.id).second)
            return invalid("drawing: empty or duplicate annotation id '" + h.id + "'");
        if (!h.view.empty() && env.views.find(h.view) == env.views.end())
            return invalid("drawing: sheet shape '" + h.id + "' refers to unknown view '" + h.view + "'");
        if (h.closed && h.kind != SheetShapeKind::Polyline)
            return invalid("drawing: sheet shape '" + h.id + "': only a polyline can be closed");
        if (!pointCountOk(h))
            return invalid("drawing: sheet shape '" + h.id + "' of kind '" + toString(h.kind) + "' has the wrong number of points");
        bool allFree = true;
        for (const ShapePoint& p : h.points) {
            if (!std::isfinite(p.at.x) || !std::isfinite(p.at.y))
                return invalid("drawing: sheet shape '" + h.id + "': a point is not finite");
            if (!p.anchor) continue;
            allFree = false;
            if (h.view.empty()) return invalid("drawing: sheet shape '" + h.id + "': a point bound to the model needs a view");
            if (!anchorKindOk(p.anchor->kind))
                return invalid("drawing: sheet shape '" + h.id + "': a point is bound to a vertex, an end of an edge or a centre only");
        }
        if (!lineTypeOk(h.lineType)) return invalid("drawing: sheet shape '" + h.id + "': the line type is not allowed for a shape");
        if (!layerNameOk(h.layer))
            return invalid("drawing: sheet shape '" + h.id + "': the layer name must be ASCII letters, digits, '_' or '-' (31 characters at most)");
        if (allFree) {
            std::vector<Point2> p;
            for (const ShapePoint& sp : h.points) p.push_back(sp.at);
            if (const std::string why = degenerate(h.kind, p); !why.empty()) return invalid("drawing: sheet shape '" + h.id + "': " + why);
        }
    }
    return okStatus();
}

Status resolve(UpdateCtx& u, SheetCtx& c) {
    for (SheetShapeItem& item : c.sd.sheetShapes) {
        const std::string tag = c.sd.id + "/" + item.id;
        const ComputedView* cv = item.view.empty() ? nullptr : &c.cs.views[c.indexOf.at(item.view)];
        auto dangling = [&](const std::string& why) {
            u.report.dangling.push_back(tag + ": " + why);
            c.cs.sheetShapes.emplace_back(std::nullopt);
        };
        std::vector<Point2> points;
        std::string lost;
        for (ShapePoint& sp : item.points) {
            Point2 p = sp.at;
            if (sp.anchor) {
                annotations::ModelRef r = sp.anchor->ref;
                auto rb = annotations::rebindRef(r, u.binding);
                if (!rb.ok) {
                    lost = "reference is broken: " + rb.detail;
                    break;
                }
                sp.anchor->ref = r;
                auto q = annotations::anchorPoint(*sp.anchor, u.binding, cv->sheetView.view);
                if (!q) {
                    lost = q.error().message;
                    break;
                }
                p = {q.value().x + sp.at.x, q.value().y + sp.at.y};
            }
            points.push_back(cv ? cv->sheetView.toSheet(p) : p);
        }
        if (!lost.empty()) {
            dangling(lost);
            continue;
        }
        if (const std::string why = degenerate(item.kind, points); !why.empty()) {
            dangling(why);
            continue;
        }
        c.cs.sheetShapes.emplace_back(std::move(points));
    }
    return std::monostate{};
}

Status render(RenderEnv& e) {
    for (std::size_t i = 0; i < e.cs.sheetShapes.size(); ++i) {
        if (!e.cs.sheetShapes[i]) continue;
        const SheetShapeItem& item = e.sd.sheetShapes[i];
        const std::vector<Point2>& p = *e.cs.sheetShapes[i];
        const std::string layer = item.layer.empty() ? kDefaultLayer : item.layer;
        auto fail = [&](const Error& err) {
            return Error{err.code, "sheet '" + e.cs.id + "', shape '" + item.id + "': " + err.message};
        };
        if (!e.d.findLayer(layer))
            if (auto st = e.d.addLayer(Layer{layer, kDefaultLayerColor}); !st) return fail(st.error());
        Geometry g;
        switch (item.kind) {
            case SheetShapeKind::Line: g = LineSeg{p[0], p[1]}; break;
            case SheetShapeKind::Circle: g = Circle{p[0], dist(p[0], p[1])}; break;
            case SheetShapeKind::Arc: g = Arc{p[0], dist(p[0], p[1]), angleDeg(p[0], p[1]), angleDeg(p[0], p[2])}; break;
            case SheetShapeKind::Polyline: g = Polyline{p, item.closed}; break;
        }
        if (auto st = e.d.add(Entity{std::move(g), layer, item.lineType}); !st) return fail(st.error());
    }
    return std::monostate{};
}

void collectIds(const SheetDef& s, std::vector<std::string>& ids) {
    for (const auto& item : s.sheetShapes) ids.push_back(item.id);
}

std::size_t eraseByView(SheetDef& s, const std::set<std::string>& views) {
    return std::erase_if(s.sheetShapes, [&](const auto& item) { return !item.view.empty() && views.count(item.view) > 0; });
}

std::size_t eraseById(SheetDef& s, const std::string& id) {
    return std::erase_if(s.sheetShapes, [&](const auto& item) { return item.id == id; });
}

}  // namespace

extern const SheetItemKind sheetShapesKind;
const SheetItemKind sheetShapesKind = {
    "sheetShapes", toJson, fromJson, validate,
    ResolveStage::Marks, 6, resolve,
    RenderSlot::Marks, 7, render,
    collectIds,
    eraseByView,
    eraseById};

}  // namespace items
}  // namespace bendcore::drawing_v2::document
