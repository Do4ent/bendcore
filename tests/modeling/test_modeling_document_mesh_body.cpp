// Mesh nodes in the tree (D2): MeshToBody, MeshFitSurfaces, MeshBoolean read a reference mesh of the document, later
// operations refer to the faces of the mesh body, a change of the mesh or of a variable rebuilds them; file v26.
// References are formulas: a^3, a^3 - (1 - pi/4) r^2 L, pi R^2 H, areas of prisms.

#include "modeling_document_test_util.hpp"
#include "mesh_fixtures.hpp"

#include <bendcore/kernel/reference_mesh.hpp>

#include <nlohmann/json.hpp>

#include <cmath>

using namespace bendcore::modeling;
using namespace bendcore::modeling::testutil;
using nlohmann::json;

namespace {

namespace k = bendcore::kernel;

bool built(const PartDocument& doc, const std::string& id) {
    const FeatureState st = info(doc, id).state;
    return st == FeatureState::Ok || st == FeatureState::Warning;
}

std::string addMesh(PartDocument& doc, const k::TriangleMesh& mesh, const std::string& id, const std::string& unit = "mm") {
    auto stl = k::writeStlBinary(mesh);
    EXPECT_TRUE(stl.ok());
    ReferenceMeshSpec spec;
    spec.id = id;
    spec.fileName = id + ".stl";
    spec.data = stl.value();
    spec.unit = unit;
    auto r = doc.addReferenceMesh(std::move(spec));
    EXPECT_TRUE(r.ok()) << (r.ok() ? "" : r.error().message);
    return r.ok() ? r.value() : std::string();
}

}  // namespace

TEST(MeshBodyDocument, CubeBodyThenFilletFollowsTheVariableAndThePlacement) {
    const double a = 10.0;
    PartDocument doc(partRegistry());
    addMesh(doc, bendcore::test::cubeMesh(a), "Cube");
    setVar(doc, "R", 1.0);
    add(doc, {"MeshToBody", "Body", "", {}, {}, {{"mesh", "Cube"}}, false});
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Body")) << messages(info(doc, "Body"));
    EXPECT_NEAR(volume(doc.finalShape().shape()), a * a * a, 1e-6);
    const auto result = info(doc, "Body").meshResult;
    ASSERT_TRUE(result);
    EXPECT_TRUE(result->info.closed);
    EXPECT_EQ(result->info.faces, 6u);
    // A fillet on the edge x = a, z = a along Y: it names the edge of the mesh body.
    NamedShape body = doc.finalShape();
    const TopoReference edge = refTo(body, singleLine(body.shape(), 1, a, a));
    add(doc, {"Fillet", "Round", "", {{"radius", "R"}}, {{"edges", {edge}}}, {}, false});
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Round")) << messages(info(doc, "Round"));
    EXPECT_NEAR(volume(doc.finalShape().shape()), a * a * a - filletLoss(1.0, a), 1e-5);
    // Edit the dimension: the fillet is rebuilt.
    setVar(doc, "R", 2.0);
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Round")) << messages(info(doc, "Round"));
    EXPECT_NEAR(volume(doc.finalShape().shape()), a * a * a - filletLoss(2.0, a), 1e-5);
    // Edit the mesh: the file is in centimetres, the cube is ten times larger; the fillet stays on its edge.
    ASSERT_TRUE(doc.setReferenceMeshPlacement("Cube", "cm", {0, 0, 0}, {0, 0, 0}).ok());
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Body")) << messages(info(doc, "Body"));
    ASSERT_TRUE(built(doc, "Round")) << messages(info(doc, "Round"));
    EXPECT_NEAR(volume(doc.finalShape().shape()), 1.0e6 - filletLoss(2.0, 100.0), 1e-2);
    // The file is v26 and reads back.
    auto text = doc.toJson();
    ASSERT_TRUE(text.ok());
    EXPECT_EQ(json::parse(text.value()).at("version").get<int>(), 26);
    EXPECT_GE(PartDocument::kFormatVersion, 26);
    auto back = PartDocument::fromJson(text.value(), partRegistry());
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_NEAR(volume(back.value().finalShape().shape()), 1.0e6 - filletLoss(2.0, 100.0), 1e-2);
    json newer = json::parse(text.value());
    newer["version"] = PartDocument::kFormatVersion + 1;
    EXPECT_FALSE(PartDocument::fromJson(newer.dump(), partRegistry()).ok());
}

