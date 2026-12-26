// Transfer of the standard tables and materials from C++ arrays to data/*.json (stage F5a part 2,
// docs/assembly/STANDARD_DATA.md). The golden file tests/assembly_v2/golden/standard_transfer.json
// was written by this test from the library while the tables were still C++ arrays: every table
// value and material property must stay identical, dimensions of every model byte for byte, volume
// and mass within 1e-9. What a person has edited since is left out, and only that: the values and models
// of a table with tableVersion != 1 (and of what is built from it) and a material with version != 1;
// the entered check status of a verified table or material is not compared either.
// BENDCORE_WRITE_SNAPSHOT=<file> writes the snapshot instead of comparing.

#include <bendcore/assembly_v2/keys.hpp>
#include <bendcore/assembly_v2/piping.hpp>
#include <bendcore/assembly_v2/standard_parts.hpp>
#include <bendcore/kernel/material.hpp>

#include <nlohmann/json.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <cstdlib>
#include <fstream>
#include <map>
#include <set>
#include <string>

#ifdef BENDCORE_HAS_STANDARD_DATA
#include <bendcore/assembly_v2/standard_data.hpp>
#endif

namespace {

using nlohmann::ordered_json;
using namespace bendcore::assembly_v2;
namespace f = bendcore::assembly_v2::fasteners;
namespace p = bendcore::assembly_v2::piping;

template <class P>
ordered_json dimensionsJson(const P& dims) {
    ordered_json out = ordered_json::array();
    for (const auto& [k, v] : dims) out.push_back({k, v});
    return out;
}

ordered_json fastenerTables() {
    ordered_json out;
    for (int d = 1; d <= 64; ++d) {
        const auto pitch = f::coarsePitch(d);
        const auto fine = f::finePitches(d);
        if (pitch || !fine.empty()) out["pitch"][std::to_string(d)] = {pitch.value_or(0.0), fine};
    }
    for (f::FastenerStandard s : f::allStandards()) {
        const std::string name = f::toString(s);
        ordered_json t;
        const f::TableInfo info = f::tableInfo(s);
        t["source"] = info.source;
        t["verification"] = info.verification;
        t["verified"] = info.verified;
        t["sizes"] = info.sizes;
        t["lengths"] = f::standardLengths(s);
        for (int d = 0; d <= 64; ++d) t["classes"].push_back(f::strengthClasses(s, d));
        for (int d : info.sizes) {
            ordered_json row;
            switch (f::kindOf(s)) {
                case f::FastenerKind::HexBolt: {
                    const auto r = f::hexBoltRow(s, d).value();
                    row = {r.d, r.pitch, r.s, r.k, r.eMin.value_or(-1.0)};
                    break;
                }
                case f::FastenerKind::SocketHeadScrew: {
                    const auto r = f::socketScrewRow(s, d).value();
                    row = {r.d, r.pitch, r.dk, r.k, r.s, r.t};
                    break;
                }
                case f::FastenerKind::HexNut: {
                    const auto r = f::hexNutRow(s, d).value();
                    row = {r.d, r.pitch, r.s, r.m, r.eMin.value_or(-1.0)};
                    break;
                }
                case f::FastenerKind::PlainWasher: {
                    const auto r = f::washerRow(s, d).value();
                    row = {r.d, r.d1, r.d2, r.h};
                    break;
                }
                case f::FastenerKind::SpringWasher: {
                    const auto r = f::springWasherRow(s, d).value();
                    row = {r.d, r.d1, r.s, r.b};
                    break;
                }
                case f::FastenerKind::ParallelPin: {
                    const auto r = f::pinRow(s, d).value();
                    row = {r.d, r.c};
                    break;
                }
            }
            t["rows"].push_back(row);
        }
        out[name] = t;
    }
    return out;
}

ordered_json keyAndBearingTables() {
    ordered_json out;
    for (const f::KeyRow& r : f::keyTable())
        out["keys"].push_back({r.dOver, r.dUpTo, r.b, r.h, r.t1, r.t2, r.sMin, r.sMax, r.lMin, r.lMax});
    out["keyLengths"] = f::keyLengthSeries();
    out["keyInfo"] = {f::keyTableInfo().standard, f::keyTableInfo().source, f::keyTableInfo().verification};
    for (int n : f::ballBearingNumbers()) {
        const auto r = f::ballBearingRow(n).value();
        out["balls"].push_back({r.number, static_cast<int>(r.series), r.iso, r.d, r.D, r.B, r.r});
    }
    for (const std::string& n : f::rollerBearingNumbers()) {
        const auto r = f::rollerBearingRow(n).value();
        out["rollers"].push_back({static_cast<int>(r.type), r.number, r.iso, r.series, r.d, r.D, r.B, r.C, r.T, r.r});
    }
    out["bearingInfo"] = {f::bearingTableInfo().standard, f::bearingTableInfo().source, f::bearingTableInfo().verification};
    return out;
}

ordered_json pipingTables() {
    ordered_json out;
    for (p::PipeStandard s : p::allPipeStandards())
        for (const p::PipeSize& r : p::pipeSizes(s)) out[p::toString(s)].push_back({r.key, r.D, r.s, r.dn});
    for (const auto& r : p::elbowTable()) out["elbow"].push_back({r.D, r.R});
    for (const auto& r : p::teeTable()) out["tee"].push_back({r.D, r.C, r.M});
    for (const auto& r : p::reducerTable()) out["reducer"].push_back({r.D, r.H});
    for (const auto& r : p::capTable()) out["cap"].push_back({r.D, r.H});
    for (const auto& r : p::flangeTable()) out["flange"].push_back({r.dn, r.pn, r.D, r.D1, r.b, r.d, r.n});
    return out;
}

ordered_json materials() {
    ordered_json out;
    for (const auto& m : bendcore::kernel::builtInMaterials()) {
        const auto opt = [](const std::optional<double>& v) { return v ? *v : -1.0; };
        out[m.id] = {m.name,
                     bendcore::kernel::toString(m.category),
                     m.density,
                     opt(m.youngModulus),
                     opt(m.poissonRatio),
                     opt(m.yieldStrength),
                     opt(m.thermalConductivity),
                     {m.color.r, m.color.g, m.color.b},
                     m.source,
                     m.verified,
                     m.builtIn};
    }
    return out;
}

template <class Part>
ordered_json model(const Part& part) {
    ordered_json out;
    out["designation"] = part.properties.designation;
    out["equivalent"] = part.properties.equivalentDesignation;
    out["material"] = part.properties.material;
    out["density"] = part.properties.density;
    out["dimensions"] = dimensionsJson(part.dimensions);
    out["volume"] = part.properties.volume;
    out["mass"] = part.properties.mass;
    return out;
}

ordered_json standardModels() {
    ordered_json out;
    for (const f::StandardFamilyInfo& info : f::standardFamilies()) {
        ordered_json fam;
        fam["info"] = {info.standard, info.source, info.verification};
        for (const std::string& key : f::standardDesignations(info.family)) {
            const auto dims = f::standardDimensions(info.family, key);
            ordered_json item;
            item["table"] = dims ? dimensionsJson(dims.value()) : ordered_json(dims.error().message);
            item["lengths"] = f::standardLengths(info.family, key);
            item["defaultLength"] = f::standardDefaultLength(info.family, key);
            const auto part = f::makeStandardPart(info.family, key);
            item["model"] = part ? model(part.value()) : ordered_json(part.error().message);
            fam[key] = item;
        }
        out[info.id] = fam;
    }
    for (f::FastenerStandard s : f::allStandards()) {
        for (int d : f::tableInfo(s).sizes) {
            f::FastenerSpec spec;
            spec.standard = s;
            spec.size = d;
            const auto lengths = f::standardLengths(s);
            spec.length = 5.0 * d;
            for (double l : lengths)
                if (l >= 5.0 * d) {
                    spec.length = l;
                    break;
                }
            const auto part = f::makeFastener(spec);
            out[f::toString(s)][std::to_string(d)] = part ? model(part.value()) : ordered_json(part.error().message);
        }
    }
    for (const f::KeyRow& r : f::keyTable()) {
        f::KeySpec spec;
        spec.b = r.b;
        spec.h = r.h;
        for (double l : f::keyLengthSeries())
            if (l >= r.lMin) {
                spec.l = l;
                break;
            }
        const auto key = f::makeKey(spec);
        ordered_json item = key ? ordered_json{{"volume", key.value().properties.volume},
                                               {"mass", key.value().properties.mass},
                                               {"dimensions", dimensionsJson(key.value().dimensions)}}
                                : ordered_json(key.error().message);
        out["keys"].push_back(item);
    }
    return out;
}

ordered_json snapshot() {
    return {{"fasteners", fastenerTables()},
            {"keysBearings", keyAndBearingTables()},
            {"piping", pipingTables()},
            {"materials", materials()},
            {"models", standardModels()}};
}

// ------------------------------------------------------------------ what a person has edited

struct Edited {
    std::set<std::string> tables;             // tableVersion != 1
    std::set<std::string> materials;          // version != 1
    std::set<std::string> verifiedTables;     // the status texts have changed
    std::set<std::string> verifiedMaterials;
};

struct FastenerTable {
    std::string name;    // key of the snapshot: the standard
    std::string table;   // table id
    bool usesPitch;      // rows and models also come from thread-pitch-metric
};

// Removes from both snapshots what came from edited tables and materials; returns the removed paths.
std::vector<std::string> excludeEdited(ordered_json& golden, ordered_json& now, const Edited& edited,
                                       const std::vector<FastenerTable>& fasteners) {
    std::set<std::string> removed;
    const auto drop = [&](const std::string& path) {
        const ordered_json::json_pointer at(path);
        for (ordered_json* doc : {&golden, &now})
            if (doc->contains(at)) {
                (*doc)[at.parent_pointer()].erase(at.back());
                removed.insert(path);
            }
    };
    const auto blank = [&](const std::string& path) {
        const ordered_json::json_pointer at(path);
        for (ordered_json* doc : {&golden, &now})
            if (doc->contains(at)) (*doc)[at] = nullptr;
    };
    // The tapered or the cylindrical rows (their four types) of the list of roller bearings.
    const auto dropRows = [&](const std::string& path, bool tapered) {
        const ordered_json::json_pointer at(path);
        for (ordered_json* doc : {&golden, &now}) {
            if (!doc->contains(at)) continue;
            ordered_json kept = ordered_json::array();
            for (const ordered_json& row : (*doc)[at])
                if ((row[0] == static_cast<int>(f::RollerBearingType::Tapered)) != tapered) kept.push_back(row);
                else removed.insert(path);
            (*doc)[at] = std::move(kept);
        }
    };
    const bool pitch = edited.tables.count("thread-pitch-metric") != 0;
    if (pitch) drop("/fasteners/pitch");
    for (const FastenerTable& s : fasteners) {
        if (edited.tables.count(s.table)) {
            drop("/fasteners/" + s.name);
            drop("/models/" + s.name);
        } else if (pitch && s.usesPitch) {
            drop("/fasteners/" + s.name + "/rows");
            drop("/models/" + s.name);
        }
        if (edited.verifiedTables.count(s.table)) {
            blank("/fasteners/" + s.name + "/verification");
            blank("/fasteners/" + s.name + "/verified");
        }
    }
    for (const std::string& id : edited.tables) {
        drop("/models/" + id);  // a family of standard parts has the id of its table
        if (id.rfind("pipe-", 0) == 0) drop("/piping/" + id.substr(5));
        for (const char* fitting : {"elbow", "tee", "reducer", "cap", "flange"})
            if (id.rfind(std::string(fitting) + "-gost", 0) == 0) drop(std::string("/piping/") + fitting);
        if (id == "key-parallel-gost23360") {
            for (const char* part : {"/keysBearings/keys", "/keysBearings/keyLengths", "/keysBearings/keyInfo", "/models/keys"})
                drop(part);
        }
        if (id == "ball-radial") {
            drop("/keysBearings/balls");
            drop("/keysBearings/bearingInfo");
        }
        if (id == "roller-cylindrical") dropRows("/keysBearings/rollers", false);
        if (id == "roller-tapered") dropRows("/keysBearings/rollers", true);
    }
    for (const std::string& id : edited.verifiedTables) {
        blank("/models/" + id + "/info/2");
        if (id == "key-parallel-gost23360") blank("/keysBearings/keyInfo/2");
        if (id == "ball-radial") blank("/keysBearings/bearingInfo/2");
    }
    for (const std::string& id : edited.materials) drop("/materials/" + id);
    for (const std::string& id : edited.verifiedMaterials) blank("/materials/" + id + "/9");  // verified
    return {removed.begin(), removed.end()};
}

int compared = 0;

void compare(const ordered_json& want, const ordered_json& have, const std::string& path) {
    if (want.is_object()) {
        ASSERT_TRUE(have.is_object()) << path;
        std::vector<std::string> a, b;
        for (const auto& [k, v] : want.items()) a.push_back(k);
        for (const auto& [k, v] : have.items()) b.push_back(k);
        ASSERT_EQ(a, b) << path;
        for (const auto& [k, v] : want.items()) compare(v, have.at(k), path + "/" + k);
    } else if (want.is_array()) {
        ASSERT_TRUE(have.is_array()) << path;
        ASSERT_EQ(want.size(), have.size()) << path;
        for (std::size_t i = 0; i < want.size(); ++i) compare(want[i], have[i], path + "/" + std::to_string(i));
    } else {
        ++compared;
        const bool integrated = path.ends_with("/volume") || path.ends_with("/mass");
        if (integrated && want.is_number()) {
            const double w = want.get<double>(), h = have.get<double>();
            EXPECT_LE(std::abs(w - h), 1e-9 * std::abs(w)) << path << ": " << w << " != " << h;
        } else {
            EXPECT_EQ(want, have) << path;
        }
    }
}

TEST(StandardDataTransfer, TablesModelsAndMaterialsAreUnchanged) {
    const ordered_json now = snapshot();
    if (const char* target = std::getenv("BENDCORE_WRITE_SNAPSHOT")) {
        std::ofstream(target) << now.dump() << "\n";
        GTEST_SKIP() << "snapshot written";
    }
    std::ifstream in(BENDCORE_TRANSFER_GOLDEN);
    ASSERT_TRUE(in.good()) << BENDCORE_TRANSFER_GOLDEN;
    ordered_json golden = ordered_json::parse(in);
    ordered_json current = now;
#ifdef BENDCORE_HAS_STANDARD_DATA
    Edited edited;
    std::vector<FastenerTable> fasteners;
    for (const std::string& id : data::tableIds()) {
        const auto table = data::table(id);
        if (table->tableVersion != 1) edited.tables.insert(id);
        if (table->verification.verified) edited.verifiedTables.insert(id);
        if (table->kind != "fastener") continue;
        for (f::FastenerStandard s : f::allStandards()) {
            if (table->standards.front().designation != f::toString(s)) continue;
            const f::FastenerKind kind = f::kindOf(s);
            fasteners.push_back({f::toString(s), id,
                                 kind == f::FastenerKind::HexBolt || kind == f::FastenerKind::SocketHeadScrew ||
                                     kind == f::FastenerKind::HexNut});
        }
    }
    ASSERT_EQ(fasteners.size(), f::allStandards().size());
    for (const auto& m : bendcore::kernel::builtInMaterials()) {
        if (m.version != 1) edited.materials.insert(m.id);
        if (m.verified) edited.verifiedMaterials.insert(m.id);
    }
    if (edited.tables.size() == data::tableIds().size() &&
        edited.materials.size() == bendcore::kernel::builtInMaterials().size())
        GTEST_SKIP() << "every table and material was edited after the transfer";
    for (const std::string& path : excludeEdited(golden, current, edited, fasteners))
        std::cout << "excluded (edited after the transfer): " << path << "\n";
#endif
    compare(golden, current, "");
    std::cout << "compared values: " << compared << "\n";
}

TEST(StandardDataTransfer, OnlyWhatWasEditedIsExcluded) {
    const ordered_json small = ordered_json::parse(R"({
        "fasteners": {"pitch": {"6": 1}, "ISO A": {"verified": false, "verification": "no", "rows": [1]},
                      "ISO B": {"rows": [2]}},
        "keysBearings": {"keys": [1], "rollers": [[0, "n"], [2, "t"]]},
        "piping": {"gost10704": [1], "elbow": [2], "tee": [3]},
        "materials": {"m1": [0, 1, 2, 3, 4, 5, 6, 7, 8, false], "m2": [0, 1, 2, 3, 4, 5, 6, 7, 8, false]},
        "models": {"ISO A": {"6": 1}, "ISO B": {"6": 2}, "o-ring": {"info": [1, 2, "no"]}, "needle": {"info": [1, 2, "no"]}}})");
    const std::vector<FastenerTable> fasteners = {{"ISO A", "a", true}, {"ISO B", "b", false}};

