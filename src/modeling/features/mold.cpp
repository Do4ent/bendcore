// Injection moulds (PART_LEVEL2_PLAN D1, docs/modeling/MOLDS.md): shrinkage, parting line, parting surface,
// split of the blank into the matrix and the punch, check before the split.

#include "surface_common.hpp"

#include <bendcore/kernel/shape.hpp>
#include <bendcore/modeling/mold.hpp>

#include <BRepAdaptor_Curve.hxx>
#include <BRepAlgoAPI_Common.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepAlgoAPI_Splitter.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_Copy.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepClass_FaceClassifier.hxx>
#include <BRepGProp.hxx>
#include <BRepOffsetAPI_MakeOffset.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <ShapeAnalysis_FreeBounds.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_HSequenceOfShape.hxx>
#include <TopTools_IndexedDataMapOfShapeListOfShape.hxx>
#include <TopoDS.hxx>
#include <gp_Ax3.hxx>
#include <gp_Pln.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>

#include <algorithm>
#include <cmath>
#include <set>

namespace bendcore::modeling {

using namespace detail;

const char* toString(PartingVertical v) noexcept {
    switch (v) {
        case PartingVertical::Both: return "both";
        case PartingVertical::Lower: return "lower";
        case PartingVertical::Upper: return "upper";
        case PartingVertical::None: return "none";
    }
    return "both";
}

namespace {


bool finite(double v) { return std::isfinite(v); }

analysis::Vec3 vec3(const gp_Dir& d) { return {d.X(), d.Y(), d.Z()}; }

double scaleOf(const TopoDS_Shape& s) { return std::max(1.0, boundingDiagonal({s})); }

double accurateVolume(const TopoDS_Shape& s) {
    GProp_GProps p;
    BRepGProp::VolumeProperties(s, p, 1e-9, false, false);
    return p.Mass();
}

double accurateArea(const TopoDS_Shape& s) {
    GProp_GProps p;
    BRepGProp::SurfaceProperties(s, p, 1e-9, false);
    return p.Mass();
}

// Solids of a shape (a compound is entered), each once.
std::vector<TopoDS_Shape> solidsIn(const TopoDS_Shape& s) {
    std::vector<TopoDS_Shape> out;
    if (s.IsNull()) return out;
    for (TopExp_Explorer ex(s, TopAbs_SOLID); ex.More(); ex.Next())
        if (!indexIn(out, ex.Current())) out.push_back(ex.Current());
    return out;
}

double volumeOfAll(const std::vector<TopoDS_Shape>& solids) {
    double v = 0.0;
    for (const auto& s : solids) v += accurateVolume(s);
    return v;
}

}  // namespace

// ---------------------------------------------------------------------------------------- shrinkage

Result<std::array<double, 3>> shrinkFactors(const MoldShrink& s) {
    using R = Result<std::array<double, 3>>;
    const std::array<double, 3> pct = s.perAxis ? std::array<double, 3>{s.x, s.y, s.z} : std::array<double, 3>{s.all, s.all, s.all};
    std::array<double, 3> k{};
    for (std::size_t i = 0; i < 3; ++i) {
        if (!finite(pct[i]) || std::abs(pct[i]) > kMaxMoldShrinkPercent)
            return R::failure(ErrorCode::InvalidInput, "the shrinkage must be a number between -50 and 50 percent");
        k[i] = 1.0 + pct[i] / 100.0;
    }
    return k;
}

Result<FeatureResult> moldScale(const TopoDS_Shape& part, const MoldShrink& shrink, const gp_Pnt& center) {
    const PartBodies pb = partBodiesOf(part);
    if (pb.solids.empty()) return Error{ErrorCode::InvalidInput, "the shrinkage needs a solid body"};
    if (!pb.surfaces.empty())
        return Error{ErrorCode::InvalidInput, "the part holds surface bodies: apply the shrinkage before they are made"};
    auto k = shrinkFactors(shrink);
    if (!k) return k.error();
    if (std::abs(k.value()[0] - 1.0) < 1e-12 && std::abs(k.value()[1] - 1.0) < 1e-12 && std::abs(k.value()[2] - 1.0) < 1e-12)
        return Error{ErrorCode::InvalidInput, "the shrinkage is zero: nothing changes"};
    return scaleBodies(part, pb.solids, k.value()[0], k.value()[1], k.value()[2], center, false);
}

// ------------------------------------------------------------------------------------- parting line

namespace {

enum class Sign { Minus = -1, Neutral = 0, Plus = 1, Mixed = 2 };

Sign signOf(const analysis::DraftFace& f, double vertical) {
    if (f.minAngle >= -vertical && f.maxAngle <= vertical) return Sign::Neutral;
    if (f.minAngle >= -vertical) return Sign::Plus;
    if (f.maxAngle <= vertical) return Sign::Minus;
    return Sign::Mixed;
}

}  // namespace

Result<PartingLineResult> findPartingLine(const TopoDS_Shape& part, const PartingLineParams& p) {
    using R = Result<PartingLineResult>;
    const TopoDS_Shape solids = solidsOnlyShape(part);
    if (solids.IsNull()) return R::failure(ErrorCode::InvalidInput, "the parting line needs a solid body");
    if (!finite(p.verticalToleranceDeg) || p.verticalToleranceDeg < 0.0 || p.verticalToleranceDeg >= 45.0)
        return R::failure(ErrorCode::InvalidInput, "the vertical tolerance must be between 0 and 45 degrees");
    try {
        analysis::DraftParams dp;
        dp.pull = vec3(p.pull);
        dp.verticalToleranceDeg = p.verticalToleranceDeg;
        auto draft = analysis::analyzeDraft(solids, dp);
        if (!draft) return R::failure(draft.error().code, "parting line: " + draft.error().message);
        auto topo = kernel::TopologyIndex::build(kernel::Shape(solids));
        if (!topo) return R::failure(topo.error().code, topo.error().message);
        std::vector<Sign> sign(topo.value().faces().size(), Sign::Neutral);
        for (const auto& f : draft.value().faces)
            if (f.face < sign.size()) sign[f.face] = signOf(f, p.verticalToleranceDeg);

        PartingLineResult out;
        std::vector<bool> straddle(sign.size(), false);
        TopTools_IndexedDataMapOfShapeListOfShape ancestors;
        TopExp::MapShapesAndAncestors(solids, TopAbs_EDGE, TopAbs_FACE, ancestors);
        for (int i = 1; i <= ancestors.Extent(); ++i) {
            const TopoDS_Edge edge = TopoDS::Edge(ancestors.FindKey(i));
            if (BRep_Tool::Degenerated(edge)) continue;
            std::vector<std::uint32_t> faces;
            for (const TopoDS_Shape& f : ancestors.FindFromIndex(i)) {
                auto idx = topo.value().faceIndex(f);
                if (idx && std::find(faces.begin(), faces.end(), *idx) == faces.end()) faces.push_back(*idx);
            }
            if (faces.size() != 2) continue;
            const Sign a = sign[faces[0]], b = sign[faces[1]];
            if (a == Sign::Mixed || b == Sign::Mixed) {
                if (a == Sign::Mixed) straddle[faces[0]] = true;
                if (b == Sign::Mixed) straddle[faces[1]] = true;
                continue;
            }
            bool take = false;
            if (static_cast<int>(a) * static_cast<int>(b) == -1) {
                take = true;
            } else if ((a == Sign::Neutral) != (b == Sign::Neutral)) {
                const Sign other = a == Sign::Neutral ? b : a;  // Plus: the upper end of the wall
                take = p.vertical == PartingVertical::Both || (p.vertical == PartingVertical::Upper && other == Sign::Plus) ||
                       (p.vertical == PartingVertical::Lower && other == Sign::Minus);
            }
            if (take) out.automatic.push_back(edge);
        }
        for (std::size_t f = 0; f < straddle.size(); ++f)
            if (straddle[f]) out.straddling.push_back(topo.value().faces()[f].face);

        out.edges = out.automatic;
        for (const TopoDS_Edge& e : p.include) {
            if (!containsSubShape(solids, e)) return R::failure(ErrorCode::InvalidInput, "an edge added to the parting line is not an edge of the part");
            if (!indexIn(std::vector<TopoDS_Shape>(out.edges.begin(), out.edges.end()), e)) out.edges.push_back(e);
        }
        for (const TopoDS_Edge& e : p.exclude) {
            if (!containsSubShape(solids, e)) return R::failure(ErrorCode::InvalidInput, "an edge taken out of the parting line is not an edge of the part");
            out.edges.erase(std::remove_if(out.edges.begin(), out.edges.end(), [&](const TopoDS_Edge& x) { return x.IsSame(e); }),
                            out.edges.end());
        }
        if (out.edges.empty()) {
            std::string msg = "no edge of the part is on the silhouette for this direction: choose the edges in 'include'";
            if (!out.straddling.empty()) msg += "; " + std::to_string(out.straddling.size()) + " faces change the sign of the normal inside (split them by a curve first)";
            return R::failure(ErrorCode::OperationFailed, msg);
        }
        return out;
    } catch (const Standard_Failure& e) {
        return R::failure(ErrorCode::OperationFailed, occtMessage("parting line", e.what()));
    }
}

// ---------------------------------------------------------------------------------- parting surface

namespace {

constexpr int kLoopSamples = 12;

double alongPull(const gp_Pnt& p, const gp_Dir& pull) { return p.XYZ().Dot(pull.XYZ()); }

}  // namespace

Result<std::vector<PartingLoop>> partingLoops(const std::vector<TopoDS_Edge>& edges, const gp_Dir& pull) {
    using R = Result<std::vector<PartingLoop>>;
    if (edges.empty()) return R::failure(ErrorCode::InvalidInput, "the parting line has no edges");
    try {
        const double scale = scaleOf(compoundOf(std::vector<TopoDS_Shape>(edges.begin(), edges.end())));
        const double tol = 1e-6 * scale;
        opencascade::handle<TopTools_HSequenceOfShape> in = new TopTools_HSequenceOfShape, out;
        for (const auto& e : edges) in->Append(e);
        ShapeAnalysis_FreeBounds::ConnectEdgesToWires(in, tol, true, out);
        std::vector<PartingLoop> loops;
        for (int i = 1; i <= out->Length(); ++i) {
            const TopoDS_Wire w = TopoDS::Wire(out->Value(i));
            if (!BRep_Tool::IsClosed(w))
                return R::failure(ErrorCode::InvalidInput, "the parting line is not closed (chain " + std::to_string(i) +
                                                               "): add the missing edges in 'include'");
            // The loop lies in a plane perpendicular to the pull direction: every sample has the same height.
            double lo = 1e300, hi = -1e300;
            for (TopExp_Explorer ex(w, TopAbs_EDGE); ex.More(); ex.Next()) {
                BRepAdaptor_Curve c(TopoDS::Edge(ex.Current()));
                for (int k = 0; k <= kLoopSamples; ++k) {
                    const double h = alongPull(c.Value(c.FirstParameter() + (c.LastParameter() - c.FirstParameter()) * k / kLoopSamples), pull);
                    lo = std::min(lo, h);
                    hi = std::max(hi, h);
                }
            }
            if (hi - lo > 1e-5 * scale)
                return R::failure(ErrorCode::InvalidInput, "the parting line (loop " + std::to_string(i) +
                                                               ") is not planar and perpendicular to the pull direction: it varies by " +
                                                               std::to_string(hi - lo) + " mm; stepped parting lines are not supported, edit the line");
            PartingLoop loop;
            loop.wire = w;
            loop.level = 0.5 * (lo + hi);
            loops.push_back(loop);
        }
        // Depth: the loops of the same level that enclose a loop (projection along the pull direction).
        std::vector<TopoDS_Face> faces(loops.size());
        for (std::size_t i = 0; i < loops.size(); ++i) {
            TopExp_Explorer ex(loops[i].wire, TopAbs_VERTEX);
            const gp_Pnt at = BRep_Tool::Pnt(TopoDS::Vertex(ex.Current()));
            BRepBuilderAPI_MakeFace mf(gp_Pln(gp_Pnt(at.XYZ() + pull.XYZ() * (loops[i].level - alongPull(at, pull))), pull),
                                       TopoDS::Wire(BRepBuilderAPI_Copy(loops[i].wire).Shape()), true);
            if (!mf.IsDone()) return R::failure(ErrorCode::OperationFailed, "the parting loop " + std::to_string(i + 1) + " bounds no planar face");
            faces[i] = mf.Face();
        }
        for (std::size_t i = 0; i < loops.size(); ++i) {
            TopExp_Explorer ex(loops[i].wire, TopAbs_VERTEX);
            const gp_Pnt at = BRep_Tool::Pnt(TopoDS::Vertex(ex.Current()));
            for (std::size_t j = 0; j < loops.size(); ++j) {
                if (i == j || std::abs(loops[i].level - loops[j].level) > 1e-5 * scale) continue;
                const gp_Pnt onJ(at.XYZ() + pull.XYZ() * (loops[j].level - alongPull(at, pull)));
                BRepClass_FaceClassifier cl(faces[j], onJ, tol);
                if (cl.State() == TopAbs_IN) ++loops[i].depth;
            }
        }
        return loops;
    } catch (const Standard_Failure& e) {
        return R::failure(ErrorCode::OperationFailed, occtMessage("parting loops", e.what()));
    }
}

Result<FeatureResult> partingSurface(const TopoDS_Shape& target, const std::vector<TopoDS_Edge>& line, const PartingSurfaceParams& p) {
    if (!(finite(p.width) && p.width > 0.0)) return Error{ErrorCode::InvalidInput, "the width of the parting surface must be positive"};
    if (line.empty()) return Error{ErrorCode::InvalidInput, "the parting surface needs a parting line"};
    try {
        auto loops = partingLoops(line, p.pull);
        if (!loops) return loops.error();
        std::vector<TopoDS_Shape> faces;
        History history = newHistory();
        auto edgesOfLoop = [&](const TopoDS_Wire& w) {
            std::vector<TopoDS_Edge> es;
            for (TopExp_Explorer ex(w, TopAbs_EDGE); ex.More(); ex.Next()) es.push_back(TopoDS::Edge(ex.Current()));
            return es;
        };
        auto generatedFrom = [&](const TopoDS_Wire& w, const TopoDS_Shape& face) {
            for (const TopoDS_Edge& e : edgesOfLoop(w))
                for (const TopoDS_Edge& l : line)
                    if (l.IsSame(e) && containsSubShape(target, l)) history->AddGenerated(l, face);
        };
        int strip = 0, patch = 0;
        std::vector<std::pair<TopoDS_Shape, std::string>> roles;
        for (const PartingLoop& loop : loops.value()) {
            TopExp_Explorer ex(loop.wire, TopAbs_VERTEX);
            const gp_Pnt at = BRep_Tool::Pnt(TopoDS::Vertex(ex.Current()));
            const gp_Pln plane(gp_Pnt(at.XYZ() + p.pull.XYZ() * (loop.level - alongPull(at, p.pull))), p.pull);
            BRepBuilderAPI_MakeFace inner(plane, TopoDS::Wire(BRepBuilderAPI_Copy(loop.wire).Shape()), true);
            if (!inner.IsDone()) return Error{ErrorCode::OperationFailed, "a parting loop bounds no planar face"};
            if (loop.depth % 2 == 1) {
                if (!p.shutoff) continue;
                faces.push_back(inner.Face());
                roles.emplace_back(inner.Face(), "Patch" + std::to_string(++patch));
                generatedFrom(loop.wire, inner.Face());
                continue;
            }
            // Outer loop: the ring between the loop and its offset curve outwards (a plane with intersection joins).
            const double area0 = accurateArea(inner.Face());
            TopoDS_Face outer;
            for (double sign : {1.0, -1.0}) {
                BRepOffsetAPI_MakeOffset mk(inner.Face(), GeomAbs_Intersection);
                mk.Perform(sign * p.width);
                if (!mk.IsDone() || mk.Shape().IsNull()) continue;
                TopoDS_Wire w;
                for (TopExp_Explorer wx(mk.Shape(), TopAbs_WIRE); wx.More(); wx.Next()) {
                    w = TopoDS::Wire(wx.Current());
                    break;
                }
                if (w.IsNull()) continue;
                BRepBuilderAPI_MakeFace mf(plane, w, true);
                if (mf.IsDone() && accurateArea(mf.Face()) > area0 * (1.0 + 1e-9)) {
                    outer = mf.Face();
                    break;
                }
            }
            if (outer.IsNull()) return Error{ErrorCode::OperationFailed, "the parting loop cannot be offset outwards by " + std::to_string(p.width) +
                                                                          " mm (the width is larger than the loop allows)"};
            BRepAlgoAPI_Cut ring(outer, inner.Face());
            if (!ring.IsDone() || ring.HasErrors()) return Error{ErrorCode::OperationFailed, "the ring of the parting surface cannot be built"};
            const std::vector<TopoDS_Face> made = uniqueFacesOf(ring.Shape());
            if (made.empty()) return Error{ErrorCode::OperationFailed, "the ring of the parting surface is empty"};
            for (const TopoDS_Face& f : made) {
                faces.push_back(f);
                roles.emplace_back(f, "Strip" + std::to_string(strip + 1));
                generatedFrom(loop.wire, f);
            }
            ++strip;
        }
        // Extra loops patched by hand.
        if (!p.shutoffEdges.empty()) {
            auto extra = partingLoops(p.shutoffEdges, p.pull);
            if (!extra) return extra.error();
            for (const PartingLoop& loop : extra.value()) {
                TopExp_Explorer ex(loop.wire, TopAbs_VERTEX);
                const gp_Pnt at = BRep_Tool::Pnt(TopoDS::Vertex(ex.Current()));
                const gp_Pln plane(gp_Pnt(at.XYZ() + p.pull.XYZ() * (loop.level - alongPull(at, p.pull))), p.pull);
                BRepBuilderAPI_MakeFace mf(plane, TopoDS::Wire(BRepBuilderAPI_Copy(loop.wire).Shape()), true);
                if (!mf.IsDone()) return Error{ErrorCode::OperationFailed, "a shut-off loop bounds no planar face"};
                faces.push_back(mf.Face());
                roles.emplace_back(mf.Face(), "Patch" + std::to_string(++patch));
            }
        }
        if (strip == 0) return Error{ErrorCode::InvalidInput, "the parting line has no outer loop: every loop lies inside another"};
        std::vector<TopoDS_Face> faceList;
        for (const auto& f : faces) faceList.push_back(TopoDS::Face(f));
        const std::vector<TopoDS_Shape> bodies = groupFacesIntoBodies(faceList);
        for (const auto& b : bodies)
            if (!isValidShape(b)) return Error{ErrorCode::OperationFailed, "the parting surface is invalid"};
        FeatureResult out = partResult(target, {}, bodies, history);
        ShapeMap resMap;
        TopExp::MapShapes(out.shape, resMap);
        for (auto& [f, role] : roles)
            if (resMap.Contains(f)) out.roles.emplace_back(f, role);
        return out;
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("parting surface", e.what())};
    }
}

