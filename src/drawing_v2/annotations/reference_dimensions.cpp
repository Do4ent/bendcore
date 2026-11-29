// Справочный размер вида по сохранённому измерению модели: сопоставление элементов измерения с
// рёбрами и точками вида HLR, выбор типа размера, сверка значения вида с измерением.
// Алгоритм — docs/drawing/ANNOTATIONS.md, «Справочные размеры из измерений модели».

#include <bendcore/drawing_v2/reference_dimensions.hpp>

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <Standard_Failure.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <gp_Lin.hxx>
#include <gp_Pln.hxx>

#include <algorithm>
#include <cmath>
#include <set>
#include <sstream>

namespace bendcore::drawing_v2::annotations {

using namespace views;

namespace {

// Синус угла, ниже которого направление считается лежащим в плоскости вида (или вдоль взгляда).
constexpr double kParallelSin = 1e-6;
constexpr double kAngleTolDeg = 1e-3;

Error unsupported(std::string m) { return Error{ErrorCode::Unsupported, std::move(m)}; }
Error invalid(std::string m) { return Error{ErrorCode::InvalidInput, std::move(m)}; }

Vec3 toVec(const gp_Dir& d) { return {d.X(), d.Y(), d.Z()}; }

double linearTolerance(double value) { return 1e-4 * std::max(1.0, std::abs(value)); }

std::string num(double v) {
    std::ostringstream s;
    s.precision(9);
    s << v;
    return s.str();
}

// Как подписи элементов в причинах висячих размеров (dimensions.cpp): «face #3 'имя'».
std::string label(const ModelRef& r) {
    const char* kind = r.kind == RefKind::Face ? "face" : r.kind == RefKind::Edge ? "edge" : "vertex";
    std::string s = std::string(kind) + " #" + std::to_string(r.index);
    if (!r.persistent.name.empty()) s += " '" + r.persistent.name + "'";
    return s;
}

Status checkRef(const ModelRef& r, const ModelBinding& m) {
    const auto& t = m.topology();
    const std::size_t n = r.kind == RefKind::Face ? t.faces().size() : r.kind == RefKind::Edge ? t.edges().size() : t.vertices().size();
    if (r.index >= n) return Status::failure(ErrorCode::InvalidInput, label(r) + " does not exist in the model of the view");
    return okStatus();
}

bool shownOnView(const ProjectedView& v, std::uint32_t edge) {
    for (const ViewEdge& e : v.edges)
        if (e.edgeIndex && *e.edgeIndex == edge) return true;
    return false;
}

bool visibleOnView(const ProjectedView& v, std::uint32_t edge) {
    for (const ViewEdge& e : v.edges)
        if (e.edgeIndex && *e.edgeIndex == edge && e.visibility == Visibility::Visible) return true;
    return false;
}

// Направление прямолинейного ребра; nullopt — ребро не прямое.
std::optional<Vec3> lineDirection(const TopoDS_Edge& e) {
    BRepAdaptor_Curve c(e);
    if (c.GetType() != GeomAbs_Line) return std::nullopt;
    return toVec(c.Line().Direction());
}

double sinToPlane(Vec3 dir, Vec3 toward) { return std::abs(dot(dir, toward)) / std::max(1e-300, length(dir)); }

// Прямолинейное ребро, видимое на виде точкой: направление вдоль взгляда.
bool seenAsPoint(const TopoDS_Edge& e, Vec3 toward) {
    auto d = lineDirection(e);
    return d && std::abs(std::abs(dot(*d, toward)) - 1.0) < kParallelSin;
}

std::vector<std::uint32_t> faceEdges(const ModelBinding& m, std::uint32_t face) {
    std::vector<std::uint32_t> out;
    std::set<std::uint32_t> seen;
    for (TopExp_Explorer ex(m.topology().faces()[face].face, TopAbs_EDGE); ex.More(); ex.Next())
        if (auto i = m.topology().edgeIndex(ex.Current()); i && seen.insert(*i).second) out.push_back(*i);
    return out;
}

Result<ModelRef> edgeRef(const ModelBinding& m, std::uint32_t edge) { return m.ref(RefKind::Edge, edge); }

enum class Axis { X, Y, Both };

// Точка привязки элемента el, совпадающая на виде с измеренной точкой target (по оси axis).
Result<Anchor> anchorAt(const ModelRef& el, Point2 target, Axis axis, const ModelBinding& m, const ProjectedView& v,
                        double tol) {
    std::vector<Anchor> candidates;
    if (el.kind == RefKind::Vertex) {
        candidates.push_back(Anchor{el, AnchorKind::Point, {}});
    } else if (el.kind == RefKind::Edge) {
        const TopoDS_Edge& e = m.topology().edges()[el.index].edge;
        if (seenAsPoint(e, v.frame.toward))
            return unsupported(label(el) + " is perpendicular to the view plane: it is seen as a point");
        if (!shownOnView(v, el.index)) return unsupported(label(el) + " is not shown in the view");
        candidates.push_back(Anchor{el, AnchorKind::Start, {}});
        candidates.push_back(Anchor{el, AnchorKind::End, {}});
    } else {
        for (std::uint32_t ei : faceEdges(m, el.index)) {
            if (!shownOnView(v, ei)) continue;
            auto r = edgeRef(m, ei);
            if (!r) return r.error();
            candidates.push_back(Anchor{r.value(), AnchorKind::Start, {}});
            candidates.push_back(Anchor{r.value(), AnchorKind::End, {}});
        }
        if (candidates.empty()) return unsupported(label(el) + " has no edges shown in the view");
    }
    std::optional<Anchor> best;
    double bestScore = 1e300;
    for (const Anchor& a : candidates) {
        auto p = anchorPoint(a, m, v);
        if (!p) continue;
        const double dx = p.value().x - target.x, dy = p.value().y - target.y;
        const double off = axis == Axis::X ? std::abs(dx) : axis == Axis::Y ? std::abs(dy) : std::hypot(dx, dy);
        if (off > tol) continue;
        // Видимое ребро лучше невидимого (ГОСТ 2.307: размеры к линиям невидимого контура не
        // ставят без необходимости), затем — ближе к измеренной точке.
        const bool visible = a.ref.kind != RefKind::Edge || visibleOnView(v, a.ref.index);
        const double score = (visible ? 0.0 : 1e6) + std::hypot(dx, dy);
        if (score < bestScore) {
            bestScore = score;
            best = a;
        }
    }
    if (!best) {
        if (axis == Axis::Both)
            return unsupported("the measured point on " + label(el) +
                               " is not a vertex in the view: an oblique distance is dimensioned only between points shown in the view");
        return unsupported("no point of " + label(el) + " shown in the view lies at the measured point");
    }
    return *best;
}

Result<ReferenceDimension> finish(DimensionDef def, double measured, bool angle, const ModelBinding& m,
                                  const SheetView& v, const AnnotationStyle& st) {
    auto ev = evaluateDimension(def, m, v, st);
    if (!ev) return ev.error();
    if (ev.value().state != DimensionState::Ok) return unsupported(ev.value().reason);
    const double got = ev.value().value;
    const double tol = angle ? kAngleTolDeg : linearTolerance(measured);
    if (std::abs(got - measured) > tol) {
        if (angle) return Error{ErrorCode::OperationFailed, "the view gives " + num(got) + "°, the measurement " + num(measured) + "°"};
        return Error{ErrorCode::OperationFailed, "the view gives " + num(got) + " mm, the measurement " + num(measured) + " mm"};
    }
    ReferenceDimension out;
    out.def = std::move(def);
    out.viewValue = got;
    out.measuredValue = measured;
    return out;
}

DimensionDef base(DimensionType type, const ReferenceDimensionOptions& o) {
    DimensionDef d;
    d.type = type;
    d.reference = true;
    d.offset = o.offset;
    d.decimals = o.decimals;
    return d;
}

// Тип линейного размера по направлению u на виде.
DimensionType linearType(Point2 u) {
    if (std::abs(u.y) <= kParallelSin * std::hypot(u.x, u.y)) return DimensionType::Horizontal;
    if (std::abs(u.x) <= kParallelSin * std::hypot(u.x, u.y)) return DimensionType::Vertical;
    return DimensionType::Aligned;
}

Result<ReferenceDimension> distance(const MeasuredElements& me, const ModelBinding& m, const SheetView& sv,
                                    const AnnotationStyle& st, const ReferenceDimensionOptions& o) {
    const ProjectedView& v = sv.view;
    if (me.points.size() < 2) return invalid("reference dimension: a distance needs its two measured points");
    if (!(me.value > 1e-9)) return unsupported("a zero distance is not a dimension");
    const Vec3 d = me.points[1] - me.points[0];
    const double s = sinToPlane(d, v.frame.toward);
    if (s > kParallelSin) {
        const double deg = std::asin(std::min(1.0, s)) * 180.0 / 3.14159265358979323846;
        return unsupported("the distance is not parallel to the view plane (" + num(deg) +
                           "° to it): it is shortened in this view");
    }
    const Point2 pa = v.frame.project(me.points[0]), pb = v.frame.project(me.points[1]);
    const DimensionType type = linearType({pb.x - pa.x, pb.y - pa.y});
    const Axis axis = type == DimensionType::Horizontal ? Axis::X : type == DimensionType::Vertical ? Axis::Y : Axis::Both;
    const double tol = linearTolerance(me.value);
    auto a = anchorAt(me.elements[0], pa, axis, m, v, tol);
    if (!a) return a.error();
    auto b = anchorAt(me.elements[1], pb, axis, m, v, tol);
    if (!b) return b.error();
    DimensionDef def = base(type, o);
    def.anchors = {a.value(), b.value()};
    return finish(std::move(def), me.value, false, m, sv, st);
}

Result<ReferenceDimension> length(const MeasuredElements& me, const ModelBinding& m, const SheetView& sv,
                                  const AnnotationStyle& st, const ReferenceDimensionOptions& o) {
    const ProjectedView& v = sv.view;
    const ModelRef& el = me.elements[0];
    if (el.kind != RefKind::Edge) return invalid("reference dimension: a length is measured on an edge");
    const TopoDS_Edge& e = m.topology().edges()[el.index].edge;
    auto dir = lineDirection(e);
    if (!dir) return unsupported("the length of curved " + label(el) + " is not a linear dimension of a view");
    if (seenAsPoint(e, v.frame.toward))
        return unsupported(label(el) + " is perpendicular to the view plane: it is seen as a point");
    if (sinToPlane(*dir, v.frame.toward) > kParallelSin)
        return unsupported(label(el) + " is not parallel to the view plane: it is shortened in this view");
    if (!shownOnView(v, el.index)) return unsupported(label(el) + " is not shown in the view");
    DimensionDef def = base(DimensionType::Aligned, o);
    def.anchors = {Anchor{el, AnchorKind::Start, {}}, Anchor{el, AnchorKind::End, {}}};
    auto p0 = anchorPoint(def.anchors[0], m, v);
    auto p1 = anchorPoint(def.anchors[1], m, v);
    if (!p0) return unsupported(p0.error().message);
    if (!p1) return unsupported(p1.error().message);
    def.type = linearType({p1.value().x - p0.value().x, p1.value().y - p0.value().y});
    return finish(std::move(def), me.value, false, m, sv, st);
}

Result<ReferenceDimension> radius(const MeasuredElements& me, const ModelBinding& m, const SheetView& sv,
                                  const AnnotationStyle& st, const ReferenceDimensionOptions& o) {
    const ModelRef& el = me.elements[0];
    if (el.kind == RefKind::Vertex) return invalid("reference dimension: a radius is measured on an edge or a face");
    DimensionDef def = base(o.diameter ? DimensionType::Diameter : DimensionType::Radius, o);
    def.anchors = {Anchor{el, AnchorKind::Center, {}}};
    const double measured = o.diameter ? (me.diameter > 0 ? me.diameter : 2.0 * me.value) : me.value;
    return finish(std::move(def), measured, false, m, sv, st);
}

// Прямолинейное ребро грани, лежащее в плоскости, параллельной плоскости вида, и изображённое
// на виде (видимые и длинные — лучше).
Result<ModelRef> traceEdge(const ModelRef& face, const ModelBinding& m, const ProjectedView& v) {
    std::optional<std::uint32_t> best;
    double bestScore = -1e300;
    for (std::uint32_t ei : faceEdges(m, face.index)) {
        const TopoDS_Edge& e = m.topology().edges()[ei].edge;
        auto d = lineDirection(e);
        if (!d || sinToPlane(*d, v.frame.toward) > kParallelSin || !shownOnView(v, ei)) continue;
        double len = 0.0;
        for (const ViewEdge& ve : v.edges)
            if (ve.edgeIndex && *ve.edgeIndex == ei)
                if (const auto* l = std::get_if<LineSeg>(&ve.curve)) len += std::hypot(l->b.x - l->a.x, l->b.y - l->a.y);
        if (len <= 0.0) continue;
        const double score = (visibleOnView(v, ei) ? 1e9 : 0.0) + len;
        if (score > bestScore) {
            bestScore = score;
            best = ei;
        }
    }
    if (!best) return unsupported(label(face) + " has no straight edge in the view");
    return edgeRef(m, *best);
}

Result<ReferenceDimension> angle(const MeasuredElements& me, const ModelBinding& m, const SheetView& sv,
                                 const AnnotationStyle& st, const ReferenceDimensionOptions& o) {
    const ProjectedView& v = sv.view;
    std::vector<Anchor> anchors;
    for (const ModelRef& el : me.elements) {
        if (el.kind == RefKind::Vertex) return invalid("reference dimension: an angle is measured between faces or edges");
        if (el.kind == RefKind::Edge) {
            const TopoDS_Edge& e = m.topology().edges()[el.index].edge;
            auto d = lineDirection(e);
            if (!d) return unsupported(label(el) + " is not straight: the angle has no dimension in the view");
            if (seenAsPoint(e, v.frame.toward))
                return unsupported(label(el) + " is perpendicular to the view plane: it is seen as a point");
            if (sinToPlane(*d, v.frame.toward) > kParallelSin)
                return unsupported(label(el) + " is not parallel to the view plane: the angle is distorted in this view");
            if (!shownOnView(v, el.index)) return unsupported(label(el) + " is not shown in the view");
            anchors.push_back(Anchor{el, AnchorKind::Start, {}});
            continue;
        }
        BRepAdaptor_Surface s(m.topology().faces()[el.index].face, false);
        if (s.GetType() != GeomAbs_Plane) return unsupported(label(el) + " is not planar: the angle has no dimension in the view");
        // Грань видна линией (ребром) только перпендикулярно плоскости вида: нормаль ⟂ взгляду.
        if (sinToPlane(toVec(s.Plane().Axis().Direction()), v.frame.toward) > kParallelSin)
            return unsupported(label(el) + " is not perpendicular to the view plane: the angle is distorted in this view");
        auto r = traceEdge(el, m, v);
        if (!r) return r.error();
        anchors.push_back(Anchor{r.value(), AnchorKind::Start, {}});
    }
    DimensionDef def = base(DimensionType::Angle, o);
    def.anchors = std::move(anchors);
    if (!(def.offset > 0)) def.offset = 15.0;
    auto direct = finish(def, me.value, true, m, sv, st);
    if (direct || direct.error().code != ErrorCode::OperationFailed) return direct;
    // Измеренный угол дополняет угол между лучами к рёбрам (угол граней — между внешними
    // нормалями): размер дополнительного угла.
    def.supplementary = true;
    auto supp = finish(def, me.value, true, m, sv, st);
    if (supp) return supp;
    return direct.error();
}

}  // namespace

Result<ReferenceDimension> referenceDimension(const MeasuredElements& me, const ModelBinding& m, const SheetView& sv,
                                              const AnnotationStyle& st, const ReferenceDimensionOptions& o) {
    const std::size_t need = me.type == modeling::MeasurementType::Distance || me.type == modeling::MeasurementType::Angle ? 2 : 1;
    if (me.elements.size() != need)
        return invalid("reference dimension: the measurement needs " + std::to_string(need) + " element(s)");
    for (const ModelRef& r : me.elements)
        if (auto s = checkRef(r, m); !s) return s.error();
    if (!(sv.scale > 0)) return invalid("reference dimension: the view scale must be positive");
    if (o.diameter && me.type != modeling::MeasurementType::Radius)
        return invalid("reference dimension: a diameter is made from a radius measurement");
    try {
        switch (me.type) {
            case modeling::MeasurementType::Distance: return distance(me, m, sv, st, o);
            case modeling::MeasurementType::Length: return length(me, m, sv, st, o);
            case modeling::MeasurementType::Radius: return radius(me, m, sv, st, o);
            case modeling::MeasurementType::Angle: return angle(me, m, sv, st, o);
            case modeling::MeasurementType::Area:
                return unsupported("an area is not a dimension of a view: drawing dimensions are lengths and angles");
        }
    } catch (const Standard_Failure& f) {
        return Error{ErrorCode::OperationFailed, std::string("reference dimension: OCCT: ") + f.what()};
    }
    return invalid("reference dimension: unknown measurement type");
}

}  // namespace bendcore::drawing_v2::annotations
