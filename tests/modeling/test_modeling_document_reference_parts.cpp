// Reference parts of phases 1 and 2 (docs/ROADMAP_GENERAL_CAD.md, docs/modeling/REFERENCE_PARTS.md):
// every part is built through the part document from sketches and feature operations (phase 1 parts in
// reference_parts_phase1.cpp, phase 2 parts in reference_parts_phase2.cpp). For each part:
//   * the volume is checked against an analytic formula, the mass (kernel mass properties) against
//     the formula volume times the density, the number of bodies against the expected one;
//   * scenarios change sketch dimensions and feature parameters (document variables used by
//     sketch constraints and feature parameters); after each rebuild every reference of the
//     fillets, chamfers, holes, patterns, mirrors, shells, drafts, face sketches, phase 2
//     operations and body operations must still resolve (exactly or through history) with the
//     feature built, and the volume must match; the share of surviving references over all
//     parts and scenarios is printed (>= 95 %);
//   * save -> load gives identical volumes, states and reference names (with and without the
//     BRep cache);
//   * undo / redo of a dimension change and of a structural edit return the exact volumes;
//   * the final shape goes through STEP (write -> read) with the same volume and bodies; with
//     BENDCORE_WRITE_REFERENCE_STEP=1 the files and manifest.json are written to
//     tests/corpus/reference_parts/, and the committed files are checked by a second test.

#include "reference_parts.hpp"

#include <bendcore/kernel/mass_properties.hpp>
#include <bendcore/kernel/step_io.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <functional>
#include <map>
#include <set>

using namespace bendcore::modeling;
using namespace bendcore::modeling::testutil;
using namespace bendcore::modeling::refparts;

