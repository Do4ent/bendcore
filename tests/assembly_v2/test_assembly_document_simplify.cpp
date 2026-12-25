// Exclusion rules, shrinkwrap and the supplier export (docs/assembly/LARGE_ASSEMBLIES.md).
// References: analytic volumes of boxes and cylinders, the union of the bodies computed here, and
// the silhouettes of the parts along 26 directions rasterized here.

#include "assembly_document_helpers.hpp"

#include <bendcore/assembly_v2/fasteners.hpp>
#include <bendcore/assembly_v2/bom.hpp>
#include <bendcore/assembly_v2/history.hpp>
#include <bendcore/assembly_v2/simplify.hpp>

#include <nlohmann/json.hpp>
#include <bendcore/modeling/part_features.hpp>
#include <bendcore/kernel/tessellation.hpp>

#include "../../src/assembly_v2/document/visibility.hpp"

#include <BRepAlgoAPI_Fuse.hxx>

#include <algorithm>
#include <set>

using namespace bendcore::assembly_v2;
using namespace bendcore::assembly_v2::testing;

namespace {

OccurrenceId add(AssemblyDocument& doc, const std::string& name, const TopoDS_Shape& s,
                 const Vec3& at = Vec3::Zero()) {
    const DefinitionId d = doc.addPart(name, {s, nullptr}).value();
    return doc.addOccurrence(d, Transform::fromTranslation(at), name).value();
}

// Box 100 x 80 x 60 with a closed cavity 60 x 40 x 30; `window`: a 20 x 20 opening through the +x wall.
TopoDS_Shape housing(bool window) {
    TopoDS_Shape s = cut(box(0, 0, 0, 100, 80, 60), box(20, 20, 15, 60, 40, 30));
    if (window) s = cut(s, box(70, 30, 20, 40, 20, 20));
    return s;
}

std::set<ExclusionReason> reasonsOf(const std::vector<Exclusion>& e, OccurrenceId o) {
    std::set<ExclusionReason> out;
    for (const Exclusion& x : e)
        if (x.path == OccurrencePath{o}) out.insert(x.reason);
    return out;
}

// ---- silhouettes

struct Tri2 {
    double x[3], y[3];
};

std::vector<std::array<Vec3, 3>> triangles(const std::vector<TopoDS_Shape>& shapes) {
    std::vector<std::array<Vec3, 3>> out;
    for (const TopoDS_Shape& s : shapes) {
        bendcore::kernel::TessellationParams p;
        p.linearDeflection = 0.02;
        p.angularDeflection = 0.1;
        const auto m = bendcore::kernel::tessellate(bendcore::kernel::Shape(s), p);
        EXPECT_TRUE(m.ok());
        auto v = [&](std::uint32_t i) {
            const auto& q = m.value().positions;
            return Vec3(q[i * 3], q[i * 3 + 1], q[i * 3 + 2]);
        };
        const auto& idx = m.value().indices;
        for (std::size_t i = 0; i < idx.size(); i += 3) out.push_back({v(idx[i]), v(idx[i + 1]), v(idx[i + 2])});
    }
    return out;
}

constexpr int kGrid = 240;

std::vector<char> raster(const std::vector<std::array<Vec3, 3>>& tris, const Vec3& u, const Vec3& v, double u0, double v0,
                         double step) {
    std::vector<char> mask(kGrid * kGrid, 0);
    for (const auto& t : tris) {
        Tri2 p;
        for (int k = 0; k < 3; ++k) {
            p.x[k] = (t[k].dot(u) - u0) / step;
            p.y[k] = (t[k].dot(v) - v0) / step;
        }
        const double area = (p.x[1] - p.x[0]) * (p.y[2] - p.y[0]) - (p.x[2] - p.x[0]) * (p.y[1] - p.y[0]);
        if (std::abs(area) < 1e-12) continue;
        const int i0 = std::max(0, static_cast<int>(std::floor(std::min({p.x[0], p.x[1], p.x[2]}))));
        const int i1 = std::min(kGrid - 1, static_cast<int>(std::ceil(std::max({p.x[0], p.x[1], p.x[2]}))));
        const int j0 = std::max(0, static_cast<int>(std::floor(std::min({p.y[0], p.y[1], p.y[2]}))));
        const int j1 = std::min(kGrid - 1, static_cast<int>(std::ceil(std::max({p.y[0], p.y[1], p.y[2]}))));
        for (int i = i0; i <= i1; ++i)
            for (int j = j0; j <= j1; ++j) {
                const double cx = i + 0.5, cy = j + 0.5;
                bool inside = true;
                for (int k = 0; k < 3 && inside; ++k) {
                    const int n = (k + 1) % 3;
                    inside = ((p.x[n] - p.x[k]) * (cy - p.y[k]) - (p.y[n] - p.y[k]) * (cx - p.x[k])) * area >= -1e-9;
                }
                if (inside) mask[i * kGrid + j] = 1;
            }
    }
    return mask;
}

struct Difference {
    std::size_t lost = 0, added = 0, total = 0;
};

// Pixels of the silhouettes of `before` lost in `after` and added by it, over the 26 directions.
Difference silhouettes(const std::vector<TopoDS_Shape>& before, const TopoDS_Shape& after) {
    const auto a = triangles(before), b = triangles({after});
    Difference out;
    for (int x = -1; x <= 1; ++x)
        for (int y = -1; y <= 1; ++y)
            for (int z = -1; z <= 1; ++z) {
                if (!x && !y && !z) continue;
                const Vec3 d = Vec3(x, y, z).normalized();
                const Vec3 u = d.cross(std::abs(d.z()) < 0.9 ? Vec3::UnitZ() : Vec3::UnitX()).normalized();
                const Vec3 v = d.cross(u);
                double u0 = 1e30, u1 = -1e30, v0 = 1e30, v1 = -1e30;
                for (const auto* list : {&a, &b})
                    for (const auto& t : *list)
                        for (const Vec3& q : t) {
                            u0 = std::min(u0, q.dot(u));
                            u1 = std::max(u1, q.dot(u));
                            v0 = std::min(v0, q.dot(v));
                            v1 = std::max(v1, q.dot(v));
                        }
                const double step = std::max(u1 - u0, v1 - v0) / (kGrid - 2);
                const auto ma = raster(a, u, v, u0 - step, v0 - step, step);
                const auto mb = raster(b, u, v, u0 - step, v0 - step, step);
                for (std::size_t i = 0; i < ma.size(); ++i) {
                    out.total += ma[i] ? 1 : 0;
                    out.lost += ma[i] && !mb[i] ? 1 : 0;
                    out.added += !ma[i] && mb[i] ? 1 : 0;
                }
            }
    return out;
}

double unionVolume(const std::vector<TopoDS_Shape>& shapes) {
    TopoDS_Shape u = shapes.front();
    for (std::size_t i = 1; i < shapes.size(); ++i) u = fuse(u, shapes[i]);
    return volumeOf(u);
}

}  // namespace

