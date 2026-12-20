#include <bendcore/kernel/tessellation.hpp>

#include "occt_failure.hpp"

#include <algorithm>
#include <cmath>
#include <exception>
#include <optional>
#include <utility>
#include <string>
#include <vector>

#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <BRepLProp_SLProps.hxx>
#include <BRepMeshData_Model.hxx>
#include <BRepMesh_Context.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRepMesh_ModelBuilder.hxx>
#include <BRepMesh_ShapeTool.hxx>
#include <BRep_Builder.hxx>
#include <Bnd_Box.hxx>
#include <NCollection_DataMap.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS_Compound.hxx>
#include <BRepTools.hxx>
#include <BRep_Tool.hxx>
#include <IMeshTools_Parameters.hxx>
#include <NCollection_IndexedDataMap.hxx>
#include <NCollection_List.hxx>
#include <OSD_ThreadPool.hxx>
#include <Poly_Polygon3D.hxx>
#include <Poly_PolygonOnTriangulation.hxx>
#include <Poly_Triangulation.hxx>
#include <Precision.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopLoc_Location.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>

namespace bendcore::kernel {

using detail::failureText;

namespace {

using EdgeFaceMap = NCollection_IndexedDataMap<TopoDS_Shape, NCollection_List<TopoDS_Shape>, TopTools_ShapeMapHasher>;

// Calls fn(thread, i) for i in [0, count): on OCCT's default thread pool when parallel (the
// cores in native, the module's threads in WebAssembly with pthreads; the calling thread only
// in the single-threaded module), else in order in the calling thread. Every call writes only
// its own slot, so the result does not depend on the thread count.
template <typename Fn>
void forEachIndex(bool parallel, std::size_t count, Fn&& fn) {
    if (count == 0) {
        return;
    }
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
    parallel = false;  // WebAssembly without pthreads: no threads to start
#endif
    if (parallel && count > 1) {
        const occ::handle<OSD_ThreadPool>& pool = OSD_ThreadPool::DefaultPool();
        if (!pool.IsNull() && pool->NbThreads() > 1) {
            OSD_ThreadPool::Launcher launcher(*pool, static_cast<int>(std::min<std::size_t>(count, pool->NbThreads())));
            if (launcher.NbThreads() > 1) {
                launcher.Perform(0, static_cast<int>(count), fn);
                return;
            }
        }
    }
    for (std::size_t i = 0; i < count; ++i) {
        fn(-1, static_cast<int>(i));
    }
}

void appendPoint(std::vector<float>& out, const gp_XYZ& p) {
    out.push_back(static_cast<float>(p.X()));
    out.push_back(static_cast<float>(p.Y()));
    out.push_back(static_cast<float>(p.Z()));
}

void writePoint(float* out, const gp_XYZ& p) {
    out[0] = static_cast<float>(p.X());
    out[1] = static_cast<float>(p.Y());
    out[2] = static_cast<float>(p.Z());
}

// Place of one face in the output arrays: counts from its triangulation, offsets by a prefix
// sum over the faces in TopologyIndex order (the layout does not depend on threads).
struct FaceSlot {
    occ::handle<Poly_Triangulation> tri;  // null: no triangulation (Mesh::missingFaces)
    TopLoc_Location location;
    std::size_t nodeBase = 0;   // first vertex
    std::size_t indexBase = 0;  // first entry of Mesh::indices
};

// Writes the triangulation of one face into its slot of mesh.positions/normals/indices. Reads
// only the face, so faces are written in parallel.
void writeFace(const TopoDS_Face& face, const FaceSlot& slot, Mesh& mesh) {
    const Poly_Triangulation& tri = *slot.tri;
    const gp_Trsf trsf = slot.location.Transformation();
    const bool reversed = face.Orientation() == TopAbs_REVERSED;
    const int nbNodes = tri.NbNodes();
    const auto base = static_cast<std::uint32_t>(slot.nodeBase);

    std::vector<gp_XYZ> nodes(nbNodes);
    for (int n = 1; n <= nbNodes; ++n) {
        nodes[n - 1] = tri.Node(n).Transformed(trsf).XYZ();
    }

    // Triangles in outward winding: the triangulation follows the surface parametrisation
    // (Du x Dv), which points inward on a REVERSED face.
    std::uint32_t* index = mesh.indices.data() + slot.indexBase;
    std::vector<gp_XYZ> fanNormals(nbNodes, gp_XYZ(0.0, 0.0, 0.0));
    for (int t = 1; t <= tri.NbTriangles(); ++t) {
        int n1 = 0, n2 = 0, n3 = 0;
        tri.Triangle(t).Get(n1, n2, n3);
        if (reversed) {
            std::swap(n2, n3);
        }
        *index++ = base + static_cast<std::uint32_t>(n1 - 1);
        *index++ = base + static_cast<std::uint32_t>(n2 - 1);
        *index++ = base + static_cast<std::uint32_t>(n3 - 1);
        // Area-weighted triangle normal, used where the surface normal is undefined.
        const gp_XYZ cross = (nodes[n2 - 1] - nodes[n1 - 1]).Crossed(nodes[n3 - 1] - nodes[n1 - 1]);
        fanNormals[n1 - 1] += cross;
        fanNormals[n2 - 1] += cross;
        fanNormals[n3 - 1] += cross;
    }

    // Exact normals from the surface at the node's UV; the adaptor carries the face location,
    // so they come out in global coordinates.
    const bool useSurface = tri.HasUVNodes() && !BRep_Tool::Surface(face).IsNull();
    std::optional<BRepAdaptor_Surface> surface;
    if (useSurface) {
        surface.emplace(face, false);
    }
    float* position = mesh.positions.data() + 3 * slot.nodeBase;
    float* normalOut = mesh.normals.data() + 3 * slot.nodeBase;
    for (int n = 1; n <= nbNodes; ++n) {
        writePoint(position + 3 * (n - 1), nodes[n - 1]);
        gp_XYZ normal = fanNormals[n - 1];
        bool fromSurface = false;
        if (surface) {
            const gp_Pnt2d uv = tri.UVNode(n);
            BRepLProp_SLProps props(*surface, uv.X(), uv.Y(), 1, Precision::Confusion());
            if (props.IsNormalDefined()) {
                normal = props.Normal().XYZ();
                if (reversed) {
                    normal.Reverse();
                }
                fromSurface = true;
            }
        }
        if (!fromSurface) {
            const double length = normal.Modulus();
            if (length > 0.0) {
                normal /= length;
            }
        }
        writePoint(normalOut + 3 * (n - 1), normal);
    }
}

// Polyline of one edge: its polygon on the triangulation of an adjacent face, or its own 3D
// polygon for an edge without faces. Empty when neither exists. Reads only, so edges are
// processed in parallel.
std::optional<EdgePolyline> edgePolyline(const TopoDS_Edge& edge, std::uint32_t edgeIndex,
                                         const EdgeFaceMap& edgeFaces) {
    EdgePolyline polyline;
    polyline.edgeIndex = edgeIndex;
    if (const NCollection_List<TopoDS_Shape>* faces = edgeFaces.Seek(edge)) {
        for (const TopoDS_Shape& faceShape : *faces) {
            TopLoc_Location location;
            const occ::handle<Poly_Triangulation>& tri =
                BRep_Tool::Triangulation(TopoDS::Face(faceShape), location);
            if (tri.IsNull()) {
                continue;
            }
            const occ::handle<Poly_PolygonOnTriangulation>& polygon =
                BRep_Tool::PolygonOnTriangulation(edge, tri, location);
            if (polygon.IsNull() || polygon->NbNodes() < 2) {
                continue;
            }
            const gp_Trsf trsf = location.Transformation();
            for (int i = 1; i <= polygon->NbNodes(); ++i) {
                appendPoint(polyline.points, tri->Node(polygon->Node(i)).Transformed(trsf).XYZ());
            }
            return polyline;
        }
    }
    TopLoc_Location location;
    const occ::handle<Poly_Polygon3D>& polygon = BRep_Tool::Polygon3D(edge, location);
    if (polygon.IsNull() || polygon->NbNodes() < 2) {
        return std::nullopt;
    }
    const gp_Trsf trsf = location.Transformation();
    const NCollection_Array1<gp_Pnt>& nodes = polygon->Nodes();
    for (int i = nodes.Lower(); i <= nodes.Upper(); ++i) {
        appendPoint(polyline.points, nodes(i).Transformed(trsf).XYZ());
    }
    return polyline;
}

// Model builder of one batch that keeps the size of the whole shape: with relative deflection
// BRepMesh scales the edge deflection by the largest dimension of the meshed shape
// (BRepMesh_Deflection::ComputeAbsoluteDeflection), so a batch must use the value of the whole
// shape to give the same edges as one call on the whole shape.
class WholeShapeSizeModelBuilder : public BRepMesh_ModelBuilder {
public:
    explicit WholeShapeSizeModelBuilder(double maxSize) : maxSize_(maxSize) {}

protected:
    occ::handle<IMeshData_Model> performInternal(const TopoDS_Shape& shape,
                                                 const IMeshTools_Parameters& parameters) override {
        occ::handle<IMeshData_Model> model = BRepMesh_ModelBuilder::performInternal(shape, parameters);
        if (parameters.Relative) {
            if (auto data = occ::down_cast<BRepMeshData_Model>(model); !data.IsNull()) {
                data->SetMaxSize(maxSize_);
            }
        }
        return model;
    }

private:
    double maxSize_;
};

// Union-find over the meshing items (faces without location, then free edges).
struct DisjointSets {
    std::vector<std::uint32_t> parent;
    std::uint32_t add() {
        parent.push_back(static_cast<std::uint32_t>(parent.size()));
        return parent.back();
    }
    std::uint32_t find(std::uint32_t i) {
        while (parent[i] != i) {
            parent[i] = parent[parent[i]];
            i = parent[i];
        }
        return i;
    }
    void unite(std::uint32_t a, std::uint32_t b) {
        a = find(a);
        b = find(b);
        if (a != b) {
            parent[std::max(a, b)] = std::min(a, b);
        }
    }
};

using ShapeIdMap = NCollection_DataMap<TopoDS_Shape, std::uint32_t, TopTools_ShapeMapHasher>;

// Splits the shape into batches of independent parts. Two faces belong to one part when they
// share an edge or are one face placed twice; a free edge (not on a face) joins the part of a
// face that has it, or is a part of its own. BRepMesh discretises an edge from all faces of
// the model that bound it and meshes a face from its own edges only, so meshing the parts
// separately gives the same triangulation as one run on the whole shape. Parts are packed
// whole, in the order of their first face in the topology index, into batches of at most
// faceLimit faces (a larger part makes a batch of its own). Each face goes in once, at its
// first placement, as BRepMesh itself meshes a face placed twice only once.
std::vector<TopoDS_Compound> meshingBatches(const Shape& shape, const TopologyIndex& index,
                                            std::size_t faceLimit) {
    const TopLoc_Location noLocation;
    DisjointSets sets;
    ShapeIdMap faceItem;  // face without location -> its item
    ShapeIdMap edgeItem;  // edge without location -> item of the first face or free edge with it
    std::vector<std::uint32_t> itemOfFace(index.faces().size(), 0);
    std::vector<bool> firstPlacement(index.faces().size(), false);
    for (std::size_t i = 0; i < index.faces().size(); ++i) {
        const TopoDS_Shape key = index.faces()[i].face.Located(noLocation);
        if (const std::uint32_t* item = faceItem.Seek(key)) {
            itemOfFace[i] = *item;
            continue;
        }
        const std::uint32_t item = sets.add();
        faceItem.Bind(key, item);
        itemOfFace[i] = item;
        firstPlacement[i] = true;
        for (TopExp_Explorer e(key, TopAbs_EDGE); e.More(); e.Next()) {
            const TopoDS_Shape edgeKey = e.Current().Located(noLocation);
            if (const std::uint32_t* owner = edgeItem.Seek(edgeKey)) {
                sets.unite(item, *owner);
            } else {
                edgeItem.Bind(edgeKey, item);
            }
        }
    }
    std::vector<TopoDS_Shape> freeEdges;
    std::vector<std::uint32_t> itemOfFreeEdge;
    for (TopExp_Explorer e(shape.occt(), TopAbs_EDGE, TopAbs_FACE); e.More(); e.Next()) {
        const TopoDS_Shape edgeKey = e.Current().Located(noLocation);
        std::uint32_t item = 0;
        if (const std::uint32_t* owner = edgeItem.Seek(edgeKey)) {
            item = *owner;
        } else {
            item = sets.add();
            edgeItem.Bind(edgeKey, item);
        }
        freeEdges.push_back(e.Current());
        itemOfFreeEdge.push_back(item);
    }

    std::vector<std::size_t> facesOfPart(sets.parent.size(), 0);
    for (std::size_t i = 0; i < index.faces().size(); ++i) {
        if (firstPlacement[i]) {
            ++facesOfPart[sets.find(itemOfFace[i])];
        }
    }
    constexpr std::uint32_t unassigned = 0xFFFFFFFFu;
    std::vector<std::uint32_t> batchOfPart(sets.parent.size(), unassigned);
    std::vector<std::size_t> batchFaces;
    BRep_Builder builder;
    std::vector<TopoDS_Compound> batches;
    auto add = [&](std::uint32_t item, const TopoDS_Shape& member) {
        const std::uint32_t part = sets.find(item);
        if (batchOfPart[part] == unassigned) {
            const std::size_t faces = facesOfPart[part];
            if (batches.empty() || (batchFaces.back() > 0 && batchFaces.back() + faces > faceLimit)) {
                batches.emplace_back();
                builder.MakeCompound(batches.back());
                batchFaces.push_back(0);
            }
            batchOfPart[part] = static_cast<std::uint32_t>(batches.size() - 1);
            batchFaces.back() += faces;
        }
        builder.Add(batches[batchOfPart[part]], member);
    };
    for (std::size_t i = 0; i < index.faces().size(); ++i) {
        if (firstPlacement[i]) {
            add(itemOfFace[i], index.faces()[i].face);
        }
    }
    for (std::size_t k = 0; k < freeEdges.size(); ++k) {
        add(itemOfFreeEdge[k], freeEdges[k]);
    }
    return batches;
}

}  // namespace

Result<Mesh> tessellate(const Shape& shape, const TessellationParams& params) {
    using R = Result<Mesh>;
    if (shape.isNull()) {
        return R::failure(ErrorCode::InvalidInput, "shape is null");
    }
    if (!std::isfinite(params.linearDeflection) || params.linearDeflection <= Precision::Confusion()) {
        return R::failure(ErrorCode::InvalidInput, "linear deflection must be a positive number");
    }
    if (!std::isfinite(params.angularDeflection) || params.angularDeflection <= Precision::Angular()) {
        return R::failure(ErrorCode::InvalidInput, "angular deflection must be a positive number of radians");
    }
    try {
        Result<TopologyIndex> indexResult = TopologyIndex::build(shape);
        if (!indexResult) {
            return indexResult.error();
        }
        const TopologyIndex& index = indexResult.value();
        if (index.faces().empty() && index.edges().empty()) {
            return R::failure(ErrorCode::InvalidInput, "shape has no faces or edges to tessellate");
        }

        BRepTools::Clean(shape.occt());
        IMeshTools_Parameters meshParams;
        meshParams.Deflection = params.linearDeflection;
        meshParams.Angle = params.angularDeflection;
        meshParams.Relative = params.relative;
        meshParams.InParallel = params.inParallel;
        double maxSize = 0.0;
        if (params.relative) {
            Bnd_Box box;
            BRepBndLib::Add(shape.occt(), box, false);  // as BRepMesh_ModelBuilder does
            if (!box.IsVoid()) {
                BRepMesh_ShapeTool::BoxMaxDimension(box, maxSize);
            }
        }
        // One BRepMesh run per batch: its discrete model and working allocators are released
        // before the next batch, so the peak follows the largest batch, not the whole file.
        // With inParallel the batches themselves run on OCCT's thread pool (each batch is a set
        // of whole parts: no face or edge is shared between batches, so the runs write to
        // disjoint TShapes); BRepMesh inside a batch takes the pool threads left free. The mesh
        // does not depend on the batch layout, so neither on the threads; the peak grows to at
        // most (threads) batches at a time.
        const std::size_t faceLimit = params.batchFaceLimit > 0 ? params.batchFaceLimit : index.faces().size();
        const std::vector<TopoDS_Compound> batches = meshingBatches(shape, index, faceLimit);
        std::vector<std::optional<std::string>> batchFailures(batches.size());
        auto meshBatch = [&](int, int b) {
            std::optional<std::string>& failure = batchFailures[static_cast<std::size_t>(b)];
            try {
                BRepMesh_IncrementalMesh mesher;
                mesher.SetShape(batches[static_cast<std::size_t>(b)]);
                mesher.ChangeParameters() = meshParams;
                occ::handle<BRepMesh_Context> context = new BRepMesh_Context(meshParams.MeshAlgo);
                context->SetModelBuilder(new WholeShapeSizeModelBuilder(maxSize));
                mesher.Perform(context);
                if (!mesher.IsDone()) {
                    failure = "BRepMesh_IncrementalMesh failed (status flags " +
                              std::to_string(mesher.GetStatusFlags()) + ")";
                }
            } catch (const Standard_Failure& f) {
                failure = failureText(f);
            } catch (const std::exception& e) {
                failure = e.what();
            }
        };
        forEachIndex(params.inParallel, batches.size(), meshBatch);
        for (const auto& failure : batchFailures) {
            if (failure) {
                return R::failure(ErrorCode::OperationFailed, *failure);
            }
        }

        // Output layout: faces in TopologyIndex order, each at its prefix-sum offset; then the
        // faces are written in parallel (with inParallel), each into its own slice.
        const std::size_t faceCount = index.faces().size();
        std::vector<FaceSlot> slots(faceCount);
        Mesh mesh;
        std::size_t nodes = 0;
        std::size_t indices = 0;
        for (std::size_t i = 0; i < faceCount; ++i) {
            FaceSlot& slot = slots[i];
            const occ::handle<Poly_Triangulation>& tri = BRep_Tool::Triangulation(index.faces()[i].face, slot.location);
            if (tri.IsNull() || tri->NbNodes() == 0 || tri->NbTriangles() == 0) {
                mesh.missingFaces.push_back(static_cast<std::uint32_t>(i));
                continue;
            }
            slot.tri = tri;
            slot.nodeBase = nodes;
            slot.indexBase = indices;
            FaceSpan span;
            span.faceIndex = static_cast<std::uint32_t>(i);
            span.firstIndex = static_cast<std::uint32_t>(indices);
            span.indexCount = static_cast<std::uint32_t>(3 * tri->NbTriangles());
            mesh.faceSpans.push_back(span);
            nodes += static_cast<std::size_t>(tri->NbNodes());
            indices += 3 * static_cast<std::size_t>(tri->NbTriangles());
        }
        if (params.requireAllFaces && !mesh.missingFaces.empty()) {
            std::string list;
            for (std::size_t k = 0; k < mesh.missingFaces.size() && k < 16; ++k) {
                list += (k ? ", " : "") + std::to_string(mesh.missingFaces[k]);
            }
            if (mesh.missingFaces.size() > 16) {
                list += ", ...";
            }
            return R::failure(ErrorCode::OperationFailed,
                              std::to_string(mesh.missingFaces.size()) + " of " +
                                  std::to_string(index.faces().size()) +
                                  " faces have no triangulation (face indices: " + list + ")");
        }
        mesh.positions.resize(3 * nodes);
        mesh.normals.resize(3 * nodes);
        mesh.indices.resize(indices);
        std::vector<std::optional<std::string>> faceFailures(faceCount);
        forEachIndex(params.inParallel, faceCount, [&](int, int i) {
            const FaceSlot& slot = slots[static_cast<std::size_t>(i)];
            if (slot.tri.IsNull()) {
                return;
            }
            try {
                writeFace(index.faces()[static_cast<std::size_t>(i)].face, slot, mesh);
            } catch (const Standard_Failure& f) {
                faceFailures[static_cast<std::size_t>(i)] = failureText(f);
            } catch (const std::exception& e) {
                faceFailures[static_cast<std::size_t>(i)] = e.what();
            }
        });
        for (const auto& failure : faceFailures) {
            if (failure) {
                return R::failure(ErrorCode::OperationFailed, *failure);
            }
        }

        EdgeFaceMap edgeFaces;
        TopExp::MapShapesAndAncestors(shape.occt(), TopAbs_EDGE, TopAbs_FACE, edgeFaces);
        const std::size_t edgeCount = index.edges().size();
        std::vector<std::optional<EdgePolyline>> polylines(edgeCount);
        std::vector<std::optional<std::string>> edgeFailures(edgeCount);
        forEachIndex(params.inParallel, edgeCount, [&](int, int i) {
            const EdgeInfo& info = index.edges()[static_cast<std::size_t>(i)];
            if (info.curve == CurveType::Degenerated) {
                return;  // collapsed to a point: nothing to draw
            }
            try {
                polylines[static_cast<std::size_t>(i)] = edgePolyline(info.edge, static_cast<std::uint32_t>(i), edgeFaces);
            } catch (const Standard_Failure& f) {
                edgeFailures[static_cast<std::size_t>(i)] = failureText(f);
            } catch (const std::exception& e) {
                edgeFailures[static_cast<std::size_t>(i)] = e.what();
            }
        });
        for (std::size_t i = 0; i < edgeCount; ++i) {
            if (edgeFailures[i]) {
                return R::failure(ErrorCode::OperationFailed, *edgeFailures[i]);
            }
            if (index.edges()[i].curve == CurveType::Degenerated) {
                continue;
            }
            if (polylines[i]) {
                mesh.edgePolylines.push_back(std::move(*polylines[i]));
            } else {
                mesh.missingEdges.push_back(static_cast<std::uint32_t>(i));
            }
        }
        return mesh;
    } catch (const Standard_Failure& failure) {
        return R::failure(ErrorCode::OperationFailed, failureText(failure));
    } catch (const std::exception& e) {
        return R::failure(ErrorCode::OperationFailed, e.what());
    }
}

}  // namespace bendcore::kernel
