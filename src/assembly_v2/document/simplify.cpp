// Simplification of large assemblies (docs/assembly/LARGE_ASSEMBLIES.md).
#include <bendcore/assembly_v2/simplify.hpp>

#include <bendcore/kernel/shape.hpp>
#include <bendcore/kernel/tessellation.hpp>

#include "visibility.hpp"

#include <BRepAlgoAPI_Defeaturing.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_MakeSolid.hxx>
#include <BRepBuilderAPI_Sewing.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepClass3d.hxx>
#include <BRepClass3d_SolidClassifier.hxx>
#include <BRepGProp.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <ShapeFix_Solid.hxx>
#include <ShapeUpgrade_UnifySameDomain.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_IndexedDataMapOfShapeListOfShape.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <TopTools_ListOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Shell.hxx>
#include <TopoDS_Solid.hxx>
#include <gp_Quaternion.hxx>
#include <gp_Trsf.hxx>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace bendcore::assembly_v2 {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

const char* toString(ExclusionReason reason) noexcept {
    switch (reason) {
        case ExclusionReason::Small: return "small";
        case ExclusionReason::Fastener: return "fastener";
        case ExclusionReason::Internal: return "internal";
        case ExclusionReason::Listed: return "listed";
    }
    return "listed";
}

namespace {

std::array<float, 3> apply(const Transform& t, const Vec3& p) {
    const Vec3 q = t.applyToPoint(p);
    return {static_cast<float>(q.x()), static_cast<float>(q.y()), static_cast<float>(q.z())};
}

void appendTriangles(const kernel::Mesh& m, const Transform& world, std::vector<Triangle>& out) {
    auto v = [&](std::uint32_t i) {
        return apply(world, Vec3(m.positions[i * 3], m.positions[i * 3 + 1], m.positions[i * 3 + 2]));
    };
    for (std::size_t i = 0; i + 2 < m.indices.size(); i += 3)
        out.push_back({v(m.indices[i]), v(m.indices[i + 1]), v(m.indices[i + 2])});
}

// True if `path` starts with one of the paths of `list`.
bool listed(const std::vector<std::vector<std::uint32_t>>& list, const OccurrencePath& path) {
    return std::any_of(list.begin(), list.end(), [&](const std::vector<std::uint32_t>& p) {
        return p.size() <= path.size() && std::equal(p.begin(), p.end(), path.begin());
    });
}

Result<std::vector<Exclusion>> evaluate(const AssemblyDocument& doc, const std::vector<PlacedOccurrence>& placed,
                                        const SimplifyRules& rules) {
    std::vector<Exclusion> out;
    std::vector<std::size_t> candidates;  // not excluded yet, for the internal test
    for (std::size_t i = 0; i < placed.size(); ++i) {
        const PlacedOccurrence& p = placed[i];
        if (listed(rules.exclude, p.path)) {
            out.push_back({p.path, ExclusionReason::Listed});
            continue;
        }
        const bool kept = listed(rules.keep, p.path);
        if (!kept && (rules.minSize > 0.0 || rules.excludeFasteners)) {
            const auto cache = doc.geometryCache(p.definition);
            if (!cache)
                return Error{ErrorCode::InvalidInput, "part '" + doc.definitionInfo(p.definition).name + "' has no geometry"};
            if (rules.excludeFasteners && (p.fastener || cache->properties.fastener)) {
                out.push_back({p.path, ExclusionReason::Fastener});
                continue;
            }
            if (rules.minSize > 0.0 && cache->properties.diagonal() < rules.minSize) {
                out.push_back({p.path, ExclusionReason::Small});
                continue;
            }
        }
        candidates.push_back(i);
    }
    if (!rules.excludeInternal) return out;
    // Visibility among the remaining parts, on the coarsest level of detail: a software ID buffer along the 26
    // directions (visibility.hpp); the part that gets no pixel is internal.
    std::vector<std::vector<Triangle>> surfaces(candidates.size());
    for (std::size_t k = 0; k < candidates.size(); ++k) {
        const PlacedOccurrence& p = placed[candidates[k]];
        const auto cache = doc.geometryCache(p.definition);
        if (!cache)
            return Error{ErrorCode::InvalidInput, "part '" + doc.definitionInfo(p.definition).name + "' has no geometry"};
        appendTriangles(cache->lods.back(), p.world, surfaces[k]);
    }
    const std::vector<bool> seen = visibleSurfaces(surfaces);
    for (std::size_t k = 0; k < candidates.size(); ++k) {
        const PlacedOccurrence& p = placed[candidates[k]];
        if (!listed(rules.keep, p.path) && !seen[k]) out.push_back({p.path, ExclusionReason::Internal});
    }
    return out;
}

std::set<OccurrencePath> pathsOf(const std::vector<Exclusion>& e) {
    std::set<OccurrencePath> out;
    for (const Exclusion& x : e) out.insert(x.path);
    return out;
}

double volumeOf(const TopoDS_Shape& s) {
    GProp_GProps props;
    BRepGProp::VolumeProperties(s, props);
    return std::abs(props.Mass());
}

std::size_t faceCount(const TopoDS_Shape& s) {
    TopTools_IndexedMapOfShape faces;
    TopExp::MapShapes(s, TopAbs_FACE, faces);
    return static_cast<std::size_t>(faces.Extent());
}

std::vector<TopoDS_Solid> solidsOf(const TopoDS_Shape& s) {
    std::vector<TopoDS_Solid> out;
    for (TopExp_Explorer e(s, TopAbs_SOLID); e.More(); e.Next()) out.push_back(TopoDS::Solid(e.Current()));
    return out;
}

TopoDS_Shape compoundOf(const std::vector<TopoDS_Solid>& solids) {
    if (solids.size() == 1) return solids.front();
    BRep_Builder builder;
    TopoDS_Compound c;
    builder.MakeCompound(c);
    for (const TopoDS_Solid& s : solids) builder.Add(c, s);
    return c;
}

// The solid bounded by the outer shell only: internal voids are filled. Faces of a shell that is
// not closed are sewn first.
Result<TopoDS_Solid> outerSolid(const TopoDS_Solid& solid) {
    TopoDS_Shell shell = BRepClass3d::OuterShell(solid);
    if (shell.IsNull()) return Error{ErrorCode::OperationFailed, "a solid of the union has no outer shell"};
    if (!BRep_Tool::IsClosed(shell)) {
        BRepBuilderAPI_Sewing sewing(1e-6);
        for (TopExp_Explorer e(shell, TopAbs_FACE); e.More(); e.Next()) sewing.Add(e.Current());
        sewing.Perform();
        TopExp_Explorer s(sewing.SewedShape(), TopAbs_SHELL);
        if (!s.More()) return Error{ErrorCode::OperationFailed, "sewing the outer faces gave no shell"};
        shell = TopoDS::Shell(s.Current());
    }
    ShapeFix_Solid fix;
    const TopoDS_Solid out = fix.SolidFromShell(shell);
    if (out.IsNull()) return Error{ErrorCode::OperationFailed, "the outer shell does not bound a solid"};
    return out;
}

// True if solid `a` lies inside solid `b` (the union already removed crossings).
bool inside(const TopoDS_Solid& a, const TopoDS_Solid& b) {
    TopExp_Explorer v(a, TopAbs_VERTEX);
    if (!v.More()) return false;
    BRepClass3d_SolidClassifier c(b, BRep_Tool::Pnt(TopoDS::Vertex(v.Current())), 1e-7);
    return c.State() == TopAbs_IN;
}

// Faces invisible from outside (by rays against the tessellation of the shape itself).
Result<std::vector<bool>> invisibleFaces(const TopoDS_Shape& shape, const TopTools_IndexedMapOfShape& faces) {
    kernel::TessellationParams params;
    Bnd_Box box;
    BRepBndLib::Add(shape, box);
    double x0, y0, z0, x1, y1, z1;
    box.Get(x0, y0, z0, x1, y1, z1);
    params.linearDeflection = std::max(1e-3, 0.002 * std::hypot(x1 - x0, y1 - y0, z1 - z0));
    params.requireAllFaces = false;
    auto mesh = kernel::tessellate(kernel::Shape(shape), params);
    if (!mesh) return mesh.error();
    auto index = kernel::TopologyIndex::build(kernel::Shape(shape));
    if (!index) return index.error();
    std::vector<Triangle> all;
    appendTriangles(mesh.value(), Transform::identity(), all);
    // Every face is a surface of the ID buffer; the faces that get no pixel are invisible.
    std::vector<std::vector<Triangle>> surfaces;
    std::vector<std::size_t> faceOf;
    for (const kernel::FaceSpan& span : mesh.value().faceSpans) {
        std::vector<Triangle> surface(all.begin() + span.firstIndex / 3, all.begin() + (span.firstIndex + span.indexCount) / 3);
        const int i = faces.FindIndex(index.value().faces().at(span.faceIndex).face);
        if (i > 0 && !surface.empty()) {
            faceOf.push_back(static_cast<std::size_t>(i - 1));
            surfaces.push_back(std::move(surface));
        }
    }
    const std::vector<bool> seen = visibleSurfaces(surfaces);
    std::vector<bool> out(static_cast<std::size_t>(faces.Extent()), false);
    for (std::size_t k = 0; k < surfaces.size(); ++k) out[faceOf[k]] = !seen[k];
    return out;
}

double diagonalOf(const std::vector<TopoDS_Shape>& shapes) {
    Bnd_Box box;
    for (const TopoDS_Shape& s : shapes) BRepBndLib::Add(s, box);
    if (box.IsVoid()) return 0.0;
    double x0, y0, z0, x1, y1, z1;
    box.Get(x0, y0, z0, x1, y1, z1);
    return std::hypot(x1 - x0, y1 - y0, z1 - z0);
}

// Connected groups (by shared edges) of the faces marked in `mark`.
std::vector<std::vector<TopoDS_Shape>> groupsOf(const TopoDS_Shape& shape, const TopTools_IndexedMapOfShape& faces,
                                                const std::vector<bool>& mark) {
    TopTools_IndexedDataMapOfShapeListOfShape edges;
    TopExp::MapShapesAndAncestors(shape, TopAbs_EDGE, TopAbs_FACE, edges);
    std::vector<bool> seen(mark.size(), false);
    std::vector<std::vector<TopoDS_Shape>> out;
    for (std::size_t start = 0; start < mark.size(); ++start) {
        if (!mark[start] || seen[start]) continue;
        std::vector<std::size_t> queue{start};
        seen[start] = true;
        std::vector<TopoDS_Shape> group;
        while (!queue.empty()) {
            const std::size_t i = queue.back();
            queue.pop_back();
            const TopoDS_Shape& face = faces.FindKey(static_cast<int>(i + 1));
            group.push_back(face);
            for (TopExp_Explorer e(face, TopAbs_EDGE); e.More(); e.Next()) {
                const int k = edges.FindIndex(e.Current());
                if (k == 0) continue;
                for (const TopoDS_Shape& other : edges.FindFromIndex(k)) {
                    const int j = faces.FindIndex(other) - 1;
                    if (j >= 0 && mark[static_cast<std::size_t>(j)] && !seen[static_cast<std::size_t>(j)]) {
                        seen[static_cast<std::size_t>(j)] = true;
                        queue.push_back(static_cast<std::size_t>(j));
                    }
                }
            }
        }
        out.push_back(std::move(group));
    }
    return out;
}

// Removes small (diagonal < minFeature) and, optionally, invisible face groups with
// BRepAlgoAPI_Defeaturing, one group at a time. keepVolume: a removal that reduces the volume is
// refused. Returns the number of removed groups; `shape` is updated.
Result<std::size_t> defeature(TopoDS_Shape& shape, double minFeature, bool removeInvisible, bool keepVolume) {
    std::size_t removed = 0;
    std::vector<Vec3> refused;  // centres of the groups defeaturing could not remove
    for (int pass = 0; pass < 2000; ++pass) {
        TopTools_IndexedMapOfShape faces;
        TopExp::MapShapes(shape, TopAbs_FACE, faces);
        std::vector<bool> mark(static_cast<std::size_t>(faces.Extent()), false);
        if (minFeature > 0.0)
            for (int i = 1; i <= faces.Extent(); ++i)
                mark[static_cast<std::size_t>(i - 1)] = diagonalOf({faces.FindKey(i)}) < minFeature;
        if (removeInvisible) {
            auto hidden = invisibleFaces(shape, faces);
            if (!hidden) return hidden.error();
            for (std::size_t i = 0; i < mark.size(); ++i) mark[i] = mark[i] || hidden.value()[i];
        }
        const double before = volumeOf(shape);
        bool changed = false;
        for (const std::vector<TopoDS_Shape>& group : groupsOf(shape, faces, mark)) {
            Bnd_Box box;
            for (const TopoDS_Shape& f : group) BRepBndLib::Add(f, box);
            double x0, y0, z0, x1, y1, z1;
            box.Get(x0, y0, z0, x1, y1, z1);
            const Vec3 centre((x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2);
            if (std::any_of(refused.begin(), refused.end(), [&](const Vec3& c) { return (c - centre).norm() < 1e-6; }))
                continue;
            TopTools_ListOfShape list;
            for (const TopoDS_Shape& f : group) list.Append(f);
            BRepAlgoAPI_Defeaturing op;
            op.SetShape(shape);
            op.AddFacesToRemove(list);
            op.SetRunParallel(false);
            op.Build();
            bool accept = op.IsDone() && !op.HasErrors() && !op.Shape().IsNull();
            if (accept) {
                const TopoDS_Shape result = op.Shape();
                accept = !solidsOf(result).empty() && faceCount(result) < static_cast<std::size_t>(faces.Extent()) &&
                         BRepCheck_Analyzer(result).IsValid() &&
                         (!keepVolume || volumeOf(result) >= before * (1.0 - 1e-9) - 1e-9);
                if (accept) {
                    shape = result;
                    ++removed;
                    changed = true;
                    break;  // the faces of the result are new: group them again
                }
            }
            refused.push_back(centre);
        }
        if (!changed) break;
    }
    return removed;
}

// Parts below the occurrence at `path` (empty: all), placed in the frame of that occurrence.
Result<std::vector<PlacedOccurrence>> partsUnder(const AssemblyDocument& doc, const OccurrencePath& path,
                                                 PlacedGeometry geometry) {
    if (path.empty()) return doc.placedParts(nullptr, nullptr, false, geometry);
    const auto world = doc.occurrenceWorld(path);
    if (!world) return Error{ErrorCode::InvalidInput, "the source of the shrinkwrap is not an occurrence of the document"};
    auto placed = doc.placedPartsUnder(path, geometry);
    if (!placed) return placed.error();
    const Transform back = world->inverse();
    for (PlacedOccurrence& p : placed.value()) p.world = back * p.world;
    return placed;
}

TopoDS_Shape located(const TopoDS_Shape& shape, const Transform& t) {
    gp_Trsf trsf;
    const Quat q = t.rotation.normalized();
    trsf.SetTransformation(gp_Quaternion(q.x(), q.y(), q.z(), q.w()), gp_Vec(t.position.x(), t.position.y(), t.position.z()));
    return shape.Moved(TopLoc_Location(trsf));
}

}  // namespace

Result<std::vector<Exclusion>> evaluateRules(const AssemblyDocument& document, const SimplifyRules& rules) {
    auto placed = document.placedParts(nullptr, nullptr, false, PlacedGeometry::Placements);
    if (!placed) return placed.error();
    return evaluate(document, placed.value(), rules);
}

Result<ShrinkwrapResult> shrinkwrap(const AssemblyDocument& document, OccurrenceId occurrence,
                                    const ShrinkwrapOptions& options) {
    if (occurrence == 0) return shrinkwrapAt(document, {}, options);
    // The public command wraps a top-level component (or the whole assembly).
    const auto parent = document.parentOf(occurrence);
    if (!document.findOccurrence(occurrence) || !parent || *parent != document.root())
        return Error{ErrorCode::InvalidInput, "occurrence " + std::to_string(occurrence) + " is not a top-level component"};
    return shrinkwrapAt(document, {occurrence}, options);
}

Result<ShrinkwrapResult> shrinkwrapAt(const AssemblyDocument& document, const OccurrencePath& source,
                                      const ShrinkwrapOptions& options) {
    if (!std::isfinite(options.minFeature) || options.minFeature < 0.0)
        return Error{ErrorCode::InvalidInput, "the smallest feature size must be >= 0"};
    try {
        auto parts = partsUnder(document, source, PlacedGeometry::Shapes);
        if (!parts) return parts.error();
        // Rules work on the paths of the document (from the top level).
        auto excluded = evaluateRules(document, options.rules);
        if (!excluded) return excluded.error();
        const std::set<OccurrencePath> skip = pathsOf(excluded.value());
        ShrinkwrapResult out;
        for (const Exclusion& e : excluded.value())
            if (source.empty() || (e.path.size() >= source.size() && std::equal(source.begin(), source.end(), e.path.begin())))
                out.excluded.push_back(e);
        TopTools_ListOfShape bodies;
        for (const PlacedOccurrence& p : parts.value()) {
            if (skip.count(p.path)) continue;
            const TopoDS_Shape shape = document.definition(p.definition).shape;
            if (shape.IsNull())
                return Error{ErrorCode::InvalidInput, "part '" + p.pathName + "' has no geometry"};
            for (const TopoDS_Solid& s : solidsOf(located(shape, p.world))) bodies.Append(s);
            ++out.bodies;
        }
        if (bodies.IsEmpty()) return Error{ErrorCode::InvalidInput, "no solid bodies to wrap"};
        TopoDS_Shape united = bodies.First();
        if (bodies.Extent() > 1) {
            TopTools_ListOfShape arguments, tools;
            arguments.Append(bodies.First());
            for (const TopoDS_Shape& s : bodies)
                if (!s.IsSame(bodies.First())) tools.Append(s);
            BRepAlgoAPI_Fuse fuse;
            fuse.SetArguments(arguments);
            fuse.SetTools(tools);
            fuse.SetRunParallel(false);
            fuse.Build();
            if (!fuse.IsDone() || fuse.HasErrors())
                return Error{ErrorCode::OperationFailed, "the union of the bodies failed"};
            united = fuse.Shape();
        }
        // Outer shells only, then drop the solids that ended up inside another one.
        std::vector<TopoDS_Solid> outer;
        for (const TopoDS_Solid& s : solidsOf(united)) {
            auto o = outerSolid(s);
            if (!o) return o.error();
            outer.push_back(o.value());
        }
        std::vector<TopoDS_Solid> kept;
        for (std::size_t i = 0; i < outer.size(); ++i) {
            bool enclosed = false;
            for (std::size_t j = 0; j < outer.size() && !enclosed; ++j)
                enclosed = i != j && inside(outer[i], outer[j]);
            if (!enclosed) kept.push_back(outer[i]);
        }
        out.facesBefore = faceCount(united);
        std::vector<TopoDS_Solid> finished;
        for (const TopoDS_Solid& s : kept) {
            ShapeUpgrade_UnifySameDomain unify(s, true, true, false);
            unify.Build();
            TopoDS_Shape shape = unify.Shape();
            if (!BRepCheck_Analyzer(shape).IsValid() || volumeOf(shape) < volumeOf(s) * (1.0 - 1e-9)) shape = s;
            auto removed = defeature(shape, options.minFeature, options.removeInvisible, true);
            if (!removed) return removed.error();
            out.featuresRemoved += removed.value();
            for (const TopoDS_Solid& x : solidsOf(shape)) finished.push_back(x);
        }
        out.shape = compoundOf(finished);
        out.solids = finished.size();
        out.facesAfter = faceCount(out.shape);
        for (const TopoDS_Solid& s : finished) out.volume += volumeOf(s);
        return out;
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, std::string("OCCT exception in shrinkwrap: ") + e.what()};
    }
}