TEST(AssemblySimplify, RulesBySizeFastenerAndVisibility) {
    for (const bool window : {false, true}) {
        AssemblyDocument doc("Rules");
        const OccurrenceId body = add(doc, "Housing", housing(window));
        const OccurrenceId inner = add(doc, "Inner", box(40, 35, 25, 10, 10, 10));
        const OccurrenceId tiny = add(doc, "Tiny", box(120, 0, 0, 1, 1, 1));
        fasteners::FastenerSpec spec;
        spec.standard = fasteners::FastenerStandard::Iso4014;
        spec.size = 8;
        spec.length = 30;
        const auto bolt = fasteners::makeFastener(spec);
        ASSERT_TRUE(bolt.ok()) << bolt.error().message;
        const DefinitionId bd = doc.addPart("Bolt", fasteners::toPartData(bolt.value())).value();
        const OccurrenceId screw = doc.addOccurrence(bd, Transform::fromTranslation(Vec3(150, 0, 0)), "Bolt").value();
        SimplifyRules rules;
        rules.minSize = 5.0;  // the diagonal of the 1 mm cube is 1.73
        rules.excludeFasteners = true;
        rules.excludeInternal = true;
        const auto e = evaluateRules(doc, rules);
        ASSERT_TRUE(e.ok()) << e.error().message;
        EXPECT_EQ(reasonsOf(e.value(), tiny), std::set<ExclusionReason>{ExclusionReason::Small});
        EXPECT_EQ(reasonsOf(e.value(), screw), std::set<ExclusionReason>{ExclusionReason::Fastener});
        EXPECT_TRUE(reasonsOf(e.value(), body).empty());
        // A closed cavity hides the inner cube; through the window it is seen.
        EXPECT_EQ(reasonsOf(e.value(), inner).count(ExclusionReason::Internal), window ? 0u : 1u) << window;
        rules.keep = {{tiny}};
        rules.exclude = {{body}};
        const auto kept = evaluateRules(doc, rules);
        ASSERT_TRUE(kept.ok());
        EXPECT_TRUE(reasonsOf(kept.value(), tiny).empty());
        EXPECT_EQ(reasonsOf(kept.value(), body), std::set<ExclusionReason>{ExclusionReason::Listed});
    }
}

