#include <bendcore/assembly_v2/guides.hpp>

#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRepClass_FaceClassifier.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <GeomAPI_ProjectPointOnCurve.hxx>
#include <GeomAPI_ProjectPointOnSurf.hxx>
#include <Geom_Curve.hxx>
#include <Geom_Surface.hxx>
#include <TopAbs_Orientation.hxx>
#include <TopExp.hxx>
#include <TopTools_IndexedDataMapOfShapeListOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Vertex.hxx>
#include <gp_Pnt.hxx>
#include <gp_Pnt2d.hxx>
#include <gp_Vec.hxx>

#include <Eigen/Eigenvalues>

#include <algorithm>
#include <cmath>
#include <limits>

namespace bendcore::assembly_v2 {

using kernel::ErrorCode;

namespace {

Vec3 toVec(const gp_Pnt& p) { return Vec3(p.X(), p.Y(), p.Z()); }
Vec3 toVec(const gp_Vec& v) { return Vec3(v.X(), v.Y(), v.Z()); }

class FaceChainGuide final : public SurfaceGuide {
public:
    struct Item {
        TopoDS_Face face;
        Handle(Geom_Surface) surface;
        double sign = 1.0;  // −1 у перевёрнутой грани
    };
    explicit FaceChainGuide(std::vector<Item> items) : items_(std::move(items)) {}

    bool nearest(const Vec3& p, Foot& out) const override {
        const gp_Pnt gp(p.x(), p.y(), p.z());
        double best = std::numeric_limits<double>::infinity();
        bool found = false;
        for (const Item& it : items_) {
            Foot f;
            double dist = 0.0;
            if (!onFace(it, gp, f, dist)) continue;
            if (dist < best) {
                best = dist;
                out = f;
                found = true;
            }
        }
        return found;
    }

private:
    static bool normalAt(const Item& it, double u, double v, Vec3& n) {
        gp_Pnt pt;
        gp_Vec du, dv;
        it.surface->D1(u, v, pt, du, dv);
        const gp_Vec c = du.Crossed(dv);
        if (c.Magnitude() < 1e-14) return false;
        n = toVec(c).normalized() * it.sign;
        return true;
    }

    static bool onFace(const Item& it, const gp_Pnt& gp, Foot& f, double& dist) {
        GeomAPI_ProjectPointOnSurf proj(gp, it.surface);
        if (proj.NbPoints() > 0) {
            double bestD = std::numeric_limits<double>::infinity();
            for (int i = 1; i <= proj.NbPoints(); ++i) {
                double u = 0, v = 0;
                proj.Parameters(i, u, v);
                BRepClass_FaceClassifier clf(it.face, gp_Pnt2d(u, v), 1e-7);
                if (clf.State() != TopAbs_IN && clf.State() != TopAbs_ON) continue;
                if (proj.Distance(i) >= bestD) continue;
                Vec3 n;
                if (!normalAt(it, u, v, n)) continue;
                bestD = proj.Distance(i);
                f.point = toVec(proj.Point(i));
                f.normal = n;
            }
            if (std::isfinite(bestD)) {
                dist = bestD;
                return true;
            }
        }
        // Ни один экстремум не лежит в грани: ближайшая точка границы.
        BRepExtrema_DistShapeShape dss(BRepBuilderAPI_MakeVertex(gp).Vertex(), it.face);
        if (!dss.IsDone() || dss.NbSolution() < 1) return false;
        const gp_Pnt q = dss.PointOnShape2(1);
        GeomAPI_ProjectPointOnSurf back(q, it.surface);
        if (back.NbPoints() < 1) return false;
        double u = 0, v = 0;
        back.LowerDistanceParameters(u, v);
        Vec3 n;
        if (!normalAt(it, u, v, n)) return false;
        f.point = toVec(q);
        f.normal = n;
        dist = dss.Value();
        return true;
    }

    std::vector<Item> items_;
};

class EdgeChainGuide final : public CurveGuide {
public:
    struct Item {
        Handle(Geom_Curve) curve;
        double first = 0.0, last = 0.0;
        bool openFirst = false, openLast = false;  // конец ребра — конец цепочки
    };
    EdgeChainGuide(std::vector<Item> items, Vec3 up) : items_(std::move(items)), up_(up) {}

