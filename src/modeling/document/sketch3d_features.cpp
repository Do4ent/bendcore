// 3D-эскиз: данные, JSON, решение с привязкой к модели и узел Sketch3D дерева построения
// (docs/modeling/SKETCH3D.md, этап B2b).

#include "part_document_internal.hpp"
#include "part_features_internal.hpp"

#include <bendcore/modeling/curves.hpp>
#include <bendcore/modeling/sketch3d.hpp>

#include <BRepAdaptor_Curve.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRep_Tool.hxx>
#include <GCPnts_AbscissaPoint.hxx>
#include <GC_MakeArcOfCircle.hxx>
#include <GeomAPI_Interpolate.hxx>
#include <GeomAPI_ProjectPointOnCurve.hxx>
#include <GeomAPI_ProjectPointOnSurf.hxx>
#include <GeomLProp_SLProps.hxx>
#include <Geom_Circle.hxx>
#include <Geom_Curve.hxx>
#include <Geom_Surface.hxx>
#include <Geom_TrimmedCurve.hxx>
#include <NCollection_Array1.hxx>
#include <NCollection_HArray1.hxx>
#include <Standard_Failure.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Vertex.hxx>
#include <gp_Ax2.hxx>
#include <gp_Circ.hxx>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace bendcore::modeling {

using nlohmann::json;
namespace s3 = sketch3d;

// ---------------------------------------------------------------- данные

std::vector<const std::string*> sketch3dExpressions(const Sketch3DData& data) {
    std::vector<const std::string*> out;
    for (const auto& p : data.points) {
        out.push_back(&p.x);
        out.push_back(&p.y);
        out.push_back(&p.z);
        out.push_back(&p.param);
    }
    for (const auto& c : data.constraints) out.push_back(&c.value);
    return out;
}

namespace {

std::optional<s3::GeometryType> geometryTypeOf(const std::string& t) {
    if (t == "line") return s3::GeometryType::Line;
    if (t == "arc3") return s3::GeometryType::Arc3;
    if (t == "arcCenter") return s3::GeometryType::ArcCenter;
    if (t == "spline") return s3::GeometryType::Spline;
    return std::nullopt;
}

std::optional<s3::ConstraintType> constraintTypeOf(const std::string& t) {
    using C = s3::ConstraintType;
    for (C c : {C::Coincident, C::Fix, C::ParallelAxis, C::Parallel, C::Perpendicular, C::PointOnCurve, C::Tangent,
                C::EqualLength, C::Distance, C::Length, C::Angle, C::Radius})
        if (t == s3::toString(c)) return c;
    return std::nullopt;
}

bool isDimensionType(s3::ConstraintType t) {
    return t == s3::ConstraintType::Distance || t == s3::ConstraintType::Length || t == s3::ConstraintType::Angle ||
           t == s3::ConstraintType::Radius;
}

}  // namespace