TEST(AssemblySimplify, ShrinkwrapFillsVoidsAndKeepsSilhouettes) {
    AssemblyDocument doc("Wrap");
    const TopoDS_Shape shell = housing(false), ball = box(40, 35, 25, 10, 10, 10);
    const TopoDS_Shape post = cylinder(50, 40, 60, 12, 25);  // on the top face
    add(doc, "Housing", shell);
    add(doc, "Inner", ball);
    add(doc, "Post", post);
    const auto r = shrinkwrap(doc, 0);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(r.value().bodies, 3u);
    EXPECT_EQ(r.value().solids, 1u);
    const double expected = 100 * 80 * 60 + kPi * 144 * 25;
    EXPECT_NEAR(r.value().volume, expected, 1e-6 * expected);
    EXPECT_NEAR(volumeOf(r.value().shape), expected, 1e-6 * expected);
    EXPECT_GE(r.value().volume, unionVolume({shell, ball, post}) - 1e-6);
    EXPECT_LT(r.value().facesAfter, r.value().facesBefore + 1);
    const Difference d = silhouettes({shell, ball, post}, r.value().shape);
    EXPECT_LE(d.lost, d.total / 1000) << d.lost << " of " << d.total;
    EXPECT_LE(d.added, d.total / 1000) << d.added << " of " << d.total;
}

TEST(AssemblySimplify, ShrinkwrapRemovesSmallHolesAndNeverLosesVolume) {
    AssemblyDocument doc("Holes");
    TopoDS_Shape plate = box(0, 0, 0, 100, 60, 10);
    for (int i = 0; i < 3; ++i) plate = cut(plate, cylinder(20 + 30 * i, 30, -1, 3, 12));  // diagonal 13.1
    add(doc, "Plate", plate);
    ShrinkwrapOptions keep;
    const auto untouched = shrinkwrap(doc, 0, keep);
    ASSERT_TRUE(untouched.ok()) << untouched.error().message;
    EXPECT_NEAR(untouched.value().volume, volumeOf(plate), 1e-6 * volumeOf(plate));
    ShrinkwrapOptions o;
    o.minFeature = 20.0;
    const auto r = shrinkwrap(doc, 0, o);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(r.value().featuresRemoved, 3u);
    EXPECT_NEAR(r.value().volume, 100 * 60 * 10, 1e-6);
    EXPECT_GE(r.value().volume, volumeOf(plate));
    const Difference d = silhouettes({plate}, r.value().shape);
    EXPECT_EQ(d.lost, 0u);
    o.minFeature = -1.0;
    EXPECT_FALSE(shrinkwrap(doc, 0, o).ok());
}

// A skeleton (reference geometry, B2) is not part of a representation, envelope or supplier file,
// and a lightweight reopen neither defers it nor parses a part for the BOM.
TEST(AssemblySimplify, SkeletonIsNotPartOfRepresentations) {
    namespace m = bendcore::modeling;
    m::PartDocument part(m::partRegistry());
    m::FeatureSpec plane;
    plane.type = "DatumPlane";
    plane.id = "Top";
    plane.options = {{"method", "offset"}, {"base", "XY"}};
    plane.parameters = {{"offset", "50"}};
    ASSERT_TRUE(part.addFeature(plane).ok());
    part.rebuild();
    AssemblyDocument doc("Skeleton");
    const auto skeleton = doc.addSkeleton("Frame", part);
    ASSERT_TRUE(skeleton.ok()) << skeleton.error().message;
    add(doc, "Block", box(0, 0, 0, 10, 20, 30));

    SimplifyRules rules;
    rules.minSize = 1e6;
    const auto excluded = evaluateRules(doc, rules);
    ASSERT_TRUE(excluded.ok()) << excluded.error().message;
    EXPECT_EQ(excluded.value().size(), 1u);
    const auto envelope = shrinkwrap(doc, 0, {});
    ASSERT_TRUE(envelope.ok()) << envelope.error().message;
    EXPECT_NEAR(envelope.value().volume, 6000.0, 1e-6);
    const auto supplier = exportSupplierStep(doc, {});
    ASSERT_TRUE(supplier.ok()) << supplier.error().message;
    EXPECT_EQ(supplier.value().parts, 1u);

    SaveOptions save;
    save.geometryCache = true;
    const auto text = doc.toJson(save);
    ASSERT_TRUE(text.ok()) << text.error().message;
    LoadOptions load;
    load.lightweight = true;
    auto light = AssemblyDocument::fromJson(text.value(), load);
    ASSERT_TRUE(light.ok()) << light.error().message;
    EXPECT_EQ(light.value().document.pendingGeometry(), 1u);
    const auto bom = flatBom(light.value().document);
    ASSERT_TRUE(bom.ok()) << bom.error().message;
    EXPECT_EQ(bom.value().rows.size(), 1u);
    EXPECT_EQ(bom.value().totalParts, 1);
    EXPECT_EQ(light.value().document.pendingGeometry(), 1u);
}