    bool nearest(const Vec3& p, Foot& out) const override {
        const gp_Pnt gp(p.x(), p.y(), p.z());
        double best = std::numeric_limits<double>::infinity();
        bool found = false;
        auto take = [&](const Item& it, double u, double dist, bool clamped) {
            if (dist >= best) return;
            best = dist;
            gp_Pnt pt;
            gp_Vec d1, d2;
            it.curve->D2(u, pt, d1, d2);
            out.point = toVec(pt);
            out.d1 = toVec(d1);
            out.d2 = toVec(d2);
            out.clamped = clamped;
            found = true;
        };
        for (const Item& it : items_) {
            GeomAPI_ProjectPointOnCurve proj;
            proj.Init(gp, it.curve, it.first, it.last);
            for (int i = 1; i <= proj.NbPoints(); ++i) take(it, proj.Parameter(i), proj.Distance(i), false);
            take(it, it.first, gp.Distance(it.curve->Value(it.first)), it.openFirst);
            take(it, it.last, gp.Distance(it.curve->Value(it.last)), it.openLast);
        }
        return found;
    }
    Vec3 up() const override { return up_; }

private:
    std::vector<Item> items_;
    Vec3 up_;
};

}  // namespace

kernel::Result<std::shared_ptr<const SurfaceGuide>> makeSurfaceGuide(const std::vector<TopoDS_Shape>& faces) {
    using R = kernel::Result<std::shared_ptr<const SurfaceGuide>>;
    if (faces.empty()) return R::failure(ErrorCode::InvalidInput, "the cam needs at least one face");
    std::vector<FaceChainGuide::Item> items;
    for (const TopoDS_Shape& s : faces) {
        if (s.IsNull() || s.ShapeType() != TopAbs_FACE)
            return R::failure(ErrorCode::InvalidInput, "the cam chain must consist of faces");
        FaceChainGuide::Item it;
        it.face = TopoDS::Face(s);
        it.surface = BRep_Tool::Surface(it.face);
        if (it.surface.IsNull()) return R::failure(ErrorCode::Unsupported, "a cam face has no surface");
        it.sign = it.face.Orientation() == TopAbs_REVERSED ? -1.0 : 1.0;
        items.push_back(std::move(it));
    }
    return std::shared_ptr<const SurfaceGuide>(std::make_shared<FaceChainGuide>(std::move(items)));
}

kernel::Result<std::shared_ptr<const CurveGuide>> makeCurveGuide(const std::vector<TopoDS_Shape>& edges) {
    using R = kernel::Result<std::shared_ptr<const CurveGuide>>;
    if (edges.empty()) return R::failure(ErrorCode::InvalidInput, "the guide curve needs at least one edge");
    BRep_Builder builder;
    TopoDS_Compound chain;
    builder.MakeCompound(chain);
    for (const TopoDS_Shape& s : edges) {
        if (s.IsNull() || s.ShapeType() != TopAbs_EDGE)
            return R::failure(ErrorCode::InvalidInput, "the guide curve must consist of edges");
        builder.Add(chain, s);
    }
    TopTools_IndexedDataMapOfShapeListOfShape ancestors;
    TopExp::MapShapesAndAncestors(chain, TopAbs_VERTEX, TopAbs_EDGE, ancestors);
    auto isOpenEnd = [&](const TopoDS_Vertex& v) {
        const int i = ancestors.FindIndex(v);
        return i > 0 && ancestors.FindFromIndex(i).Extent() == 1;
    };
    std::vector<EdgeChainGuide::Item> items;
    std::vector<Vec3> samples;
    for (const TopoDS_Shape& s : edges) {
        const TopoDS_Edge e = TopoDS::Edge(s);
        EdgeChainGuide::Item it;
        it.curve = BRep_Tool::Curve(e, it.first, it.last);
        if (it.curve.IsNull()) return R::failure(ErrorCode::Unsupported, "a guide edge has no curve (degenerated)");
        TopoDS_Vertex v0, v1;
        TopExp::Vertices(e, v0, v1, Standard_True);
        const bool closed = !v0.IsNull() && v0.IsSame(v1);
        it.openFirst = !closed && !v0.IsNull() && isOpenEnd(v0);
        it.openLast = !closed && !v1.IsNull() && isOpenEnd(v1);
        for (int k = 0; k <= 16; ++k) samples.push_back(toVec(it.curve->Value(it.first + (it.last - it.first) * k / 16.0)));
        items.push_back(std::move(it));
    }
    // Опорное направление: нормаль плоскости плоской цепочки (знак — наибольшая компонента положительна), иначе Z.
    Vec3 mean = Vec3::Zero();
    for (const Vec3& p : samples) mean += p;
    mean /= static_cast<double>(samples.size());
    Eigen::Matrix3d cov = Eigen::Matrix3d::Zero();
    for (const Vec3& p : samples) cov += (p - mean) * (p - mean).transpose();
    Eigen::SelfAdjointEigenSolver<Eigen::Matrix3d> es(cov);
    Vec3 up = Vec3::UnitZ();
    if (es.info() == Eigen::Success && es.eigenvalues()(2) > 1e-12 && es.eigenvalues()(0) < 1e-9 * es.eigenvalues()(2)) {
        up = es.eigenvectors().col(0).normalized();
        int big = 0;
        for (int k = 1; k < 3; ++k)
            if (std::abs(up(k)) > std::abs(up(big)) + 1e-9) big = k;
        if (up(big) < 0) up = -up;
    }
    return std::shared_ptr<const CurveGuide>(std::make_shared<EdgeChainGuide>(std::move(items), up));
}

}  // namespace bendcore::assembly_v2
