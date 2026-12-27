// Elements of the model (sketch dimensions, parameters of operations) as dimensions of the drawing views:
// the supports of an item are found in the final body by position, the dimension is made on the view that
// shows it at its true size. docs/drawing/ANNOTATIONS.md, "Элементы модели".

#include "model_geometry_index.hpp"

#include <BRepAdaptor_Curve.hxx>
#include <BRep_Tool.hxx>
#include <GeomAbs_CurveType.hxx>
#include <TopExp.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Vertex.hxx>
#include <gp_Circ.hxx>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace bendcore::drawing_v2::document {

namespace {

Error invalid(std::string message) { return Error{ErrorCode::InvalidInput, std::move(message)}; }

double dist(const gp_Pnt& p, const ModelItemPoint& q) { return std::sqrt((p.X() - q.x) * (p.X() - q.x) + (p.Y() - q.y) * (p.Y() - q.y) + (p.Z() - q.z) * (p.Z() - q.z)); }

}  // namespace

ModelGeometryIndex::ModelGeometryIndex(const annotations::ModelBinding& binding, const ModelSnapshot& model) : model_(model) {
    for (const auto& v : binding.topology().vertices()) vertices_.emplace_back(v.point[0], v.point[1], v.point[2]);
    const auto& edges = binding.topology().edges();
    for (std::uint32_t i = 0; i < edges.size(); ++i) {
        try {
            BRepAdaptor_Curve c(edges[i].edge);
            if (c.GetType() == GeomAbs_Line) {
                lines_.push_back({i, c.Value(c.FirstParameter()), c.Value(c.LastParameter())});
                continue;
            }
            if (c.GetType() != GeomAbs_Circle) continue;
            const gp_Circ ci = c.Circle();
            CircleEdge e;
            e.edge = i;
            e.centre = ci.Location();
            e.radius = ci.Radius();
            e.ax = ci.Axis().Direction().X();
            e.ay = ci.Axis().Direction().Y();
            e.az = ci.Axis().Direction().Z();
            e.start = c.Value(c.FirstParameter());
            e.full = std::fabs(c.LastParameter() - c.FirstParameter() - 2.0 * 3.14159265358979323846) < 1e-9;
            if (model.named && model.historyNames && i < model.named->count(modeling::ElementKind::Edge))
                e.feature = model.named->record(modeling::ElementKind::Edge, i).feature;
            circles_.push_back(std::move(e));
        } catch (const Standard_Failure&) {
            // An edge without a 3D curve is not a circle of the model.
        }
    }
}

std::vector<std::uint32_t> ModelGeometryIndex::verticesAt(const ModelItemPoint& p) const {
    std::vector<std::uint32_t> out;
    for (std::uint32_t i = 0; i < vertices_.size(); ++i)
        if (dist(vertices_[i], p) <= kTolerance) out.push_back(i);
    return out;
}

std::vector<std::uint32_t> ModelGeometryIndex::verticesInPlaneAt(const ModelItemPoint& p, const ModelItemPoint& n) const {
    std::vector<std::pair<double, std::uint32_t>> found;
    for (std::uint32_t i = 0; i < vertices_.size(); ++i) {
        const double dx = vertices_[i].X() - p.x, dy = vertices_[i].Y() - p.y, dz = vertices_[i].Z() - p.z;
        const double along = dx * n.x + dy * n.y + dz * n.z;
        const double px = dx - along * n.x, py = dy - along * n.y, pz = dz - along * n.z;
        if (std::sqrt(px * px + py * py + pz * pz) <= kTolerance) found.push_back({std::fabs(along), i});
    }
    std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<std::uint32_t> out;
    for (const auto& f : found) out.push_back(f.second);
    return out;
}

std::vector<const CircleEdge*> ModelGeometryIndex::circlesInPlaneAt(const ModelItemPoint& p, const ModelItemPoint& n) const {
    std::vector<std::pair<double, const CircleEdge*>> found;
    for (const CircleEdge& c : circles_) {
        if (std::fabs(std::fabs(c.ax * n.x + c.ay * n.y + c.az * n.z) - 1.0) > 1e-9) continue;
        const double dx = c.centre.X() - p.x, dy = c.centre.Y() - p.y, dz = c.centre.Z() - p.z;
        const double along = dx * n.x + dy * n.y + dz * n.z;
        const double px = dx - along * n.x, py = dy - along * n.y, pz = dz - along * n.z;
        if (std::sqrt(px * px + py * py + pz * pz) <= kTolerance) found.push_back({std::fabs(along), &c});
    }
    std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<const CircleEdge*> out;
    for (const auto& f : found) out.push_back(f.second);
    return out;
}

