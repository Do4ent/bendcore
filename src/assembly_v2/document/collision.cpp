// Collision detection while dragging and physical movement (docs/assembly/COLLISION.md).

#include <bendcore/assembly_v2/collision.hpp>
#include <bendcore/kernel/boolean.hpp>

#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <BRepClass3d_SolidClassifier.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepExtrema_ShapeProximity.hxx>
#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <BRepGProp_Face.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRep_Tool.hxx>
#include <Poly_Triangulation.hxx>
#include <gp_Pln.hxx>
#include <gp_Pnt.hxx>
#include <Standard_Failure.hxx>
#include <TopAbs.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace bendcore::assembly_v2 {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

namespace {

Status failure(ErrorCode code, std::string message) { return Status::failure(code, std::move(message)); }

bool sameTransform(const Transform& a, const Transform& b) {
    return (a.position - b.position).norm() <= 1e-9 && a.rotation.angularDistance(b.rotation) <= 1e-12;
}

Vec3 boxCentre(const Bnd_Box& b) {
    double x0, y0, z0, x1, y1, z1;
    b.Get(x0, y0, z0, x1, y1, z1);
    return Vec3(0.5 * (x0 + x1), 0.5 * (y0 + y1), 0.5 * (z0 + z1));
}

// Result of the triangle test of two shapes.
struct Overlap {
    bool done = false;
    bool hit = false;
    std::vector<TopoDS_Face> facesA;  // faces with overlapping triangles
    std::vector<TopoDS_Face> facesB;
};

Overlap proximity(const TopoDS_Shape& a, const TopoDS_Shape& b, double tolerance, bool collectFaces) {
    Overlap out;
    BRepExtrema_ShapeProximity prox(tolerance);
    // IsDone() of the tool tells that overlapping elements were found, not that the test ran.
    if (!prox.LoadShape1(a) || !prox.LoadShape2(b)) return out;
    prox.Perform();
    out.done = true;
    out.hit = !prox.OverlapSubShapes1().IsEmpty() || !prox.OverlapSubShapes2().IsEmpty();
    if (out.hit && collectFaces) {
        using FaceMap = NCollection_DataMap<int, TColStd_PackedMapOfInteger>;
        for (FaceMap::Iterator it(prox.OverlapSubShapes1()); it.More(); it.Next()) {
            const TopoDS_Shape& s = prox.GetSubShape1(it.Key());
            if (s.ShapeType() == TopAbs_FACE) out.facesA.push_back(TopoDS::Face(s));
        }
        for (FaceMap::Iterator it(prox.OverlapSubShapes2()); it.More(); it.Next()) {
            const TopoDS_Shape& s = prox.GetSubShape2(it.Key());
            if (s.ShapeType() == TopAbs_FACE) out.facesB.push_back(TopoDS::Face(s));
        }
    }
    return out;
}

// Sample points of a tessellated shape: centroids of triangles of up to maxFaces faces (the first and the
// middle triangle of a face), in the world frame.
std::vector<gp_Pnt> samplePoints(const TopoDS_Shape& shape, std::size_t limit) {
    std::vector<gp_Pnt> out;
    for (TopExp_Explorer ex(shape, TopAbs_FACE); ex.More() && out.size() < limit; ex.Next()) {
        TopLoc_Location loc;
        const occ::handle<Poly_Triangulation>& tri = BRep_Tool::Triangulation(TopoDS::Face(ex.Current()), loc);
        if (tri.IsNull() || tri->NbTriangles() == 0) continue;
        const gp_Trsf trsf = loc.Transformation();
        const int count = tri->NbTriangles();
        for (int index : {1, count / 2 + 1}) {
            if (index > count || out.size() >= limit) continue;
            int n1, n2, n3;
            tri->Triangle(index).Get(n1, n2, n3);
            const gp_Pnt c((tri->Node(n1).XYZ() + tri->Node(n2).XYZ() + tri->Node(n3).XYZ()) / 3.0);
            out.push_back(c.Transformed(trsf));
            if (count == 1) break;
        }
    }
    return out;
}

// Some sample of `inner` lies strictly inside the solid `outer`: the bodies overlap although no pair of
// triangles crosses (one is inside the other, or the faces coincide on the whole overlap).
bool sampleInside(const std::vector<gp_Pnt>& inner, const TopoDS_Shape& outer) {
    for (const gp_Pnt& p : inner) {
        BRepClass3d_SolidClassifier cls(outer, p, 1e-7);
        if (cls.State() == TopAbs_IN) return true;
    }
    return false;
}

constexpr std::size_t kSamples = 12;
constexpr double kBoxContact = 2e-7;    // mm: overlap of the exact boxes taken for a mere contact
constexpr double kVolumeNoise = 1e-12;  // mm^3: below this a common part is round-off of a contact

// True when every overlapping face is planar and lies in the plane of an overlapping face of the other
// shape: the shapes touch with coincident faces, no surface crosses another one.
bool coincidentFacesOnly(const Overlap& o) {
    struct Plane {
        gp_Pnt p;
        gp_Dir n;
    };
    auto planes = [](const std::vector<TopoDS_Face>& faces, std::vector<Plane>& out) {
        for (const TopoDS_Face& f : faces) {
            BRepAdaptor_Surface surf(f);
            if (surf.GetType() != GeomAbs_Plane) return false;
            const gp_Pln pl = surf.Plane();
            out.push_back({pl.Location(), pl.Axis().Direction()});
        }
        return true;
    };
    std::vector<Plane> a, b;
    if (!planes(o.facesA, a) || !planes(o.facesB, b) || a.empty() || b.empty()) return false;
    auto covered = [](const std::vector<Plane>& from, const std::vector<Plane>& to) {
        for (const Plane& f : from) {
            bool found = false;
            for (const Plane& t : to) {
                if (std::abs(f.n.Dot(t.n)) < 1.0 - 1e-9) continue;
                const gp_Vec d(t.p, f.p);
                if (std::abs(d.Dot(gp_Vec(f.n))) <= 1e-6) {
                    found = true;
                    break;
                }
            }
            if (!found) return false;
        }
        return true;
    };
    return covered(a, b) && covered(b, a);
}

// Tessellation nodes of the shape in the world frame, one face at a time up to `limit` points. Unlike the
// centroids of samplePoints the nodes lie on the surfaces themselves, so for two bodies whose surfaces do not
// touch a node is strictly inside or outside the other one.
std::vector<gp_Pnt> surfaceNodes(const TopoDS_Shape& shape, std::size_t limit) {
    std::vector<gp_Pnt> out;
    for (TopExp_Explorer ex(shape, TopAbs_FACE); ex.More() && out.size() < limit; ex.Next()) {
        TopLoc_Location loc;
        const occ::handle<Poly_Triangulation>& tri = BRep_Tool::Triangulation(TopoDS::Face(ex.Current()), loc);
        if (!tri.IsNull() && tri->NbNodes() > 0) out.push_back(tri->Node(1).Transformed(loc.Transformation()));
    }
    return out;
}

// Points that lie on the surfaces themselves: one tessellation node per face and, for planar faces, the
// centroids of two triangles (the middle of a face is what penetrates when the edges and corners stay level).
std::vector<gp_Pnt> surfacePoints(const TopoDS_Shape& shape, std::size_t limit) {
    std::vector<gp_Pnt> out;
    for (TopExp_Explorer ex(shape, TopAbs_FACE); ex.More() && out.size() < limit; ex.Next()) {
        const TopoDS_Face face = TopoDS::Face(ex.Current());
        if (BRepAdaptor_Surface(face, false).GetType() == GeomAbs_Plane) {
            for (const gp_Pnt& p : samplePoints(face, 2)) out.push_back(p);
        } else {
            for (const gp_Pnt& p : surfaceNodes(face, 1)) out.push_back(p);
        }
    }
    return out;
}

// A point of the surface of one body strictly inside the other one, deeper than `tolerance`: the bodies
// have a common region without a boolean operation to prove it.
bool penetrates(const TopoDS_Shape& a, const TopoDS_Shape& b, double tolerance) {
    auto any = [tolerance](const TopoDS_Shape& from, const TopoDS_Shape& into) {
        const std::vector<gp_Pnt> points = surfacePoints(from, 2 * kSamples);
        if (points.empty()) return false;
        BRepClass3d_SolidClassifier cls(into);
        for (const gp_Pnt& p : points) {
            cls.Perform(p, std::max(tolerance, 1e-7));
            if (cls.State() == TopAbs_IN) return true;
        }
        return false;
    };
    return any(a, b) || any(b, a);
}

bool hasSolid(const TopoDS_Shape& s) { return TopExp_Explorer(s, TopAbs_SOLID).More(); }

// The exact boxes of the two shapes overlap by no more than `tolerance` along some axis: there is no common
// volume to speak of (stacked and side by side bodies, without a boolean operation).
bool boxesOnlyTouch(const TopoDS_Shape& a, const TopoDS_Shape& b, double tolerance) {
    Bnd_Box x, y;
    BRepBndLib::AddOptimal(a, x, false, false);
    BRepBndLib::AddOptimal(b, y, false, false);
    if (x.IsVoid() || y.IsVoid()) return false;
    double p[6], q[6];
    x.Get(p[0], p[1], p[2], p[3], p[4], p[5]);
    y.Get(q[0], q[1], q[2], q[3], q[4], q[5]);
    for (int k = 0; k < 3; ++k)
        if (std::min(p[k + 3], q[k + 3]) - std::max(p[k], q[k]) <= tolerance) return true;
    return false;
}

// Outward normal of the face near the point (world frame).
std::optional<Vec3> faceNormalNear(const TopoDS_Face& face, const Vec3& near) {
    try {
        BRepBuilderAPI_MakeVertex mv(gp_Pnt(near.x(), near.y(), near.z()));
        BRepExtrema_DistShapeShape dist(face, mv.Vertex());
        if (!dist.IsDone() || dist.NbSolution() < 1) return std::nullopt;
        double u = 0.0, v = 0.0;
        dist.ParOnFaceS1(1, u, v);
        BRepGProp_Face prop(face);
        gp_Pnt p;
        gp_Vec n;
        prop.Normal(u, v, p, n);
        if (n.Magnitude() < 1e-12) return std::nullopt;
        n.Normalize();
        return Vec3(n.X(), n.Y(), n.Z());
    } catch (const Standard_Failure&) {
        return std::nullopt;
    }
}

TopoDS_Shape translated(const TopoDS_Shape& s, const Vec3& t) {
    gp_Trsf tr;
    tr.SetTranslation(gp_Vec(t.x(), t.y(), t.z()));
    return s.Moved(TopLoc_Location(tr));
}

}  // namespace