namespace {

// FNV-1a over 64-bit words.
struct Fnv {
    std::uint64_t h = 1469598103934665603ULL;
    void word(std::uint64_t v) {
        for (int i = 0; i < 8; ++i) {
            h ^= (v >> (8 * i)) & 0xffu;
            h *= 1099511628211ULL;
        }
    }
    void real(double v, double quantum) { word(static_cast<std::uint64_t>(static_cast<std::int64_t>(std::llround(v / quantum)))); }
};

}  // namespace

std::uint64_t shrinkwrapStamp(const AssemblyDocument& document, const OccurrencePath& source) {
    const auto world = document.occurrenceWorld(source);
    if (!world) return 0;
    auto placed = document.placedPartsUnder(source, PlacedGeometry::Placements);
    if (!placed) return 0;
    // The order of the traversal is the order of the occurrences: the same composition gives the same sequence.
    const Transform back = world->inverse();
    Fnv f;
    f.word(placed.value().size());
    for (const PlacedOccurrence& p : placed.value()) {
        f.word(p.path.size() - source.size());
        for (std::size_t i = source.size(); i < p.path.size(); ++i) f.word(p.path[i]);
        f.word(p.definition);
        f.word(document.definitionInfo(p.definition).revision);
        const Transform rel = back * p.world;
        f.real(rel.position.x(), 1e-4);
        f.real(rel.position.y(), 1e-4);
        f.real(rel.position.z(), 1e-4);
        // The rotation matrix, not the quaternion: q and -q are the same turn.
        const auto r = rel.rotationMatrix();
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) f.real(r(i, j), 1e-7);
    }
    return f.h == 0 ? 1 : f.h;
}