std::vector<std::uint32_t> ModelGeometryIndex::lineEdgesOn(const ModelItemPoint& p, const ModelItemPoint& q) const {
    const double dx = q.x - p.x, dy = q.y - p.y, dz = q.z - p.z;
    const double len = std::sqrt(dx * dx + dy * dy + dz * dz);
    std::vector<std::pair<double, std::uint32_t>> found;
    if (len < kTolerance) return {};
    auto off = [&](const gp_Pnt& x) {
        const double vx = x.X() - p.x, vy = x.Y() - p.y, vz = x.Z() - p.z;
        const double cx = vy * dz - vz * dy, cy = vz * dx - vx * dz, cz = vx * dy - vy * dx;
        return std::sqrt(cx * cx + cy * cy + cz * cz) / len;
    };
    for (const LineEdge& l : lines_) {
        if (off(l.a) > kTolerance || off(l.b) > kTolerance) continue;
        found.push_back({-l.a.Distance(l.b), l.edge});
    }
    std::sort(found.begin(), found.end());
    std::vector<std::uint32_t> out;
    for (const auto& f : found) out.push_back(f.second);
    return out;
}

std::vector<const CircleEdge*> ModelGeometryIndex::circlesAt(const ModelItemPoint& centre, const ModelItemPoint* axis) const {
    std::vector<const CircleEdge*> out;
    for (const CircleEdge& c : circles_) {
        if (dist(c.centre, centre) > kTolerance) continue;
        if (axis && std::fabs(std::fabs(c.ax * axis->x + c.ay * axis->y + c.az * axis->z) - 1.0) > 1e-9) continue;
        out.push_back(&c);
    }
    return out;
}

std::vector<const CircleEdge*> ModelGeometryIndex::circlesOfRadius(double radius, const std::string& feature) const {
    std::vector<const CircleEdge*> out;
    for (const CircleEdge& c : circles_) {
        if (std::fabs(c.radius - radius) > kTolerance * std::max(1.0, radius)) continue;
        if (!feature.empty() && model_.historyNames && c.feature != feature) continue;
        out.push_back(&c);
    }
    return out;
}

std::string ModelGeometryIndex::featureOf(annotations::RefKind kind, std::uint32_t index) const {
    if (!model_.named || !model_.historyNames) return {};
    const modeling::ElementKind ek = kind == annotations::RefKind::Face ? modeling::ElementKind::Face
                                     : kind == annotations::RefKind::Edge ? modeling::ElementKind::Edge
                                                                           : modeling::ElementKind::Vertex;
    if (index >= model_.named->count(ek)) return {};
    return model_.named->record(ek, index).feature;
}

