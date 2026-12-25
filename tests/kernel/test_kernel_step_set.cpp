// STEP with external references: an assembly written as a set of files and read back.
#include <bendcore/kernel/xcaf_io.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <map>

#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <GeomAbs_SurfaceType.hxx>
#include <gp_Ax2.hxx>
#include <gp_Trsf.hxx>

#include <cmath>
#include <numbers>

using namespace bendcore::kernel;

namespace {

double volumeOf(const AssemblyDocument& doc) {
    auto placed = flattenAssembly(doc);
    EXPECT_TRUE(placed);
    double total = 0.0;
    for (const PlacedPart& p : placed.value()) {
        GProp_GProps props;
        BRepGProp::VolumeProperties(p.shape.occt(), props);
        total += props.Mass();
    }
    return total;
}

TopLoc_Location moved(double x, double y, double z) {
    gp_Trsf t;
    t.SetTranslation(gp_Vec(x, y, z));
    return TopLoc_Location(t);
}

// A box 10x20x30 and two cylinders r5 h40 in a subassembly used twice.
AssemblyDocument sample() {
    AssemblyDocument d;
    AssemblyDefinition box, pin, sub, top;
    box.name = "box";
    box.shape = Shape(BRepPrimAPI_MakeBox(10, 20, 30).Shape());
    box.color = AssemblyColor{1, 0, 0, 1};
    pin.name = "pin";
    pin.shape = Shape(BRepPrimAPI_MakeCylinder(5, 40).Shape());
    sub.name = "pair";
    sub.kind = DefinitionKind::Assembly;
    sub.components = {{"pin:1", 1, moved(0, 0, 0)}, {"pin:2", 1, moved(20, 0, 0)}};
    top.name = "root";
    top.kind = DefinitionKind::Assembly;
    top.components = {{"box:1", 0, moved(0, 0, 100)}, {"pair:1", 2, moved(50, 0, 0)}, {"pair:2", 2, moved(0, 60, 0)}};
    d.definitions = {box, pin, sub, top};
    d.roots = {3};
    return d;
}

TEST(StepSet, WritesExternalFilesAndReadsThemBack) {
    const double expected = 10.0 * 20.0 * 30.0 + 4.0 * 3.14159265358979323846 * 25.0 * 40.0;
    auto set = writeStepAssemblySet(sample(), "unit", {StepSchema::AP242});
    ASSERT_TRUE(set) << set.error().message;
    ASSERT_GE(set.value().size(), 3u);  // main file and one file per part
    EXPECT_EQ(set.value().front().name, "unit.stp");
    for (const StepFile& f : set.value()) std::printf("%s %zu\n", f.name.c_str(), f.data.size());
    auto back = readStepAssemblySet(set.value(), "unit.stp");
    ASSERT_TRUE(back) << back.error().message;
    auto placed = flattenAssembly(back.value());
    ASSERT_TRUE(placed);
    EXPECT_EQ(placed.value().size(), 5u);
    EXPECT_NEAR(volumeOf(back.value()), expected, 1e-6 * expected);
    std::vector<std::string> paths;
    for (const PlacedPart& p : placed.value()) paths.push_back(p.path);
    std::sort(paths.begin(), paths.end());
    EXPECT_EQ(paths, (std::vector<std::string>{"root/box:1", "root/pair:1/pin:1", "root/pair:1/pin:2", "root/pair:2/pin:1",
                                                "root/pair:2/pin:2"}));
    for (const PlacedPart& p : placed.value()) {
        if (p.path != "root/box:1") continue;
        ASSERT_TRUE(p.color);
        EXPECT_NEAR(p.color->r, 1.0, 1e-6);
        EXPECT_NEAR(p.color->g, 0.0, 1e-6);
        EXPECT_NEAR(p.location.Transformation().TranslationPart().Z(), 100.0, 1e-9);
    }
}

TEST(StepSet, AMissingExternalFileIsReported) {
    auto set = writeStepAssemblySet(sample(), "unit");
    ASSERT_TRUE(set) << set.error().message;
    std::vector<StepFile> partial(set.value().begin(), set.value().end() - 1);
    auto back = readStepAssemblySet(partial, "unit.stp");
    ASSERT_FALSE(back);
    std::printf("%s\n", back.error().message.c_str());
}

TEST(StepSet, RejectsPathsAndUnknownMainFile) {
    EXPECT_FALSE(writeStepAssemblySet(sample(), "../x"));
    EXPECT_FALSE(readStepAssemblySet({{"../a.stp", "x"}}, "../a.stp"));
    EXPECT_FALSE(readStepAssemblySet({{"a.stp", "x"}}, "b.stp"));
}

// Two different assemblies with the same part at the same place: every occurrence keeps its NAUO.
TEST(StepSet, SharedComponentOfTwoAssemblies) {
    AssemblyDocument d = sample();
    AssemblyDefinition other = d.definitions[2];
    other.name = "other";
    other.components = {{"pin:1", 1, moved(0, 0, 0)}, {"box:9", 0, moved(0, 0, 0)}};
    AssemblyDefinition top = d.definitions[3];
    top.components[2].definition = 3;
    d.definitions[3] = other;
    d.definitions.push_back(top);
    d.roots = {4};
    auto step = writeStepAssembly(d);
    ASSERT_TRUE(step) << step.error().message;
    auto back = readStepAssembly(step.value());
    ASSERT_TRUE(back) << back.error().message;
    EXPECT_EQ(flattenAssembly(back.value()).value().size(), 5u);
}

// Two assemblies share a component with one and the same location object (and one at identity).
TEST(StepSet, ComponentsSharingALocationObject) {
    const AssemblyDocument base = sample();
    AssemblyDocument d;
    AssemblyDefinition first, second, top;
    first.name = "first";
    second.name = "second";
    top.name = "top";
    first.kind = second.kind = top.kind = DefinitionKind::Assembly;
    const TopLoc_Location shared = moved(30, 0, 0);
    first.components = {{"a", 0, TopLoc_Location()}, {"b", 1, shared}};
    second.components = {{"a", 0, TopLoc_Location()}, {"b", 1, shared}, {"c", 1, moved(60, 0, 0)}};
    top.components = {{"first", 2, moved(100, 0, 0)}, {"second", 3, moved(0, 100, 0)}};
    d.definitions = {base.definitions[0], base.definitions[1], first, second, top};
    d.roots = {4};
    auto step = writeStepAssembly(d);
    ASSERT_TRUE(step) << step.error().message;
    auto back = readStepAssembly(step.value());
    ASSERT_TRUE(back) << back.error().message;
    EXPECT_EQ(flattenAssembly(back.value()).value().size(), 5u);
}

}  // namespace