const char* toString(ShrinkwrapState state) noexcept {
    switch (state) {
        case ShrinkwrapState::Current: return "current";
        case ShrinkwrapState::Stale: return "stale";
        case ShrinkwrapState::SourceMissing: return "sourceMissing";
    }
    return "current";
}

std::vector<ShrinkwrapStatus> shrinkwrapStale(const AssemblyDocument& document) {
    std::vector<ShrinkwrapStatus> out;
    for (const Definition& d : document.definitions()) {
        if (d.removed || !d.shrinkwrap) continue;
        ShrinkwrapStatus s;
        s.definition = d.id;
        s.name = d.name;
        s.source = d.shrinkwrap->source;
        const std::uint64_t now = shrinkwrapStamp(document, d.shrinkwrap->source);
        if (now == 0) {
            s.state = ShrinkwrapState::SourceMissing;
            s.message = "the wrapped component is gone from the assembly";
        } else if (now != d.shrinkwrap->stamp) {
            s.state = ShrinkwrapState::Stale;
            s.message = "the composition of the wrapped component changed after the shell was made";
        }
        out.push_back(std::move(s));
    }
    return out;
}

Result<ShrinkwrapUpdate> updateShrinkwrap(AssemblyDocument& document, DefinitionId definition) {
    if (!document.hasDefinition(definition) || document.definitionInfo(definition).kind != DefinitionKind::Part ||
        !document.definitionInfo(definition).shrinkwrap)
        return Error{ErrorCode::InvalidInput, "definition " + std::to_string(definition) + " is not a shrinkwrap shell"};
    ShrinkwrapRecord record = *document.definitionInfo(definition).shrinkwrap;
    const std::uint64_t now = shrinkwrapStamp(document, record.source);
    if (now == 0)
        return Error{ErrorCode::InvalidInput, "the component wrapped by '" + document.definitionInfo(definition).name + "' is gone"};
    ShrinkwrapOptions options;
    options.rules = record.rules;
    options.minFeature = record.minFeature;
    options.removeInvisible = record.removeInvisible;
    auto wrapped = shrinkwrapAt(document, record.source, options);
    if (!wrapped) return wrapped.error();
    auto shape = canonicalPartShape(wrapped.value().shape);
    if (!shape) return shape.error();
    auto replaced = document.replacePartGeometry(definition, PartData{shape.value(), nullptr});
    if (!replaced) return replaced.error();
    record.stamp = now;
    if (auto st = document.setShrinkwrap(definition, std::move(record)); !st) return st.error();
    ShrinkwrapUpdate out;
    out.definition = definition;
    out.result = std::move(wrapped).value();
    out.replace = std::move(replaced).value();
    return out;
}