// ----- scene

Result<CollisionScene> CollisionScene::build(const AssemblyDocument& document, const CollisionOptions& options) {
    if (!(options.deflection > 0.0) || !(options.angularDeflection > 0.0) || !(options.clearance >= 0.0) ||
        !(options.contactTolerance >= 0.0) || !(options.volumeTolerance >= 0.0))
        return Error{ErrorCode::InvalidInput, "collision: deflection and angular deflection must be positive, clearance and tolerances not negative"};
    auto placed = document.placedParts();
    if (!placed) return placed.error();
    CollisionScene scene;
    scene.options_ = options;
    const double pad = options.deflection + options.clearance + 1e-7;
    double smallest = 0.0;
    for (PlacedOccurrence& p : placed.value()) {
        Part part;
        try {
            BRepMesh_IncrementalMesh mesh(p.shape, options.deflection, false, options.angularDeflection, false);
            Bnd_Box box;
            BRepBndLib::Add(p.shape, box, true);
            if (box.IsVoid()) return Error{ErrorCode::OperationFailed, "collision: part '" + p.pathName + "' has no tessellation"};
            box.Enlarge(pad);
            part.initialBox = box;
            part.box = box;
            double a[6];
            box.Get(a[0], a[1], a[2], a[3], a[4], a[5]);
            const double dim = std::min({a[3] - a[0], a[4] - a[1], a[5] - a[2]}) - 2.0 * pad;
            if (dim > 0.0 && (smallest == 0.0 || 0.5 * dim < smallest)) smallest = 0.5 * dim;
        } catch (const Standard_Failure& e) {
            return Error{ErrorCode::OperationFailed, "collision: tessellation of '" + p.pathName + "' failed"};
        }
        const Occurrence* top = document.findOccurrence(p.path.front());
        part.flexible = top && top->flexible;
        auto ref = document.worldPlacement(p.path);
        if (!ref) return ref.error();
        part.reference = ref.value();
        part.initialShape = p.shape;
        part.initialWorld = p.world;
        part.world = p.world;
        part.marked = p.world;
        part.placed = std::move(p);
        scene.parts_.push_back(std::move(part));
    }
    scene.smallest_ = smallest;
    return scene;
}