TEST(AssemblySimplify, ReplaceSubassemblyWithEnvelope) {
    AssemblyDocument doc("Replace");
    const DefinitionId sub = doc.addSubassembly("Unit").value();
    const DefinitionId a = doc.addPart("A", {box(0, 0, 0, 10, 10, 10), nullptr}).value();
    ASSERT_TRUE(doc.addOccurrence(a, Transform::identity(), "a1", sub).ok());
    ASSERT_TRUE(doc.addOccurrence(a, Transform::fromTranslation(Vec3(10, 0, 0)), "a2", sub).ok());
    const OccurrenceId o = doc.addOccurrence(sub, Transform::fromTranslation(Vec3(0, 0, 100)), "Unit:1").value();
    const auto r = replaceWithShrinkwrap(doc, o);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_TRUE(doc.findOccurrence(o)->suppressed);
    const auto placed = doc.placedParts();
    ASSERT_TRUE(placed.ok());
    ASSERT_EQ(placed.value().size(), 1u);
    EXPECT_NEAR(volumeOf(placed.value()[0].shape), 2000.0, 1e-6);
    const auto b = bounds(placed.value()[0].shape);
    EXPECT_NEAR(b[2], 100.0, 1e-5);
    EXPECT_NEAR(b[3], 20.0, 1e-5);
    EXPECT_FALSE(replaceWithShrinkwrap(doc, 999).ok());
}

TEST(AssemblySimplify, SupplierStepWithoutInternalPartsAndSmallHoles) {
    AssemblyDocument doc("Supplier");
    const TopoDS_Shape shell = housing(false);
    add(doc, "Housing", shell);
    add(doc, "Inner", box(40, 35, 25, 10, 10, 10));
    TopoDS_Shape lid = cut(box(0, 0, 0, 100, 80, 5), cylinder(10, 10, -1, 2, 7));
    add(doc, "Lid", lid, Vec3(0, 0, 60));
    SupplierOptions o;
    o.rules.excludeInternal = true;
    o.minFeature = 12.0;
    const auto r = exportSupplierStep(doc, o);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(r.value().parts, 2u);
    EXPECT_EQ(r.value().excluded.size(), 1u);
    EXPECT_EQ(r.value().featuresRemoved, 1u);
    const auto back = AssemblyDocument::importStep(r.value().step);
    ASSERT_TRUE(back.ok()) << back.error().message;
    const auto placed = back.value().placedParts();
    ASSERT_TRUE(placed.ok());
    ASSERT_EQ(placed.value().size(), 2u);
    double volume = 0.0;
    for (const auto& p : placed.value()) volume += volumeOf(p.shape);
    EXPECT_NEAR(volume, volumeOf(shell) + 100 * 80 * 5, 1.0);
    // The document itself is unchanged.
    EXPECT_EQ(doc.topLevel().size(), 3u);
}

// ---- hidden parts by the software ID buffer (visibility.hpp, docs/assembly/LARGE_ASSEMBLIES.md, section 4)

namespace {

// Closed box 100 x 100 x 100 with a cavity 80 x 80 x 80 (walls 10) and a tunnel through the +x wall at (y, z) of
// the size w x w.
TopoDS_Shape closedBox(double y, double z, double w) {
    return cut(cut(box(0, 0, 0, 100, 100, 100), box(10, 10, 10, 80, 80, 80)), box(89, y, z, 12, w, w));
}

bool internalCube(const TopoDS_Shape& housingShape) {
    AssemblyDocument doc("Hidden");
    const OccurrenceId body = add(doc, "Box", housingShape);
    const OccurrenceId cube = add(doc, "Cube", box(40, 40, 40, 20, 20, 20));
    SimplifyRules rules;
    rules.excludeInternal = true;
    const auto e = evaluateRules(doc, rules);
    EXPECT_TRUE(e.ok()) << e.error().message;
    EXPECT_TRUE(reasonsOf(e.value(), body).empty());
    return reasonsOf(e.value(), cube).count(ExclusionReason::Internal) == 1;
}

// The view along +x of this scene (the box 100 x 100): the image axes are y and z, one pixel is kPixel and the centre
// of pixel k is at kOrigin + (k + 0.5) * kPixel.
constexpr double kPixel = 100.0 * (1.0 + 4e-6) / static_cast<double>(kVisibilityResolution);
constexpr double kOrigin = -1e-4;
constexpr double centre(int k) { return kOrigin + (k + 0.5) * kPixel; }

}  // namespace