// ------------------------------------------------------------------------------------------- check

Result<MoldCheckResult> checkMold(const TopoDS_Shape& part, const MoldCheckParams& p) {
    using R = Result<MoldCheckResult>;
    const TopoDS_Shape solids = solidsOnlyShape(part);
    if (solids.IsNull()) return R::failure(ErrorCode::InvalidInput, "the check needs a solid body");
    if (!(finite(p.thresholdDeg) && p.thresholdDeg >= 0.0 && p.thresholdDeg < 90.0))
        return R::failure(ErrorCode::InvalidInput, "the draft threshold must be between 0 and 90 degrees");
    try {
        auto topo = kernel::TopologyIndex::build(kernel::Shape(solids));
        if (!topo) return R::failure(topo.error().code, topo.error().message);
        MoldCheckResult out;
        analysis::DraftParams dp;
        dp.pull = vec3(p.pull);
        dp.thresholdDeg = p.thresholdDeg;
        dp.verticalToleranceDeg = p.verticalToleranceDeg;
        auto draft = analysis::analyzeDraft(solids, dp);
        if (!draft) return R::failure(draft.error().code, "mould check: " + draft.error().message);
        for (const auto& f : draft.value().faces) {
            if (f.cls != analysis::DraftClass::Insufficient && f.cls != analysis::DraftClass::Vertical) continue;
            MoldCheckFace r;
            r.index = f.face;
            r.face = topo.value().faces()[f.face].face;
            r.minAngle = f.minAngle;
            r.maxAngle = f.maxAngle;
            r.area = f.area;
            out.lowDraftArea += f.area;
            out.lowDraft.push_back(r);
        }
        if (p.undercuts) {
            analysis::UndercutParams up;
            up.pull = vec3(p.pull);
            up.bothSides = p.bothSides;
            up.verticalToleranceDeg = p.verticalToleranceDeg;
            auto under = analysis::analyzeUndercut(solids, up);
            if (!under) return R::failure(under.error().code, "mould check: " + under.error().message);
            for (const auto& f : under.value().faces) {
                MoldCheckFace r;
                r.index = f.face;
                r.face = topo.value().faces()[f.face].face;
                r.blockedRatio = f.blockedRatio;
                r.blockDistance = f.blockDistance;
                GProp_GProps props;
                BRepGProp::SurfaceProperties(r.face, props);
                r.area = props.Mass();
                out.undercuts.push_back(r);
            }
            out.undercutArea = under.value().blockedArea;
        }
        return out;
    } catch (const Standard_Failure& e) {
        return R::failure(ErrorCode::OperationFailed, occtMessage("mould check", e.what()));
    }
}