void CollisionScene::applyPose(Part& p, const Transform& world) {
    p.world = world;
    p.placed.world = world;
    const Transform delta = world * p.initialWorld.inverse();
    const TopLoc_Location loc = toLocation(delta);
    p.placed.shape = p.initialShape.Moved(loc);
    p.box = p.initialBox.Transformed(loc.Transformation());
}

Status CollisionScene::sync(const AssemblyDocument& document) {
    for (Part& p : parts_) {
        auto w = document.worldPlacement(p.placed.path);
        if (!w) return failure(ErrorCode::InvalidInput, "collision: the occurrence set changed, rebuild the scene (" + w.error().message + ")");
        const Transform world = w.value() * p.reference.inverse() * p.initialWorld;
        if (!sameTransform(world, p.world)) applyPose(p, world);
    }
    return std::monostate{};
}

Vec3 CollisionScene::centre(std::size_t i) const { return boxCentre(parts_[i].box); }

void CollisionScene::mark() {
    for (Part& p : parts_) p.marked = p.world;
}

std::vector<std::size_t> CollisionScene::movedSinceMark() const {
    std::vector<std::size_t> out;
    for (std::size_t i = 0; i < parts_.size(); ++i)
        if (!sameTransform(parts_[i].world, parts_[i].marked)) out.push_back(i);
    return out;
}