TEST(AssemblyHiddenParts, CubeInClosedBoxIsInternal) {
    EXPECT_TRUE(internalCube(cut(box(0, 0, 0, 100, 100, 100), box(10, 10, 10, 80, 80, 80))));
}

// A tunnel 4 x 4 mm through the wall, away from the centres of the two triangles of the +x face of the cube
// (the centres of the triangles of a face 20 x 20 lie 6.7 mm from its corners along the diagonal, at 46.7 and 53.3).
// The cube is seen along the +x axis only, so rays from the centres of its triangles do not escape, but its pixels
// do.
TEST(AssemblyHiddenParts, CubeSeenOnlyThroughATunnelAlongOneAxisIsExternal) {
    EXPECT_FALSE(internalCube(closedBox(41, 41, 4)));
    EXPECT_FALSE(internalCube(closedBox(41, 54, 4)));
}

// The boundary of the resolution: a tunnel wider than one pixel is always found; a tunnel of a third of a pixel
// between two pixel centres is not (the cube is then internal, as documented).
TEST(AssemblyHiddenParts, TunnelNarrowerThanAPixelIsNotFoundWiderIsFound) {
    const int k = 420;  // pixel 420 is at about 41 mm: inside the face of the cube (40..60)
    ASSERT_GT(centre(k), 40.5);
    ASSERT_LT(centre(k + 1), 59.0);
    const double narrow = 0.3 * kPixel;
    const double from = centre(k) + 0.2 * kPixel;  // between the centres k and k + 1, no centre inside
    EXPECT_TRUE(internalCube(closedBox(from, from, narrow)));
    const double wide = 1.5 * kPixel;  // any interval of 1.5 pixels contains a centre in each axis
    EXPECT_FALSE(internalCube(closedBox(from, from, wide)));
    // A ruling of the documented limit: one pixel of the view along the axis of the cube is 0.098 mm.
    EXPECT_NEAR(visibilityPixelSize(100.0f), 0.09766f, 1e-4f);
}

namespace {

std::vector<Triangle> soup(const TopoDS_Shape& s) {
    bendcore::kernel::TessellationParams p;
    p.linearDeflection = 0.05;
    const auto m = bendcore::kernel::tessellate(bendcore::kernel::Shape(s), p);
    EXPECT_TRUE(m.ok());
    std::vector<Triangle> out;
    const auto& q = m.value().positions;
    auto v = [&](std::uint32_t i) { return std::array<float, 3>{q[i * 3], q[i * 3 + 1], q[i * 3 + 2]}; };
    const auto& idx = m.value().indices;
    for (std::size_t i = 0; i < idx.size(); i += 3) out.push_back({v(idx[i]), v(idx[i + 1]), v(idx[i + 2])});
    return out;
}

}  // namespace

TEST(AssemblyHiddenParts, BufferRulesOnClosedSolids) {
    const auto outer = soup(box(0, 0, 0, 10, 10, 10));
    const auto inner = soup(box(4, 4, 4, 2, 2, 2));
    const auto stacked = soup(box(0, 0, 10, 10, 10, 10));  // touches the outer cube by a face
    // The inner cube is hidden; the stacked cube shares a face with the outer one and both are seen.
    EXPECT_EQ(visibleSurfaces({outer, inner, stacked}), (std::vector<bool>{true, false, true}));
    // A surface without triangles is never visible; an empty scene is empty.
    EXPECT_EQ(visibleSurfaces({{}, outer}), (std::vector<bool>{false, true}));
    EXPECT_TRUE(visibleSurfaces({}).empty());
    EXPECT_TRUE(visibleSurfaces({outer}, 0).empty() == false);  // no buffer: nothing is seen
    EXPECT_EQ(visibleSurfaces({outer}, 0), (std::vector<bool>{false}));
}

// A part smaller than a pixel of the scene is not lost: a bolt head 1 mm across at a distance of 5 m from the
// other end of the scene (a pixel is 5 mm) that nothing hides is visible.
TEST(AssemblyHiddenParts, ExposedPartSmallerThanAPixelIsVisible) {
    AssemblyDocument doc("Far");
    add(doc, "Big", box(0, 0, 0, 20, 20, 20));
    const OccurrenceId far = add(doc, "Far", box(5000, 3000, 2000, 1, 1, 1));
    SimplifyRules rules;
    rules.excludeInternal = true;
    const auto e = evaluateRules(doc, rules);
    ASSERT_TRUE(e.ok());
    EXPECT_TRUE(reasonsOf(e.value(), far).empty());
}

