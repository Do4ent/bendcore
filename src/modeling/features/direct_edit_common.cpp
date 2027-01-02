// Helpers of the direct editing operations (docs/modeling/DIRECT_EDIT.md): scope of a body, comparison of
// surfaces, defeaturing with history, and the check of an edit against the topology of the input.

#include "direct_edit_internal.hpp"

#include <BRepAlgoAPI_Defeaturing.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepClass_FaceClassifier.hxx>
#include <BRepGProp.hxx>
#include <BRepTools.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <GProp_GProps.hxx>
#include <Geom_Surface.hxx>
#include <GeomAPI_ProjectPointOnSurf.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <gp_Cone.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Pnt2d.hxx>
#include <gp_Sphere.hxx>
#include <gp_Torus.hxx>

#include <algorithm>
#include <cmath>
#include <limits>

namespace bendcore::modeling::direct {

using detail::occtMessage;

EdgeFaces edgeFaces(const TopoDS_Shape& shape) {
    EdgeFaces map;
    TopExp::MapShapesAndAncestors(shape, TopAbs_EDGE, TopAbs_FACE, map);
    return map;
}

std::vector<TopoDS_Face> facesOf(const TopoDS_Shape& shape) {
    ShapeMap m;
    TopExp::MapShapes(shape, TopAbs_FACE, m);
    std::vector<TopoDS_Face> out;
    for (int i = 1; i <= m.Extent(); ++i) out.push_back(TopoDS::Face(m(i)));
    return out;
}

bool inList(const std::vector<TopoDS_Face>& list, const TopoDS_Shape& s) {
    return std::any_of(list.begin(), list.end(), [&](const TopoDS_Face& f) { return f.IsSame(s); });
}

void addUnique(std::vector<TopoDS_Face>& list, const TopoDS_Face& s) {
    if (!inList(list, s)) list.push_back(s);
}

std::vector<TopoDS_Face> neighboursOf(const EdgeFaces& map, const std::vector<TopoDS_Face>& group) {
    std::vector<TopoDS_Face> out;
    for (const TopoDS_Face& f : group) {
        for (TopExp_Explorer ex(f, TopAbs_EDGE); ex.More(); ex.Next()) {
            if (!map.Contains(ex.Current())) continue;
            for (const TopoDS_Shape& g : map.FindFromKey(ex.Current()))
                if (!inList(group, g)) addUnique(out, TopoDS::Face(g));
        }
    }
    return out;
}

TopoDS_Shape BodyScope::recompose(const TopoDS_Shape& newBody) const {
    if (!compound && others.empty()) return newBody;
    TopoDS_Compound c;
    BRep_Builder b;
    b.MakeCompound(c);
    for (const auto& o : others) b.Add(c, o);
    if (newBody.ShapeType() == TopAbs_COMPOUND) {
        for (TopoDS_Iterator it(newBody); it.More(); it.Next()) b.Add(c, it.Value());
    } else {
        b.Add(c, newBody);
    }
    return c;
}

Result<BodyScope> scopeOf(const TopoDS_Shape& target, const std::vector<TopoDS_Face>& faces) {
    using R = Result<BodyScope>;
    if (target.IsNull()) return R::failure(ErrorCode::InvalidInput, "direct edit needs an existing body");
    if (faces.empty()) return R::failure(ErrorCode::InvalidInput, "no faces chosen");
    if (std::string e = detail::checkSolidInput(target, "target body"); !e.empty()) return R::failure(ErrorCode::InvalidInput, e);
    ShapeMap all;
    TopExp::MapShapes(target, TopAbs_FACE, all);
    for (std::size_t i = 0; i < faces.size(); ++i)
        if (faces[i].IsNull() || !all.Contains(faces[i]))
            return R::failure(ErrorCode::InvalidInput, "face #" + std::to_string(i) + " is not a face of the body");
    std::vector<TopoDS_Shape> solids;
    for (TopExp_Explorer ex(target, TopAbs_SOLID); ex.More(); ex.Next()) solids.push_back(ex.Current());
    BodyScope scope;
    scope.compound = target.ShapeType() != TopAbs_SOLID;
    int owner = -1;
    for (std::size_t s = 0; s < solids.size(); ++s) {
        ShapeMap m;
        TopExp::MapShapes(solids[s], TopAbs_FACE, m);
        const bool first = m.Contains(faces[0]);
        for (const auto& f : faces) {
            if (m.Contains(f) != first)
                return R::failure(ErrorCode::InvalidInput, "the faces belong to different bodies");
        }
        if (first) owner = static_cast<int>(s);
    }
    if (owner < 0) return R::failure(ErrorCode::InvalidInput, "the faces belong to no solid");
    scope.body = solids[owner];
    for (std::size_t s = 0; s < solids.size(); ++s)
        if (static_cast<int>(s) != owner) scope.others.push_back(solids[s]);
    return scope;
}

std::optional<gp_Pln> planeOf(const TopoDS_Face& face) {
    try {
        BRepAdaptor_Surface s(face, false);
        if (s.GetType() != GeomAbs_Plane) return std::nullopt;
        return s.Plane();
    } catch (const Standard_Failure&) {
        return std::nullopt;
    }
}

std::optional<gp_Dir> normalOf(const TopoDS_Face& face) {
    auto p = detail::pointInsideFace(face);
    if (!p) return std::nullopt;
    return detail::outwardNormal(face, *p);
}

GeomAbs_SurfaceType typeOf(const TopoDS_Face& face) {
    BRepAdaptor_Surface s(face, false);
    return s.GetType();
}

gp_Pnt centroidOf(const TopoDS_Shape& shape) {
    GProp_GProps g;
    BRepGProp::SurfaceProperties(shape, g);
    return g.CentreOfMass();
}

std::optional<gp_Ax1> axisOf(const TopoDS_Face& face) {
    BRepAdaptor_Surface s(face, false);
    switch (s.GetType()) {
        case GeomAbs_Cylinder: return s.Cylinder().Axis();
        case GeomAbs_Cone: return s.Cone().Axis();
        case GeomAbs_Torus: return s.Torus().Axis();
        default: return std::nullopt;
    }
}

bool sameAxis(const gp_Ax1& a, const gp_Ax1& b, double tol) {
    if (!a.Direction().IsParallel(b.Direction(), 1e-7)) return false;
    const gp_Vec d(a.Location(), b.Location());
    const gp_Vec cross = d.Crossed(gp_Vec(a.Direction()));
    return cross.Magnitude() <= tol;
}

bool sameSurface(const TopoDS_Face& a, const TopoDS_Face& b, double tol) {
    try {
        BRepAdaptor_Surface sa(a, false), sb(b, false);
        if (sa.GetType() != sb.GetType()) return false;
        switch (sa.GetType()) {
            case GeomAbs_Plane: {
                const gp_Pln pa = sa.Plane(), pb = sb.Plane();
                if (!pa.Axis().Direction().IsParallel(pb.Axis().Direction(), 1e-8)) return false;
                return std::abs(gp_Vec(pa.Location(), pb.Location()).Dot(gp_Vec(pa.Axis().Direction()))) <= tol;
            }
            case GeomAbs_Cylinder: {
                const gp_Cylinder ca = sa.Cylinder(), cb = sb.Cylinder();
                return std::abs(ca.Radius() - cb.Radius()) <= tol && sameAxis(ca.Axis(), cb.Axis(), tol);
            }
            case GeomAbs_Cone: {
                const gp_Cone ca = sa.Cone(), cb = sb.Cone();
                return std::abs(ca.SemiAngle() - cb.SemiAngle()) <= 1e-7 && ca.Apex().Distance(cb.Apex()) <= tol &&
                       sameAxis(ca.Axis(), cb.Axis(), tol);
            }
            case GeomAbs_Sphere: {
                const gp_Sphere ca = sa.Sphere(), cb = sb.Sphere();
                return std::abs(ca.Radius() - cb.Radius()) <= tol && ca.Location().Distance(cb.Location()) <= tol;
            }
            case GeomAbs_Torus: {
                const gp_Torus ca = sa.Torus(), cb = sb.Torus();
                return std::abs(ca.MajorRadius() - cb.MajorRadius()) <= tol && std::abs(ca.MinorRadius() - cb.MinorRadius()) <= tol &&
                       ca.Location().Distance(cb.Location()) <= tol && sameAxis(ca.Axis(), cb.Axis(), tol);
            }
            default: return false;
        }
    } catch (const Standard_Failure&) {
        return false;
    }
}

Result<Healed> defeature(const TopoDS_Shape& body, const std::vector<TopoDS_Face>& faces, DirectEditReport* report) {
    using R = Result<Healed>;
    auto listAll = [&] {
        if (report) report->faces.assign(faces.begin(), faces.end());
    };
    try {
        BRepAlgoAPI_Defeaturing d;
        d.SetShape(body);
        for (const auto& f : faces) d.AddFaceToRemove(f);
        d.SetToFillHistory(true);
        d.SetRunParallel(false);
        d.Build();
        if (!d.IsDone() || d.HasErrors() || d.Shape().IsNull()) {
            listAll();
            return R::failure(ErrorCode::OperationFailed, "the faces cannot be removed: defeaturing failed");
        }
        const TopoDS_Shape result = d.Shape();
        History raw = d.History();
        ShapeMap res;
        TopExp::MapShapes(result, res);
        std::vector<TopoDS_Shape> kept;
        for (const auto& f : faces)
            if (res.Contains(f) && (raw.IsNull() || (!raw->IsRemoved(f) && raw->Modified(f).IsEmpty()))) kept.push_back(f);
        if (!kept.empty()) {
            if (report) report->faces = kept;
            return R::failure(ErrorCode::OperationFailed, "the faces cannot be removed: the neighbours do not close the body");
        }
        if (std::string e = detail::checkSolidResult(result); !e.empty()) {
            listAll();
            return R::failure(ErrorCode::OperationFailed, "defeaturing result rejected: " + e);
        }
        if (detail::countSolids(result) != detail::countSolids(body)) {
            listAll();
            return R::failure(ErrorCode::OperationFailed, "defeaturing changed the number of solids");
        }
        Healed out;
        out.shape = result;
        out.history = raw.IsNull() ? detail::newHistory() : detail::normalizeHistory(body, result, raw);
        return out;
    } catch (const Standard_Failure& e) {
        listAll();
        return R::failure(ErrorCode::OperationFailed, occtMessage("defeaturing", e.what()));
    }
}

TopoDS_Face faceAt(const TopoDS_Shape& shape, const gp_Pnt& point) {
    TopoDS_Face best;
    bool bestPlanar = false;
    for (const TopoDS_Face& f : facesOf(shape)) {
        try {
            opencascade::handle<Geom_Surface> surf = BRep_Tool::Surface(f);
            if (surf.IsNull()) continue;
            GeomAPI_ProjectPointOnSurf proj(point, surf);
            if (proj.NbPoints() == 0 || proj.LowerDistance() > 1e-5) continue;
            double u, v;
            proj.LowerDistanceParameters(u, v);
            BRepClass_FaceClassifier fc(f, gp_Pnt2d(u, v), 1e-6);
            if (fc.State() != TopAbs_IN && fc.State() != TopAbs_ON) continue;
            const bool planar = typeOf(f) == GeomAbs_Plane;
            if (best.IsNull() || (planar && !bestPlanar)) {
                best = f;
                bestPlanar = planar;
            }
        } catch (const Standard_Failure&) {
        }
    }
    return best;
}

namespace {

std::vector<TopoDS_Shape> imagesOf(const TopoDS_Shape& s, const History& h, const ShapeMap& res) {
    std::vector<TopoDS_Shape> out;
    const auto& mod = h->Modified(s);
    if (mod.IsEmpty()) {
        if (res.Contains(s)) out.push_back(s);
        return out;
    }
    for (const TopoDS_Shape& m : mod)
        if (res.Contains(m)) out.push_back(m);
    return out;
}

}  // namespace

Result<FeatureResult> finishEdit(const TopoDS_Shape& body, const TopoDS_Shape& result, const History& raw,
                                 const std::vector<TopoDS_Face>& group, const EditCheck& check, DirectEditReport* report,
                                 const char* what) {
    using R = Result<FeatureResult>;
    try {
        const History norm = detail::normalizeHistory(body, result, raw.IsNull() ? detail::newHistory() : raw);
        ShapeMap res;
        TopExp::MapShapes(result, TopAbs_FACE, res);
        ShapeMap resAll;
        TopExp::MapShapes(result, resAll);
        std::vector<TopoDS_Face> offending;
        ShapeMap claimed;
        for (const TopoDS_Face& f : facesOf(body)) {
            if (inList(group, f)) continue;
            auto imgs = imagesOf(f, norm, res);
            if (imgs.size() > 1) {
                // Images that lie on another surface belong to new faces of the edit (a hole wall named after
                // the face it opens on): the face continues as the one on its own surface.
                std::vector<TopoDS_Shape> same;
                for (const auto& i : imgs)
                    if (sameSurface(f, TopoDS::Face(i))) same.push_back(i);
                if (same.size() == 1) imgs = same;
            }
            if (imgs.size() != 1) {
                offending.push_back(f);
                continue;
            }
            claimed.Add(imgs[0]);
        }
        std::vector<TopoDS_Face> unclaimed;
        for (int i = 1; i <= res.Extent(); ++i)
            if (!claimed.Contains(res(i))) unclaimed.push_back(TopoDS::Face(res(i)));
        // Old group face -> new faces.
        std::vector<std::vector<TopoDS_Face>> assigned(group.size());
        std::vector<gp_Pnt> oldCentre;
        for (const auto& f : group) {
            gp_Pnt c = centroidOf(f);
            if (check.motion) c.Transform(*check.motion);
            oldCentre.push_back(c);
        }
        std::vector<TopoDS_Face> unmatched;
        for (const TopoDS_Face& g : unclaimed) {
            const gp_Pnt gc = centroidOf(g);
            int best = -1;
            double bestD = std::numeric_limits<double>::infinity();
            for (std::size_t k = 0; k < group.size(); ++k) {
                if (check.compatible && !check.compatible(group[k], g)) continue;
                const double d = oldCentre[k].Distance(gc);
                if (d < bestD) {
                    bestD = d;
                    best = static_cast<int>(k);
                }
            }
            if (best < 0) unmatched.push_back(g);
            else assigned[best].push_back(g);
        }
        if (check.strict) {
            for (std::size_t k = 0; k < group.size(); ++k)
                if (assigned[k].size() != 1) offending.push_back(group[k]);
            if (!unmatched.empty())
                for (const auto& f : group) addUnique(offending, f);
        }
        if (!offending.empty()) {
            if (report) report->faces.assign(offending.begin(), offending.end());
            return R::failure(ErrorCode::Unsupported, "topology change is not supported for this face");
        }
        // The history without the removal of the group faces: they continue as the new faces.
        History fin = detail::newHistory();
        for (TopAbs_ShapeEnum type : {TopAbs_SOLID, TopAbs_FACE, TopAbs_EDGE, TopAbs_VERTEX}) {
            ShapeMap m;
            TopExp::MapShapes(body, type, m);
            for (int i = 1; i <= m.Extent(); ++i) {
                const TopoDS_Shape& s = m(i);
                if (type == TopAbs_FACE && inList(group, s)) {
                    std::size_t k = 0;
                    while (!group[k].IsSame(s)) ++k;
                    for (const auto& g : assigned[k]) fin->AddModified(s, g);
                    if (assigned[k].empty()) fin->Remove(s);
                    continue;
                }
                for (const TopoDS_Shape& x : norm->Modified(s)) fin->AddModified(s, x);
                for (const TopoDS_Shape& x : norm->Generated(s)) fin->AddGenerated(s, x);
                if (norm->IsRemoved(s)) fin->Remove(s);
            }
        }
        FeatureResult out;
        out.shape = result;
        out.history = fin;
        if (std::string e = detail::checkSolidResult(result); !e.empty())
            return R::failure(ErrorCode::OperationFailed, std::string(what) + " result rejected: " + e);
        return out;
    } catch (const Standard_Failure& e) {
        return R::failure(ErrorCode::OperationFailed, occtMessage(what, e.what()));
    }
}

}  // namespace bendcore::modeling::direct