namespace {

using annotations::Anchor;
using annotations::AnchorKind;
using annotations::DimensionDef;
using annotations::DimensionType;
using annotations::RefKind;

// A ModelRef of the binding, cached by element.
class RefCache {
public:
    explicit RefCache(const annotations::ModelBinding& b) : binding_(b) {}
    std::optional<annotations::ModelRef> get(RefKind kind, std::uint32_t index) {
        const auto key = std::make_pair(int(kind), index);
        auto it = cache_.find(key);
        if (it != cache_.end()) return it->second;
        auto r = binding_.ref(kind, index);
        std::optional<annotations::ModelRef> v;
        if (r) v = std::move(r).value();
        cache_[key] = v;
        return v;
    }

private:
    const annotations::ModelBinding& binding_;
    std::map<std::pair<int, std::uint32_t>, std::optional<annotations::ModelRef>> cache_;
};

// Anchors at a model point: the vertices first, then the centres of circles.
std::vector<Anchor> anchorsAt(const ModelItemPoint& p, const ModelItemPoint* axis, bool inPlane, const ModelGeometryIndex& index,
                              RefCache& refs) {
    std::vector<Anchor> out;
    const std::vector<std::uint32_t> vertices = inPlane && axis ? index.verticesInPlaneAt(p, *axis) : index.verticesAt(p);
    for (std::uint32_t v : vertices) {
        if (out.size() >= 3) break;
        if (auto r = refs.get(RefKind::Vertex, v)) out.push_back({*r, AnchorKind::Point, {}});
    }
    std::size_t centres = 0;
    const std::vector<const CircleEdge*> circles = inPlane && axis ? index.circlesInPlaneAt(p, *axis) : index.circlesAt(p, axis);
    for (const CircleEdge* c : circles) {
        if (centres >= 3) break;
        if (auto r = refs.get(RefKind::Edge, c->edge)) {
            out.push_back({*r, AnchorKind::Center, {}});
            ++centres;
        }
    }
    return out;
}

// Candidate dimensions of an item on a view (the first one that is shown with the value of the item is made).
std::vector<DimensionDef> candidatesOn(const ModelItem& item, const views::ProjectedView& view, const ModelGeometryIndex& index,
                                       RefCache& refs, double offset, bool& hasSupports) {
    std::vector<DimensionDef> defs;
    const views::Vec3 right = view.frame.right, up = view.frame.up();
    switch (item.geometry) {
        case ModelItemGeometry::Points: {
            std::vector<DimensionType> types;
            if (item.hasDirection) {
                const views::Vec3 d{item.direction.x, item.direction.y, item.direction.z};
                if (std::fabs(std::fabs(views::dot(d, right)) - 1.0) < 1e-9) types = {DimensionType::Horizontal};
                else if (std::fabs(std::fabs(views::dot(d, up)) - 1.0) < 1e-9) types = {DimensionType::Vertical};
            } else {
                types = {DimensionType::Horizontal, DimensionType::Vertical, DimensionType::Aligned};
            }
            for (std::size_t k = 0; k + 1 < item.points.size(); k += 2) {
                const ModelItemPoint* normal = item.matchInPlane ? &item.axis : nullptr;
                const auto as = anchorsAt(item.points[k], normal, item.matchInPlane, index, refs);
                const auto bs = anchorsAt(item.points[k + 1], normal, item.matchInPlane, index, refs);
                if (as.empty() || bs.empty()) continue;
                hasSupports = true;
                for (const Anchor& a : as)
                    for (const Anchor& b : bs)
                        for (DimensionType t : types) {
                            DimensionDef d;
                            d.type = t;
                            d.anchors = {a, b};
                            d.offset = offset;
                            defs.push_back(std::move(d));
                        }
            }
            break;
        }
        case ModelItemGeometry::Circle: {
            std::vector<const CircleEdge*> found;
            if (!item.points.empty()) {
                const auto at = item.matchInPlane ? index.circlesInPlaneAt(item.points[0], item.axis) : index.circlesAt(item.points[0], &item.axis);
                for (const CircleEdge* c : at)
                    if (std::fabs(c->radius - item.radius) <= ModelGeometryIndex::kTolerance * std::max(1.0, item.radius)) found.push_back(c);
            } else {
                found = index.circlesOfRadius(item.radius, item.feature);
            }
            for (std::size_t i = 0; i < found.size() && i < 16; ++i) {
                auto r = refs.get(RefKind::Edge, found[i]->edge);
                if (!r) continue;
                hasSupports = true;
                DimensionDef d;
                d.type = item.dimension;
                d.anchors = {Anchor{*r, AnchorKind::Center, {}}};
                d.offset = offset;
                defs.push_back(std::move(d));
            }
            break;
        }
        case ModelItemGeometry::Lines: {
            if (item.points.size() < 4) break;
            const auto ea = index.lineEdgesOn(item.points[0], item.points[1]);
            const auto eb = index.lineEdgesOn(item.points[2], item.points[3]);
            for (std::size_t i = 0; i < ea.size() && i < 3; ++i)
                for (std::size_t j = 0; j < eb.size() && j < 3; ++j) {
                    if (ea[i] == eb[j]) continue;
                    auto ra = refs.get(RefKind::Edge, ea[i]);
                    auto rb = refs.get(RefKind::Edge, eb[j]);
                    if (!ra || !rb) continue;
                    hasSupports = true;
                    for (bool supplementary : {false, true}) {
                        DimensionDef d;
                        d.type = DimensionType::Angle;
                        d.anchors = {Anchor{*ra, AnchorKind::Start, {}}, Anchor{*rb, AnchorKind::Start, {}}};
                        d.offset = std::max(offset, 15.0);
                        d.supplementary = supplementary;
                        defs.push_back(std::move(d));
                    }
                }
            break;
        }
        case ModelItemGeometry::None: break;
    }
    return defs;
}

bool sameAnchors(const std::vector<Anchor>& a, const std::vector<Anchor>& b) {
    if (a.size() != b.size()) return false;
    auto key = [](const std::vector<Anchor>& v) {
        std::set<std::pair<int, std::uint32_t>> s;
        for (const Anchor& x : v) s.insert({int(x.ref.kind) * 8 + int(x.kind), x.ref.index});
        return s;
    };
    return key(a) == key(b);
}

}  // namespace