std::vector<std::size_t> CollisionScene::partsOf(OccurrenceId topLevel) const {
    std::vector<std::size_t> out;
    for (std::size_t i = 0; i < parts_.size(); ++i)
        if (parts_[i].placed.path.front() == topLevel) out.push_back(i);
    return out;
}

bool CollisionScene::testable(std::size_t a, std::size_t b) const noexcept {
    if (a == b) return false;
    const Part& pa = parts_[a];
    const Part& pb = parts_[b];
    if (pa.placed.path.front() != pb.placed.path.front()) return true;
    return pa.flexible;
}

Result<bool> CollisionScene::shapesOverlap(const TopoDS_Shape& a, const TopoDS_Shape& b, CollisionContact* out,
                                           bool volumes) const {
    const CollisionOptions& opt = options_;
    if (opt.clearance > 0.0) {
        const Overlap o = proximity(a, b, opt.clearance, false);
        if (!o.done) return Error{ErrorCode::OperationFailed, "collision: the triangle test failed (no tessellation?)"};
        return o.hit;
    }
    // Only a shortcut for exact contact: with a wider margin the stop position would sink into the other body.
    if (boxesOnlyTouch(a, b, std::min(opt.contactTolerance, kBoxContact))) return false;
    const Overlap crossing = proximity(a, b, 0.0, true);
    if (!crossing.done) return Error{ErrorCode::OperationFailed, "collision: the triangle test failed (no tessellation?)"};
    auto insideSample = [&] {
        return opt.detectContainment &&
               (sampleInside(samplePoints(a, kSamples), b) || sampleInside(samplePoints(b, kSamples), a));
    };
    // Triangles that cross only where coincident planar faces touch, and no sample of one body inside the other.
    const bool coincident = crossing.hit && coincidentFacesOnly(crossing);
    if (coincident && !insideSample()) return false;
    // Crossing triangles are decided by the volume. Otherwise the broad phase: meshes within the tessellation
    // error of each other, and then the exact distance.
    bool close = crossing.hit;
    if (!close) {
        const Overlap near = proximity(a, b, 2.0 * opt.deflection, false);
        close = !near.done || near.hit;
        if (close) {
            BRepExtrema_DistShapeShape dist(a, b);
            if (dist.IsDone() && dist.Value() > opt.contactTolerance && !dist.InnerSolution()) close = false;
        }
    }
    if (!close) {
        // The surfaces are apart: the bodies overlap only when one is inside the other.
        if (!opt.detectContainment) return false;
        const bool inside = sampleInside(surfaceNodes(a, kSamples), b) || sampleInside(surfaceNodes(b, kSamples), a);
        if (!inside) return false;
    }
    // Sheets have no common volume: the triangles decide.
    if (!hasSolid(a) || !hasSolid(b)) {
        const bool hit = crossing.hit ? !coincident || insideSample() : insideSample();
        if (hit && out) out->containment = !crossing.hit;
        return hit;
    }
    if ((!volumes || !out) && penetrates(a, b, opt.contactTolerance)) {
        if (out) out->containment = !crossing.hit;
        return true;
    }
    // Volume of the common part, cached by the two shapes and their relative position.
    VerdictKey key{};
    key[0] = static_cast<std::int64_t>(reinterpret_cast<std::uintptr_t>(a.TShape().get()));
    key[1] = static_cast<std::int64_t>(reinterpret_cast<std::uintptr_t>(b.TShape().get()));
    const gp_Trsf relative = a.Location().Transformation().Inverted() * b.Location().Transformation();
    for (int row = 1; row <= 3; ++row)
        for (int col = 1; col <= 4; ++col)
            key[static_cast<std::size_t>(2 + 4 * (row - 1) + (col - 1))] = std::llround(relative.Value(row, col) * 1e9);
    auto cached = verdicts_.find(key);
    if (cached == verdicts_.end()) {
        kernel::BooleanOptions bo;
        bo.runParallel = false;
        bo.checkInputs = false;
        bo.simplifyResult = false;
        bo.checkVolumeBounds = false;
        ++booleans_;
        auto common = kernel::booleanOp(kernel::BooleanType::Common, a, b, bo);
        Verdict v;
        if (common) {
            v.volume = common.value().volume;
            v.hit = v.volume > opt.volumeTolerance;
            // A corner or an edge pressed into a face has a volume of the order of depth^2 or depth^3, far below the
            // tolerance while the depth is still large: the mean thickness 2 V / A of the common part decides too.
            if (!v.hit && v.volume > kVolumeNoise && !common.value().shape.IsNull()) {
                GProp_GProps surface;
                BRepGProp::SurfaceProperties(common.value().shape, surface);
                v.hit = surface.Mass() > 0.0 && 2.0 * v.volume / surface.Mass() > opt.contactTolerance;
            }
        } else {
            // Unknown volume: reported as a collision with the reason, never silently dropped.
            v.hit = true;
            v.note = common.error().message;
        }
        if (verdicts_.size() >= 20000) verdicts_.clear();
        cached = verdicts_.emplace(key, std::move(v)).first;
    }
    const Verdict& v = cached->second;
    if (v.hit && out) {
        out->containment = !crossing.hit;
        out->volume = v.volume;
        out->note = v.note;
    }
    return v.hit;
}

