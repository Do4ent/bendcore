// Mesh to B-rep (docs/modeling/MESH_TO_BREP.md): facets -> sewn faces -> solid, coplanar faces united;
// cut of a mesh by a plane; measures of a mesh.

#include <bendcore/modeling/mesh_body.hpp>

#include "mesh_internal.hpp"

#include <bendcore/kernel/reference_mesh.hpp>
#include <bendcore/kernel/shape.hpp>

#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_Sewing.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepGProp.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <GProp_GProps.hxx>
#include <ShapeFix_Solid.hxx>
#include <ShapeUpgrade_UnifySameDomain.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_IndexedDataMapOfShapeListOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Shell.hxx>
#include <TopoDS_Solid.hxx>
#include <gp_Pnt.hxx>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>

namespace bendcore::modeling {

namespace {

using Vec = std::array<double, 3>;

Vec sub(const Vec& a, const Vec& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
Vec cross(const Vec& a, const Vec& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
double dot(const Vec& a, const Vec& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
double norm(const Vec& a) { return std::sqrt(dot(a, a)); }

double diagonalOf(const TriangleMesh& m) {
    if (m.vertices.empty()) return 0.0;
    Vec lo = m.vertices[0], hi = m.vertices[0];
    for (const auto& v : m.vertices)
        for (int k = 0; k < 3; ++k) {
            lo[k] = std::min(lo[k], v[k]);
            hi[k] = std::max(hi[k], v[k]);
        }
    return norm(sub(hi, lo));
}

bool validMesh(const TriangleMesh& m) {
    for (const auto& t : m.triangles)
        for (int k = 0; k < 3; ++k)
            if (t[k] >= m.vertices.size()) return false;
    for (const auto& v : m.vertices)
        for (int k = 0; k < 3; ++k)
            if (!std::isfinite(v[k])) return false;
    return true;
}

gp_Pnt pnt(const Vec& v) { return gp_Pnt(v[0], v[1], v[2]); }

}  // namespace

const char* toString(MeshSurfaceKind kind) noexcept {
    switch (kind) {
        case MeshSurfaceKind::Plane: return "plane";
        case MeshSurfaceKind::Cylinder: return "cylinder";
        case MeshSurfaceKind::Sphere: return "sphere";
        case MeshSurfaceKind::Cone: return "cone";
    }
    return "plane";
}

// ---------------------------------------------------------------- measures

double meshAreaOf(const TriangleMesh& mesh, const std::vector<std::uint32_t>& triangles) {
    auto areaOf = [&](const std::array<std::uint32_t, 3>& t) {
        return 0.5 * norm(cross(sub(mesh.vertices[t[1]], mesh.vertices[t[0]]), sub(mesh.vertices[t[2]], mesh.vertices[t[0]])));
    };
    double sum = 0.0;
    if (triangles.empty()) {
        for (const auto& t : mesh.triangles) sum += areaOf(t);
    } else {
        for (std::uint32_t i : triangles)
            if (i < mesh.triangles.size()) sum += areaOf(mesh.triangles[i]);
    }
    return sum;
}

double meshVolumeOf(const TriangleMesh& mesh) {
    double v = 0.0;
    for (const auto& t : mesh.triangles) v += dot(mesh.vertices[t[0]], cross(mesh.vertices[t[1]], mesh.vertices[t[2]])) / 6.0;
    return v;
}

Result<double> meshPointDistance(const TriangleMesh& mesh, const Point3& p) {
    auto r = kernel::nearestPointOnMesh(mesh, p);
    if (!r) return Result<double>::failure(r.error().code, r.error().message);
    return norm(sub(r.value().point, p));
}

Result<double> meshMeshDistance(const TriangleMesh& a, const TriangleMesh& b) {
    if (a.triangles.empty() || b.triangles.empty())
        return Result<double>::failure(ErrorCode::InvalidInput, "mesh distance needs two meshes with triangles");
    double best = std::numeric_limits<double>::infinity();
    auto scan = [&](const TriangleMesh& from, const TriangleMesh& to) {
        for (const auto& v : from.vertices) {
            auto r = kernel::nearestPointOnMesh(to, v);
            if (r) best = std::min(best, norm(sub(r.value().point, v)));
            if (best == 0.0) return;
        }
    };
    scan(a, b);
    if (best > 0.0) scan(b, a);
    return best;
}

// ---------------------------------------------------------------- meshToBody

namespace {

// Free edges (one face) and non-manifold edges (more than two) of the sewn shape.
void analyseEdges(const TopoDS_Shape& shape, std::vector<MeshFreeEdge>& free, std::size_t& nonManifold,
                  std::map<const TopoDS_TShape*, bool>* shellOpen) {
    TopTools_IndexedDataMapOfShapeListOfShape edgeFaces;
    TopExp::MapShapesAndAncestors(shape, TopAbs_EDGE, TopAbs_FACE, edgeFaces);
    for (int i = 1; i <= edgeFaces.Extent(); ++i) {
        const TopoDS_Edge& e = TopoDS::Edge(edgeFaces.FindKey(i));
        if (BRep_Tool::Degenerated(e)) continue;
        std::vector<const TopoDS_TShape*> owners;
        for (const TopoDS_Shape& f : edgeFaces(i))
            if (std::find(owners.begin(), owners.end(), f.TShape().get()) == owners.end()) owners.push_back(f.TShape().get());
        const std::size_t n = owners.size();
        // A seam (closed on its only face) is no free edge.
        if (n == 1 && BRep_Tool::IsClosed(e, TopoDS::Face(edgeFaces(i).First()))) continue;
        if (n > 2) ++nonManifold;
        if (n == 1) {
            const gp_Pnt a = BRep_Tool::Pnt(TopExp::FirstVertex(e, true));
            const gp_Pnt b = BRep_Tool::Pnt(TopExp::LastVertex(e, true));
            free.push_back({{a.X(), a.Y(), a.Z()}, {b.X(), b.Y(), b.Z()}});
            if (shellOpen) {
                for (const TopoDS_Shape& f : edgeFaces(i)) (*shellOpen)[f.TShape().get()] = true;
            }
        }
    }
}

bool isValid(const TopoDS_Shape& s) {
    try {
        return BRepCheck_Analyzer(s).IsValid();
    } catch (const Standard_Failure&) {
        return false;
    }
}

std::size_t countFaces(const TopoDS_Shape& s) {
    std::size_t n = 0;
    for (TopExp_Explorer ex(s, TopAbs_FACE); ex.More(); ex.Next()) ++n;
    return n;
}

}  // namespace


Result<MeshBody> finishBody(const std::vector<TopoDS_Face>& faces, double sewTol, double diagonal, bool unify, std::size_t triangles,
                            std::size_t skipped) {
    using R = Result<MeshBody>;
    if (faces.empty()) return R::failure(ErrorCode::InvalidInput, "mesh to body: the mesh has no triangle of non-zero area");
    TopoDS_Shape sewed;
    try {
        BRepBuilderAPI_Sewing sew(sewTol, true, true, false, false);
        for (const TopoDS_Face& f : faces) sew.Add(f);
        sew.Perform();
        sewed = sew.SewedShape();
    } catch (const Standard_Failure& f) {
        return R::failure(ErrorCode::OperationFailed, std::string("mesh to body: sewing failed: ") + f.what());
    }
    if (sewed.IsNull() || countFaces(sewed) == 0) return R::failure(ErrorCode::OperationFailed, "mesh to body: sewing gave no faces");

    MeshBody body;
    body.info.triangles = triangles;
    body.info.skipped = skipped;
    std::map<const TopoDS_TShape*, bool> openFaces;
    analyseEdges(sewed, body.info.freeEdges, body.info.nonManifoldEdges, &openFaces);

    // Shells and the faces that belong to no shell.
    std::vector<TopoDS_Shape> parts;
    BRep_Builder bb;
    for (TopExp_Explorer ex(sewed, TopAbs_SHELL); ex.More(); ex.Next()) {
        const TopoDS_Shell shell = TopoDS::Shell(ex.Current());
        bool open = false;
        for (TopExp_Explorer fx(shell, TopAbs_FACE); fx.More(); fx.Next())
            if (openFaces.count(fx.Current().TShape().get())) open = true;
        if (!open) {
            ShapeFix_Solid fix;
            TopoDS_Shape solid;
            try {
                solid = fix.SolidFromShell(shell);
            } catch (const Standard_Failure&) {
            }
            if (!solid.IsNull() && solid.ShapeType() == TopAbs_SOLID) {
                parts.push_back(solid);
                ++body.info.shells;
                continue;
            }
        }
        parts.push_back(shell);
        ++body.info.shells;
    }
    for (TopExp_Explorer fx(sewed, TopAbs_FACE, TopAbs_SHELL); fx.More(); fx.Next()) {
        // A face that closes on itself (a whole sphere) is a shell of one face.
        if (!openFaces.count(fx.Current().TShape().get())) {
            TopoDS_Shell shell;
            bb.MakeShell(shell);
            bb.Add(shell, fx.Current());
            try {
                const TopoDS_Shape solid = ShapeFix_Solid().SolidFromShell(shell);
                if (!solid.IsNull() && solid.ShapeType() == TopAbs_SOLID) {
                    parts.push_back(solid);
                    ++body.info.shells;
                    continue;
                }
            } catch (const Standard_Failure&) {
            }
        }
        parts.push_back(fx.Current());
    }

    bool allSolid = true;
    for (const auto& p : parts) allSolid = allSolid && p.ShapeType() == TopAbs_SOLID;
    body.info.closed = allSolid && body.info.freeEdges.empty();
    TopoDS_Shape shape;
    if (parts.size() == 1) {
        shape = parts[0];
    } else {
        TopoDS_Compound c;
        bb.MakeCompound(c);
        for (const auto& p : parts) bb.Add(c, p);
        shape = c;
    }
    if (unify) {
        try {
            ShapeUpgrade_UnifySameDomain usd(shape, true, true, false);
            usd.SetLinearTolerance(std::max(1.0e-6, diagonal * 1.0e-6));
            usd.SetAngularTolerance(1.0e-6);
            usd.Build();
            const TopoDS_Shape united = usd.Shape();
            if (!united.IsNull() && countFaces(united) > 0 && isValid(united)) shape = united;
        } catch (const Standard_Failure&) {
        }
    }
    body.shape = shape;
    body.info.faces = countFaces(shape);
    return body;
}

TopoDS_Face triangleFace(const TriangleMesh& mesh, std::uint32_t triangle, double diagonal) {
    const auto& t = mesh.triangles[triangle];
    const Vec& a = mesh.vertices[t[0]];
    const Vec& b = mesh.vertices[t[1]];
    const Vec& c = mesh.vertices[t[2]];
    if (norm(cross(sub(b, a), sub(c, a))) <= 1.0e-12 * diagonal * diagonal) return {};
    try {
        BRepBuilderAPI_MakePolygon poly(pnt(a), pnt(b), pnt(c), true);
        if (!poly.IsDone()) return {};
        BRepBuilderAPI_MakeFace face(poly.Wire(), true);
        if (!face.IsDone()) return {};
        return face.Face();
    } catch (const Standard_Failure&) {
        return {};
    }
}

bool isValidShape(const TopoDS_Shape& shape) { return isValid(shape); }

double shapeVolume(const TopoDS_Shape& shape) {
    GProp_GProps props;
    BRepGProp::VolumeProperties(shape, props);
    return props.Mass();
}

Result<MeshBody> meshToBody(const TriangleMesh& mesh, const MeshToBodyParams& params) {
    using R = Result<MeshBody>;
    if (mesh.triangles.empty()) return R::failure(ErrorCode::InvalidInput, "mesh to body: the mesh has no triangle");
    if (!validMesh(mesh)) return R::failure(ErrorCode::InvalidInput, "mesh to body: the mesh has an index out of range or a non-finite coordinate");
    if (!std::isfinite(params.sewTolerance) || params.sewTolerance < 0.0)
        return R::failure(ErrorCode::InvalidInput, "mesh to body: the sewing tolerance must not be negative");
    const double diag = diagonalOf(mesh);
    const double sewTol = params.sewTolerance > 0.0 ? params.sewTolerance : std::max(1.0e-7, diag * 1.0e-7);
    std::vector<TopoDS_Face> faces;
    std::size_t skipped = 0;
    for (std::uint32_t t = 0; t < mesh.triangles.size(); ++t) {
        const TopoDS_Face f = triangleFace(mesh, t, diag);
        if (f.IsNull()) ++skipped;
        else faces.push_back(f);
    }
    return finishBody(faces, sewTol, diag, params.unify, faces.size(), skipped);
}

Result<TriangleMesh> meshOfShape(const TopoDS_Shape& shape, double linearDeflection) {
    kernel::MeshExportParams p;
    p.linearDeflection = linearDeflection;
    return kernel::meshForExport(kernel::Shape(shape), p);
}

// ---------------------------------------------------------------- clip

Result<TriangleMesh> clipMesh(const TriangleMesh& mesh, const kernel::SectionPlane& plane, bool cap) {
    using R = Result<TriangleMesh>;
    const Vec n = plane.normal;
    const double len = norm(n);
    if (!(len > 0.0) || !std::isfinite(len)) return R::failure(ErrorCode::InvalidInput, "clip mesh: the plane normal must not be zero");
    if (mesh.triangles.empty() || !validMesh(mesh)) return R::failure(ErrorCode::InvalidInput, "clip mesh: the mesh is empty or malformed");
    if (cap) {
        if (!kernel::meshProperties(mesh).closed)
            return R::failure(ErrorCode::InvalidInput, "clip mesh: a capped cut needs a closed mesh");
        auto body = meshToBody(mesh);
        if (!body) return R::failure(body.error().code, body.error().message);
        if (!body.value().info.closed) return R::failure(ErrorCode::OperationFailed, "clip mesh: the mesh does not make a solid");
        auto clipped = kernel::clipByPlane(kernel::Shape(body.value().shape), plane);
        if (!clipped) return R::failure(clipped.error().code, clipped.error().message);
        if (!TopExp_Explorer(clipped.value().occt(), TopAbs_FACE).More())
            return R::failure(ErrorCode::OperationFailed, "clip mesh: nothing is left on the kept side of the plane");
        return meshOfShape(clipped.value().occt(), 1.0e-3 * std::max(diagonalOf(mesh), 1.0));
    }
    const Vec un = {n[0] / len, n[1] / len, n[2] / len};
    const Vec o = plane.origin;
    std::vector<double> d(mesh.vertices.size());
    for (std::size_t i = 0; i < d.size(); ++i) d[i] = dot(sub(mesh.vertices[i], o), un);
    TriangleMesh out;
    out.vertices = mesh.vertices;
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::uint32_t> cut;
    auto crossing = [&](std::uint32_t a, std::uint32_t b) {
        const auto key = std::minmax(a, b);
        auto it = cut.find({key.first, key.second});
        if (it != cut.end()) return it->second;
        const Vec& p = out.vertices[key.first];
        const Vec& q = out.vertices[key.second];
        const double t = d[key.first] / (d[key.first] - d[key.second]);
        const std::uint32_t id = static_cast<std::uint32_t>(out.vertices.size());
        out.vertices.push_back({p[0] + t * (q[0] - p[0]), p[1] + t * (q[1] - p[1]), p[2] + t * (q[2] - p[2])});
        cut.emplace(std::make_pair(key.first, key.second), id);
        return id;
    };
    for (const auto& t : mesh.triangles) {
        std::vector<std::uint32_t> poly;
        for (int k = 0; k < 3; ++k) {
            const std::uint32_t a = t[k];
            const std::uint32_t b = t[(k + 1) % 3];
            const bool ain = d[a] <= 0.0;
            if (ain) poly.push_back(a);
            if ((d[a] < 0.0 && d[b] > 0.0) || (d[a] > 0.0 && d[b] < 0.0)) poly.push_back(crossing(a, b));
        }
        if (poly.size() < 3) continue;
        // A triangle that only touches the plane from the removed side is dropped.
        if (std::all_of(poly.begin(), poly.end(), [&](std::uint32_t i) { return i < d.size() && d[i] == 0.0; })) continue;
        for (std::size_t i = 1; i + 1 < poly.size(); ++i) out.triangles.push_back({poly[0], poly[i], poly[i + 1]});
    }
    if (out.triangles.empty()) return R::failure(ErrorCode::OperationFailed, "clip mesh: nothing is left on the kept side of the plane");
    // Drop the vertices that no triangle uses.
    std::vector<std::int64_t> remap(out.vertices.size(), -1);
    TriangleMesh packed;
    for (auto& t : out.triangles)
        for (int k = 0; k < 3; ++k) {
            if (remap[t[k]] < 0) {
                remap[t[k]] = static_cast<std::int64_t>(packed.vertices.size());
                packed.vertices.push_back(out.vertices[t[k]]);
            }
            t[k] = static_cast<std::uint32_t>(remap[t[k]]);
        }
    packed.triangles = std::move(out.triangles);
    return packed;
}

}  // namespace bendcore::modeling