// ------------------------------------------------------------------------------------ PMI in a set

namespace {

// An 80 x 60 x 20 plate with a through hole of diameter 12 at (40, 30); the faces a dimension
// refers to are found by their geometry (plane x = 0 / x = 80, the cylinder), not by index.
struct PlateWithHole {
    Shape shape;
    std::uint32_t faceX0 = 0, faceX80 = 0, faceHole = 0;
    static constexpr double volume = 80.0 * 60.0 * 20.0 - std::numbers::pi * 36.0 * 20.0;
};

PlateWithHole makePlateWithHole() {
    TopoDS_Shape box = BRepPrimAPI_MakeBox(80.0, 60.0, 20.0).Shape();
    TopoDS_Shape pin = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(40, 30, -1), gp_Dir(0, 0, 1)), 6.0, 22.0).Shape();
    PlateWithHole p;
    p.shape = Shape(BRepAlgoAPI_Cut(box, pin).Shape());
    auto index = TopologyIndex::build(p.shape);
    EXPECT_TRUE(index.ok());
    const auto& faces = index.value().faces();
    for (std::uint32_t i = 0; i < faces.size(); ++i) {
        BRepAdaptor_Surface s(faces[i].face);
        if (s.GetType() == GeomAbs_Cylinder) p.faceHole = i;
        if (s.GetType() == GeomAbs_Plane && std::abs(s.Plane().Axis().Direction().X()) > 0.9) {
            (s.Plane().Location().X() < 1.0 ? p.faceX0 : p.faceX80) = i;
        }
    }
    return p;
}