Result<std::monostate> checkSketch3D(const Sketch3DData& d) {
    using R = Result<std::monostate>;
    const int np = static_cast<int>(d.points.size());
    const int ng = static_cast<int>(d.geometry.size());
    for (std::size_t i = 0; i < d.points.size(); ++i) {
        const auto& p = d.points[i];
        if (!p.attach.empty() && p.attach != "vertex" && p.attach != "edge" && p.attach != "face")
            return R::failure(ErrorCode::InvalidInput, "3D sketch point " + std::to_string(i) + ": unknown attachment '" + p.attach + "'");
        if (!p.attach.empty() && p.ref < 0)
            return R::failure(ErrorCode::InvalidInput, "3D sketch point " + std::to_string(i) + ": the attachment has no reference index");
    }
    for (std::size_t g = 0; g < d.geometry.size(); ++g) {
        const auto& geo = d.geometry[g];
        const auto t = geometryTypeOf(geo.type);
        if (!t) return R::failure(ErrorCode::InvalidInput, "3D sketch curve " + std::to_string(g) + ": unknown type '" + geo.type + "'");
        const std::size_t need = *t == s3::GeometryType::Line ? 2 : *t == s3::GeometryType::Spline ? 2 : 3;
        if (geo.points.size() < need || (*t != s3::GeometryType::Spline && geo.points.size() != need))
            return R::failure(ErrorCode::InvalidInput, "3D sketch curve " + std::to_string(g) + " (" + geo.type + "): wrong number of points");
        if (geo.points.size() > 64)
            return R::failure(ErrorCode::InvalidInput, "3D sketch curve " + std::to_string(g) + ": a spline has at most 64 points");
        for (int p : geo.points)
            if (p < 0 || p >= np) return R::failure(ErrorCode::InvalidInput, "3D sketch curve " + std::to_string(g) + ": no point " + std::to_string(p));
    }
    for (std::size_t k = 0; k < d.constraints.size(); ++k) {
        const auto& c = d.constraints[k];
        const auto t = constraintTypeOf(c.type);
        if (!t) return R::failure(ErrorCode::InvalidInput, "3D sketch constraint " + std::to_string(k + 1) + ": unknown type '" + c.type + "'");
        const bool pointOps = *t == s3::ConstraintType::Coincident || *t == s3::ConstraintType::Distance;
        const bool pointA = pointOps || *t == s3::ConstraintType::Fix || *t == s3::ConstraintType::PointOnCurve;
        const bool geoA = !pointOps && *t != s3::ConstraintType::Fix && *t != s3::ConstraintType::PointOnCurve;
        const bool geoB = *t == s3::ConstraintType::PointOnCurve || *t == s3::ConstraintType::Parallel ||
                          *t == s3::ConstraintType::Perpendicular || *t == s3::ConstraintType::Tangent ||
                          *t == s3::ConstraintType::EqualLength || *t == s3::ConstraintType::Angle;
        const std::string number = std::to_string(k + 1);
        if (pointA && (c.a < 0 || c.a >= np))
            return R::failure(ErrorCode::InvalidInput, "3D sketch constraint " + number + " (" + c.type + "): point a is out of range");
        if (pointOps && (c.b < 0 || c.b >= np))
            return R::failure(ErrorCode::InvalidInput, "3D sketch constraint " + number + " (" + c.type + "): point b is out of range");
        if (geoA && (c.a < 0 || c.a >= ng))
            return R::failure(ErrorCode::InvalidInput, "3D sketch constraint " + number + " (" + c.type + "): curve a is out of range");
        if (geoB && (c.b < 0 || c.b >= ng))
            return R::failure(ErrorCode::InvalidInput, "3D sketch constraint " + number + " (" + c.type + "): curve b is out of range");
        if (*t == s3::ConstraintType::ParallelAxis && (c.b < 0 || c.b > 2))
            return R::failure(ErrorCode::InvalidInput, "3D sketch constraint " + number + " (" + c.type + "): axis b must be 0 (X), 1 (Y) or 2 (Z)");
        if (c.driven && !isDimensionType(*t))
            return R::failure(ErrorCode::InvalidInput, "3D sketch constraint " + number + " (" + c.type + "): only a dimension can be a reference");
    }
    return std::monostate{};
}

std::string sketch3dToJson(const Sketch3DData& d) {
    json points = json::array();
    for (const auto& p : d.points) {
        json e{{"x", p.x}, {"y", p.y}, {"z", p.z}};
        if (!p.attach.empty()) {
            e["attach"] = p.attach;
            e["ref"] = p.ref;
            e["param"] = p.param;
            if (p.slide) e["slide"] = true;
        }
        points.push_back(std::move(e));
    }
    json geometry = json::array();
    for (const auto& g : d.geometry) {
        json e{{"type", g.type}, {"points", g.points}};
        if (g.construction) e["construction"] = true;
        if (g.large) e["large"] = true;
        geometry.push_back(std::move(e));
    }
    json constraints = json::array();
    for (const auto& c : d.constraints) {
        json e{{"type", c.type}, {"a", c.a}, {"b", c.b}, {"value", c.value}};
        if (c.driven) e["driven"] = true;
        if (!c.name.empty()) e["name"] = c.name;
        constraints.push_back(std::move(e));
    }
    return json{{"points", points}, {"geometry", geometry}, {"constraints", constraints}}.dump();
}

