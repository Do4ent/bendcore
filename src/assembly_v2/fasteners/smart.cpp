// Smart fasteners of a hole series: length selection and placement (B3,
// docs/assembly/ASSEMBLY_FEATURES.md).

#include <bendcore/assembly_v2/fasteners.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace bendcore::assembly_v2::fasteners {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

std::vector<double> standardLengths(FastenerStandard standard) {
    switch (standard) {
        case FastenerStandard::Gost7798:
            return {8,  10, 12, 14, 16, 18, 20,  22,  25,  28,  30,  32,  35,  38,  40,  45,  50,  55,  60,  65,
                    70, 75, 80, 85, 90, 95, 100, 105, 110, 115, 120, 125, 130, 140, 150, 160, 170, 180, 190, 200};
        case FastenerStandard::Iso4014:
        case FastenerStandard::Iso4017:
            return {6,  8,  10, 12, 16, 20, 25,  30,  35,  40,  45,  50,  55,  60,
                    65, 70, 80, 90, 100, 110, 120, 130, 140, 150, 160, 180, 200};
        case FastenerStandard::Gost11738:
        case FastenerStandard::Iso4762:
            return {5,  6,  8,  10, 12, 16, 20,  25,  30,  35,  40,  45,  50,  55,  60,
                    65, 70, 80, 90, 100, 110, 120, 130, 140, 150, 160, 180, 200};
        default: return {};
    }
}

std::optional<FastenerStandard> standardFromString(const std::string& text) {
    for (FastenerStandard s : allStandards())
        if (text == toString(s)) return s;
    return std::nullopt;
}

namespace {

Error invalid(const std::string& what) { return Error{ErrorCode::InvalidInput, "smart fastener: " + what}; }

std::string mm(double v) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.3f", v);
    std::string s = buf;
    s.erase(s.find_last_not_of('0') + 1);
    if (!s.empty() && s.back() == '.') s.pop_back();
    return s;
}

// The definition of this fastener, reused when the document already has it.
Result<DefinitionId> definitionOf(AssemblyDocument& doc, const Fastener& f) {
    for (const Definition& d : doc.definitions())
        if (d.kind == DefinitionKind::Part && d.name == f.properties.designation && d.source.empty() && !d.partDocument &&
            d.elementMap && d.elementMap->find(ElementKind::Face, faceName(roles::kBearing)))
            return d.id;
    return addFastenerPart(doc, f);
}

}  // namespace

