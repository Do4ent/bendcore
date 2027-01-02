// Manual centre lines of a view (format v8; GOST 2.303 table 1, GOST 2.305): the centre mark of a circle or arc of any sweep, the axis
// between two edges, the axis through two points, the circle of centres through three or more centres, a free axis.
// The lines are drawn by renderCenterLines, like the automatic ones.

#include "item_kind.hpp"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <Standard_Failure.hxx>
#include <gp_Circ.hxx>
#include <gp_Cylinder.hxx>

#include <cmath>
#include <limits>

namespace bendcore::drawing_v2::document {

const char* toString(CenterKind kind) noexcept {
    switch (kind) {
        case CenterKind::Mark: return "mark";
        case CenterKind::AxisEdges: return "axisEdges";
        case CenterKind::AxisPoints: return "axisPoints";
        case CenterKind::PitchCircle: return "pitchCircle";
        case CenterKind::Free: return "free";
    }
    return "mark";
}

namespace items {
using namespace ser;

namespace {

const std::vector<std::pair<CenterKind, const char*>> kCenterKinds = {
    {CenterKind::Mark, "mark"},
    {CenterKind::AxisEdges, "axisEdges"},
    {CenterKind::AxisPoints, "axisPoints"},
    {CenterKind::PitchCircle, "pitchCircle"},
    {CenterKind::Free, "free"}};

void toJson(const SheetDef& s, json& js) {
    if (s.centerItems.empty()) return;
    json items = json::array();
    for (const CenterItem& c : s.centerItems) {
        json jc = {{"id", c.id}, {"view", c.view}, {"kind", enumName(c.kind, kCenterKinds)}, {"refs", anchorsJson(c.refs)}};
        if (!c.free.empty()) {
            json fp = json::array();
            for (const Point2& p : c.free) fp.push_back(pt(p));
            jc["free"] = std::move(fp);
        }
        if (c.radiusOverride) jc["radiusOverride"] = *c.radiusOverride;
        if (!c.layer.empty()) jc["layer"] = c.layer;
        items.push_back(std::move(jc));
    }
    js["centerItems"] = std::move(items);
}

void fromJson(const json& js, SheetDef& s, int version) {
    if (!js.contains("centerItems")) return;
    if (version < kFmtManualCenters) fail("manual centre lines need format version " + std::to_string(kFmtManualCenters));
    for (const json& jc : js.at("centerItems")) {
        CenterItem c;
        c.id = str(jc, "id");
        c.view = str(jc, "view");
        c.kind = enumValue(field(jc, "kind"), kCenterKinds, "centre line kind");
        if (jc.contains("refs")) c.refs = anchorsFrom(jc.at("refs"), version);
        if (jc.contains("free")) {
            if (!jc.at("free").is_array()) fail("centre line 'free' must be an array of points");
            for (const json& p : jc.at("free")) c.free.push_back(ptFrom(p));
        }
        if (jc.contains("radiusOverride") && !jc.at("radiusOverride").is_null()) c.radiusOverride = num(jc, "radiusOverride", 0);
        c.layer = str(jc, "layer");
        s.centerItems.push_back(std::move(c));
    }
}

Status validate(const SheetDef& s, ValidateEnv& env) {
    for (const CenterItem& c : s.centerItems) {
        if (c.id.empty() || !env.annotationIds.insert(c.id).second)
            return invalid("drawing: empty or duplicate annotation id '" + c.id + "'");
        auto it = env.views.find(c.view);
        if (it == env.views.end()) return invalid("drawing: centre line '" + c.id + "' refers to unknown view '" + c.view + "'");
        if (it->second->kind == ViewKind::Axonometric)
            return invalid("drawing: centre line '" + c.id + "': the view '" + c.view + "' is an axonometric view (no centre lines there)");
        const std::size_t refs = c.refs.size(), points = c.free.size();
        bool ok = true;
        switch (c.kind) {
            case CenterKind::Mark: ok = refs == 1 && points == 0; break;
            case CenterKind::AxisEdges:
            case CenterKind::AxisPoints: ok = refs == 2 && points == 0; break;
            case CenterKind::PitchCircle: ok = refs >= 3 && points == 0; break;
            case CenterKind::Free: ok = refs == 0 && points == 2; break;
        }
        if (!ok)
            return invalid("drawing: centre line '" + c.id + "' of kind '" + toString(c.kind) + "' has the wrong number of references or points");
        for (const annotations::Anchor& a : c.refs) {
            if (c.kind == CenterKind::Mark && a.kind != annotations::AnchorKind::Center)
                return invalid("drawing: centre mark '" + c.id + "' needs a centre anchor of a circle, an arc or a cylinder");
            if (c.kind == CenterKind::AxisEdges && a.ref.persistent.kind != modeling::ElementKind::Edge)
                return invalid("drawing: centre line '" + c.id + "': the axis between edges needs references to edges");
        }
        for (const Point2& p : c.free)
            if (!std::isfinite(p.x) || !std::isfinite(p.y)) return invalid("drawing: centre line '" + c.id + "': a point is not finite");
        if (c.radiusOverride && !(*c.radiusOverride > 0.0 && std::isfinite(*c.radiusOverride)))
            return invalid("drawing: centre line '" + c.id + "': the radius must be positive");
        if (!layerNameOk(c.layer)) return invalid("drawing: centre line '" + c.id + "': the layer name must be ASCII letters, digits, '_' or '-' (31 characters at most)");
    }
    return okStatus();
}

// Re-binds the references of the item to the current model; false and the reason when one is lost.
bool rebindAll(std::vector<annotations::Anchor>& refs, const ModelBinding& binding, std::string& why) {
    for (annotations::Anchor& a : refs) {
        annotations::ModelRef r = a.ref;
        auto rb = annotations::rebindRef(r, binding);
        if (!rb.ok) {
            why = "reference is broken: " + rb.detail;
            return false;
        }
        a.ref = r;
    }
    return true;
}

// Radius of the circle (edge) or the cylinder (face) of a centre anchor, the circle seen along its axis; nullopt and the reason otherwise.
std::optional<double> circleRadius(const annotations::Anchor& a, const ModelBinding& binding, const ViewFrame& frame, std::string& why) {
    try {
        Vec3 axis;
        double radius = 0.0;
        if (a.ref.kind == annotations::RefKind::Edge) {
            BRepAdaptor_Curve curve(binding.topology().edges().at(a.ref.index).edge);
            if (curve.GetType() != GeomAbs_Circle) {
                why = "the edge is not a circle or an arc";
                return std::nullopt;
            }
            const gp_Circ circ = curve.Circle();
            axis = {circ.Axis().Direction().X(), circ.Axis().Direction().Y(), circ.Axis().Direction().Z()};
            radius = circ.Radius();
        } else if (a.ref.kind == annotations::RefKind::Face) {
            BRepAdaptor_Surface surface(binding.topology().faces().at(a.ref.index).face, false);
            if (surface.GetType() != GeomAbs_Cylinder) {
                why = "the face is not a cylinder";
                return std::nullopt;
            }
            const gp_Cylinder cyl = surface.Cylinder();
            axis = {cyl.Axis().Direction().X(), cyl.Axis().Direction().Y(), cyl.Axis().Direction().Z()};
            radius = cyl.Radius();
        } else {
            why = "a centre mark needs an edge or a face";
            return std::nullopt;
        }
        if (std::abs(std::abs(dot(axis, frame.toward)) - 1.0) > 1e-9) {
            why = "the circle is not seen along its axis in this view (use an axis line)";
            return std::nullopt;
        }
        return radius;
    } catch (const Standard_Failure& f) {
        why = f.what();
        return std::nullopt;
    }
}

// The longest visible straight piece of the image of the edge in the view.
std::optional<LineSeg> straightImage(const ModelBinding&, const ComputedView& cv, std::uint32_t edge) {
    std::optional<LinePick> best;
    for (const ViewEdge& e : cv.sheetView.view.edges) {
        if (e.visibility != Visibility::Visible || !e.edgeIndex || *e.edgeIndex != edge) continue;
        if (auto p = straightPiece(e.curve); p && (!best || p->length > best->length)) best = p;
    }
    if (!best) return std::nullopt;
    return LineSeg{best->a, best->b};
}

constexpr double kSameCentre = 1e-4;  // mm of the model: centres closer than this are one

Status resolve(UpdateCtx& u, SheetCtx& c) {
    const ModelBinding& binding = u.binding;
    for (CenterItem& item : c.sd.centerItems) {
        const std::string tag = c.sd.id + "/" + item.id;
        ComputedView& cv = c.cs.views[c.indexOf.at(item.view)];
        auto dangling = [&](const std::string& why) {
            u.report.dangling.push_back(tag + ": " + why);
            c.cs.centerItems.emplace_back(std::nullopt);
        };
        std::string why;
        if (!rebindAll(item.refs, binding, why)) {
            dangling(why);
            continue;
        }
        auto pointOf = [&](const annotations::Anchor& a) { return annotations::anchorPoint(a, binding, cv.sheetView.view); };
        CenterGeometry g;
        switch (item.kind) {
            case CenterKind::Mark: {
                const annotations::Anchor& a = item.refs[0];
                auto centre = pointOf(a);
                if (!centre) {
                    dangling(centre.error().message);
                    continue;
                }
                auto radius = circleRadius(a, binding, cv.sheetView.view.frame, why);
                if (!radius) {
                    dangling(why);
                    continue;
                }
                const double r = item.radiusOverride.value_or(*radius);
                CenterMark m{centre.value(), r, std::numeric_limits<std::uint32_t>::max(), std::nullopt, std::nullopt};
                if (a.ref.kind == annotations::RefKind::Edge) m.edgeIndex = a.ref.index;
                else m.faceIndex = a.ref.index;
                g.marks.push_back(m);
                // The manual mark replaces the automatic one at the same centre.
                std::erase_if(cv.centers.marks, [&](const CenterMark& k) {
                    return std::hypot(k.center.x - m.center.x, k.center.y - m.center.y) <= kSameCentre;
                });
                break;
            }
            case CenterKind::AxisEdges: {
                std::optional<LineSeg> lines[2];
                for (int k = 0; k < 2; ++k) {
                    lines[k] = straightImage(binding, cv, item.refs[std::size_t(k)].ref.index);
                    if (!lines[k]) {
                        why = "edge " + std::to_string(k + 1) + " is not shown as a straight visible line in view '" + item.view + "'";
                        break;
                    }
                }
                if (!lines[0] || !lines[1]) {
                    dangling(why);
                    continue;
                }
                auto axis = axisBetweenEdges(*lines[0], *lines[1]);
                if (!axis) {
                    dangling(axis.error().message);
                    continue;
                }
                AxisLine ax = axis.value();
                if (item.radiusOverride) ax.radius = *item.radiusOverride;
                g.axes.push_back(ax);
                break;
            }
            case CenterKind::AxisPoints:
            case CenterKind::Free: {
                Point2 p[2];
                bool lost = false;
                for (std::size_t k = 0; k < 2 && !lost; ++k) {
                    if (item.kind == CenterKind::Free) {
                        p[k] = item.free[k];
                        continue;
                    }
                    auto q = pointOf(item.refs[k]);
                    if (!q) {
                        dangling(q.error().message);
                        lost = true;
                    } else {
                        p[k] = q.value();
                    }
                }
                if (lost) continue;
                const double half = 0.5 * std::hypot(p[1].x - p[0].x, p[1].y - p[0].y);
                auto axis = axisThroughPoints(p[0], p[1], item.radiusOverride.value_or(half));
                if (!axis) {
                    dangling(axis.error().message);
                    continue;
                }
                g.axes.push_back(axis.value());
                break;
            }
            case CenterKind::PitchCircle: {
                std::vector<Point2> centres;
                bool lost = false;
                for (const annotations::Anchor& a : item.refs) {
                    auto q = pointOf(a);
                    if (!q) {
                        dangling(q.error().message);
                        lost = true;
                        break;
                    }
                    centres.push_back(q.value());
                }
                if (lost) continue;
                auto circle = pitchCircleThrough(centres);
                if (!circle) {
                    dangling(circle.error().message);
                    continue;
                }
                // The same circle was found automatically (an array of holes): it is drawn once.
                const bool known = std::any_of(cv.centers.circles.begin(), cv.centers.circles.end(), [&](const PitchCircle& k) {
                    return std::hypot(k.center.x - circle.value().center.x, k.center.y - circle.value().center.y) <= kSameCentre &&
                           std::abs(k.radius - circle.value().radius) <= kSameCentre;
                });
                if (!known) g.circles.push_back(circle.value());
                break;
            }
        }
        c.cs.centerItems.emplace_back(std::move(g));
    }
    return std::monostate{};
}

Status render(RenderEnv& e) {
    for (std::size_t i = 0; i < e.cs.centerItems.size(); ++i) {
        if (!e.cs.centerItems[i]) continue;
        const CenterItem& item = e.sd.centerItems[i];
        RenderOptions ro;
        if (!item.layer.empty()) ro.centerLayer = item.layer;
        const SheetView& sv = e.byId.at(item.view)->sheetView;
        SheetView flat = sv;
        flat.breaks.clear();
        flat.crop.clear();
        const std::size_t first = e.d.entities().size();
        if (auto st = renderCenterLines(e.d, flat, *e.cs.centerItems[i], ro); !st)
            return Error{st.error().code, "sheet '" + e.cs.id + "', centre line '" + item.id + "': " + st.error().message};
        if (auto st = applyViewCuts(e.d, first, sv, ro); !st)
            return Error{st.error().code, "sheet '" + e.cs.id + "', centre lines '" + item.id + "': " + st.error().message};
    }
    return std::monostate{};
}

void collectIds(const SheetDef& s, std::vector<std::string>& ids) {
    for (const auto& item : s.centerItems) ids.push_back(item.id);
}

std::size_t eraseByView(SheetDef& s, const std::set<std::string>& views) {
    return std::erase_if(s.centerItems, [&](const auto& item) { return views.count(item.view) > 0; });
}

std::size_t eraseById(SheetDef& s, const std::string& id) {
    return std::erase_if(s.centerItems, [&](const auto& item) { return item.id == id; });
}

}  // namespace

extern const SheetItemKind centerItemsKind;
const SheetItemKind centerItemsKind = {
    "centerItems", toJson, fromJson, validate,
    ResolveStage::Marks, 3, resolve,
    RenderSlot::Marks, 6, render,
    collectIds,
    eraseByView,
    eraseById};

}  // namespace items
}  // namespace bendcore::drawing_v2::document