Result<bool> CollisionScene::pairCollides(std::size_t a, std::size_t b, CollisionContact* out, bool volumes) const {
    if (a >= parts_.size() || b >= parts_.size()) return Error{ErrorCode::InvalidInput, "collision: part index out of range"};
    if (!testable(a, b)) return false;
    const Part& pa = parts_[a];
    const Part& pb = parts_[b];
    if (pa.box.IsOut(pb.box)) return false;
    try {
        CollisionContact found;
        auto r = shapesOverlap(pa.placed.shape, pb.placed.shape, &found, volumes && out);
        if (!r) return Error{r.error().code, "collision: '" + pa.placed.pathName + "' and '" + pb.placed.pathName + "': " + r.error().message};
        const bool hit = r.value();
        if (hit && out) {
            out->a = a;
            out->b = b;
            out->pathA = pa.placed.path;
            out->pathB = pb.placed.path;
            out->nameA = pa.placed.pathName;
            out->nameB = pb.placed.pathName;
            out->containment = found.containment;
            out->volume = found.volume;
            out->note = std::move(found.note);
            // Centre of the common region of the two boxes.
            double x[6], y[6];
            pa.box.Get(x[0], x[1], x[2], x[3], x[4], x[5]);
            pb.box.Get(y[0], y[1], y[2], y[3], y[4], y[5]);
            out->point = Vec3(0.5 * (std::max(x[0], y[0]) + std::min(x[3], y[3])), 0.5 * (std::max(x[1], y[1]) + std::min(x[4], y[4])),
                              0.5 * (std::max(x[2], y[2]) + std::min(x[5], y[5])));
        }
        return hit;
    } catch (const Standard_Failure&) {
        return Error{ErrorCode::OperationFailed, "collision: the triangle test of '" + pa.placed.pathName + "' and '" + pb.placed.pathName + "' failed"};
    }
}

Result<std::vector<CollisionContact>> CollisionScene::findContacts(const std::vector<std::size_t>& movers, bool volumes) const {
    std::vector<CollisionContact> out;
    std::vector<char> isMover(parts_.size(), 0);
    for (std::size_t m : movers)
        if (m < parts_.size()) isMover[m] = 1;
    for (std::size_t m : movers) {
        if (m >= parts_.size()) continue;
        for (std::size_t j = 0; j < parts_.size(); ++j) {
            if (j == m || (isMover[j] && j < m)) continue;  // a pair of two movers once
            CollisionContact c;
            auto r = pairCollides(std::min(m, j), std::max(m, j), &c, volumes);
            if (!r) return r.error();
            if (r.value()) out.push_back(std::move(c));
        }
    }
    return out;
}

Result<std::vector<CollisionContact>> CollisionScene::findContacts() const {
    std::vector<CollisionContact> out;
    for (std::size_t i = 0; i < parts_.size(); ++i)
        for (std::size_t j = i + 1; j < parts_.size(); ++j) {
            CollisionContact c;
            auto r = pairCollides(i, j, &c);
            if (!r) return r.error();
            if (r.value()) out.push_back(std::move(c));
        }
    return out;
}

// ----- movement

namespace {

using PairKey = std::pair<std::size_t, std::size_t>;

PairKey keyOf(const CollisionContact& c) { return {std::min(c.a, c.b), std::max(c.a, c.b)}; }

struct Evaluation {
    AssemblyDocument doc;
    DocumentSolveReport solve;
    std::vector<CollisionContact> hits;  // hits that stopped the evaluation (not in the baseline)
    std::vector<OccurrenceId> pushed;
    bool blocked = false;
};

class Mover {
public:
    Mover(CollisionScene& scene, const CollisionMoveOptions& options, const OccurrencePath& component,
          const Vec3& localPoint, const std::set<PairKey>& baseline)
        : scene_(scene), opt_(options), component_(component), local_(localPoint), baseline_(baseline) {}