Result<ShrinkwrapReplacement> replaceWithShrinkwrap(AssemblyDocument& document, OccurrenceId occurrence,
                                                    const ShrinkwrapOptions& options) {
    const Occurrence* o = document.findOccurrence(occurrence);
    if (!o) return Error{ErrorCode::InvalidInput, "unknown occurrence " + std::to_string(occurrence)};
    const Transform placement = o->placement;
    const std::string name = o->name;
    auto wrapped = shrinkwrap(document, occurrence, options);
    if (!wrapped) return wrapped.error();
    auto shape = canonicalPartShape(wrapped.value().shape);
    if (!shape) return shape.error();
    const std::string title = name + " (shrinkwrap)";
    auto definition = document.addPart(title, PartData{shape.value(), nullptr});
    if (!definition) return definition.error();
    auto added = document.addOccurrence(definition.value(), placement, title);
    if (!added) return added.error();
    // The record: what was wrapped and how, and the composition it was made from (the stamp ignores the
    // suppression of the source itself).
    ShrinkwrapRecord record;
    record.source = {occurrence};
    record.rules = options.rules;
    record.minFeature = options.minFeature;
    record.removeInvisible = options.removeInvisible;
    record.stamp = shrinkwrapStamp(document, record.source);
    if (auto s = document.setShrinkwrap(definition.value(), std::move(record)); !s) return s.error();
    if (auto s = document.setOccurrenceSuppressed(occurrence, true); !s) return s.error();
    ShrinkwrapReplacement out;
    out.occurrence = added.value();
    out.definition = definition.value();
    out.result = std::move(wrapped).value();
    return out;
}