Result<ModelTransferReport> DrawingDocument::transferModelItems(const ModelSnapshot& model, const ModelTransferRequest& rq) {
    if (!computed()) return invalid("model items: the drawing is not updated");
    SheetDef* sd = findSheet(rq.sheet);
    const ComputedSheet* cs = nullptr;
    for (const ComputedSheet& c : computed_)
        if (c.id == rq.sheet) cs = &c;
    if (!sd || !cs) return invalid("model items: no sheet '" + rq.sheet + "'");
    if (!std::isfinite(rq.offset)) return invalid("model items: the offset is not finite");
    if (model.shape.isNull() || !model.named) return invalid("model items: empty model snapshot");
    if (model.kind != ModelKind::Part) return Error{ErrorCode::Unsupported, "model items: only a part document has them"};

    std::vector<const ComputedView*> views;
    if (rq.views.empty()) {
        for (const ComputedView& v : cs->views)
            if (v.kind == ViewKind::Base || v.kind == ViewKind::Projected || v.kind == ViewKind::Auxiliary) views.push_back(&v);
    } else {
        for (const std::string& id : rq.views) {
            const ComputedView* found = nullptr;
            for (const ComputedView& v : cs->views)
                if (v.id == id) found = &v;
            if (!found) return invalid("model items: no view '" + id + "' on sheet '" + rq.sheet + "'");
            views.push_back(found);
        }
    }

    auto binding = model.historyNames ? annotations::ModelBinding::fromNamedShape(*model.named)
                                      : annotations::ModelBinding::fromShape(model.shape);
    if (!binding) return binding.error();
    const ModelGeometryIndex index(binding.value(), model);
    RefCache refs(binding.value());
    annotations::AnnotationStyle style;
    style.font = textMetrics(font_);
    style.referenceMark = referenceMarkOf(settings_.sheetStyle);

    std::set<std::string> used;
    for (const SheetDef& s : sheets_)
        for (const DimensionItem& d : s.dimensions) used.insert(d.id);
    auto freshId = [&]() {
        for (int n = 1;; ++n)
            if (!used.count("D" + std::to_string(n))) return "D" + std::to_string(n);
    };

    // The items to place, in the order of the model.
    std::vector<const ModelItem*> items;
    ModelTransferReport report;
    if (rq.items.empty()) {
        for (const ModelItem& it : model.items)
            if (it.geometry != ModelItemGeometry::None) items.push_back(&it);
    } else {
        for (const std::string& id : rq.items) {
            auto f = std::find_if(model.items.begin(), model.items.end(), [&](const ModelItem& m) { return m.id == id; });
            if (f == model.items.end()) report.skipped.push_back({id, kSkipUnknownItem, "the model has no item '" + id + "'"});
            else items.push_back(&*f);
        }
    }

    for (const ModelItem* itp : items) {
        const ModelItem& it = *itp;
        if (it.geometry == ModelItemGeometry::None) {
            report.skipped.push_back({it.id, kSkipNoGeometry,
                                      it.kind == ModelItemKind::Variable ? "a variable has no geometry; it is shown by the items that use it"
                                                                         : "the parameter is not a dimension of the model"});
            continue;
        }
        if (!(it.value > 1e-9)) {
            report.skipped.push_back({it.id, kSkipZeroValue, "the value is 0: there is nothing to dimension"});
            continue;
        }
        const std::string kind = toString(it.kind);
        bool placedBefore = false;
        for (const DimensionItem& d : sd->dimensions)
            if (d.source.kind == kind && d.source.nodeId == it.nodeId && d.source.key == it.key) placedBefore = true;
        if (placedBefore) {
            report.skipped.push_back({it.id, kSkipAlreadyPlaced, "the item is already on the sheet"});
            continue;
        }
        bool supports = false, placed = false, duplicate = false;
        for (const ComputedView* cv : views) {
            bool viewSupports = false;
            const auto defs = candidatesOn(it, cv->sheetView.view, index, refs, rq.offset, viewSupports);
            supports = supports || viewSupports;
            for (const DimensionDef& def : defs) {
                auto res = annotations::evaluateDimension(def, binding.value(), cv->sheetView, style);
                if (!res || res.value().state != annotations::DimensionState::Ok) continue;
                if (std::fabs(res.value().value - it.value) > 1e-6 * std::max(1.0, std::fabs(it.value))) continue;
                bool same = false;
                for (const DimensionItem& d : sd->dimensions)
                    if (d.view == cv->id && d.def.type == def.type && sameAnchors(d.def.anchors, def.anchors)) same = true;
                if (same) {
                    duplicate = true;
                    break;
                }
                DimensionItem di;
                di.id = freshId();
                used.insert(di.id);
                di.view = cv->id;
                di.def = def;
                di.lastValue = res.value().value;
                di.source = {kind, it.nodeId, it.key};
                report.transferred.push_back({it.id, di.id, cv->id});
                sd->dimensions.push_back(std::move(di));
                placed = true;
                break;
            }
            if (placed || duplicate) break;
        }
        if (placed) continue;
        if (duplicate) report.skipped.push_back({it.id, kSkipAlreadyPlaced, "an equal dimension between the same elements is on the view"});
        else if (!supports) report.skipped.push_back({it.id, kSkipNoSupports, "its points or circle are not vertices or circular edges of the body"});
        else report.skipped.push_back({it.id, kSkipNotShown, "no view of the sheet shows it at its true size"});
    }
    return report;
}

}  // namespace bendcore::drawing_v2::document
