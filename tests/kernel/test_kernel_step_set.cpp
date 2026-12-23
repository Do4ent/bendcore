// STEP with external references: an assembly written as a set of files and read back.
#include <bendcore/kernel/xcaf_io.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>

#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <gp_Trsf.hxx>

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
