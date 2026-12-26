// Large assembly (docs/assembly/LARGE_ASSEMBLIES.md, docs/qa/PERFORMANCE.md): 10 000
// occurrences of 500 unique parts. Measures save, lightweight and full open, the tessellation
// handed to the view, a drag solve and the peak memory of the process. The bounds are loose
// regression limits; the measured values are printed.

#include "assembly_document_helpers.hpp"

#include <bendcore/assembly_v2/simplify.hpp>

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>

using namespace bendcore::assembly_v2;
using namespace bendcore::assembly_v2::testing;

namespace {

double seconds(const std::chrono::steady_clock::time_point& since) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - since).count();
}

double peakMegabytes() {
    std::ifstream status("/proc/self/status");
    std::string line;
    while (std::getline(status, line))
        if (line.rfind("VmHWM:", 0) == 0) return std::atof(line.c_str() + 6) / 1024.0;
    return 0.0;
}

int envInt(const char* name, int fallback) {
    const char* v = std::getenv(name);
    return v ? std::atoi(v) : fallback;
}

}  // namespace

TEST(LargeAssemblyPerformance, TenThousandOccurrencesFiveHundredParts) {
    const int parts = envInt("BENDCORE_LARGE_PARTS", 500);
    const int occurrences = envInt("BENDCORE_LARGE_OCCURRENCES", 10000);
    std::string text;
    OccurrenceId shaft = 0;
    auto t0 = std::chrono::steady_clock::now();
    {
        AssemblyDocument doc("Large");
        std::vector<DefinitionId> defs;
        std::vector<TopoDS_Shape> shapes;
        for (int i = 0; i < parts; ++i) {
            // Plates with a bore, bushings and shafts of different sizes.
            const double a = 8.0 + (i % 25), h = 4.0 + (i % 7);
            TopoDS_Shape s = i % 3 == 0   ? cut(box(-a, -a, 0, 2 * a, 2 * a, h), cylinder(0, 0, -1, a / 3, h + 2))
                             : i % 3 == 1 ? bushing(a, a / 2, h + 0.01 * i)
                                          : cylinder(0, 0, 0, a / 2, h * 3 + 0.01 * i);
            // BENDCORE_LARGE_HOLES = n: the plates get n x n small holes (heavier parts).
            if (const int n = envInt("BENDCORE_LARGE_HOLES", 0); i % 3 == 0 && n > 0)
                for (int x = 0; x < n; ++x)
                    for (int y = 0; y < n; ++y) {
                        const double pitch = 1.4 * a / n;
                        const double px = -0.7 * a + pitch * (x + 0.5), py = -0.7 * a + pitch * (y + 0.5);
                        if (std::hypot(px, py) > a / 3 + pitch / 4) s = cut(s, cylinder(px, py, -1, pitch / 5, h + 2));
                    }
            shapes.push_back(s);
            defs.push_back(doc.addPart("Part" + std::to_string(i), {s, nullptr}).value());
        }
        std::vector<OccurrenceId> ids;
        const int side = 100;
        for (int i = 0; i < occurrences; ++i) {
            const Vec3 at(80.0 * (i % side), 80.0 * ((i / side) % side), 80.0 * (i / (side * side)));
            ids.push_back(doc.addOccurrence(defs[i % parts], Transform::fromTranslation(at),
                                            "o" + std::to_string(i))
                              .value());
        }
        // 100 bushings with a shaft mated into each (the parts 1 and 2 of every group).
        for (int k = 0; k < 100 && k * parts + 2 < occurrences; ++k) {
            const OccurrenceId bush = ids[k * parts + 1], pin = ids[k * parts + 2];
            EXPECT_TRUE(doc.setFixed(bush, true).ok());
            auto m = doc.addMate(MateSpec::concentric(faceRef(bush, cylinderFace(shapes[1], 9.0 / 2)),
                                                      faceRef(pin, cylinderFace(shapes[2], 10.0 / 2))));
            EXPECT_TRUE(m.ok()) << m.error().message;
            if (k == 0) shaft = pin;
        }
        ASSERT_TRUE(doc.solve().ok());
        std::cout << "[large] build+solve " << seconds(t0) << " s\n";
        t0 = std::chrono::steady_clock::now();
        SaveOptions o;
        o.geometryCache = true;
        o.indent = -1;
        text = doc.toJson(o).value();
        std::cout << "[large] save with caches " << seconds(t0) << " s, " << text.size() / 1048576.0 << " MB\n";
        // BENDCORE_LARGE_OUT: the file for the WebAssembly measurement
        // (tests/wasm/assembly_large_performance.mjs), with the ids of the dragged shaft.
        if (const char* out = std::getenv("BENDCORE_LARGE_OUT")) {
            std::ofstream(out) << text;
            std::cout << "[large] dragged occurrence " << shaft << "\n";
        }
    }
    t0 = std::chrono::steady_clock::now();
    LoadOptions light;
    light.lightweight = true;
    auto opened = AssemblyDocument::fromJson(text, light);
    ASSERT_TRUE(opened.ok()) << opened.error().message;
    AssemblyDocument& doc = opened.value().document;
    const auto placed = doc.placedParts(nullptr, nullptr, false, PlacedGeometry::Placements);
    ASSERT_TRUE(placed.ok());
    const double lightSeconds = seconds(t0);
    std::cout << "[large] lightweight open with placements " << lightSeconds << " s, pending " << doc.pendingGeometry()
              << ", peak " << peakMegabytes() << " MB\n";
    ASSERT_EQ(placed.value().size(), static_cast<std::size_t>(occurrences));
    EXPECT_EQ(doc.pendingGeometry(), static_cast<std::size_t>(parts));
    EXPECT_LT(lightSeconds, 60.0);
    for (int pass = 0; pass < 3; ++pass) {
        AssemblyDocument copy = doc;
        t0 = std::chrono::steady_clock::now();
        ASSERT_TRUE(copy.drag(shaft, Vec3::Zero(), Vec3(80, 0, 20.0 + pass)).ok());
        const auto moved = copy.placedParts(nullptr, nullptr, false, PlacedGeometry::Placements);
        ASSERT_TRUE(moved.ok());
        std::cout << "[large] drag solve with placements " << seconds(t0) << " s (pass " << pass << "), pending "
                  << copy.pendingGeometry() << "\n";
        if (pass == 0) doc = copy;  // the mated parts stay parsed
    }
    t0 = std::chrono::steady_clock::now();
    {
        const auto full = AssemblyDocument::fromJson(text, LoadOptions{});
        ASSERT_TRUE(full.ok()) << full.error().message;
        std::cout << "[large] full open " << seconds(t0) << " s, peak " << peakMegabytes() << " MB\n";
    }
    SimplifyRules internal;
    internal.excludeInternal = true;
    t0 = std::chrono::steady_clock::now();
    const auto hidden = evaluateRules(doc, internal);
    ASSERT_TRUE(hidden.ok()) << hidden.error().message;
    std::cout << "[large] internal parts by the ID buffer " << seconds(t0) << " s, excluded " << hidden.value().size() << "\n";
    SimplifyRules rules;
    rules.minSize = 20.0;
    t0 = std::chrono::steady_clock::now();
    const auto small = evaluateRules(doc, rules);
    ASSERT_TRUE(small.ok());
    std::cout << "[large] rules by size " << seconds(t0) << " s, excluded " << small.value().size() << "\n";
    t0 = std::chrono::steady_clock::now();
    ASSERT_TRUE(doc.loadGeometry().ok());
    std::cout << "[large] parse all B-reps " << seconds(t0) << " s, peak " << peakMegabytes() << " MB\n";
}