namespace {

std::vector<ReferencePart> allParts() {
    std::vector<ReferencePart> parts = phase1Parts();
    for (auto& part : phase2Parts()) parts.push_back(std::move(part));
    return parts;
}

// ------------------------------------------------------------------ checks

const std::set<std::string> kWatched{"Fillet", "Chamfer", "Hole", "LinearPattern", "CircularPattern",
                                     "Mirror", "Shell", "Draft", "Sketch", "DatumPlane",
                                     "ThreadedHole", "Sweep", "Loft", "Rib", "BodyBoolean", "BodyMirror",
                                     "BodyLinearPattern", "BodyCircularPattern", "DeleteBody"};

struct Tally {
    int total = 0;
    int survived = 0;
};

void setValues(PartDocument& doc, const Values& v) {
    for (const auto& [k, x] : v) setVar(doc, k, x);
}

// References of the watched features in the current state; a watched feature without
// references (a pattern, a mirror) counts once by its state.
void tallyReferences(const PartDocument& doc, const std::string& where, bool volumeOk, Tally& tally) {
    for (const auto& id : doc.featureIds()) {
        FeatureInfo fi = info(doc, id);
        if (!kWatched.count(fi.type)) continue;
        if (fi.type == "Sketch" && fi.references.at("face").empty()) continue;
        if (fi.type == "DatumPlane" && fi.referenceReports.empty()) continue;
        const bool built = fi.state == FeatureState::Ok;
        const std::size_t n = std::max<std::size_t>(1, fi.referenceReports.size());
        for (std::size_t k = 0; k < n; ++k) {
            bool ok = built && volumeOk;
            if (k < fi.referenceReports.size()) {
                const ResolveMethod m = fi.referenceReports[k].resolution.method;
                ok = ok && (m == ResolveMethod::Exact || m == ResolveMethod::History);
            }
            ++tally.total;
            if (ok) {
                ++tally.survived;
            } else {
                ADD_FAILURE() << where << ": reference " << k << " of " << id << " lost (state " << toString(fi.state)
                              << ")\n" << messages(fi);
            }
        }
    }
}

bool volumeMatches(const PartDocument& doc, double expected, const std::string& where) {
    const double v = volume(doc.finalShape().shape());
    EXPECT_NEAR(v, expected, 1e-6 * expected) << where;
    return std::abs(v - expected) <= 1e-6 * expected;
}

void expectSameState(const PartDocument& a, const PartDocument& b, const std::string& where) {
    ASSERT_EQ(a.featureIds(), b.featureIds()) << where;
    for (const auto& id : a.featureIds()) {
        FeatureInfo fa = info(a, id), fb = info(b, id);
        EXPECT_EQ(fa.state, fb.state) << where << " " << id;
        for (const auto& [slot, refs] : fa.references) {
            ASSERT_EQ(refs.size(), fb.references.at(slot).size()) << where << " " << id;
            for (std::size_t k = 0; k < refs.size(); ++k) {
                EXPECT_EQ(refs[k].name, fb.references.at(slot)[k].name) << where << " " << id;
            }
        }
        ASSERT_EQ(static_cast<bool>(fa.output), static_cast<bool>(fb.output)) << where << " " << id;
        if (!fa.output) continue;
        const double va = volume(fa.output->shape()), vb = volume(fb.output->shape());
        EXPECT_NEAR(va, vb, 1e-9 * va) << where << " " << id;
        for (ElementKind k : {ElementKind::Face, ElementKind::Edge}) {
            ASSERT_EQ(fa.output->count(k), fb.output->count(k)) << where << " " << id;
            for (std::size_t i = 0; i < fa.output->count(k); ++i) {
                EXPECT_EQ(fa.output->record(k, i).name, fb.output->record(k, i).name) << where << " " << id;
            }
        }
    }
}

// Mass of the part (kernel mass properties of the final shape) against the analytic volume
// times the density: kg = mm³ · 1e-9 · kg/m³.
void expectMass(const ReferencePart& part, const TopoDS_Shape& shape) {
    auto mp = bendcore::kernel::computeMassProperties(bendcore::kernel::Shape(shape), part.density);
    ASSERT_TRUE(mp.ok()) << mp.error().message;
    const double expected = part.volume(part.base) * 1e-9 * part.density;
    EXPECT_NEAR(mp.value().mass, expected, 1e-6 * expected) << part.name;
    EXPECT_EQ(mp.value().bodyCount, part.bodies) << part.name;
}

std::size_t solidCount(const TopoDS_Shape& shape) {
    std::size_t n = 0;
    for (TopExp_Explorer ex(shape, TopAbs_SOLID); ex.More(); ex.Next()) ++n;
    return n;
}

// STEP of the final shape: written, read back, volume and number of solids against the formula.
// With BENDCORE_WRITE_REFERENCE_STEP set, the file is also written to
// tests/corpus/reference_parts/ (docs/modeling/REFERENCE_PARTS.md, "STEP для сверки").
std::string stepRoundTrip(const ReferencePart& part, const TopoDS_Shape& shape) {
    auto text = bendcore::kernel::writeStep(bendcore::kernel::Shape(shape));
    EXPECT_TRUE(text.ok()) << (text.ok() ? "" : text.error().message);
    if (!text.ok()) return {};
    auto back = bendcore::kernel::readStep(text.value());
    EXPECT_TRUE(back.ok()) << (back.ok() ? "" : back.error().message);
    if (!back.ok()) return {};
    const double expected = part.volume(part.base);
    EXPECT_NEAR(volume(back.value().occt()), expected, 1e-6 * expected) << part.name << " (STEP)";
    EXPECT_EQ(solidCount(back.value().occt()), part.bodies) << part.name << " (STEP)";
    return text.value();
}

std::string readFile(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

}  // namespace

TEST(ModelingReferenceParts, BuildChangeSaveLoadUndo) {
    Tally tally;
    int scenarioCount = 0;
    const auto parts = allParts();
    ASSERT_GE(parts.size(), 25u);
    const bool writeStep = std::getenv("BENDCORE_WRITE_REFERENCE_STEP") != nullptr;
    nlohmann::json manifest = nlohmann::json::array();
    for (const ReferencePart& part : parts) {
        SCOPED_TRACE(part.name);
        PartDocument doc(partRegistry());
        setValues(doc, part.base);
        part.build(doc);
        RebuildReport rep = doc.rebuild();
        ASSERT_TRUE(rep.failed.empty()) << part.name << ": " << rep.failed.front() << ": "
                                        << messages(info(doc, rep.failed.front()));
        for (const auto& id : doc.featureIds()) {
            EXPECT_EQ(info(doc, id).state, FeatureState::Ok) << part.name << " " << id << ": " << messages(info(doc, id));
        }
        const double v0 = volume(doc.finalShape().shape());
        tallyReferences(doc, part.name + " / base", volumeMatches(doc, part.volume(part.base), part.name), tally);
        ++scenarioCount;
        EXPECT_EQ(doc.bodies().size(), part.bodies) << part.name;
        expectMass(part, doc.finalShape().shape());
        const std::string step = stepRoundTrip(part, doc.finalShape().shape());
        if (writeStep && !step.empty()) {
            const std::string file = stepFileName(part.name);
            std::ofstream(std::string(BENDCORE_REFERENCE_PARTS_DIR) + "/" + file, std::ios::binary) << step;
            manifest.push_back({{"name", part.name},
                                {"file", file},
                                {"material", part.material},
                                {"density_kg_m3", part.density},
                                {"volume_mm3", part.volume(part.base)},
                                {"mass_kg", part.volume(part.base) * 1e-9 * part.density},
                                {"bodies", part.bodies},
                                {"parameters", part.base}});
        }

        // Dimension and parameter changes.
        for (const auto& [name, changes] : part.scenarios) {
            Values v = part.base;
            for (const auto& [k, x] : changes) v[k] = x;
            setValues(doc, v);
            doc.rebuild();
            const std::string where = part.name + " / " + name;
            tallyReferences(doc, where, volumeMatches(doc, part.volume(v), where), tally);
            ++scenarioCount;
        }
        setValues(doc, part.base);
        doc.rebuild();
        tallyReferences(doc, part.name + " / back to base", volumeMatches(doc, part.volume(part.base), part.name + " back"), tally);
        ++scenarioCount;
        EXPECT_EQ(volume(doc.finalShape().shape()), v0) << "the pool returns the base results exactly";

        // Save -> load, without and with the BRep cache.
        for (bool cache : {false, true}) {
            auto text = doc.toJson({.includeCache = cache});
            ASSERT_TRUE(text.ok()) << text.error().message;
            RebuildReport lrep;
            auto loaded = PartDocument::fromJson(text.value(), partRegistry(), &lrep);
            ASSERT_TRUE(loaded.ok()) << loaded.error().message;
            EXPECT_TRUE(lrep.failed.empty());
            if (cache) EXPECT_FALSE(lrep.fromCache.empty());
            expectSameState(doc, loaded.value(), part.name + (cache ? " (cache)" : " (no cache)"));
            // The loaded document stays parametric.
            const auto& [sname, schanges] = part.scenarios.front();
            Values v = part.base;
            for (const auto& [k, x] : schanges) v[k] = x;
            setValues(loaded.value(), v);
            loaded.value().rebuild();
            volumeMatches(loaded.value(), part.volume(v), part.name + " loaded / " + sname);
        }

        // Undo / redo: one transaction with a dimension change, then a structural edit.
        doc.clearHistory();
        const auto& [sname, schanges] = part.scenarios.front();
        ASSERT_TRUE(doc.beginTransaction(sname).ok());
        Values v = part.base;
        for (const auto& [k, x] : schanges) v[k] = x;
        setValues(doc, v);
        ASSERT_TRUE(doc.commitTransaction().ok());
        doc.rebuild();
        const double v1 = volume(doc.finalShape().shape());
        ASSERT_EQ(doc.undoHistory().size(), 1u);
        auto u = doc.undo();
        ASSERT_TRUE(u.ok());
        EXPECT_EQ(volume(doc.finalShape().shape()), v0) << "undo restores the exact volume";
        EXPECT_TRUE(u.value().recomputed.empty()) << "results come from the pool";
        auto r = doc.redo();
        ASSERT_TRUE(r.ok());
        EXPECT_EQ(volume(doc.finalShape().shape()), v1) << "redo restores the exact volume";
        const std::string last = doc.featureIds().back();
        ASSERT_TRUE(doc.removeFeature(last).ok());
        doc.rebuild();
        EXPECT_NE(volume(doc.finalShape().shape()), v1);
        ASSERT_TRUE(doc.undo().ok());
        EXPECT_EQ(doc.featureIds().back(), last);
        EXPECT_EQ(volume(doc.finalShape().shape()), v1) << "undo of the removal";
        ASSERT_TRUE(doc.undo().ok());
        EXPECT_EQ(volume(doc.finalShape().shape()), v0);
        EXPECT_FALSE(doc.canUndo());
        std::printf("[reference part] %-34s volume %.6f mm3, mass %.6f kg (%s), %zu features, %zu scenarios\n",
                    part.name.c_str(), v0, v0 * 1e-9 * part.density, part.material.c_str(), doc.size(),
                    part.scenarios.size() + 2);
    }
    const double rate = static_cast<double>(tally.survived) / tally.total;
    std::printf("[reference parts] parts: %zu, scenarios: %d, references checked: %d, survived: %d, rate: %.1f %%\n",
                parts.size(), scenarioCount, tally.total, tally.survived, 100.0 * rate);
    RecordProperty("survival_rate_percent", std::to_string(100.0 * rate));
    EXPECT_GE(rate, 0.95);
    if (writeStep) {
        std::ofstream(std::string(BENDCORE_REFERENCE_PARTS_DIR) + "/manifest.json") << manifest.dump(2) << "\n";
    }
}

// The committed STEP files of tests/corpus/reference_parts/ (for the mass comparison in another
// CAD system): one per part, read back with the volume, the mass and the number of bodies of
// the analytic formula; the manifest lists the same values.
TEST(ModelingReferenceParts, CommittedStepFilesMatchFormulas) {
    const std::string dir = BENDCORE_REFERENCE_PARTS_DIR;
    const std::string text = readFile(dir + "/manifest.json");
    ASSERT_FALSE(text.empty()) << dir << "/manifest.json";
    const nlohmann::json manifest = nlohmann::json::parse(text);
    const auto parts = allParts();
    ASSERT_EQ(manifest.size(), parts.size());
    for (const ReferencePart& part : parts) {
        SCOPED_TRACE(part.name);
        const auto entry = std::find_if(manifest.begin(), manifest.end(), [&](const nlohmann::json& e) {
            return e.at("name").get<std::string>() == part.name;
        });
        ASSERT_NE(entry, manifest.end());
        const double expected = part.volume(part.base);
        EXPECT_EQ((*entry).at("file").get<std::string>(), stepFileName(part.name));
        EXPECT_NEAR((*entry).at("volume_mm3").get<double>(), expected, 1e-9 * expected);
        EXPECT_NEAR((*entry).at("mass_kg").get<double>(), expected * 1e-9 * part.density, 1e-9 * expected * 1e-9 * part.density);
        auto shape = bendcore::kernel::readStep(readFile(dir + "/" + stepFileName(part.name)));
        ASSERT_TRUE(shape.ok()) << shape.error().message;
        EXPECT_NEAR(volume(shape.value().occt()), expected, 1e-6 * expected);
        EXPECT_EQ(solidCount(shape.value().occt()), part.bodies);
        auto mp = bendcore::kernel::computeMassProperties(shape.value(), part.density);
        ASSERT_TRUE(mp.ok()) << mp.error().message;
        EXPECT_NEAR(mp.value().mass, expected * 1e-9 * part.density, 1e-6 * expected * 1e-9 * part.density);
    }
}