// The resolution is the limit of the gap: the tunnel of 4 mm through a wall of a box 100 mm across is 41 pixels
// wide of 1024, and 0.64 pixel of 16 (the lattice of centres is 6.25 mm: 40.6, 46.9, no centre in 41..45).
TEST(AssemblyHiddenParts, ResolutionIsTheLimitOfTheGap) {
    const std::vector<Triangle> housing = soup(closedBox(41, 41, 4));
    const std::vector<Triangle> cube = soup(box(40, 40, 40, 20, 20, 20));
    EXPECT_TRUE(visibleSurfaces({housing, cube}, kVisibilityResolution)[1]);
    EXPECT_FALSE(visibleSurfaces({housing, cube}, 16)[1]);
    EXPECT_TRUE(visibleSurfaces({housing, cube}, 64)[1]);  // 1.56 mm a pixel: the tunnel holds 2 or 3 centres
}

// ---- stale shrinkwrap shells (format v36, docs/assembly/LARGE_ASSEMBLIES.md, section 5)

namespace {

constexpr double kBrick = 10.0 * 20.0 * 30.0;  // the volume a * b * c of one brick

// Subassembly "Unit" of two separate bricks 10 x 20 x 30 (a gap of 10 mm along x), one occurrence of it at the top level.
struct Unit {
    AssemblyDocument doc{"Unit"};
    DefinitionId sub = 0, brick = 0;
    OccurrenceId first = 0, second = 0, unit = 0;
    Unit() {
        sub = doc.addSubassembly("Unit").value();
        brick = doc.addPart("Brick", {box(0, 0, 0, 10, 20, 30), nullptr}).value();
        first = doc.addOccurrence(brick, Transform::identity(), "b1", sub).value();
        second = doc.addOccurrence(brick, Transform::fromTranslation(Vec3(20, 0, 0)), "b2", sub).value();
        unit = doc.addOccurrence(sub, Transform::fromTranslation(Vec3(0, 0, 100)), "Unit:1").value();
    }
    double shellVolume(DefinitionId d) const { return volumeOf(doc.definition(d).shape); }
};

const ShrinkwrapStatus* statusOf(const std::vector<ShrinkwrapStatus>& all, DefinitionId d) {
    for (const ShrinkwrapStatus& s : all)
        if (s.definition == d) return &s;
    return nullptr;
}

}  // namespace

TEST(AssemblyShrinkwrapStale, ThirdBrickMakesItStaleAndTheUpdateWrapsAllThree) {
    Unit u;
    const auto r = replaceWithShrinkwrap(u.doc, u.unit);
    ASSERT_TRUE(r.ok()) << r.error().message;
    const DefinitionId shell = r.value().definition;
    EXPECT_NEAR(u.shellVolume(shell), 2 * kBrick, 1e-6);
    ASSERT_TRUE(u.doc.definition(shell).shrinkwrap.has_value());
    EXPECT_EQ(u.doc.definition(shell).shrinkwrap->source, (OccurrencePath{u.unit}));
    // Only the shells that have a record are listed; a fresh shell is current.
    ASSERT_NE(statusOf(shrinkwrapStale(u.doc), shell), nullptr);
    EXPECT_EQ(statusOf(shrinkwrapStale(u.doc), shell)->state, ShrinkwrapState::Current);
    EXPECT_EQ(shrinkwrapStale(u.doc).size(), 1u);
    // The whole subassembly moves and turns: not stale.
    ASSERT_TRUE(u.doc.setPlacement(u.unit, Transform::fromAxisAngle(Vec3(1, 2, 3), 0.7, Vec3(500, -40, 12))).ok());
    EXPECT_EQ(statusOf(shrinkwrapStale(u.doc), shell)->state, ShrinkwrapState::Current);
    // A third brick is added to the subassembly: stale (no B-rep was parsed to find out: the stamps differ).
    const std::uint64_t before = u.doc.definition(shell).shrinkwrap->stamp;
    ASSERT_TRUE(u.doc.addOccurrence(u.brick, Transform::fromTranslation(Vec3(40, 0, 0)), "b3", u.sub).ok());
    const auto stale = shrinkwrapStale(u.doc);
    EXPECT_EQ(statusOf(stale, shell)->state, ShrinkwrapState::Stale);
    EXPECT_NE(shrinkwrapStamp(u.doc, {u.unit}), before);
    // The update keeps the occurrence and the definition, gives the volume of the three bricks and renews the stamp.
    const OccurrenceId shellOccurrence = r.value().occurrence;
    const std::uint32_t revision = u.doc.definitionInfo(shell).revision;
    const auto up = updateShrinkwrap(u.doc, shell);
    ASSERT_TRUE(up.ok()) << up.error().message;
    EXPECT_NEAR(u.shellVolume(shell), 3 * kBrick, 1e-6);
    EXPECT_NEAR(up.value().result.volume, 3 * kBrick, 1e-6);
    EXPECT_EQ(u.doc.definitionInfo(shell).revision, revision + 1);
    ASSERT_NE(u.doc.findOccurrence(shellOccurrence), nullptr);
    EXPECT_EQ(u.doc.findOccurrence(shellOccurrence)->definition, shell);
    EXPECT_EQ(statusOf(shrinkwrapStale(u.doc), shell)->state, ShrinkwrapState::Current);
}