AssemblyDocument plateSet(const PlateWithHole& p, bool withPmi) {
    AssemblyDocument d;
    AssemblyDefinition plate, box, top;
    plate.name = "Plate";
    plate.shape = p.shape;
    plate.color = AssemblyColor{0, 0, 1, 1};
    plate.layers = {"Plates"};
    plate.productId = "PL-01";
    plate.description = "Mounting plate";
    if (withPmi) {
        PmiDimension width;
        width.type = PmiDimensionType::LinearDistance;
        width.elements = {{PmiElementKind::Face, p.faceX0}, {PmiElementKind::Face, p.faceX80}};
        width.value = 80.0;
        width.tolerance = PmiTolerance{0.1, -0.2};
        PmiDimension hole;
        hole.type = PmiDimensionType::Diameter;
        hole.elements = {{PmiElementKind::Face, p.faceHole}};
        hole.value = 12.0;
        plate.pmi.dimensions = {width, hole};
    }
    box.name = "Block";
    box.shape = Shape(BRepPrimAPI_MakeBox(10, 10, 10).Shape());
    top.name = "Unit";
    top.kind = DefinitionKind::Assembly;
    top.components = {{"plate:1", 0, moved(0, 0, 0)}, {"block:1", 1, moved(100, 0, 0)}};
    d.definitions = {plate, box, top};
    d.roots = {2};
    return d;
}

double volumeOfShape(const Shape& shape) {
    GProp_GProps props;
    BRepGProp::VolumeProperties(shape.occt(), props);
    return props.Mass();
}

const AssemblyDefinition* findPart(const AssemblyDocument& doc, const std::string& name) {
    for (const AssemblyDefinition& d : doc.definitions)
        if (d.name == name) return &d;
    return nullptr;
}

}  // namespace

