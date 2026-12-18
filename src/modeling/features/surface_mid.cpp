// Surface modelling, part 2 (B4b): the mid surface of thin walls, found automatically or from chosen pairs of
// faces (docs/modeling/SURFACES.md).

#include "surface_common.hpp"

#include <BRepAlgoAPI_Common.hxx>
#include <BRepBuilderAPI_Sewing.hxx>
#include <BRepClass3d_SolidClassifier.hxx>
#include <BRepClass_FaceClassifier.hxx>
#include <BRepGProp.hxx>
#include <BRep_Tool.hxx>
#include <GProp_GProps.hxx>
#include <GeomAPI_ProjectPointOnSurf.hxx>
#include <GeomLProp_SLProps.hxx>
#include <Geom_Surface.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopoDS.hxx>

#include <algorithm>
#include <cmath>

namespace bendcore::modeling {

using namespace detail;

namespace {

struct OffsetRelation {
    double thickness = 0.0;
    gp_Pnt middle;  // a point half way between the faces
};

// `a` and `b` are offsets of each other with `b` against the outward normal of `a` and the normals opposite:
// the distance from the samples of `a` to the surface of `b` is one number along the normal, and the
// projection lands inside `b` for at least one sample.
std::optional<OffsetRelation> offsetRelation(const TopoDS_Face& a, const TopoDS_Face& b) {
    try {
        const opencascade::handle<Geom_Surface> surfB = BRep_Tool::Surface(b);
        if (surfB.IsNull()) return std::nullopt;
        const std::vector<gp_Pnt> samples = pointsInsideFace(a, 64);
        if (samples.empty()) return std::nullopt;
        OffsetRelation rel;
        bool first = true;
        int inside = 0;
        for (const gp_Pnt& p : samples) {
            const auto na = outwardNormal(a, p);
            if (!na) return std::nullopt;
            GeomAPI_ProjectPointOnSurf proj(p, surfB);
            if (proj.NbPoints() == 0) return std::nullopt;
            double u, v;
            proj.LowerDistanceParameters(u, v);
            const gp_Pnt q = proj.NearestPoint();
            const gp_Vec delta(p, q);
            const double d = delta.Magnitude();
            if (d < 1e-7) return std::nullopt;
            if ((delta.Normalized() + gp_Vec(*na)).Magnitude() > 1e-4) return std::nullopt;
            GeomLProp_SLProps props(surfB, u, v, 1, 1e-9);
            if (!props.IsNormalDefined()) return std::nullopt;
            gp_Dir nb = props.Normal();
            if (b.Orientation() == TopAbs_REVERSED) nb.Reverse();
            if (na->Dot(nb) > -1.0 + 1e-4) return std::nullopt;
            if (first) {
                rel.thickness = d;
                rel.middle = gp_Pnt(p.XYZ() + delta.XYZ() * 0.5);
                first = false;
            } else if (std::abs(d - rel.thickness) > 1e-6 * std::max(1.0, rel.thickness)) {
                return std::nullopt;
            }
            BRepClass_FaceClassifier fc(b, gp_Pnt2d(u, v), 1e-7);
            if (fc.State() == TopAbs_IN || fc.State() == TopAbs_ON) ++inside;
        }
        if (inside == 0) return std::nullopt;
        return rel;
    } catch (const Standard_Failure&) {
        return std::nullopt;
    }
}

bool materialAt(const TopoDS_Shape& solid, const gp_Pnt& p) {
    BRepClass3d_SolidClassifier cls(solid, p, 1e-7);
    return cls.State() == TopAbs_IN;
}

// Relation of a pair of faces of one solid in either order.
std::optional<std::pair<OffsetRelation, bool>> pairRelation(const TopoDS_Shape& solid, const TopoDS_Face& a, const TopoDS_Face& b) {
    if (auto r = offsetRelation(a, b); r && materialAt(solid, r->middle)) return std::make_pair(*r, false);
    if (auto r = offsetRelation(b, a); r && materialAt(solid, r->middle)) return std::make_pair(*r, true);
    return std::nullopt;
}

}  // namespace

Result<std::vector<MidPair>> findMidSurfacePairs(const TopoDS_Shape& target, const std::vector<TopoDS_Shape>& bodies, double threshold) {
    using R = Result<std::vector<MidPair>>;
    if (!(std::isfinite(threshold) && threshold > 0.0)) return R::failure(ErrorCode::InvalidInput, "the thickness threshold must be positive");
    const PartBodies pb = partBodiesOf(target);
    std::vector<TopoDS_Shape> solids;
    if (bodies.empty()) {
        solids = pb.solids;
    } else {
        for (const auto& b : bodies) {
            if (!indexIn(pb.solids, b)) return R::failure(ErrorCode::InvalidInput, "a chosen body is not a solid of the part");
            if (!indexIn(solids, b)) solids.push_back(b);
        }
    }
    if (solids.empty()) return R::failure(ErrorCode::InvalidInput, "mid surface needs a solid body");
    try {
        std::vector<MidPair> found;
        for (const auto& solid : solids) {
            const std::vector<TopoDS_Face> faces = uniqueFacesOf(solid);
            std::vector<MidPair> candidates;
            for (std::size_t i = 0; i < faces.size(); ++i)
                for (std::size_t j = i + 1; j < faces.size(); ++j) {
                    const auto rel = pairRelation(solid, faces[i], faces[j]);
                    if (!rel || rel->first.thickness > threshold) continue;
                    candidates.push_back(MidPair{faces[i], faces[j], rel->first.thickness});
                }
            // The thinnest pairs first; a face belongs to one pair.
            std::stable_sort(candidates.begin(), candidates.end(), [](const MidPair& a, const MidPair& b) { return a.thickness < b.thickness; });
            std::vector<TopoDS_Face> used;
            auto isUsed = [&](const TopoDS_Face& f) {
                return std::any_of(used.begin(), used.end(), [&](const TopoDS_Face& u) { return u.IsSame(f); });
            };
            for (const MidPair& c : candidates) {
                if (isUsed(c.first) || isUsed(c.second)) continue;
                used.push_back(c.first);
                used.push_back(c.second);
                found.push_back(c);
            }
        }
        return found;
    } catch (const Standard_Failure& e) {
        return R::failure(ErrorCode::OperationFailed, occtMessage("mid surface search", e.what()));
    }
}

Result<FeatureResult> midSurface(const TopoDS_Shape& target, const std::vector<std::pair<TopoDS_Face, TopoDS_Face>>& pairs, FaceReport* report) {
    if (pairs.empty()) return Error{ErrorCode::InvalidInput, "mid surface needs at least one pair of faces"};
    const PartBodies pb = partBodiesOf(target);
    try {
        std::vector<TopoDS_Face> mids;
        std::vector<std::pair<TopoDS_Face, TopoDS_Face>> sources;
        for (const auto& [a, b] : pairs) {
            auto fail = [&](const char* message) {
                if (report) report->faces = {a, b};
                return Error{ErrorCode::InvalidInput, message};
            };
            const TopoDS_Shape* owner = nullptr;
            for (const auto& s : pb.solids)
                if (containsSubShape(s, a) && containsSubShape(s, b)) {
                    owner = &s;
                    break;
                }
            if (!owner) return fail("mid surface: the two faces of a pair must belong to one solid");
            const auto rel = pairRelation(*owner, a, b);
            if (!rel) return fail("mid surface: the faces are not parallel offsets of each other with material between them");
            const TopoDS_Face& from = rel->second ? b : a;
            const TopoDS_Face& to = rel->second ? a : b;
            const double half = 0.5 * rel->first.thickness;
            auto midFrom = offsetFace(from, TopoDS::Face(from.Oriented(TopAbs_FORWARD)), -half);
            if (!midFrom) return Error{midFrom.error().code, "mid surface: " + midFrom.error().message};
            auto midTo = offsetFace(to, TopoDS::Face(to.Oriented(TopAbs_FORWARD)), -half);
            if (!midTo) return Error{midTo.error().code, "mid surface: " + midTo.error().message};
            // Where both faces overlap: the common part of the two mid faces; coincident faces of equal area and place
            // (a boolean on identical periodic faces finds nothing) overlap entirely.
            const double fuzz = 1e-6 * std::max(1.0, boundingDiagonal({midFrom.value()}));
            std::vector<TopoDS_Face> parts;
            for (double fuzzy : {0.0, fuzz}) {
                BRepAlgoAPI_Common common;
                ShapeList args, tools;
                args.Append(midFrom.value());
                tools.Append(midTo.value());
                common.SetArguments(args);
                common.SetTools(tools);
                common.SetFuzzyValue(fuzzy);
                common.Build();
                if (!common.IsDone() || common.HasErrors()) continue;
                parts = uniqueFacesOf(common.Shape());
                if (!parts.empty()) break;
            }
            if (parts.empty()) {
                GProp_GProps gf, gt;
                BRepGProp::SurfaceProperties(midFrom.value(), gf);
                BRepGProp::SurfaceProperties(midTo.value(), gt);
                if (std::abs(gf.Mass() - gt.Mass()) <= 1e-6 * gf.Mass() && gf.CentreOfMass().Distance(gt.CentreOfMass()) <= fuzz * 10)
                    parts.push_back(midFrom.value());
            }
            if (parts.empty()) return fail("mid surface: the faces of a pair do not overlap");
            for (const TopoDS_Face& f : parts) {
                GProp_GProps gp;
                BRepGProp::SurfaceProperties(f, gp);
                if (gp.Mass() < 1e-9) return fail("mid surface: the faces of a pair do not overlap");
                mids.push_back(f);
                sources.emplace_back(a, b);
            }
        }
        const double diag = std::max(1.0, boundingDiagonal(std::vector<TopoDS_Shape>(mids.begin(), mids.end())));
        BRepBuilderAPI_Sewing sew(1e-6 * diag);
        for (const auto& f : mids) sew.Add(f);
        sew.Perform();
        const TopoDS_Shape sewn = sew.SewedShape();
        auto bodies = checkedBodies(sewn, "mid surface");
        if (!bodies) return bodies.error();
        FeatureResult out = partResult(target, {}, bodies.value(), newHistory());
        ShapeMap resMap;
        TopExp::MapShapes(sewn, resMap);
        for (std::size_t i = 0; i < mids.size(); ++i) {
            TopoDS_Shape img = mids[i];
            if (sew.IsModified(img)) img = sew.Modified(img);
            if (!resMap.Contains(img)) continue;
            out.history->AddGenerated(sources[i].first, img);
            out.history->AddGenerated(sources[i].second, img);
            out.roles.emplace_back(img, "Mid" + std::to_string(i + 1));
        }
        return out;
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("mid surface", e.what())};
    }
}

}  // namespace bendcore::modeling