Result<SupplierExport> exportSupplierStep(const AssemblyDocument& document, const SupplierOptions& options) {
    if (!std::isfinite(options.minFeature) || options.minFeature < 0.0)
        return Error{ErrorCode::InvalidInput, "the smallest feature size must be >= 0"};
    try {
        auto parts = document.placedParts();
        if (!parts) return parts.error();
        auto excluded = evaluateRules(document, options.rules);
        if (!excluded) return excluded.error();
        const std::set<OccurrencePath> skip = pathsOf(excluded.value());
        SupplierExport out;
        out.excluded = excluded.value();
        kernel::AssemblyDocument x;
        kernel::AssemblyDefinition root;
        root.kind = kernel::DefinitionKind::Assembly;
        root.name = document.name();
        x.definitions.push_back(root);
        std::map<DefinitionId, std::size_t> written;
        for (const PlacedOccurrence& p : parts.value()) {
            if (skip.count(p.path)) continue;
            auto it = written.find(p.definition);
            if (it == written.end()) {
                const Definition& d = document.definition(p.definition);
                if (d.shape.IsNull()) return Error{ErrorCode::InvalidInput, "part '" + d.name + "' has no geometry"};
                TopoDS_Shape shape = d.shape;
                kernel::AssemblyDefinition part;
                part.kind = kernel::DefinitionKind::Part;
                part.name = d.name;
                if (!d.properties.designation.empty()) part.productId = d.properties.designation;
                part.description = d.properties.name;
                part.color = d.color;
                if (options.minFeature > 0.0) {
                    auto removed = defeature(shape, options.minFeature, false, false);
                    if (!removed) return removed.error();
                    out.featuresRemoved += removed.value();
                    if (removed.value() == 0) part.faceColors = d.faceColors;
                } else {
                    part.faceColors = d.faceColors;
                }
                part.shape = kernel::Shape(shape);
                it = written.emplace(p.definition, x.definitions.size()).first;
                x.definitions.push_back(std::move(part));
            }
            kernel::AssemblyComponent c;
            c.name = p.pathName;
            c.definition = it->second;
            gp_Trsf trsf;
            const Quat q = p.world.rotation.normalized();
            trsf.SetTransformation(gp_Quaternion(q.x(), q.y(), q.z(), q.w()),
                                   gp_Vec(p.world.position.x(), p.world.position.y(), p.world.position.z()));
            c.location = TopLoc_Location(trsf);
            x.definitions[0].components.push_back(std::move(c));
            ++out.parts;
        }
        if (out.parts == 0) return Error{ErrorCode::InvalidInput, "the rules exclude every component"};
        x.roots = {0};
        out.definitions = written.size();
        auto step = kernel::writeStepAssembly(x, options.step);
        if (!step) return step.error();
        out.step = std::move(step).value();
        return out;
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, std::string("OCCT exception in the supplier export: ") + e.what()};
    }
}

}  // namespace bendcore::assembly_v2