Result<Sketch3DData> sketch3dFromJson(const std::string& text) {
    using R = Result<Sketch3DData>;
    try {
        const json j = json::parse(text);
        Sketch3DData d;
        auto str = [](const json& o, const char* key, const char* def) {
            if (!o.contains(key)) return std::string(def);
            if (o.at(key).is_number()) {
                char buf[64];
                std::snprintf(buf, sizeof buf, "%.12g", o.at(key).get<double>());
                return std::string(buf);
            }
            return o.at(key).get<std::string>();
        };
        for (const auto& p : j.at("points")) {
            Sketch3DPointDef q;
            q.x = str(p, "x", "0");
            q.y = str(p, "y", "0");
            q.z = str(p, "z", "0");
            q.attach = p.value("attach", std::string());
            q.ref = p.value("ref", -1);
            q.param = str(p, "param", "0.5");
            q.slide = p.value("slide", false);
            d.points.push_back(std::move(q));
        }
        for (const auto& g : j.at("geometry")) {
            Sketch3DGeometryDef q;
            q.type = g.at("type").get<std::string>();
            q.points = g.at("points").get<std::vector<int>>();
            q.construction = g.value("construction", false);
            q.large = g.value("large", false);
            d.geometry.push_back(std::move(q));
        }
        for (const auto& c : j.at("constraints")) {
            Sketch3DConstraintDef q;
            q.type = c.at("type").get<std::string>();
            q.a = c.value("a", -1);
            q.b = c.value("b", -1);
            q.value = str(c, "value", "0");
            q.driven = c.value("driven", false);
            q.name = c.value("name", std::string());
            d.constraints.push_back(std::move(q));
        }
        return d;
    } catch (const std::exception& e) {
        return R::failure(ErrorCode::ParseError, std::string("3D sketch data: ") + e.what());
    }
}

// ---------------------------------------------------------------- геометрия