    // From the accepted `base` (the scene is synced to it and marked) the grabbed point goes to `target`.
    Result<Evaluation> evaluate(const AssemblyDocument& base, const Vec3& target) {
        Evaluation ev{base, {}, {}, {}, false};
        auto solved = ev.doc.dragComponent(component_, local_, target, opt_.solver);
        if (!solved) return solved.error();
        ev.solve = std::move(solved.value());
        if (auto s = scene_.sync(ev.doc); !s) return s.error();
        ++evaluations;
        const bool detect = opt_.mode != CollisionMode::Off || opt_.physical;
        if (!detect) return ev;
        for (int pass = 0;; ++pass) {
            auto found = scene_.findContacts(scene_.movedSinceMark(), false);
            if (!found) return found.error();
            std::vector<CollisionContact> hits;
            for (CollisionContact& c : found.value())
                if (!baseline_.count(keyOf(c))) hits.push_back(std::move(c));
            ev.hits = hits;
            if (hits.empty()) return ev;
            if (!opt_.physical) {
                ev.blocked = opt_.mode == CollisionMode::Stop;
                return ev;
            }
            if (pass >= opt_.maxPushPasses) {
                ev.blocked = true;
                return ev;
            }
            auto pushed = pushOnce(ev, hits);
            if (!pushed) return pushed.error();
            if (!pushed.value()) {
                ev.blocked = true;
                return ev;
            }
        }
    }

    std::size_t evaluations = 0;

private:
    // Moves the unmoved body of every hit out of the mover; false - some push cannot be made.
    Result<bool> pushOnce(Evaluation& ev, const std::vector<CollisionContact>& hits) {
        std::set<OccurrenceId> moved;
        std::map<OccurrenceId, double> travel;  // how far the body went since the mark
        for (std::size_t i : scene_.movedSinceMark()) {
            const OccurrenceId top = scene_.part(i).path.front();
            moved.insert(top);
            const double d = (scene_.pose(i).position - scene_.markedPose(i).position).norm();
            travel[top] = std::max(travel[top], d);
        }
        std::map<OccurrenceId, std::vector<const CollisionContact*>> work;
        for (const CollisionContact& c : hits) {
            const OccurrenceId ta = c.pathA.front();
            const OccurrenceId tb = c.pathB.front();
            const bool ma = moved.count(ta) != 0;
            const bool mb = moved.count(tb) != 0;
            if (!ma && !mb) return false;
            // Both bodies went (a body mated to the dragged one is taken along a little by the solver): the one
            // that went less is pushed by the other.
            const OccurrenceId victim = (ma && mb) ? (travel[ta] <= travel[tb] ? ta : tb) : (ma ? tb : ta);
            const Occurrence* o = ev.doc.findOccurrence(victim);
            if (!o || o->fixed || o->flexible || o->pattern) return false;
            work[victim].push_back(&c);
        }
        // The bodies that move the victim are held in place while the solver moves it: whatever is mated to
        // both stays consistent, and the victim cannot drag the pusher back.
        std::vector<std::pair<OccurrenceId, bool>> held;
        for (OccurrenceId top : moved) {
            const Occurrence* o = ev.doc.findOccurrence(top);
            if (o && !o->fixed && work.count(top) == 0) {
                held.emplace_back(top, false);
                if (auto f = ev.doc.setFixed(top, true); !f) return f.error();
            }
        }
        auto release = [&] {
            for (const auto& [top, was] : held) ev.doc.setFixed(top, was);
        };
        for (auto& [victim, cs] : work) {
            auto d = displacementFor(victim, cs);
            if (!d) {
                release();
                return d.error();
            }
            if (!d.value()) {
                release();
                return false;
            }
            auto placement = ev.doc.worldPlacement({victim});
            if (!placement) {
                release();
                return placement.error();
            }
            // A margin beyond the search accuracy: the solver reaches the goal to its own tolerance only.
            const double length = d.value()->norm();
            const Vec3 goal = placement.value().position + *d.value() * (1.0 + 2.0 * opt_.tolerance / std::max(length, 1e-12));
            auto r = ev.doc.dragComponent({victim}, Vec3::Zero(), goal, opt_.solver);
            if (!r) {
                release();
                return false;
            }
            if (std::find(ev.pushed.begin(), ev.pushed.end(), victim) == ev.pushed.end()) ev.pushed.push_back(victim);
        }
        release();
        if (auto s = scene_.sync(ev.doc); !s) return s.error();
        return true;
    }

    // Does the victim, translated by t, still touch the pushers of the hits.
    Result<bool> overlapsAfter(const std::vector<const CollisionContact*>& cs, OccurrenceId victim, const Vec3& t) const {
        for (const CollisionContact* c : cs) {
            const bool aVictim = c->pathA.front() == victim;
            const std::size_t iv = aVictim ? c->a : c->b;
            const std::size_t ip = aVictim ? c->b : c->a;
            auto hit = scene_.shapesOverlap(translated(scene_.part(iv).shape, t), scene_.part(ip).shape);
            if (!hit) return hit.error();
            if (hit.value()) return true;
        }
        return false;
    }