TEST(AssemblyShrinkwrapStale, EveryChangeOfTheCompositionIsSeen) {
    Unit u;
    const DefinitionId shell = replaceWithShrinkwrap(u.doc, u.unit).value().definition;
    auto state = [&] { return statusOf(shrinkwrapStale(u.doc), shell)->state; };
    ASSERT_EQ(state(), ShrinkwrapState::Current);
    // A part inside moves by a micrometre-scale step it can be told from.
    ASSERT_TRUE(u.doc.setPlacement(u.second, Transform::fromTranslation(Vec3(21, 0, 0))).ok());
    EXPECT_EQ(state(), ShrinkwrapState::Stale);
    ASSERT_TRUE(updateShrinkwrap(u.doc, shell).ok());
    ASSERT_EQ(state(), ShrinkwrapState::Current);
    // A part inside is suppressed: stale; the update wraps the one that is left.
    ASSERT_TRUE(u.doc.setOccurrenceSuppressed(u.second, true).ok());
    EXPECT_EQ(state(), ShrinkwrapState::Stale);
    ASSERT_TRUE(updateShrinkwrap(u.doc, shell).ok());
    EXPECT_NEAR(u.shellVolume(shell), kBrick, 1e-6);
    // A different part is put in place of one (replace): stale.
    const DefinitionId thick = u.doc.addPart("Thick", {box(0, 0, 0, 10, 20, 60), nullptr}).value();
    ASSERT_TRUE(u.doc.replaceOccurrenceDefinition(u.first, thick).ok());
    EXPECT_EQ(state(), ShrinkwrapState::Stale);
    ASSERT_TRUE(updateShrinkwrap(u.doc, shell).ok());
    EXPECT_NEAR(u.shellVolume(shell), 2 * kBrick, 1e-6);
    // A part that is not under the source (another top-level part) changes nothing.
    ASSERT_TRUE(u.doc.addOccurrence(u.brick, Transform::fromTranslation(Vec3(500, 0, 0)), "Other").ok());
    EXPECT_EQ(state(), ShrinkwrapState::Current);
}

TEST(AssemblyShrinkwrapStale, SourceFollowsMovesAndGoneSourceIsAStateNotAFailure) {
    Unit u;
    const DefinitionId shell = replaceWithShrinkwrap(u.doc, u.unit).value().definition;
    // The source goes into a subassembly and comes back: the record follows the path, the stamp stays valid.
    auto formed = u.doc.formSubassembly({{{u.unit}}, "Node", false});
    ASSERT_TRUE(formed.ok()) << formed.error().message;
    EXPECT_EQ(u.doc.definition(shell).shrinkwrap->source, (OccurrencePath{formed.value().occurrence, u.unit}));
    EXPECT_EQ(statusOf(shrinkwrapStale(u.doc), shell)->state, ShrinkwrapState::Current);
    // It can be wrapped again from the new place, and a third brick found there is seen.
    ASSERT_TRUE(u.doc.addOccurrence(u.brick, Transform::fromTranslation(Vec3(40, 0, 0)), "b3", u.sub).ok());
    EXPECT_EQ(statusOf(shrinkwrapStale(u.doc), shell)->state, ShrinkwrapState::Stale);
    ASSERT_TRUE(updateShrinkwrap(u.doc, shell).ok());
    EXPECT_NEAR(u.shellVolume(shell), 3 * kBrick, 1e-6);
    ASSERT_TRUE(u.doc.dissolveSubassembly({formed.value().occurrence}).ok());
    EXPECT_EQ(u.doc.definition(shell).shrinkwrap->source, (OccurrencePath{u.unit}));
    EXPECT_EQ(statusOf(shrinkwrapStale(u.doc), shell)->state, ShrinkwrapState::Current);
    // The source is removed: a state that tells so, the shell stays and the update is refused with a message.
    ASSERT_TRUE(u.doc.removeOccurrence(u.unit).ok());
    const auto gone = shrinkwrapStale(u.doc);
    ASSERT_NE(statusOf(gone, shell), nullptr);
    EXPECT_EQ(statusOf(gone, shell)->state, ShrinkwrapState::SourceMissing);
    EXPECT_FALSE(statusOf(gone, shell)->message.empty());
    const auto refused = updateShrinkwrap(u.doc, shell);
    ASSERT_FALSE(refused.ok());
    EXPECT_EQ(refused.error().code, bendcore::kernel::ErrorCode::InvalidInput);
    EXPECT_NEAR(u.shellVolume(shell), 3 * kBrick, 1e-6);
    // Not a shell at all.
    EXPECT_FALSE(updateShrinkwrap(u.doc, u.brick).ok());
}