TEST(StepSet, PmiOfAPartSurvivesTheSetWithoutLosingTheRest) {
    const PlateWithHole p = makePlateWithHole();
    auto set = writeStepAssemblySet(plateSet(p, true), "unit", {StepSchema::AP242});
    ASSERT_TRUE(set) << set.error().message;
    ASSERT_EQ(set.value().size(), 3u);  // the main file and a file per part
    const auto plateFile = std::find_if(set.value().begin(), set.value().end(), [](const StepFile& f) { return f.name == "unit_Plate.stp"; });
    ASSERT_NE(plateFile, set.value().end());
    EXPECT_NE(plateFile->data.find("DIMENSIONAL_"), std::string::npos);
    EXPECT_NE(plateFile->data.find("PL-01"), std::string::npos);

    StepSetReadOptions read;
    read.pmi = true;
    auto back = readStepAssemblySet(set.value(), "unit.stp", read);
    ASSERT_TRUE(back) << back.error().message;
    const AssemblyDefinition* plate = findPart(back.value(), "Plate");
    ASSERT_NE(plate, nullptr);
    // Geometry, names, colour, layer and PRODUCT attributes are those of the document.
    EXPECT_NEAR(volumeOfShape(plate->shape), PlateWithHole::volume, 1e-6 * PlateWithHole::volume);
    EXPECT_EQ(plate->productId.value_or(""), "PL-01");
    EXPECT_EQ(plate->description, "Mounting plate");
    ASSERT_TRUE(plate->color);
    EXPECT_NEAR(plate->color->b, 1.0, 1e-6);
    EXPECT_EQ(plate->layers, (std::vector<std::string>{"Plates"}));
    // Two dimensions with the nominal values of the construction (80 between planes, 12 for the hole).
    ASSERT_EQ(plate->pmi.dimensions.size(), 2u);
    std::map<PmiDimensionType, const PmiDimension*> byType;
    for (const PmiDimension& d : plate->pmi.dimensions) byType[d.type] = &d;
    ASSERT_TRUE(byType.count(PmiDimensionType::LinearDistance));
    ASSERT_TRUE(byType.count(PmiDimensionType::Diameter));
    EXPECT_NEAR(byType[PmiDimensionType::LinearDistance]->value, 80.0, 1e-6);
    EXPECT_NEAR(byType[PmiDimensionType::Diameter]->value, 12.0, 1e-6);
    ASSERT_TRUE(byType[PmiDimensionType::LinearDistance]->tolerance);
    EXPECT_NEAR(byType[PmiDimensionType::LinearDistance]->tolerance->upper, 0.1, 1e-9);
    EXPECT_NEAR(byType[PmiDimensionType::LinearDistance]->tolerance->lower, -0.2, 1e-9);
    // The elements are the faces of the imported shape that sit at the measured places.
    auto index = TopologyIndex::build(plate->shape);
    ASSERT_TRUE(index.ok());
    const PmiDimension& hole = *byType[PmiDimensionType::Diameter];
    ASSERT_EQ(hole.elements.size(), 1u);
    BRepAdaptor_Surface holeSurface(index.value().faces()[hole.elements[0].index].face);
    EXPECT_EQ(holeSurface.GetType(), GeomAbs_Cylinder);
    EXPECT_NEAR(holeSurface.Cylinder().Radius(), 6.0, 1e-9);
    // The other part has no PMI, and the placement of the components is kept.
    const AssemblyDefinition* block = findPart(back.value(), "Block");
    ASSERT_NE(block, nullptr);
    EXPECT_TRUE(block->pmi.empty());
    auto placed = flattenAssembly(back.value());
    ASSERT_TRUE(placed);
    EXPECT_EQ(placed.value().size(), 2u);
}

TEST(StepSet, WithoutTheOptionThePmiIsNotReadAndTheGeometryIsTheSame) {
    const PlateWithHole p = makePlateWithHole();
    auto set = writeStepAssemblySet(plateSet(p, true), "unit", {StepSchema::AP242});
    ASSERT_TRUE(set) << set.error().message;
    auto back = readStepAssemblySet(set.value(), "unit.stp");
    ASSERT_TRUE(back) << back.error().message;
    const AssemblyDefinition* plate = findPart(back.value(), "Plate");
    ASSERT_NE(plate, nullptr);
    EXPECT_TRUE(plate->pmi.empty());
    EXPECT_NEAR(volumeOfShape(plate->shape), PlateWithHole::volume, 1e-6 * PlateWithHole::volume);
    // A set without PMI has the same files; a part without PMI is not rewritten.
    auto plain = writeStepAssemblySet(plateSet(p, false), "unit", {StepSchema::AP242});
    ASSERT_TRUE(plain) << plain.error().message;
    ASSERT_EQ(plain.value().size(), set.value().size());
    for (std::size_t i = 0; i < plain.value().size(); ++i) {
        EXPECT_EQ(plain.value()[i].name, set.value()[i].name);
        // The part without PMI is written by the multi-file writer in both sets, the same bytes.
        if (plain.value()[i].name == "unit_Block.stp") EXPECT_EQ(plain.value()[i].data, set.value()[i].data);
    }
}

TEST(StepSet, PmiNeedsAp242) {
    const PlateWithHole p = makePlateWithHole();
    auto set = writeStepAssemblySet(plateSet(p, true), "unit", {StepSchema::AP214});
    ASSERT_FALSE(set);
    EXPECT_EQ(set.error().code, ErrorCode::InvalidInput);
}