TEST(MeshBodyDocument, MissingMeshAndOpenMesh) {
    PartDocument doc(partRegistry());
    add(doc, {"MeshToBody", "Body", "", {}, {}, {}, false});
    doc.rebuild();
    EXPECT_EQ(info(doc, "Body").state, FeatureState::Error);
    ASSERT_TRUE(doc.setOption("Body", "mesh", "Nope").ok());
    doc.rebuild();
    EXPECT_EQ(info(doc, "Body").state, FeatureState::Error);
    EXPECT_NE(messages(info(doc, "Body")).find("Nope"), std::string::npos);
    // An open mesh gives a shell (surface body) and the free edges.
    k::TriangleMesh open = bendcore::test::cubeMesh(10.0);
    open.triangles.erase(open.triangles.begin() + 2, open.triangles.begin() + 4);
    addMesh(doc, open, "Open");
    ASSERT_TRUE(doc.setOption("Body", "mesh", "Open").ok());
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Body")) << messages(info(doc, "Body"));
    EXPECT_EQ(info(doc, "Body").state, FeatureState::Warning);
    const auto result = info(doc, "Body").meshResult;
    ASSERT_TRUE(result);
    EXPECT_FALSE(result->info.closed);
    EXPECT_EQ(result->info.freeEdges.size(), 4u);
    EXPECT_EQ(doc.finalShape().surfaceCount(), 1u);
}

TEST(MeshBodyDocument, FitSurfacesRecognisesTheCylinder) {
    const double R = 6.0, H = 14.0;
    const int n = 64;
    PartDocument doc(partRegistry());
    addMesh(doc, bendcore::test::cylinderMesh(R, H, n), "Cyl");
    add(doc, {"MeshFitSurfaces", "Fit", "", {}, {}, {{"mesh", "Cyl"}}, false});
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Fit")) << messages(info(doc, "Fit"));
    const auto result = info(doc, "Fit").meshResult;
    ASSERT_TRUE(result);
    ASSERT_EQ(result->regions.size(), 3u);
    const MeshRegion* cyl = nullptr;
    for (const auto& r : result->regions)
        if (r.kind == MeshSurfaceKind::Cylinder) cyl = &r;
    ASSERT_NE(cyl, nullptr);
    EXPECT_TRUE(cyl->built);
    const double sagitta = R * (1.0 - std::cos(M_PI / n));
    EXPECT_NEAR(cyl->radius, R, sagitta);
    EXPECT_TRUE(hasCylinder(doc.finalShape().shape(), R, 2, 0, 0, sagitta + 1e-6));
    // The lateral area of the inscribed prism: n chords of 2 R sin(pi / n) times H.
    std::size_t cylIndex = 0;
    for (std::size_t i = 0; i < result->regions.size(); ++i)
        if (result->regions[i].kind == MeshSurfaceKind::Cylinder) cylIndex = i;
    auto area = doc.meshRegionArea("Fit", cylIndex);
    ASSERT_TRUE(area.ok());
    EXPECT_NEAR(area.value(), n * 2.0 * R * std::sin(M_PI / n) * H, 1e-4);  // STL stores float32
    EXPECT_FALSE(doc.meshRegionArea("Fit", 9).ok());
    EXPECT_FALSE(doc.meshRegionArea("Nope", 0).ok());
    const double exact = M_PI * R * R * H;
    EXPECT_NEAR(volume(doc.finalShape().shape()), exact, 0.01 * exact);
    // Only planes: the cylinder stays facets.
    ASSERT_TRUE(doc.setOption("Fit", "cylinders", "false").ok());
    ASSERT_TRUE(doc.setOption("Fit", "cones", "false").ok());
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Fit")) << messages(info(doc, "Fit"));
    EXPECT_FALSE(hasCylinder(doc.finalShape().shape(), R, 2, 0, 0, 1.0));
    ASSERT_TRUE(doc.setOption("Fit", "planes", "false").ok());
    ASSERT_TRUE(doc.setOption("Fit", "spheres", "false").ok());
    doc.rebuild();
    EXPECT_EQ(info(doc, "Fit").state, FeatureState::Error);
}