TEST(AssemblyShrinkwrapStale, RecordIsSavedAndStaleStateSurvivesTheFile) {
    Unit u;
    ShrinkwrapOptions options;
    options.rules.minSize = 3.0;
    options.rules.keep = {{u.unit, u.first}};
    options.minFeature = 0.5;
    options.removeInvisible = false;
    const DefinitionId shell = replaceWithShrinkwrap(u.doc, u.unit, options).value().definition;
    ASSERT_TRUE(u.doc.addOccurrence(u.brick, Transform::fromTranslation(Vec3(40, 0, 0)), "b3", u.sub).ok());
    EXPECT_GE(AssemblyDocument::kFormatVersion, 36);
    const std::string text = u.doc.toJson().value();
    const auto j = nlohmann::json::parse(text);
    bool found = false;
    for (const auto& d : j.at("definitions"))
        if (d.contains("shrinkwrap")) {
            found = true;
            EXPECT_EQ(d.at("shrinkwrap").at("source"), nlohmann::json::array({u.unit}));
            EXPECT_TRUE(d.at("shrinkwrap").at("stamp").is_string());
            EXPECT_DOUBLE_EQ(d.at("shrinkwrap").at("minFeature").get<double>(), 0.5);
            EXPECT_FALSE(d.at("shrinkwrap").at("removeInvisible").get<bool>());
        }
    EXPECT_TRUE(found);
    auto loaded = AssemblyDocument::fromJson(text, {});
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    const AssemblyDocument& back = loaded.value().document;
    ASSERT_TRUE(back.definition(shell).shrinkwrap.has_value());
    EXPECT_EQ(*back.definition(shell).shrinkwrap, *u.doc.definition(shell).shrinkwrap);
    EXPECT_EQ(statusOf(shrinkwrapStale(back), shell)->state, ShrinkwrapState::Stale);  // the file keeps it stale
    EXPECT_EQ(back.toJson().value(), text);
    // Files older than v36 do not have the key; a malformed one is an error.
    auto bad = nlohmann::json::parse(text);
    for (auto& d : bad["definitions"])
        if (d.contains("shrinkwrap")) {
            auto old = bad;
            old["version"] = 35;
            EXPECT_FALSE(AssemblyDocument::fromJson(old.dump(), {}).ok());
            d["shrinkwrap"]["source"] = nlohmann::json::array();
            break;
        }
    EXPECT_FALSE(AssemblyDocument::fromJson(bad.dump(), {}).ok());
    // The rules of the record follow the moves of components as the stored paths do.
    auto formed = u.doc.formSubassembly({{{u.unit}}, "Node", false});
    ASSERT_TRUE(formed.ok());
    const OccurrenceId node = formed.value().occurrence;
    EXPECT_EQ(u.doc.definition(shell).shrinkwrap->rules.keep[0], (OccurrencePath{node, u.unit, u.first}));
}

TEST(AssemblyShrinkwrapStale, UpdateIsOneUndoStep) {
    Unit u;
    const DefinitionId shell = replaceWithShrinkwrap(u.doc, u.unit).value().definition;
    AssemblyHistory history(std::move(u.doc));
    ASSERT_TRUE(history.apply("third", [&](AssemblyDocument& d) {
                    return d.addOccurrence(u.brick, Transform::fromTranslation(Vec3(40, 0, 0)), "b3", u.sub).ok()
                               ? Status(std::monostate{})
                               : Status(bendcore::kernel::Error{bendcore::kernel::ErrorCode::OperationFailed, "add"});
                }).ok());
    EXPECT_EQ(statusOf(shrinkwrapStale(history.document()), shell)->state, ShrinkwrapState::Stale);
    ASSERT_TRUE(history.apply("update", [&](AssemblyDocument& d) {
                    auto r = updateShrinkwrap(d, shell);
                    return r.ok() ? Status(std::monostate{}) : Status(r.error());
                }).ok());
    EXPECT_EQ(statusOf(shrinkwrapStale(history.document()), shell)->state, ShrinkwrapState::Current);
    EXPECT_NEAR(volumeOf(history.document().definition(shell).shape), 3 * kBrick, 1e-6);
    ASSERT_TRUE(history.undo().ok());
    EXPECT_EQ(statusOf(shrinkwrapStale(history.document()), shell)->state, ShrinkwrapState::Stale);
    EXPECT_NEAR(volumeOf(history.document().definition(shell).shape), 2 * kBrick, 1e-6);
}