// -------------------------------------------------------------------------------------- mould split

namespace {

// All solids of a boolean result.
std::vector<TopoDS_Shape> piecesOf(const TopoDS_Shape& s) { return solidsIn(s); }

}  // namespace

Result<FeatureResult> moldSplit(const TopoDS_Shape& target, const MoldSplitParams& p, MoldSplitInfo* info) {
    const PartBodies pb = partBodiesOf(target);
    if (pb.solids.empty()) return Error{ErrorCode::InvalidInput, "the mould split needs the solid body of the part"};
    for (double m : {p.marginX, p.marginY, p.marginZ})
        if (!(finite(m) && m > 0.0)) return Error{ErrorCode::InvalidInput, "the margins of the blank must be positive numbers"};
    try {
        const TopoDS_Shape detail = compoundOf(pb.solids);
        const double detailVolume = volumeOfAll(pb.solids);
        const double scale = scaleOf(detail);

        // The parting surface: the given faces or every surface body of the part.
        std::vector<TopoDS_Face> parting = p.parting;
        std::vector<TopoDS_Shape> surfaceBodies;
        if (parting.empty()) {
            for (const auto& s : pb.surfaces) {
                surfaceBodies.push_back(s);
                for (const TopoDS_Face& f : uniqueFacesOf(s)) parting.push_back(f);
            }
        } else {
            for (const TopoDS_Face& f : parting)
                for (const auto& s : pb.surfaces)
                    if (containsSubShape(s, f) && !indexIn(surfaceBodies, s)) surfaceBodies.push_back(s);
        }
        if (parting.empty()) return Error{ErrorCode::InvalidInput, "the mould split needs a parting surface: make it with the parting surface node"};

        // Frame of the pull direction at the centre of the part; the blank is a box in it.
        const gp_Pnt centre = volumeCentre(detail);
        const gp_Ax3 frame(centre, p.pull);
        gp_Trsf toLocal;
        toLocal.SetTransformation(frame);
        const TopoDS_Shape local = BRepBuilderAPI_Transform(detail, toLocal, true).Shape();
        Bnd_Box box;
        BRepBndLib::AddOptimal(local, box, false, false);
        if (box.IsVoid()) return Error{ErrorCode::OperationFailed, "the bounding box of the part is empty"};
        double x0, y0, z0, x1, y1, z1;
        box.Get(x0, y0, z0, x1, y1, z1);
        x0 -= p.marginX;
        x1 += p.marginX;
        y0 -= p.marginY;
        y1 += p.marginY;
        z0 -= p.marginZ;
        z1 += p.marginZ;
        const double blankVolume = (x1 - x0) * (y1 - y0) * (z1 - z0);
        const TopoDS_Shape blank =
            BRepBuilderAPI_Transform(BRepPrimAPI_MakeBox(gp_Pnt(x0, y0, z0), gp_Pnt(x1, y1, z1)).Shape(), toLocal.Inverted(), true).Shape();
        const double diag = std::sqrt((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0) + (z1 - z0) * (z1 - z0));

        // The parting surface is planar and perpendicular to the pull direction: one level h along it.
        double level = 0.0;
        bool first = true;
        for (const TopoDS_Face& f : parting) {
            BRepAdaptor_Surface s(f, false);
            if (s.GetType() != GeomAbs_Plane)
                return Error{ErrorCode::Unsupported, "the parting surface must be planar and perpendicular to the pull direction (a face is not a plane)"};
            const gp_Dir n = s.Plane().Axis().Direction();
            if (std::sqrt(std::max(0.0, 1.0 - n.Dot(p.pull) * n.Dot(p.pull))) > 1e-6)
                return Error{ErrorCode::Unsupported, "the parting surface must be perpendicular to the pull direction (a face is inclined)"};
            const double h = (s.Plane().Location().XYZ() - centre.XYZ()).Dot(p.pull.XYZ());
            if (first) level = h;
            else if (std::abs(h - level) > 1e-5 * scale)
                return Error{ErrorCode::Unsupported, "the parting surface lies at several levels along the pull direction; keep one loop of the parting line"};
            first = false;
        }
        if (level < z0 + 1e-9 || level > z1 - 1e-9) return Error{ErrorCode::OperationFailed, "the parting surface does not cross the blank"};
        const double zPartLo = box.CornerMin().Z(), zPartHi = box.CornerMax().Z();
        if (level < zPartLo - 1e-6 * scale || level > zPartHi + 1e-6 * scale)
            return Error{ErrorCode::OperationFailed, "the parting surface does not touch the part: it is above or below it along the pull direction"};

        std::vector<TopoDS_Shape> tools(pb.solids.begin(), pb.solids.end());
        if (p.extend) {
            const gp_Pln plane(gp_Pnt(centre.XYZ() + p.pull.XYZ() * level), p.pull);
            const double half = 4.0 * diag;
            tools.push_back(BRepBuilderAPI_MakeFace(plane, -half, half, -half, half).Face());
        } else {
            for (const auto& f : parting) tools.push_back(f);
        }

        BRepAlgoAPI_Splitter splitter;
        ShapeList args, toolList;
        args.Append(blank);
        for (const auto& t : tools) toolList.Append(t);
        splitter.SetArguments(args);
        splitter.SetTools(toolList);
        splitter.SetToFillHistory(true);
        splitter.Build();
        if (!splitter.IsDone() || splitter.HasErrors())
            return Error{ErrorCode::OperationFailed, "mould split: BRepAlgoAPI_Splitter failed (the parting surface does not divide the blank)"};
        const History raw = splitter.History();

        // Sort the pieces: the part itself, the matrix (+pull side) and the punch (-pull side).
        std::vector<TopoDS_Shape> matrix, punch;
        const std::vector<TopoDS_Shape> pieces = piecesOf(splitter.Shape());
        for (const auto& piece : pieces) {
            const double v = accurateVolume(piece);
            if (!(v > 0.0)) continue;
            BRepAlgoAPI_Common common(piece, detail);
            if (common.IsDone() && !common.HasErrors() && accurateVolume(common.Shape()) > 0.5 * v) continue;  // the part
            const double h = (volumeCentre(piece).XYZ() - centre.XYZ()).Dot(p.pull.XYZ());
            if (std::abs(h - level) < 1e-7 * scale)
                return Error{ErrorCode::OperationFailed, "a piece of the blank lies on the parting plane: its side is undefined"};
            (h > level ? matrix : punch).push_back(piece);
        }
        if (matrix.empty() || punch.empty())
            return Error{ErrorCode::OperationFailed,
                         p.extend ? "the parting surface does not divide the blank into two halves"
                                  : "the parting surface does not divide the blank into two halves: widen it so that it reaches the walls of the blank or extend it"};

        // Signs: the faces of the part extended along their direction through the blank, minus the part.
        std::vector<TopoDS_Shape> signSolids;
        for (std::size_t k = 0; k < p.signs.size(); ++k) {
            const MoldSign& sign = p.signs[k];
            if (sign.faces.empty()) continue;
            std::vector<TopoDS_Shape> bodies;
            for (const TopoDS_Face& f : sign.faces) {
                if (!containsSubShape(detail, f)) return Error{ErrorCode::InvalidInput, "a face of a sign is not a face of the part"};
                BRepPrimAPI_MakePrism prism(f, gp_Vec(sign.direction) * (2.0 * diag));
                BRepAlgoAPI_Common inBlank(prism.Shape(), blank);
                if (!inBlank.IsDone() || inBlank.HasErrors()) return Error{ErrorCode::OperationFailed, "the sign cannot be cut to the blank"};
                BRepAlgoAPI_Cut outside(inBlank.Shape(), detail);
                if (!outside.IsDone() || outside.HasErrors()) return Error{ErrorCode::OperationFailed, "the part cannot be taken out of the sign"};
                for (const auto& s : piecesOf(outside.Shape()))
                    if (accurateVolume(s) > 1e-9 * scale * scale * scale) bodies.push_back(s);
            }
            if (bodies.empty())
                return Error{ErrorCode::OperationFailed, "sign " + std::to_string(k + 1) + " has no volume: its direction points into the part or away from the blank"};
            signSolids.insert(signSolids.end(), bodies.begin(), bodies.end());
        }
        if (signSolids.size() > 1) {
            BRepAlgoAPI_Fuse fuse;
            ShapeList a, t;
            a.Append(signSolids.front());
            for (std::size_t i = 1; i < signSolids.size(); ++i) t.Append(signSolids[i]);
            fuse.SetArguments(a);
            fuse.SetTools(t);
            fuse.Build();
            if (!fuse.IsDone() || fuse.HasErrors()) return Error{ErrorCode::OperationFailed, "the signs cannot be joined"};
            signSolids = piecesOf(fuse.Shape());
        }
        if (!signSolids.empty()) {
            const TopoDS_Shape signs = compoundOf(signSolids);
            for (auto* half : {&matrix, &punch}) {
                BRepAlgoAPI_Cut cut(compoundOf(*half), signs);
                if (!cut.IsDone() || cut.HasErrors()) return Error{ErrorCode::OperationFailed, "the signs cannot be taken out of the matrix and the punch"};
                *half = piecesOf(cut.Shape());
            }
        }
        for (auto* group : {&matrix, &punch, &signSolids})
            for (const auto& s : *group)
                if (!isValidShape(s)) return Error{ErrorCode::OperationFailed, "the mould split built an invalid solid"};

        MoldSplitInfo local_info;
        local_info.blankVolume = blankVolume;
        local_info.matrixVolume = volumeOfAll(matrix);
        local_info.punchVolume = volumeOfAll(punch);
        local_info.signVolume = volumeOfAll(signSolids);
        local_info.detailVolume = detailVolume;
        local_info.matrixSolids = static_cast<int>(matrix.size());
        local_info.punchSolids = static_cast<int>(punch.size());
        local_info.signSolids = static_cast<int>(signSolids.size());
        local_info.partingLevel = level;
        const double balance = local_info.matrixVolume + local_info.punchVolume + local_info.signVolume + detailVolume;
        if (std::abs(balance - blankVolume) > 1e-5 * blankVolume)
            return Error{ErrorCode::OperationFailed, "the mould split lost volume: blank " + std::to_string(blankVolume) + " mm3, pieces " +
                                                         std::to_string(balance) + " mm3 (the part may touch the walls of the blank or overlap itself)"};
        if (info) *info = local_info;

        std::vector<TopoDS_Shape> added = matrix;
        added.insert(added.end(), punch.begin(), punch.end());
        added.insert(added.end(), signSolids.begin(), signSolids.end());
        std::vector<TopoDS_Shape> removed = pb.solids;
        if (p.keepDetail) removed.clear();
        if (!p.keepSurface) removed.insert(removed.end(), surfaceBodies.begin(), surfaceBodies.end());
        History history = normalizeHistory(detail, compoundOf(added), raw);
        FeatureResult out = assembleParts(target, removed, added, history);
        addToolRoles(out, p.extend ? std::vector<TopoDS_Face>{} : parting, raw, out.shape, "Parting");

        if (p.checkUndercuts) {
            MoldCheckParams cp;
            cp.pull = p.pull;
            cp.thresholdDeg = p.draftThresholdDeg;
            auto check = checkMold(detail, cp);
            if (check) {
                std::size_t open = 0;
                double area = 0.0;
                for (const auto& u : check.value().undercuts) {
                    bool covered = false;
                    for (const auto& s : p.signs)
                        for (const auto& f : s.faces) covered = covered || f.IsSame(u.face);
                    if (!covered) {
                        ++open;
                        area += u.area * u.blockedRatio;
                    }
                }
                if (open > 0)
                    out.warnings.push_back("the part has undercuts: " + std::to_string(open) + " faces (" + std::to_string(area) +
                                           " mm2 blocked) cannot be released along the pull direction; add side signs or change the direction");
                if (!check.value().lowDraft.empty())
                    out.warnings.push_back(std::to_string(check.value().lowDraft.size()) + " faces have a draft below " +
                                           std::to_string(p.draftThresholdDeg) + " degrees (" + std::to_string(check.value().lowDraftArea) + " mm2)");
            }
        }
        return out;
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("mould split", e.what())};
    }
}

}  // namespace bendcore::modeling