Result<SmartFastenerReport> insertSmartFastener(AssemblyDocument& document, const std::string& series,
                                                const SeriesFastener& spec) {
    const HoleSeries* found = document.findHoleSeries(series);
    if (!found) return invalid("no hole series " + series);
    const HoleSeries s = *found;
    const int d = s.spec.thread;
    const bool tapped = s.spec.tappedLast;
    if (!(spec.protrusionPitches >= 1.0 && spec.protrusionPitches <= 3.0))
        return invalid("the thread beyond the nut must be 1 to 3 pitches");
    if (!(spec.engagement >= 0.5 && spec.engagement <= 3.0)) return invalid("the thread engagement must be 0.5 to 3 diameters");
    if (tapped && (!spec.nutStandard.empty() || !spec.nutWasherStandard.empty()))
        return invalid("the last part of the series is tapped: no nut and no washer under a nut");
    if (!tapped && spec.nutStandard.empty()) return invalid("all holes of the series are through: choose a nut");

    auto screwStandard = standardFromString(spec.screwStandard);
    if (!screwStandard ||
        (kindOf(*screwStandard) != FastenerKind::HexBolt && kindOf(*screwStandard) != FastenerKind::SocketHeadScrew))
        return invalid("'" + spec.screwStandard + "' is not a bolt or screw standard");
    const double pitch = s.spec.pitch > 0.0 ? s.spec.pitch : coarsePitch(d).value_or(0.0);

    // Washers and nut first: their thicknesses enter the length.
    auto make = [&](const std::string& text, FastenerKind kind, double length, const std::string& cls)
        -> Result<Fastener> {
        auto standard = standardFromString(text);
        const bool washer = kind == FastenerKind::PlainWasher;
        if (!standard || (washer ? kindOf(*standard) != FastenerKind::PlainWasher && kindOf(*standard) != FastenerKind::SpringWasher
                                 : kindOf(*standard) != kind))
            return Error{ErrorCode::InvalidInput, "smart fastener: '" + text + "' is not a standard of this part"};
        FastenerSpec fs;
        fs.standard = *standard;
        fs.size = d;
        fs.length = length;
        fs.pitch = washer ? 0.0 : s.spec.pitch;
        fs.strengthClass = cls;
        return makeFastener(fs);
    };
    std::optional<Fastener> headWasher, nutWasher, nut;
    auto optional = [&](const std::string& text, FastenerKind kind, std::optional<Fastener>& out) -> Status {
        if (text.empty()) return std::monostate{};
        auto f = make(text, kind, 0.0, {});
        if (!f) return f.error();
        out = std::move(f).value();
        return std::monostate{};
    };
    if (auto st = optional(spec.headWasherStandard, FastenerKind::PlainWasher, headWasher); !st) return st.error();
    if (auto st = optional(spec.nutWasherStandard, FastenerKind::PlainWasher, nutWasher); !st) return st.error();
    if (auto st = optional(spec.nutStandard, FastenerKind::HexNut, nut); !st) return st.error();
    // Thickness of a washer or nut: the height of its model.
    auto thickness = [](const std::optional<Fastener>& f) {
        if (!f) return 0.0;
        for (const char* key : {"h", "m", "s"})
            if (auto v = f->dimension(key)) return *v;
        return 0.0;
    };

    AssemblyDocument work = document;
    if (s.fastener)
        for (OccurrenceId o : s.fastener->occurrences)
            if (work.findOccurrence(o))
                if (auto st = work.removeOccurrence(o); !st) return st.error();
    auto stack = work.holeSeriesStack(series);
    if (!stack) return stack.error();
    const std::vector<SeriesStackPart>& parts = stack.value().parts;
    const SeriesStackPart& first = parts.front();
    const SeriesStackPart& last = parts.back();

    SmartFastenerReport report;
    const double hw = thickness(headWasher);
    double clearance = 0.0;
    if (tapped) {
        clearance = last.entry - first.entry;
        const double engagement = std::min(spec.engagement * d, last.exit - last.entry);
        report.grip = clearance;
        report.required = clearance + hw + engagement;
    } else {
        if (!last.exitFace) return invalid("the last hole has no flat exit face for the nut");
        report.grip = last.exit - first.entry;
        report.required = report.grip + hw + thickness(nutWasher) + thickness(nut) + spec.protrusionPitches * pitch;
    }
    const std::vector<double> row = standardLengths(*screwStandard);
    const auto chosen = std::find_if(row.begin(), row.end(), [&](double l) { return l >= report.required - 1e-6; });
    if (chosen == row.end())
        return invalid("no length of " + spec.screwStandard + " reaches " + mm(report.required) + " mm");
    report.length = *chosen;
    if (tapped && s.spec.threadDepth > 0.0 && report.length - hw - clearance > s.spec.threadDepth + 1e-6)
        return invalid("the length " + mm(report.length) + " mm is longer than the threaded depth " + mm(s.spec.threadDepth) +
                       " mm of the last part");

    auto screw = make(spec.screwStandard, kindOf(*screwStandard), report.length, spec.strengthClass);
    report.screwStandard = spec.screwStandard;
    if (!screw && *screwStandard == FastenerStandard::Iso4014) {
        // ISO 4014 has a plain shank and does not exist for short lengths: the full thread bolt.
        report.screwStandard = toString(FastenerStandard::Iso4017);
        screw = make(report.screwStandard, FastenerKind::HexBolt, report.length, spec.strengthClass);
    }
    if (!screw) return screw.error();
    report.screwDesignation = screw.value().properties.designation;

    FastenerStack pack;
    auto screwDefinition = definitionOf(work, screw.value());
    if (!screwDefinition) return screwDefinition.error();
    pack.screw = screwDefinition.value();
    auto add = [&](const std::optional<Fastener>& f, std::vector<DefinitionId>& into) -> Status {
        if (!f) return std::monostate{};
        auto id = definitionOf(work, *f);
        if (!id) return id.error();
        into.push_back(id.value());
        return std::monostate{};
    };
    if (auto st = add(headWasher, pack.headWashers); !st) return st.error();
    if (auto st = add(nutWasher, pack.nutWashers); !st) return st.error();
    if (nut) {
        auto id = definitionOf(work, *nut);
        if (!id) return id.error();
        pack.nut = id.value();
    }
    HoleSite site;
    site.hole = first.hole;
    site.entryFace = first.entryFace;
    if (!tapped) site.exitFace = last.exitFace;
    site.radius = 0.0;
    auto placed = insertFastenerStacks(work, pack, {site});
    if (!placed) return placed.error();
    report.placements = std::move(placed).value();

    SeriesFastener stored = spec;
    stored.length = report.length;
    stored.occurrences.clear();
    for (const StackPlacement& p : report.placements) {
        stored.occurrences.push_back(p.screw);
        stored.occurrences.insert(stored.occurrences.end(), p.headWashers.begin(), p.headWashers.end());
        stored.occurrences.insert(stored.occurrences.end(), p.nutWashers.begin(), p.nutWashers.end());
        if (p.nut) stored.occurrences.push_back(*p.nut);
    }
    if (auto st = work.setSeriesFastener(series, stored); !st) return st.error();
    document = std::move(work);
    return report;
}

Status updateSeriesWithFasteners(AssemblyDocument& document, const std::string& series, const HoleSeriesSpec& spec) {
    AssemblyDocument work = document;
    if (auto st = work.updateHoleSeries(series, spec); !st) return st;
    const HoleSeries* s = work.findHoleSeries(series);
    if (s && s->fastener) {
        SeriesFastener fastener = *s->fastener;
        // The last part changed its role: the nut side follows.
        if (spec.tappedLast) fastener.nutStandard = fastener.nutWasherStandard = "";
        if (auto r = insertSmartFastener(work, series, fastener); !r) return r.error();
    }
    document = std::move(work);
    return std::monostate{};
}

bool refreshStaleSeries(AssemblyDocument& document) {
    bool changed = false;
    std::vector<std::string> ids;
    for (const HoleSeries& s : document.holeSeries()) ids.push_back(s.id);
    for (const std::string& id : ids) {
        const HoleSeries* s = document.findHoleSeries(id);
        if (!s || !s->autoUpdate) continue;
        const auto stale = document.holeSeriesStale(id);
        if (!stale || !stale.value()) {
            if (!s->updateError.empty()) document.setHoleSeriesUpdateError(id, {});
            continue;
        }
        const HoleSeriesSpec spec = s->spec;
        if (auto st = updateSeriesWithFasteners(document, id, spec); !st) {
            document.setHoleSeriesUpdateError(id, st.error().message);
        } else {
            document.setHoleSeriesUpdateError(id, {});
            changed = true;
        }
    }
    return changed;
}

}  // namespace bendcore::assembly_v2::fasteners