TEST(MeshBodyDocument, BooleanWithABodyThroughTheConversion) {
    PartDocument doc(partRegistry());
    add(doc, {"Box", "Base", "", {{"length", "10"}, {"width", "10"}, {"height", "10"}}, {}, {}, false});
    addMesh(doc, bendcore::test::cubeMesh(10.0, 5, 0, 0), "Tool");
    const std::string ops[3] = {"union", "subtract", "intersect"};
    const double expected[3] = {1500.0, 500.0, 500.0};
    add(doc, {"MeshBoolean", "Combine", "", {}, {}, {{"mesh", "Tool"}, {"operation", "union"}}, false});
    for (int i = 0; i < 3; ++i) {
        ASSERT_TRUE(doc.setOption("Combine", "operation", ops[i]).ok());
        doc.rebuild();
        ASSERT_TRUE(built(doc, "Combine")) << ops[i] << ": " << messages(info(doc, "Combine"));
        EXPECT_NEAR(volume(doc.finalShape().shape()), expected[i], 1e-6) << ops[i];
    }
    // An open mesh is refused.
    k::TriangleMesh open = bendcore::test::cubeMesh(10.0, 5, 0, 0);
    open.triangles.pop_back();
    addMesh(doc, open, "Open");
    ASSERT_TRUE(doc.setOption("Combine", "mesh", "Open").ok());
    doc.rebuild();
    EXPECT_EQ(info(doc, "Combine").state, FeatureState::Error);
}

TEST(MeshBodyDocument, ClipAndMeasureReferenceMeshes) {
    const double a = 10.0;
    PartDocument doc(partRegistry());
    addMesh(doc, bendcore::test::cubeMesh(a), "Cube");
    auto half = doc.clipReferenceMesh("Cube", k::SectionPlane{{0, 0, a / 2}, {0, 0, 1}}, true);
    ASSERT_TRUE(half.ok()) << half.error().message;
    auto props = doc.referenceMesh(half.value());
    ASSERT_TRUE(props.ok());
    EXPECT_TRUE(props.value().properties.closed);
    EXPECT_NEAR(props.value().properties.volume, a * a * a / 2.0, 1e-6);
    // The clip is undoable like any edit.
    EXPECT_TRUE(doc.undo().ok());
    EXPECT_FALSE(doc.referenceMesh(half.value()).ok());
    EXPECT_FALSE(doc.clipReferenceMesh("Nope", k::SectionPlane{{0, 0, 0}, {0, 0, 1}}, true).ok());
    EXPECT_FALSE(doc.clipReferenceMesh("Cube", k::SectionPlane{{0, 0, 50}, {0, 0, -1}}, false).ok());
    addMesh(doc, bendcore::test::cubeMesh(a, 0, 0, 25), "Far");
    auto gap = doc.referenceMeshDistance("Cube", "Far");
    ASSERT_TRUE(gap.ok());
    EXPECT_NEAR(gap.value(), 15.0, 1e-9);
    auto d = doc.referenceMeshPointDistance("Cube", {5, 5, 18});
    ASSERT_TRUE(d.ok());
    EXPECT_NEAR(d.value(), 8.0, 1e-9);
}