Result<TopoDS_Edge> sketch3dEdge(const s3::Geometry& g, const std::vector<s3::Vec3>& pts) {
    using R = Result<TopoDS_Edge>;
    auto P = [&](std::size_t i) {
        const s3::Vec3& v = pts[static_cast<std::size_t>(g.points[i])];
        return gp_Pnt(v.x(), v.y(), v.z());
    };
    try {
        switch (g.type) {
            case s3::GeometryType::Line: {
                if (P(0).Distance(P(1)) < 1e-9) return R::failure(ErrorCode::InvalidInput, "a segment has coincident end points");
                return BRepBuilderAPI_MakeEdge(P(0), P(1)).Edge();
            }
            case s3::GeometryType::Arc3: {
                GC_MakeArcOfCircle arc(P(0), P(1), P(2));
                if (!arc.IsDone()) return R::failure(ErrorCode::InvalidInput, "the three points of an arc are collinear or coincide");
                return BRepBuilderAPI_MakeEdge(arc.Value()).Edge();
            }
            case s3::GeometryType::ArcCenter: {
                s3::Vec3 c, n;
                double r;
                if (!s3::arcCircle(g, pts, c, r, n)) return R::failure(ErrorCode::InvalidInput, "the centre, start and end of an arc are collinear");
                const s3::Vec3 s = pts[static_cast<std::size_t>(g.points[1])] - c;
                const s3::Vec3 e = pts[static_cast<std::size_t>(g.points[2])] - c;
                const double theta = std::atan2(s.cross(e).norm(), s.dot(e));
                const s3::Vec3 axis = g.large ? -n : n;
                const gp_Ax2 ax(gp_Pnt(c.x(), c.y(), c.z()), gp_Dir(axis.x(), axis.y(), axis.z()), gp_Dir(s.x(), s.y(), s.z()));
                occ::handle<Geom_Circle> circle = new Geom_Circle(gp_Circ(ax, r));
                const double sweep = g.large ? 2.0 * std::numbers::pi - theta : theta;
                occ::handle<Geom_TrimmedCurve> trimmed = new Geom_TrimmedCurve(circle, 0.0, sweep);
                return BRepBuilderAPI_MakeEdge(trimmed).Edge();
            }
            case s3::GeometryType::Spline: {
                std::vector<s3::Vec3> through;
                for (int i : g.points) through.push_back(pts[static_cast<std::size_t>(i)]);
                const int n = static_cast<int>(through.size());
                occ::handle<NCollection_HArray1<gp_Pnt>> hp = new NCollection_HArray1<gp_Pnt>(1, n);
                occ::handle<NCollection_HArray1<double>> hu = new NCollection_HArray1<double>(1, n);
                double u = 0.0;
                for (int i = 0; i < n; ++i) {
                    if (i > 0) {
                        const double d = (through[static_cast<std::size_t>(i)] - through[static_cast<std::size_t>(i) - 1]).norm();
                        if (d < 1e-9) return R::failure(ErrorCode::InvalidInput, "two neighbouring points of a spline coincide");
                        u += d;
                    }
                    hp->SetValue(i + 1, gp_Pnt(through[static_cast<std::size_t>(i)].x(), through[static_cast<std::size_t>(i)].y(),
                                               through[static_cast<std::size_t>(i)].z()));
                    hu->SetValue(i + 1, u);
                }
                // Концевые касательные естественного сплайна решателя: кривая совпадает с той, по которой решались связи.
                s3::Vec3 t0, t1;
                s3::splineEndDerivatives(through, t0, t1);
                GeomAPI_Interpolate interp(hp, hu, false, 1e-9);
                interp.Load(gp_Vec(t0.x(), t0.y(), t0.z()), gp_Vec(t1.x(), t1.y(), t1.z()), false);
                interp.Perform();
                if (!interp.IsDone()) return R::failure(ErrorCode::OperationFailed, "the spline interpolation failed");
                return BRepBuilderAPI_MakeEdge(interp.Curve()).Edge();
            }
        }
    } catch (const Standard_Failure& e) {
        return R::failure(ErrorCode::OperationFailed, std::string("3D sketch curve: ") + e.what());
    }
    return R::failure(ErrorCode::InvalidInput, "unknown curve type");
}

// ---------------------------------------------------------------- опорные элементы модели

namespace {

s3::ExternalResidual edgeResidual(const TopoDS_Edge& edge) {
    auto curve = std::make_shared<BRepAdaptor_Curve>(edge);
    return [curve](const s3::Vec3& p, Eigen::VectorXd& r, Eigen::MatrixXd& J) {
        try {
            double f = curve->FirstParameter(), l = curve->LastParameter();
            occ::handle<Geom_Curve> geo = BRep_Tool::Curve(curve->Edge(), f, l);
            if (geo.IsNull()) return false;
            GeomAPI_ProjectPointOnCurve proj(gp_Pnt(p.x(), p.y(), p.z()), geo, f, l);
            if (proj.NbPoints() == 0) return false;
            const double u = proj.LowerDistanceParameter();
            gp_Pnt c;
            gp_Vec d1;
            geo->D1(u, c, d1);
            s3::Vec3 t(d1.X(), d1.Y(), d1.Z());
            if (t.norm() < 1e-14) return false;
            t.normalize();
            const s3::Vec3 d = p - s3::Vec3(c.X(), c.Y(), c.Z());
            const Eigen::Matrix3d P = Eigen::Matrix3d::Identity() - t * t.transpose();
            r = P * d;
            J = P;
            return true;
        } catch (const Standard_Failure&) {
            return false;
        }
    };
}

s3::ExternalResidual faceResidual(const TopoDS_Face& face) {
    occ::handle<Geom_Surface> surface = BRep_Tool::Surface(face);
    return [surface](const s3::Vec3& p, Eigen::VectorXd& r, Eigen::MatrixXd& J) {
        try {
            if (surface.IsNull()) return false;
            GeomAPI_ProjectPointOnSurf proj(gp_Pnt(p.x(), p.y(), p.z()), surface);
            if (proj.NbPoints() == 0) return false;
            double u, v;
            proj.LowerDistanceParameters(u, v);
            GeomLProp_SLProps props(surface, u, v, 1, 1e-9);
            if (!props.IsNormalDefined()) return false;
            const gp_Dir n = props.Normal();
            const gp_Pnt c = proj.NearestPoint();
            const s3::Vec3 nn(n.X(), n.Y(), n.Z());
            r.resize(1);
            r(0) = nn.dot(p - s3::Vec3(c.X(), c.Y(), c.Z()));
            J.resize(1, 3);
            J = nn.transpose();
            return true;
        } catch (const Standard_Failure&) {
            return false;
        }
    };
}

}  // namespace