    // Least translation t*p along candidate p that separates the victim from the pushers; returns the
    // translation vector, empty when it cannot be found.
    Result<std::optional<Vec3>> displacementFor(OccurrenceId victim, const std::vector<const CollisionContact*>& cs) {
        // Motion of the pushing body at the contact (world), per contact.
        Vec3 u = Vec3::Zero();
        Vec3 contactPoint = Vec3::Zero();
        for (const CollisionContact* c : cs) {
            const bool aVictim = c->pathA.front() == victim;
            const std::size_t ip = aVictim ? c->b : c->a;
            const Transform delta = scene_.pose(ip) * scene_.markedPose(ip).inverse();
            u += delta.applyToPoint(c->point) - c->point;
            contactPoint += c->point;
        }
        u /= static_cast<double>(cs.size());
        contactPoint /= static_cast<double>(cs.size());
        double un = u.norm();
        if (un < 1e-12) {
            const std::size_t iv = cs.front()->pathA.front() == victim ? cs.front()->a : cs.front()->b;
            const std::size_t ip = cs.front()->pathA.front() == victim ? cs.front()->b : cs.front()->a;
            u = scene_.centre(iv) - scene_.centre(ip);
            un = u.norm();
            if (un < 1e-12) return std::optional<Vec3>{};
        }
        const Vec3 uHat = u / un;

        // Candidate directions: the move itself, the normals of the victim's faces facing the pusher, the
        // normals of the pusher's faces that lead the move.
        std::vector<Vec3> dirs{uHat};
        auto add = [&](const Vec3& n) {
            if (n.dot(uHat) < 0.2) return;
            for (const Vec3& d : dirs)
                if ((d - n).norm() < 1e-4) return;
            dirs.push_back(n);
        };
        for (const CollisionContact* c : cs) {
            const bool aVictim = c->pathA.front() == victim;
            const std::size_t iv = aVictim ? c->a : c->b;
            const std::size_t ip = aVictim ? c->b : c->a;
            // Contact decided by the volume may have no crossing triangles: faces within the tessellation error too.
            const double reach = std::max(scene_.options().clearance, 2.0 * scene_.options().deflection);
            const Overlap o = proximity(scene_.part(iv).shape, scene_.part(ip).shape, reach, true);
            // proximity(a = victim, b = pusher): facesA are the victim's, facesB the pusher's.
            for (const TopoDS_Face& f : o.facesA)
                if (auto n = faceNormalNear(f, contactPoint)) add(-*n);
            for (const TopoDS_Face& f : o.facesB)
                if (auto n = faceNormalNear(f, contactPoint)) add(*n);
        }
        // Fallback when no face of the contact gives a normal: from the pusher's centre to the victim's.
        for (const CollisionContact* c : cs) {
            const bool aVictim = c->pathA.front() == victim;
            const Vec3 between = scene_.centre(aVictim ? c->a : c->b) - scene_.centre(aVictim ? c->b : c->a);
            if (between.norm() > 1e-12) add(between.normalized());
        }
        std::optional<Vec3> best;
        double bestT = 0.0;
        for (const Vec3& p : dirs) {
            auto t = separation(cs, victim, p, un, best ? bestT : -1.0);
            if (!t) return t.error();
            if (!t.value()) continue;
            if (!best || *t.value() < bestT) {
                bestT = *t.value();
                best = p * bestT;
            }
        }
        return best;
    }

    // Smallest t >= 0 with the victim translated by t*p apart from the pushers (to opt_.tolerance/10 on
    // the free side); empty when none up to a large distance, or none below `limit` (limit >= 0).
    Result<std::optional<double>> separation(const std::vector<const CollisionContact*>& cs, OccurrenceId victim, const Vec3& p,
                                             double step, double limit) const {
        const double tol = std::max(opt_.tolerance * 0.1, 1e-9);
        if (limit >= 0.0) {
            auto o = overlapsAfter(cs, victim, p * std::max(limit - tol, 0.0));
            if (!o) return o.error();
            if (o.value()) return std::optional<double>{};  // not better than the known one
        }
        double lo = 0.0;
        double hi = std::max(step, 1e-6);
        for (int k = 0;; ++k) {
            auto o = overlapsAfter(cs, victim, p * hi);
            if (!o) return o.error();
            if (!o.value()) break;
            lo = hi;
            hi *= 2.0;
            if (k > 60) return std::optional<double>{};
        }
        while (hi - lo > tol) {
            const double mid = 0.5 * (lo + hi);
            auto o = overlapsAfter(cs, victim, p * mid);
            if (!o) return o.error();
            (o.value() ? lo : hi) = mid;
        }
        return std::optional<double>{hi};
    }

    CollisionScene& scene_;
    const CollisionMoveOptions& opt_;
    OccurrencePath component_;
    Vec3 local_;
    const std::set<PairKey>& baseline_;
};

}  // namespace

