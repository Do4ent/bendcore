// Basic automatic dimensioning of a view: overall dimensions, diameters of the holes and their positions from the
// lower left corner of the view (ordinate dimensions or a table of coordinates).
// docs/drawing/ANNOTATIONS.md, "Автообразмеривание".

#include "model_geometry_index.hpp"

#include <bendcore/drawing_v2/sheet_items.hpp>

#include <algorithm>
#include <cmath>
#include <set>

namespace bendcore::drawing_v2::document {

namespace {

Error invalid(std::string message) { return Error{ErrorCode::InvalidInput, std::move(message)}; }

using annotations::Anchor;
using annotations::AnchorKind;
using annotations::DimensionDef;
using annotations::DimensionType;
using annotations::RefKind;

struct ShownVertex {
    std::uint32_t index;
    Point2 at;  // on the view, mm of the model
};

}  // namespace

Result<AutoDimensionReport> DrawingDocument::autoDimension(const ModelSnapshot& model, const AutoDimensionRequest& rq) {
    if (!computed()) return invalid("auto dimensioning: the drawing is not updated");
    SheetDef* sd = findSheet(rq.sheet);
    const ComputedSheet* cs = nullptr;
    for (const ComputedSheet& c : computed_)
        if (c.id == rq.sheet) cs = &c;
    if (!sd || !cs) return invalid("auto dimensioning: no sheet '" + rq.sheet + "'");
    const ComputedView* cv = nullptr;
    for (const ComputedView& v : cs->views)
        if (v.id == rq.view) cv = &v;
    if (!cv) return invalid("auto dimensioning: no view '" + rq.view + "' on sheet '" + rq.sheet + "'");
    if (cv->kind != ViewKind::Base && cv->kind != ViewKind::Projected && cv->kind != ViewKind::Auxiliary)
        return Error{ErrorCode::Unsupported, "auto dimensioning: only a base, projected or auxiliary view is dimensioned"};
    if (model.kind != ModelKind::Part) return Error{ErrorCode::Unsupported, "auto dimensioning: only a part is dimensioned"};
    if (model.shape.isNull() || !model.named) return invalid("auto dimensioning: empty model snapshot");
    if (!std::isfinite(rq.offset) || rq.offset < 0.0) return invalid("auto dimensioning: the offset must be a number >= 0");

    auto binding = model.historyNames ? annotations::ModelBinding::fromNamedShape(*model.named)
                                      : annotations::ModelBinding::fromShape(model.shape);
    if (!binding) return binding.error();
    const ModelGeometryIndex index(binding.value(), model);
    annotations::AnnotationStyle style;
    style.font = textMetrics(font_);
    style.referenceMark = referenceMarkOf(settings_.sheetStyle);
    const views::ProjectedView& pv = cv->sheetView.view;
    AutoDimensionReport report;

    std::set<std::string> used;
    for (const SheetDef& s : sheets_) {
        used.insert(s.id);
        for (const ViewDef& v : s.views) used.insert(v.id);
        for (const std::string& id : sheetItemIds(s)) used.insert(id);
    }
    auto freshId = [&](const std::string& prefix) {
        for (int n = 1;; ++n)
            if (!used.count(prefix + std::to_string(n))) {
                used.insert(prefix + std::to_string(n));
                return prefix + std::to_string(n);
            }
    };
    auto refOf = [&](RefKind kind, std::uint32_t i) -> std::optional<annotations::ModelRef> {
        auto r = binding.value().ref(kind, i);
        if (!r) return std::nullopt;
        return std::move(r).value();
    };
    auto sameAnchors = [](const std::vector<Anchor>& a, const std::vector<Anchor>& b) {
        if (a.size() != b.size()) return false;
        std::multiset<std::pair<int, std::uint32_t>> x, y;
        for (const Anchor& q : a) x.insert({int(q.ref.kind) * 8 + int(q.kind), q.ref.index});
        for (const Anchor& q : b) y.insert({int(q.ref.kind) * 8 + int(q.kind), q.ref.index});
        return x == y;
    };
    auto onView = [&](const DimensionDef& def) {
        for (const DimensionItem& d : sd->dimensions)
            if (d.view == rq.view && d.def.type == def.type && d.def.ordinateY == def.ordinateY && sameAnchors(d.def.anchors, def.anchors))
                return true;
        return false;
    };
    // Makes the dimension if it is shown on the view and not there yet; returns its id.
    auto place = [&](DimensionDef def, const std::string& what) -> std::optional<std::string> {
        if (onView(def)) {
            report.skipped.push_back({what, kSkipAlreadyPlaced, "the same dimension is on the view"});
            return std::nullopt;
        }
        auto res = annotations::evaluateDimension(def, binding.value(), cv->sheetView, style);
        if (!res || res.value().state != annotations::DimensionState::Ok) {
            report.skipped.push_back({what, kSkipNotShown, res ? res.value().reason : res.error().message});
            return std::nullopt;
        }
        DimensionItem di;
        di.id = freshId("D");
        di.view = rq.view;
        di.def = std::move(def);
        di.lastValue = res.value().value;
        sd->dimensions.push_back(std::move(di));
        report.dimensions.push_back(sd->dimensions.back().id);
        return sd->dimensions.back().id;
    };

    // The vertices the view shows.
    std::vector<ShownVertex> shown;
    for (std::uint32_t i = 0; i < index.vertices().size(); ++i) {
        auto r = refOf(RefKind::Vertex, i);
        if (!r) continue;
        auto p = annotations::anchorPoint(Anchor{*r, AnchorKind::Point, {}}, binding.value(), pv);
        if (p) shown.push_back({i, p.value()});
    }
    const double tol = 1e-5 * std::max(1.0, std::max(pv.bounds.width(), pv.bounds.height()));
    auto vertexAnchor = [&](std::uint32_t i) { return Anchor{*refOf(RefKind::Vertex, i), AnchorKind::Point, {}}; };

    // 1. The overall dimensions.
    if (rq.overall && !pv.bounds.empty) {
        for (int axis = 0; axis < 2; ++axis) {
            const std::string what = axis == 0 ? "overall width" : "overall height";
            const double lo = axis == 0 ? pv.bounds.minX : pv.bounds.minY, hi = axis == 0 ? pv.bounds.maxX : pv.bounds.maxY;
            std::optional<std::uint32_t> a, b;
            for (const ShownVertex& v : shown) {
                const double c = axis == 0 ? v.at.x : v.at.y;
                if (!a && std::fabs(c - lo) <= tol) a = v.index;
                if (!b && std::fabs(c - hi) <= tol) b = v.index;
            }
            if (!a || !b || hi - lo <= tol) {
                report.skipped.push_back({what, kSkipNoSupports, "the extreme points of the view are not vertices of the body (a round contour)"});
                continue;
            }
            DimensionDef def;
            def.type = axis == 0 ? DimensionType::Horizontal : DimensionType::Vertical;
            def.anchors = {vertexAnchor(*a), vertexAnchor(*b)};
            def.offset = rq.offset;
            place(std::move(def), what);
        }
    }

    // 2. The holes of the view: the entry circle of each.
    struct HoleCircle {
        const CircleEdge* edge;
        Point2 at;  // the centre on the view
        double diameter;
    };
    std::vector<HoleCircle> holes;
    if (rq.holes || rq.positions != AutoDimensionRequest::Positions::None) {
        annotations::HoleRecognitionOptions ho;
        auto rec = annotations::recognizeHoles(binding.value().topology(), {}, pv.frame, ho);
        if (rec) {
            for (const annotations::HoleInfo& h : rec.value().holes) {
                const ModelItemPoint centre{h.center.x, h.center.y, h.center.z};
                const ModelItemPoint axis{h.axis.x, h.axis.y, h.axis.z};
                const CircleEdge* found = nullptr;
                for (const CircleEdge* c : index.circlesAt(centre, &axis))
                    if (std::fabs(2.0 * c->radius - h.diameter) <= 1e-6 * std::max(1.0, h.diameter)) {
                        found = c;
                        break;
                    }
                if (!found) {
                    report.skipped.push_back({"hole", kSkipNoSupports, "the entry circle of a hole is not an edge of the body"});
                    continue;
                }
                holes.push_back({found, h.position, h.diameter});
            }
        } else {
            report.skipped.push_back({"holes", kSkipNoSupports, rec.error().message});
        }
    }
    if (rq.holes && !holes.empty()) {
        if (rq.holeNotes) {
            const bool have = std::any_of(sd->holeNotes.begin(), sd->holeNotes.end(), [&](const HoleNotesItem& n) { return n.view == rq.view; });
            if (have) {
                report.skipped.push_back({"hole notes", kSkipAlreadyPlaced, "the view has hole notes"});
            } else {
                HoleNotesItem n;
                n.id = freshId("HN");
                n.view = rq.view;
                report.items.push_back(n.id);
                sd->holeNotes.push_back(std::move(n));
            }
        } else {
            for (const HoleCircle& h : holes) {
                auto r = refOf(RefKind::Edge, h.edge->edge);
                if (!r) continue;
                DimensionDef def;
                def.type = DimensionType::Diameter;
                def.anchors = {Anchor{*r, AnchorKind::Center, {}}};
                def.offset = rq.offset;
                place(std::move(def), "hole diameter");
            }
        }
    }

    // 3. The positions of the hole centres from the lower left corner of the view.
    if (rq.positions != AutoDimensionRequest::Positions::None && !holes.empty()) {
        std::optional<std::uint32_t> corner;
        for (const ShownVertex& v : shown)
            if (!corner && std::fabs(v.at.x - pv.bounds.minX) <= tol && std::fabs(v.at.y - pv.bounds.minY) <= tol) corner = v.index;
        if (!corner) {
            report.skipped.push_back({"hole positions", kSkipNoSupports, "the lower left corner of the view is not a vertex of the body"});
        } else if (rq.positions == AutoDimensionRequest::Positions::Table) {
            const bool have = std::any_of(sd->coordinateTables.begin(), sd->coordinateTables.end(),
                                          [&](const CoordinateTableItem& t) { return t.view == rq.view; });
            if (have) {
                report.skipped.push_back({"coordinate table", kSkipAlreadyPlaced, "the view has a coordinate table"});
            } else {
                CoordinateTableItem t;
                t.id = freshId("CT");
                t.view = rq.view;
                t.def.origin = vertexAnchor(*corner);
                std::vector<HoleCircle> sorted = holes;
                std::sort(sorted.begin(), sorted.end(), [](const HoleCircle& a, const HoleCircle& b) {
                    return a.at.x != b.at.x ? a.at.x < b.at.x : a.at.y < b.at.y;
                });
                for (const HoleCircle& h : sorted)
                    if (auto r = refOf(RefKind::Edge, h.edge->edge)) t.def.points.push_back({*r, AnchorKind::Center, {}});
                report.items.push_back(t.id);
                sd->coordinateTables.push_back(std::move(t));
            }
        } else {
            const Point2 origin = shown.empty() ? Point2{} : [&] {
                for (const ShownVertex& v : shown)
                    if (v.index == *corner) return v.at;
                return Point2{};
            }();
            for (int axis = 0; axis < 2; ++axis) {
                // One ordinate per distinct coordinate (the holes of a row share it).
                std::vector<HoleCircle> distinct;
                std::vector<double> coords;
                for (const HoleCircle& h : holes) {
                    const double c = (axis == 0 ? h.at.x : h.at.y) - (axis == 0 ? origin.x : origin.y);
                    if (std::fabs(c) <= tol) continue;  // on the datum itself
                    if (std::any_of(coords.begin(), coords.end(), [&](double q) { return std::fabs(q - c) <= tol; })) continue;
                    coords.push_back(c);
                    distinct.push_back(h);
                }
                if (distinct.empty()) continue;
                std::vector<Anchor> points;
                for (const HoleCircle& h : distinct)
                    if (auto r = refOf(RefKind::Edge, h.edge->edge)) points.push_back({*r, AnchorKind::Center, {}});
                auto defs = annotations::ordinateDimensions(axis == 1, vertexAnchor(*corner), points, binding.value(), cv->sheetView, rq.offset);
                if (!defs) {
                    report.skipped.push_back({axis == 0 ? "hole positions X" : "hole positions Y", kSkipNotShown, defs.error().message});
                    continue;
                }
                std::set<std::string> groups;
                for (const SheetDef& s : sheets_)
                    for (const DimensionItem& d : s.dimensions) groups.insert(d.group);
                std::string group;
                for (int i = 1; group.empty() || groups.count(group); ++i) group = "G" + std::to_string(i);
                for (DimensionDef& def : defs.value()) {
                    if (onView(def)) {
                        report.skipped.push_back({"hole position", kSkipAlreadyPlaced, "the same ordinate is on the view"});
                        continue;
                    }
                    DimensionItem di;
                    di.id = freshId("D");
                    di.view = rq.view;
                    di.def = std::move(def);
                    di.group = group;
                    di.groupMode = DimensionGroupMode::Ordinate;
                    report.dimensions.push_back(di.id);
                    sd->dimensions.push_back(std::move(di));
                }
            }
        }
    }

    if (rq.arrange && !report.dimensions.empty()) {
        auto arranged = arrangeDimensions(model, rq.sheet, rq.view);
        if (!arranged) report.skipped.push_back({"arrangement", kSkipNotShown, arranged.error().message});
    }
    return report;
}

}  // namespace bendcore::drawing_v2::document