// ---------------------------------------------------------------- решение

Result<Sketch3DSolved> solveSketch3D(const Sketch3DData& data, const std::vector<double>& values, const Sketch3DModel& model,
                                     bool conflictsAreErrors) {
    using R = Result<Sketch3DSolved>;
    if (auto st = checkSketch3D(data); !st) return R::failure(st.error().code, st.error().message);
    const std::size_t np = data.points.size();
    if (values.size() != 4 * np + data.constraints.size())
        return R::failure(ErrorCode::InvalidInput, "3D sketch values do not match the sketch data");
    for (double v : values)
        if (!std::isfinite(v)) return R::failure(ErrorCode::InvalidInput, "3D sketch: an expression is not a finite number");

    s3::Problem pr;
    std::vector<std::string> names;
    for (std::size_t i = 0; i < np; ++i) pr.points.emplace_back(values[4 * i], values[4 * i + 1], values[4 * i + 2]);
    for (const auto& g : data.geometry) {
        s3::Geometry q;
        q.type = *geometryTypeOf(g.type);
        q.points = g.points;
        q.construction = g.construction;
        q.large = g.large;
        pr.geometry.push_back(std::move(q));
    }
    // Привязки точек к модели.
    for (std::size_t i = 0; i < np; ++i) {
        const auto& p = data.points[i];
        if (p.attach.empty()) continue;
        const std::string where = "point " + std::to_string(i + 1);
        const std::vector<TopoDS_Shape>& list = p.attach == "vertex" ? model.vertices : p.attach == "edge" ? model.edges : model.faces;
        if (static_cast<std::size_t>(p.ref) >= list.size())
            return R::failure(ErrorCode::InvalidInput, "3D sketch " + where + ": the " + p.attach + " reference #" + std::to_string(p.ref) +
                                                           " is not among the " + std::to_string(list.size()) + " resolved references");
        const TopoDS_Shape& el = list[static_cast<std::size_t>(p.ref)];
        s3::Constraint c;
        c.a = static_cast<int>(i);
        try {
            if (p.attach == "vertex") {
                const gp_Pnt v = BRep_Tool::Pnt(TopoDS::Vertex(el));
                c.type = s3::ConstraintType::Fix;
                c.target = s3::Vec3(v.X(), v.Y(), v.Z());
                c.name = where + " at vertex";
                pr.points[i] = c.target;
            } else if (p.attach == "edge" && !p.slide) {
                const double t = values[4 * i + 3];
                if (!(t >= 0.0 && t <= 1.0)) return R::failure(ErrorCode::InvalidInput, "3D sketch " + where + ": the position on the edge must be between 0 and 1");
                BRepAdaptor_Curve ad(TopoDS::Edge(el));
                const double len = GCPnts_AbscissaPoint::Length(ad);
                GCPnts_AbscissaPoint ap(ad, t * len, ad.FirstParameter());
                if (!ap.IsDone()) return R::failure(ErrorCode::OperationFailed, "3D sketch " + where + ": the point on the edge was not found");
                const gp_Pnt q = ad.Value(ap.Parameter());
                c.type = s3::ConstraintType::Fix;
                c.target = s3::Vec3(q.X(), q.Y(), q.Z());
                c.name = where + " on edge";
                pr.points[i] = c.target;
            } else if (p.attach == "edge") {
                c.type = s3::ConstraintType::External;
                c.externalRows = 3;
                c.external = edgeResidual(TopoDS::Edge(el));
                c.name = where + " slides on edge";
            } else {
                c.type = s3::ConstraintType::External;
                c.externalRows = 1;
                c.external = faceResidual(TopoDS::Face(el));
                c.name = where + " on face";
            }
        } catch (const Standard_Failure& e) {
            return R::failure(ErrorCode::OperationFailed, "3D sketch " + where + ": " + e.what());
        }
        pr.constraints.push_back(std::move(c));
    }
    const std::size_t attached = pr.constraints.size();
    for (std::size_t k = 0; k < data.constraints.size(); ++k) {
        const auto& d = data.constraints[k];
        s3::Constraint c;
        c.type = *constraintTypeOf(d.type);
        c.a = d.a;
        c.b = d.b;
        c.value = values[4 * np + k];
        c.driven = d.driven;
        c.name = d.name.empty() ? d.type + " #" + std::to_string(k + 1) : d.name;
        if (c.type == s3::ConstraintType::Fix) c.target = pr.points[static_cast<std::size_t>(c.a)];
        pr.constraints.push_back(std::move(c));
    }
    const s3::Report rep = s3::solve(pr);
    auto nameOf = [&](int k) { return pr.constraints[static_cast<std::size_t>(k)].name; };
    if (rep.status == s3::Status::Invalid) return R::failure(ErrorCode::InvalidInput, "3D sketch: " + rep.message);

    auto result = std::make_shared<Sketch3DResult>();
    result->status = rep.status;
    result->definition = rep.definition;
    result->dof = rep.dof;
    for (const auto& p : rep.points) result->points.push_back({p.x(), p.y(), p.z()});
    result->pointDefined = rep.pointDefined;
    result->geometryDefined = rep.geometryDefined;
    for (std::size_t k = attached; k < pr.constraints.size(); ++k) {
        const auto& cr = rep.constraints[k];
        result->constraintNames.push_back(pr.constraints[k].name);
        const auto t = pr.constraints[k].type;
        result->constraintValues.push_back(isDimensionType(t) ? cr.measured : pr.constraints[k].value);
        result->constraintResiduals.push_back(cr.residual);
    }
    for (int k : rep.conflicting) {
        result->conflicting.push_back(k - static_cast<int>(attached));
    }
    for (int k : rep.redundant) result->redundant.push_back(k - static_cast<int>(attached));
    // Привязки в списки диагностики входят с отрицательными номерами; имена даёт nameOf.
    std::string conflictNames;
    for (int k : rep.conflicting) conflictNames += (conflictNames.empty() ? "" : ", ") + nameOf(k);
    if (rep.status != s3::Status::Solved) {
        result->message = rep.conflicting.empty() ? "the solver did not converge" : "constraints conflict: " + conflictNames;
        if (conflictsAreErrors) {
            if (rep.conflicting.empty()) return R::failure(ErrorCode::InvalidInput, "3D sketch the solver did not converge");
            return R::failure(ErrorCode::InvalidInput, "3D sketch constraints conflict: " + conflictNames);
        }
    }
    for (int k : rep.redundant) {
        result->message += (result->message.empty() ? "" : "; ");
        result->message += "redundant: " + nameOf(k);
    }

    Sketch3DSolved out;
    out.report = rep;
    out.result = result;
    for (std::size_t g = 0; g < pr.geometry.size(); ++g) {
        auto e = sketch3dEdge(pr.geometry[g], rep.points);
        if (!e) {
            if (conflictsAreErrors) return R::failure(e.error().code, "3D sketch curve " + std::to_string(g + 1) + ": " + e.error().message);
            out.edges.emplace_back();
        } else {
            out.edges.push_back(e.value());
        }
    }
    return out;
}