Result<CollisionMoveResult> moveWithCollision(AssemblyDocument& document, CollisionScene& scene, const OccurrencePath& component,
                                              const Vec3& localPoint, const Vec3& target, const CollisionMoveOptions& options) {
    if (!(options.tolerance > 0.0) || options.maxSteps < 1 || options.maxPushPasses < 1 || !(options.maxStep >= 0.0))
        return Error{ErrorCode::InvalidInput, "collision move: tolerance must be positive, maxSteps and maxPushPasses at least 1"};
    if (component.empty()) return Error{ErrorCode::InvalidInput, "collision move: empty component path"};
    if (auto s = scene.sync(document); !s) return s.error();
    scene.mark();
    auto startPlacement = document.worldPlacement(component);
    if (!startPlacement) return startPlacement.error();
    const Vec3 grab0 = startPlacement.value().applyToPoint(localPoint);

    CollisionMoveResult result;
    const bool detect = options.mode != CollisionMode::Off || options.physical;
    std::vector<CollisionContact> baselineList;
    if (detect) {
        if (options.baseline) {
            baselineList = *options.baseline;
        } else {
            auto all = scene.findContacts();
            if (!all) return all.error();
            baselineList = std::move(all.value());
        }
    }
    result.baseline = baselineList;
    std::set<PairKey> baseline;
    for (const CollisionContact& c : baselineList) baseline.insert(keyOf(c));

    Mover mover(scene, options, component, localPoint, baseline);
    const bool limiting = options.mode == CollisionMode::Stop || options.physical;

    const double length = (target - grab0).norm();
    int steps = 1;
    if (limiting && length > 0.0) {
        double step = options.maxStep > 0.0 ? options.maxStep : 0.5 * scene.smallestFeature();
        if (!(step > 0.0)) step = length;
        steps = static_cast<int>(std::min<double>(options.maxSteps, std::max(1.0, std::ceil(length / step))));
    }

    AssemblyDocument accepted = document;
    DocumentSolveReport lastSolve;
    std::vector<OccurrenceId> pushed;
    Vec3 from = grab0;
    double doneFraction = 0.0;
    bool stopped = false;
    for (int k = 1; k <= steps; ++k) {
        const Vec3 stepTarget = grab0 + (target - grab0) * (static_cast<double>(k) / steps);
        auto ev = mover.evaluate(accepted, k == steps ? target : stepTarget);
        if (!ev) return ev.error();
        if (!ev.value().blocked) {
            accepted = std::move(ev.value().doc);
            lastSolve = std::move(ev.value().solve);
            for (OccurrenceId o : ev.value().pushed)
                if (std::find(pushed.begin(), pushed.end(), o) == pushed.end()) pushed.push_back(o);
            result.contacts = std::move(ev.value().hits);
            // The scene follows the evaluation; mark for the next step.
            scene.mark();
            from = stepTarget;
            doneFraction = static_cast<double>(k) / steps;
            continue;
        }
        // Blocked inside this step: bisect between `from` (free) and the step target (blocked).
        result.contacts = std::move(ev.value().hits);
        const Vec3 to = k == steps ? target : stepTarget;
        double lo = 0.0, hi = 1.0;
        const double span = (to - from).norm();
        std::optional<Evaluation> best;
        int guard = 0;
        while (span * (hi - lo) > options.tolerance && guard++ < 80) {
            const double mid = 0.5 * (lo + hi);
            scene.sync(accepted);
            scene.mark();
            auto m = mover.evaluate(accepted, from + (to - from) * mid);
            if (!m) return m.error();
            if (m.value().blocked) {
                hi = mid;
                result.contacts = std::move(m.value().hits);
            } else {
                lo = mid;
                best = std::move(m.value());
            }
        }
        if (best) {
            accepted = std::move(best->doc);
            lastSolve = std::move(best->solve);
            for (OccurrenceId o : best->pushed)
                if (std::find(pushed.begin(), pushed.end(), o) == pushed.end()) pushed.push_back(o);
        } else {
            scene.sync(accepted);
        }
        doneFraction = (static_cast<double>(k - 1) + lo) / steps;
        stopped = true;
        break;
    }
    document = std::move(accepted);
    if (auto s = scene.sync(document); !s) return s.error();
    scene.mark();
    result.solve = std::move(lastSolve);
    result.fraction = std::clamp(doneFraction, 0.0, 1.0);
    result.blocked = stopped;
    result.pushed = std::move(pushed);
    result.evaluations = mover.evaluations;
    if (limiting && !stopped) result.contacts.clear();
    auto w = document.worldPlacement(component);
    if (!w) return w.error();
    result.grabbed = w.value().applyToPoint(localPoint);
    return result;
}

}  // namespace bendcore::assembly_v2
