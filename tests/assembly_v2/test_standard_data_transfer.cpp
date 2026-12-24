// Transfer of the standard tables and materials from C++ arrays to data/*.json (stage F5a part 2,
// docs/assembly/STANDARD_DATA.md). The golden file tests/assembly_v2/golden/standard_transfer.json
// was written by this test from the library while the tables were still C++ arrays: every table
// value and material property must stay identical, dimensions of every model byte for byte, volume
// and mass within 1e-9. A table whose tableVersion was raised by a person is no longer compared.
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
    const ordered_json golden = ordered_json::parse(in);
#ifdef BENDCORE_HAS_STANDARD_DATA
    // A person raised a table version: the golden values of the first version no longer apply.
    for (const std::string& id : data::tableIds())
        if (data::table(id)->tableVersion != 1) GTEST_SKIP() << "table " << id << " was edited after the transfer";
#endif
    compare(golden, now, "");
    std::cout << "compared values: " << compared << "\n";
}

}  // namespace