// ---------------------------------------------------------------- узел

namespace features {

namespace {

using detail::fail;

class Sketch3DFeature final : public Feature {
public:
    std::string type() const override { return "Sketch3D"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {}; }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"vertices", ElementKind::Vertex, true, true}, {"edges", ElementKind::Edge, true, true}, {"faces", ElementKind::Face, true, true}};
    }
    std::vector<OptionSpec> optionSpecs() const override { return {}; }
    bool hasSketch3DData() const override { return true; }
    bool readsInputBody() const override { return false; }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        const Sketch3DData* data = ctx.sketch3d();
        if (!data) return fail(ErrorCode::InvalidInput, "3D sketch node without sketch data");
        Sketch3DModel model;
        model.vertices = ctx.references("vertices");
        model.edges = ctx.references("edges");
        model.faces = ctx.references("faces");
        auto solved = solveSketch3D(*data, ctx.sketchValues(), model, true);
        if (!solved) return fail(solved.error().code, solved.error().message);
        const Sketch3DSolved& s = solved.value();

        std::vector<TopoDS_Edge> profile;
        std::vector<std::size_t> owner;
        for (std::size_t g = 0; g < data->geometry.size(); ++g) {
            if (data->geometry[g].construction) continue;
            profile.push_back(s.edges[g]);
            owner.push_back(g);
        }
        if (profile.empty()) return fail(ErrorCode::InvalidInput, "the 3D sketch has no curves (only construction geometry)");
        auto joined = connectEdges(profile, 1e-6);
        if (!joined) return fail(joined.error().code, "3D sketch: " + joined.error().message);

        CurveResult cr;
        cr.shape = joined.value();
        cr.kind = "sketch3d";
        cr.length = curveLength(cr.shape);
        cr.components = static_cast<int>(curveWires(cr.shape).size());
        cr.closed = curveClosed(cr.shape);
        cr.sketch3d = s.result;
        NamingRequest req;
        req.featureId = ctx.featureId();
        req.result = cr.shape;
        // Имя ребра — по номеру кривой эскиза (E<номер>), поэтому оно не зависит от порядка обхода цепочек.
        const auto edges = curveEdges(cr.shape);
        for (std::size_t k = 0; k < profile.size(); ++k) {
            BRepAdaptor_Curve want(profile[k]);
            const gp_Pnt wm = want.Value(0.5 * (want.FirstParameter() + want.LastParameter()));
            const TopoDS_Edge* best = nullptr;
            double bd = 1e300;
            for (const auto& e : edges) {
                BRepAdaptor_Curve have(e);
                const double d = have.Value(0.5 * (have.FirstParameter() + have.LastParameter())).Distance(wm);
                if (d < bd) {
                    bd = d;
                    best = &e;
                }
            }
            if (best && bd < 1e-6) req.roles.push_back({*best, "E" + std::to_string(owner[k] + 1), {}});
        }
        auto named = buildNamedShape(req);
        if (named) cr.named = std::make_shared<const NamedShape>(std::move(named).value());
        FeatureOutput out;
        out.curve = std::make_shared<const CurveResult>(std::move(cr));
        if (!s.result->redundant.empty()) {
            std::string list;
            for (int k : s.result->redundant) list += " " + (k >= 0 ? s.result->constraintNames[static_cast<std::size_t>(k)] : std::string("attachment"));
            out.warnings.push_back("redundant 3D sketch constraints:" + list);
        }
        return out;
    }
};

}  // namespace

void addSketch3DFeatures(std::vector<std::pair<std::string, FeatureRegistry::Factory>>& all) {
    all.emplace_back("Sketch3D", [] { return std::make_unique<Sketch3DFeature>(); });
}

}  // namespace features

}  // namespace bendcore::modeling