    ordered_json golden = small, now = small;
    EXPECT_TRUE(excludeEdited(golden, now, {}, fasteners).empty());
    EXPECT_EQ(golden, small);

    Edited edited;
    edited.tables = {"b", "o-ring", "elbow-gost17375", "roller-tapered"};
    edited.materials = {"m2"};
    edited.verifiedTables = {"a", "needle"};
    edited.verifiedMaterials = {"m1"};
    golden = small;
    now = small;
    now["models"]["o-ring"] = "changed";
    now["fasteners"]["ISO B"]["rows"] = {9};
    now["materials"]["m1"][9] = true;
    now["models"]["needle"]["info"][2] = "checked";
    const auto removed = excludeEdited(golden, now, edited, fasteners);
    EXPECT_EQ(removed, (std::vector<std::string>{"/fasteners/ISO B", "/keysBearings/rollers", "/materials/m2",
                                                 "/models/ISO B", "/models/o-ring", "/piping/elbow"}));
    EXPECT_EQ(golden, now);  // nothing edited is left, everything else is compared
    EXPECT_EQ(golden["keysBearings"]["rollers"], ordered_json::parse(R"([[0, "n"]])"));
    EXPECT_TRUE(golden["piping"].contains("tee"));
    EXPECT_TRUE(golden["models"].contains("ISO A"));

    edited = {};
    edited.tables = {"thread-pitch-metric"};
    golden = small;
    now = small;
    EXPECT_EQ(excludeEdited(golden, now, edited, fasteners),
              (std::vector<std::string>{"/fasteners/ISO A/rows", "/fasteners/pitch", "/models/ISO A"}));
}

}  // namespace
