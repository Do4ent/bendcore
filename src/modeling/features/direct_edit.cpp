// Direct editing: delete with healing, offset, move and rotate faces, and the re-making of recognised
// elements (docs/modeling/DIRECT_EDIT.md).

#include "direct_edit_internal.hpp"

#include <BOPAlgo_MakerVolume.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepFilletAPI_MakeChamfer.hxx>
#include <BRepLib.hxx>
#include <BRepOffset_MakeOffset.hxx>
#include <BRepGProp.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRep_Tool.hxx>
#include <GProp_GProps.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <gp_Ax2.hxx>

#include <algorithm>
#include <cmath>

namespace bendcore::modeling {

using namespace direct;
using detail::occtMessage;

const char* toString(RecognizedKind kind) noexcept {
    switch (kind) {
        case RecognizedKind::Hole: return "hole";
        case RecognizedKind::Fillet: return "fillet";
        case RecognizedKind::Chamfer: return "chamfer";
        case RecognizedKind::Boss: return "boss";
    }
    return "hole";
}

const char* toString(DimensionKind kind) noexcept { return kind == DimensionKind::Angle ? "angle" : "distance"; }

namespace {

std::vector<TopoDS_Shape> asShapes(const std::vector<TopoDS_Face>& faces) { return {faces.begin(), faces.end()}; }

// Result of an edit of the body of `scope`, put back into the whole target.
Result<FeatureResult> putBack(const BodyScope& scope, Result<FeatureResult> r) {
    if (!r) return r;
    r.value().shape = scope.recompose(r.value().shape);
    return r;
}

double sizeOf(const TopoDS_Shape& s) { return std::max(1.0, detail::boundingDiagonal({s})); }

// A big planar face of `plane` around `centre`.
TopoDS_Face bigPlaneFace(const gp_Pln& plane, const gp_Pnt& centre, double half) {
    const gp_Vec v(plane.Location(), centre);
    const gp_Pnt foot = plane.Location().Translated(v - gp_Vec(plane.Axis().Direction()) * v.Dot(gp_Vec(plane.Axis().Direction())));
    gp_Pln p(gp_Ax3(foot, plane.Axis().Direction(), plane.XAxis().Direction()));
    return BRepBuilderAPI_MakeFace(p, -half, half, -half, half).Face();
}

bool allFacesOnOnePlane(const std::vector<TopoDS_Face>& faces, gp_Pln& plane, gp_Dir& outward) {
    auto p0 = planeOf(faces[0]);
    auto n0 = normalOf(faces[0]);
    if (!p0 || !n0) return false;
    plane = *p0;
    outward = *n0;
    for (std::size_t i = 1; i < faces.size(); ++i) {
        auto p = planeOf(faces[i]);
        auto n = normalOf(faces[i]);
        if (!p || !n) return false;
        if (!sameSurface(faces[0], faces[i])) return false;
        if (n->Dot(outward) < 0.5) return false;
    }
    return true;
}

// Solids of a compound (a shape holding a single solid: the solid).
std::vector<TopoDS_Shape> solidsIn(const TopoDS_Shape& s) {
    std::vector<TopoDS_Shape> out;
    for (TopExp_Explorer ex(s, TopAbs_SOLID); ex.More(); ex.Next()) out.push_back(ex.Current());
    return out;
}

double volumeSum(const TopoDS_Shape& s) { return detail::volumeOf(s); }

// Move of planar faces of one plane: the region between the old and the new plane, bounded by the extended
// neighbours, is added to the body or cut from it.
Result<FeatureResult> moveCoplanar(const TopoDS_Shape& body, const std::vector<TopoDS_Face>& group, const gp_Pln& plane,
                                   const gp_Dir& outward, const gp_Trsf& motion, DirectEditReport* report) {
    using R = Result<FeatureResult>;
    const EdgeFaces map = edgeFaces(body);
    const auto neighbours = neighboursOf(map, group);
    if (neighbours.empty()) return R::failure(ErrorCode::InvalidInput, "the faces have no neighbours");
    for (const auto& n : neighbours) {
        if (typeOf(n) == GeomAbs_Plane && sameSurface(n, group[0])) {
            if (report) report->faces = {n};
            return R::failure(ErrorCode::Unsupported, "a neighbour lies in the plane of the faces: choose it too");
        }
    }
    const double scale = sizeOf(body);
    Bnd_Box box;
    BRepBndLib::Add(body, box);
    double x0, y0, z0, x1, y1, z1;
    box.Get(x0, y0, z0, x1, y1, z1);
    double shift = 0.0;
    for (const gp_Pnt& c : {gp_Pnt(x0, y0, z0), gp_Pnt(x1, y1, z1), gp_Pnt(x0, y1, z0), gp_Pnt(x1, y0, z1)})
        shift = std::max(shift, c.Distance(c.Transformed(motion)));
    const double half = 2.0 * (scale + shift) + 1.0;
    NCollection_List<TopoDS_Shape> args;
    for (const auto& n : neighbours) {
        TopoDS_Face ext;
        try {
            BRepLib::ExtendFace(n, half, true, true, true, true, ext);
        } catch (const Standard_Failure&) {
        }
        if (ext.IsNull()) {
            if (report) report->faces = {n};
            return R::failure(ErrorCode::Unsupported, "a neighbour face cannot be extended");
        }
        args.Append(ext);
    }
    for (const auto& f : group) args.Append(f);
    const gp_Pln moved = plane.Transformed(motion);
    args.Append(bigPlaneFace(moved, centroidOf(group[0]).Transformed(motion), half));
    BOPAlgo_MakerVolume mv;
    mv.SetArguments(args);
    mv.SetIntersect(true);
    mv.SetAvoidInternalShapes(true);
    mv.SetFuzzyValue(1e-7);
    mv.Perform();
    if (mv.HasErrors() || mv.Shape().IsNull()) return R::failure(ErrorCode::OperationFailed, "the region between the old and the new face was not built");
    std::vector<TopoDS_Shape> add, cut;
    for (const TopoDS_Shape& s : solidsIn(mv.Shape())) {
        GProp_GProps g;
        BRepGProp::VolumeProperties(s, g);
        if (!(g.Mass() > 1e-9 * scale * scale * scale)) continue;
        const double side = gp_Vec(plane.Location(), g.CentreOfMass()).Dot(gp_Vec(outward));
        (side > 0 ? add : cut).push_back(s);
    }
    if (add.empty() && cut.empty()) return R::failure(ErrorCode::OperationFailed, "the move encloses no volume");
    TopoDS_Shape shape = body;
    History raw = detail::newHistory();
    if (!add.empty()) {
        auto step = detail::booleanWithHistory(kernel::BooleanType::Fuse, {shape}, add, true, false);
        if (!step) return R::failure(step.error().code, "move of a face: " + step.error().message);
        shape = step.value().shape;
        detail::mergeInto(raw, step.value().history);
    }
    if (!cut.empty()) {
        auto step = detail::booleanWithHistory(kernel::BooleanType::Cut, {shape}, cut, true, false);
        if (!step) return R::failure(step.error().code, "move of a face: " + step.error().message);
        shape = step.value().shape;
        detail::mergeInto(raw, step.value().history);
    }
    EditCheck check;
    check.motion = &motion;
    check.strict = true;
    check.compatible = [&](const TopoDS_Face&, const TopoDS_Face& n) {
        auto p = planeOf(n);
        return p && p->Axis().Direction().IsParallel(moved.Axis().Direction(), 1e-7) &&
               std::abs(gp_Vec(moved.Location(), p->Location()).Dot(gp_Vec(moved.Axis().Direction()))) < 1e-6;
    };
    return finishEdit(body, shape, raw, group, check, report, "move of a face");
}

// Move of any faces: they are removed by defeaturing, the removed volume is moved with them.
Result<FeatureResult> moveByFeature(const TopoDS_Shape& body, const std::vector<TopoDS_Face>& group, const gp_Trsf& motion,
                                    DirectEditReport* report) {
    using R = Result<FeatureResult>;
    auto healed = defeature(body, group, report);
    if (!healed) return R::failure(healed.error().code, "move of faces: " + healed.error().message);
    const double v0 = volumeSum(body), v1 = volumeSum(healed.value().shape);
    const double eps = 1e-9 * std::max(1.0, v0);
    if (std::abs(v1 - v0) <= eps) return R::failure(ErrorCode::OperationFailed, "the faces enclose no volume to move");
    const bool pocket = v1 > v0;
    kernel::BooleanOptions opt;
    auto vol = pocket ? kernel::booleanOp(kernel::BooleanType::Cut, healed.value().shape, body, opt)
                      : kernel::booleanOp(kernel::BooleanType::Cut, body, healed.value().shape, opt);
    if (!vol) return R::failure(vol.error().code, "move of faces: " + vol.error().message);
    auto copy = detail::transformCopy(vol.value().shape, motion);
    if (!copy) return R::failure(copy.error().code, copy.error().message);
    auto step = detail::booleanWithHistory(pocket ? kernel::BooleanType::Cut : kernel::BooleanType::Fuse,
                                           {healed.value().shape}, {copy.value().shape}, true, false);
    if (!step) return R::failure(step.error().code, "move of faces: " + step.error().message);
    History raw = detail::copyHistory(healed.value().history);
    detail::mergeInto(raw, step.value().history);
    EditCheck check;
    check.motion = &motion;
    check.strict = true;
    check.compatible = [&](const TopoDS_Face& o, const TopoDS_Face& n) {
        auto t = detail::transformCopy(o, motion);
        return t && sameSurface(TopoDS::Face(t.value().shape), n);
    };
    return finishEdit(body, step.value().shape, raw, group, check, report, "move of faces");
}

bool motionIsIdentity(const gp_Trsf& t, double scale) {
    const gp_Pnt a(0, 0, 0), b(scale, 0, 0), c(0, scale, 0), d(0, 0, scale);
    for (const gp_Pnt& p : {a, b, c, d})
        if (p.Distance(p.Transformed(t)) > 1e-9 * std::max(1.0, scale)) return false;
    return true;
}

}  // namespace

Result<FeatureResult> deleteFacesHeal(const TopoDS_Shape& target, const std::vector<TopoDS_Face>& faces,
                                      DirectEditReport* report) {
    auto scope = scopeOf(target, faces);
    if (!scope) return scope.error();
    auto healed = defeature(scope.value().body, faces, report);
    if (!healed) return healed.error();
    FeatureResult out;
    out.shape = scope.value().recompose(healed.value().shape);
    out.history = healed.value().history;
    return out;
}

Result<FeatureResult> offsetFaces(const TopoDS_Shape& target, const std::vector<TopoDS_Face>& faces, double distance,
                                  DirectEditReport* report) {
    if (!std::isfinite(distance) || std::abs(distance) < 1e-9) return Error{ErrorCode::InvalidInput, "the offset distance must be a non-zero number"};
    auto scope = scopeOf(target, faces);
    if (!scope) return scope.error();
    const TopoDS_Shape& body = scope.value().body;
    try {
        BRepOffset_MakeOffset mk;
        mk.Initialize(body, 0.0, 1e-6, BRepOffset_Skin, true, false, GeomAbs_Intersection, false);
        for (const auto& f : faces) mk.SetOffsetOnFace(f, distance);
        mk.MakeOffsetShape();
        if (!mk.IsDone() || mk.Shape().IsNull()) {
            if (report) report->faces = asShapes(faces);
            return Error{ErrorCode::OperationFailed, "the faces cannot be offset by this distance"};
        }
        if (std::string e = detail::checkSolidResult(mk.Shape()); !e.empty()) {
            if (report) report->faces = asShapes(faces);
            return Error{ErrorCode::OperationFailed, "offset result rejected: " + e};
        }
        FeatureResult out;
        out.shape = scope.value().recompose(mk.Shape());
        out.history = detail::algoHistory(body, mk);
        if (facesOf(mk.Shape()).size() != facesOf(body).size())
            out.warnings.push_back("the number of faces changed after the offset");
        return out;
    } catch (const Standard_Failure& e) {
        if (report) report->faces = asShapes(faces);
        return Error{ErrorCode::OperationFailed, occtMessage("offset of faces", e.what())};
    }
}

Result<FeatureResult> moveFaces(const TopoDS_Shape& target, const std::vector<TopoDS_Face>& faces, const gp_Trsf& motion,
                                DirectEditReport* report) {
    auto scope = scopeOf(target, faces);
    if (!scope) return scope.error();
    const TopoDS_Shape& body = scope.value().body;
    if (motionIsIdentity(motion, sizeOf(body))) return Error{ErrorCode::InvalidInput, "the motion does nothing"};
    try {
        gp_Pln plane;
        gp_Dir outward;
        if (allFacesOnOnePlane(faces, plane, outward))
            return putBack(scope.value(), moveCoplanar(body, faces, plane, outward, motion, report));
        return putBack(scope.value(), moveByFeature(body, faces, motion, report));
    } catch (const Standard_Failure& e) {
        if (report) report->faces = asShapes(faces);
        return Error{ErrorCode::OperationFailed, occtMessage("move of faces", e.what())};
    }
}

// ---------------------------------------------------------------- recognised elements

namespace {

// New sharp edges of the healed body: edges shared by the images of two neighbours of the blend that were
// not adjacent before.
std::vector<TopoDS_Shape> restoredEdges(const TopoDS_Shape& body, const Healed& healed, const std::vector<TopoDS_Face>& group) {
    const EdgeFaces before = edgeFaces(body);
    const auto neighbours = neighboursOf(before, group);
    ShapeMap healedFaces;
    TopExp::MapShapes(healed.shape, TopAbs_FACE, healedFaces);
    std::vector<std::pair<TopoDS_Face, TopoDS_Face>> images;  // image in the healed body, neighbour
    for (const auto& n : neighbours) {
        std::vector<TopoDS_Shape> imgs;
        const auto& mod = healed.history->Modified(n);
        if (mod.IsEmpty()) {
            if (healedFaces.Contains(n)) imgs.push_back(n);
        } else {
            for (const auto& m : mod)
                if (healedFaces.Contains(m)) imgs.push_back(m);
        }
        for (const auto& i : imgs) images.push_back({TopoDS::Face(i), n});
    }
    auto adjacentBefore = [&](const TopoDS_Face& a, const TopoDS_Face& b) {
        for (TopExp_Explorer ex(a, TopAbs_EDGE); ex.More(); ex.Next())
            if (before.Contains(ex.Current()))
                for (const auto& f : before.FindFromKey(ex.Current()))
                    if (f.IsSame(b)) return true;
        return false;
    };
    const EdgeFaces after = edgeFaces(healed.shape);
    std::vector<TopoDS_Shape> edges;
    ShapeMap seen;
    for (int i = 1; i <= after.Extent(); ++i) {
        const TopoDS_Shape& e = after.FindKey(i);
        const auto& fl = after.FindFromIndex(i);
        if (fl.Extent() != 2 || BRep_Tool::Degenerated(TopoDS::Edge(e))) continue;
        TopoDS_Face fa = TopoDS::Face(fl.First()), fb = TopoDS::Face(fl.Last());
        const TopoDS_Face* na = nullptr;
        const TopoDS_Face* nb = nullptr;
        for (const auto& [img, n] : images) {
            if (img.IsSame(fa)) na = &n;
            if (img.IsSame(fb)) nb = &n;
        }
        if (!na || !nb || na->IsSame(*nb) || adjacentBefore(*na, *nb)) continue;
        if (seen.Add(e)) edges.push_back(e);
    }
    return edges;
}

bool sameType(const TopoDS_Face& a, const TopoDS_Face& b) { return typeOf(a) == typeOf(b); }

// Combines the history body -> healed with the history healed -> result.
History chain(const Healed& healed, const History& step) {
    History h = detail::copyHistory(healed.history);
    if (!step.IsNull()) detail::mergeInto(h, step);
    return h;
}

Result<FeatureResult> remakeBlend(const TopoDS_Shape& target, const std::vector<TopoDS_Face>& faces, RecognizedKind kind,
                                  const std::function<Result<FeatureResult>(const TopoDS_Shape&, const std::vector<TopoDS_Shape>&)>& make,
                                  DirectEditReport* report) {
    using R = Result<FeatureResult>;
    auto scope = scopeOf(target, faces);
    if (!scope) return scope.error();
    const TopoDS_Shape& body = scope.value().body;
    auto element = recognizedElementOf(body, faces, kind);
    if (!element) {
        if (report) report->faces = asShapes(faces);
        return R::failure(ErrorCode::InvalidInput, std::string("the faces are not a recognised ") + toString(kind));
    }
    auto healed = defeature(body, element->faces, report);
    if (!healed) return healed.error();
    const auto edges = restoredEdges(body, healed.value(), element->faces);
    if (edges.empty()) {
        if (report) report->faces = asShapes(element->faces);
        return R::failure(ErrorCode::OperationFailed, std::string("the sharp edge of the ") + toString(kind) + " was not restored");
    }
    auto made = make(healed.value().shape, edges);
    if (!made) {
        if (report) report->faces = asShapes(element->faces);
        return made.error();
    }
    EditCheck check;
    check.compatible = sameType;
    auto fin = finishEdit(body, made.value().shape, chain(healed.value(), made.value().history), element->faces, check, report,
                          "direct edit");
    return putBack(scope.value(), std::move(fin));
}

}  // namespace

Result<FeatureResult> changeFilletRadius(const TopoDS_Shape& target, const std::vector<TopoDS_Face>& faces, double radius,
                                         DirectEditReport* report) {
    if (!std::isfinite(radius) || radius <= 0.0) return Error{ErrorCode::InvalidInput, "the fillet radius must be positive"};
    return remakeBlend(target, faces, RecognizedKind::Fillet,
                       [&](const TopoDS_Shape& healed, const std::vector<TopoDS_Shape>& edges) { return fillet(healed, edges, radius); },
                       report);
}

Result<FeatureResult> changeChamfer(const TopoDS_Shape& target, const std::vector<TopoDS_Face>& faces, double distance1,
                                    double distance2, DirectEditReport* report) {
    if (!std::isfinite(distance1) || distance1 <= 0.0 || !std::isfinite(distance2) || distance2 < 0.0)
        return Error{ErrorCode::InvalidInput, "the chamfer distances must be positive"};
    return remakeBlend(
        target, faces, RecognizedKind::Chamfer,
        [&](const TopoDS_Shape& healed, const std::vector<TopoDS_Shape>& edges) -> Result<FeatureResult> {
            ChamferParams p;
            p.distance = distance1;
            if (distance2 > 0.0 && std::abs(distance2 - distance1) > 1e-12) {
                p.type = ChamferType::TwoDistances;
                p.distance2 = distance2;
            }
            return chamfer(healed, edges, p);
        },
        report);
}

Result<FeatureResult> editHole(const TopoDS_Shape& target, const std::vector<TopoDS_Face>& faces, double diameter,
                               double depth, bool through, DirectEditReport* report) {
    using R = Result<FeatureResult>;
    if (!std::isfinite(diameter) || diameter <= 0.0) return R::failure(ErrorCode::InvalidInput, "the hole diameter must be positive");
    if (!through && (!std::isfinite(depth) || depth <= 0.0)) return R::failure(ErrorCode::InvalidInput, "the hole depth must be positive");
    auto scope = scopeOf(target, faces);
    if (!scope) return scope.error();
    const TopoDS_Shape& body = scope.value().body;
    auto element = recognizedElementOf(body, faces, RecognizedKind::Hole);
    if (!element) {
        if (report) report->faces = asShapes(faces);
        return R::failure(ErrorCode::InvalidInput, "the faces are not a recognised hole");
    }
    auto healed = defeature(body, element->faces, report);
    if (!healed) return healed.error();
    const TopoDS_Face entry = faceAt(healed.value().shape, element->origin);
    if (entry.IsNull() || !planeOf(entry)) {
        if (report) report->faces = asShapes(element->faces);
        return R::failure(ErrorCode::Unsupported, "the hole does not open on a planar face");
    }
    HoleParams hp;
    hp.diameter = diameter;
    hp.depth = through ? 1.0 : depth;
    hp.end = through ? HoleEnd::Through : HoleEnd::Blind;
    hp.drillPoint = element->bottom == HoleBottom::Cone;
    auto made = hole(healed.value().shape, entry, element->origin, hp, element->direction);
    if (!made) return R::failure(made.error().code, "hole: " + made.error().message);
    EditCheck check;
    check.compatible = sameType;
    auto fin = finishEdit(body, made.value().shape, chain(healed.value(), made.value().history), element->faces, check, report, "hole");
    return putBack(scope.value(), std::move(fin));
}

Result<FeatureResult> editBoss(const TopoDS_Shape& target, const std::vector<TopoDS_Face>& faces, double diameter,
                               double height, DirectEditReport* report) {
    using R = Result<FeatureResult>;
    if (!std::isfinite(diameter) || diameter <= 0.0 || !std::isfinite(height) || height <= 0.0)
        return R::failure(ErrorCode::InvalidInput, "the boss diameter and height must be positive");
    auto scope = scopeOf(target, faces);
    if (!scope) return scope.error();
    const TopoDS_Shape& body = scope.value().body;
    auto element = recognizedElementOf(body, faces, RecognizedKind::Boss);
    if (!element) {
        if (report) report->faces = asShapes(faces);
        return R::failure(ErrorCode::InvalidInput, "the faces are not a recognised boss");
    }
    auto healed = defeature(body, element->faces, report);
    if (!healed) return healed.error();
    try {
        BRepPrimAPI_MakeCylinder cyl(gp_Ax2(element->origin, element->direction), diameter / 2.0, height);
        auto step = detail::booleanWithHistory(kernel::BooleanType::Fuse, {healed.value().shape}, {cyl.Shape()}, true, false);
        if (!step) return R::failure(step.error().code, "boss: " + step.error().message);
        EditCheck check;
        check.compatible = sameType;
        auto fin = finishEdit(body, step.value().shape, chain(healed.value(), step.value().history), element->faces, check, report, "boss");
        return putBack(scope.value(), std::move(fin));
    } catch (const Standard_Failure& e) {
        return R::failure(ErrorCode::OperationFailed, occtMessage("boss", e.what()));
    }
}

}  // namespace bendcore::modeling
