// Состав изделия (docs/assembly/ASSEMBLY_DOCUMENT.md, раздел 8).

#include <bendcore/kernel/material.hpp>
#include <bendcore/assembly_v2/bom.hpp>

#include <bendcore/kernel/shape.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <string>
#include <tuple>

namespace bendcore::assembly_v2 {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

namespace {

constexpr double kMm3ToM3 = 1e-9;

struct Unit {
    double volume = 0.0;
    std::optional<double> mass;
};

// Identical pieces of lengthwise stock are one row, whichever definition they are (the members of a frame that
// are mirror images of each other have their own definitions).
void mergeStockRows(std::vector<BomRow>& rows) {
    auto same = [](const BomRow& a, const BomRow& b) {
        return a.kind == DefinitionKind::Part && b.kind == DefinitionKind::Part && !a.stock.empty() && a.stock == b.stock &&
               a.name == b.name && a.designation == b.designation && a.material == b.material &&
               a.unitMass.has_value() == b.unitMass.has_value() &&
               (!a.unitMass || std::abs(*a.unitMass - *b.unitMass) <= 1e-9 * std::max(1.0, *a.unitMass));
    };
    std::vector<BomRow> out;
    for (BomRow& r : rows) {
        auto it = std::find_if(out.begin(), out.end(), [&](const BomRow& x) { return same(x, r); });
        if (it == out.end()) {
            out.push_back(std::move(r));
            continue;
        }
        const int total = it->quantity + r.quantity;
        it->unitVolume = (it->unitVolume * it->quantity + r.unitVolume * r.quantity) / total;
        it->quantity = total;
        if (it->totalMass && r.totalMass) *it->totalMass += *r.totalMass;
    }
    rows = std::move(out);
}

void renumber(BomRow& row, int position, const std::string& prefix) {
    row.position = position;
    row.positionPath = prefix.empty() ? std::to_string(position) : prefix + "." + std::to_string(position);
    for (std::size_t i = 0; i < row.children.size(); ++i)
        renumber(row.children[i], static_cast<int>(i) + 1, row.positionPath);
}

class BomBuilder {
public:
    explicit BomBuilder(const AssemblyDocument& doc) : doc_(doc) {}

    // Assembly features (B3): change of the volume and mass of every machined part.
    struct Change {
        double volume = 0.0;
        double mass = 0.0;
    };
    Status collectMachining() {
        if (doc_.assemblyFeatures().empty()) return std::monostate{};
        auto machined = doc_.machinedParts();
        if (!machined) return machined.error();
        for (const MachinedPart& m : machined.value()) {
            const Definition& d = doc_.definitionInfo(m.definition);
            Change c;
            c.volume = m.volume - m.originalVolume;
            // A part with a given mass loses the same share of it as of its volume.
            if (d.properties.massOverride && m.originalVolume > 0.0) c.mass = *d.properties.massOverride * c.volume / m.originalVolume;
            else if (d.properties.density) c.mass = c.volume * kMm3ToM3 * *d.properties.density;
            changes_[m.path] = c;
        }
        return std::monostate{};
    }

    // Average change of one instance of the definition chain (the root occurrences first): a row of the
    // BOM stands for all instances, so its unit values are the mean and its totals are exact.
    Change change(const std::vector<DefinitionId>& chain) const {
        Change sum;
        if (changes_.empty()) return sum;
        const std::vector<OccurrencePath> instances = instancesOf(chain);
        for (const OccurrencePath& prefix : instances)
            for (const auto& [path, c] : changes_)
                if (prefix.size() <= path.size() && std::equal(prefix.begin(), prefix.end(), path.begin())) {
                    sum.volume += c.volume;
                    sum.mass += c.mass;
                }
        if (!instances.empty()) {
            sum.volume /= static_cast<double>(instances.size());
            sum.mass /= static_cast<double>(instances.size());
        }
        return sum;
    }

    Change changeOfDefinition(DefinitionId id) const {
        Change sum;
        for (const auto& [path, c] : changes_) {
            const Occurrence* o = doc_.findOccurrence(path.back());
            if (o && o->definition == id) {
                sum.volume += c.volume;
                sum.mass += c.mass;
            }
        }
        return sum;
    }

    std::vector<OccurrencePath> instancesOf(const std::vector<DefinitionId>& chain) const {
        std::vector<OccurrencePath> out{OccurrencePath{}};
        DefinitionId parent = doc_.root();
        for (DefinitionId child : chain) {
            std::vector<OccurrencePath> next;
            for (const Occurrence& o : doc_.definitionInfo(parent).occurrences) {
                if (o.suppressed || o.definition != child) continue;
                for (OccurrencePath p : out) {
                    p.push_back(o.id);
                    next.push_back(std::move(p));
                }
            }
            out = std::move(next);
            parent = child;
        }
        return out;
    }

    // Объём и масса одного экземпляра определения (сборка — сумма по составу).
    Result<Unit> unit(DefinitionId id) {
        if (auto it = cache_.find(id); it != cache_.end()) return it->second;
        const Definition& d = doc_.definitionInfo(id);
        Unit u;
        if (d.kind == DefinitionKind::Part) {
            if (d.deferred && d.cache) {
                u.volume = d.cache->properties.volume;  // lightweight: the property of the file
            } else {
                if (d.shape.IsNull())
                    return Error{ErrorCode::InvalidInput, "part '" + d.name + "' has no geometry: " + d.loadError};
                auto v = kernel::Shape(d.shape).volumeProperties();
                if (!v) return Error{v.error().code, "part '" + d.name + "': " + v.error().message};
                u.volume = std::abs(v.value().volume);
            }
            if (d.properties.massOverride) {
                u.mass = *d.properties.massOverride;  // покупное изделие: масса задана (docs/assembly/ANALYSIS.md)
            } else if (d.properties.density) {
                if (*d.properties.density < 0.0) return Error{ErrorCode::InvalidInput, "negative density of '" + d.name + "'"};
                u.mass = u.volume * kMm3ToM3 * *d.properties.density;
            }
        } else {
            u.mass = 0.0;
            for (const Occurrence& o : d.occurrences) {
                if (o.suppressed || doc_.definitionInfo(o.definition).skeleton) continue;
                auto c = unit(o.definition);
                if (!c) return c;
                u.volume += c.value().volume;
                if (u.mass && c.value().mass) *u.mass += *c.value().mass;
                else u.mass.reset();
            }
        }
        cache_[id] = u;
        return u;
    }

    BomRow row(DefinitionId id, int quantity, int level, const Unit& u) const {
        const Definition& d = doc_.definitionInfo(id);
        BomRow r;
        r.level = level;
        r.definition = id;
        r.kind = d.kind;
        r.designation = d.properties.designation;
        r.name = d.properties.name.empty() ? d.name : d.properties.name;
        r.material = kernel::materialTitle(d.properties.material);
        r.quantity = quantity;
        r.stock = d.stock;
        r.frame = d.frame.has_value();
        r.unitVolume = u.volume;
        r.unitMass = u.mass;
        if (u.mass) r.totalMass = *u.mass * quantity;
        return r;
    }

    // Группы вхождений определения по определению, в порядке первого появления.
    std::vector<std::pair<DefinitionId, int>> groups(const Definition& d) const {
        std::vector<std::pair<DefinitionId, int>> out;
        for (const Occurrence& o : d.occurrences) {
            if (o.suppressed || doc_.definitionInfo(o.definition).skeleton) continue;
            auto it = std::find_if(out.begin(), out.end(), [&](const auto& g) { return g.first == o.definition; });
            if (it == out.end()) out.emplace_back(o.definition, 1);
            else ++it->second;
        }
        return out;
    }

    Status countParts(DefinitionId id, int multiplier, std::vector<std::pair<DefinitionId, int>>& out) {
        for (const auto& [child, n] : groups(doc_.definitionInfo(id))) {
            if (doc_.definitionInfo(child).kind == DefinitionKind::Part) {
                auto it = std::find_if(out.begin(), out.end(), [&](const auto& g) { return g.first == child; });
                if (it == out.end()) out.emplace_back(child, n * multiplier);
                else it->second += n * multiplier;
            } else if (auto s = countParts(child, n * multiplier, out); !s) {
                return s;
            }
        }
        return std::monostate{};
    }

    Result<std::vector<BomRow>> levelRows(DefinitionId id, int level, const std::string& prefix,
                                          const std::vector<DefinitionId>& chain = {}) {
        std::vector<BomRow> rows;
        int pos = 0;
        for (const auto& [child, n] : groups(doc_.definitionInfo(id))) {
            auto u = unit(child);
            if (!u) return u.error();
            std::vector<DefinitionId> here = chain;
            here.push_back(child);
            const Change c = change(here);
            Unit machined = u.value();
            machined.volume += c.volume;
            if (machined.mass) *machined.mass += c.mass;
            BomRow r = row(child, n, level, machined);
            r.position = ++pos;
            r.positionPath = prefix.empty() ? std::to_string(pos) : prefix + "." + std::to_string(pos);
            if (r.kind == DefinitionKind::Assembly) {
                auto c = levelRows(child, level + 1, r.positionPath, here);
                if (!c) return c;
                r.children = std::move(c).value();
            }
            rows.push_back(std::move(r));
        }
        mergeStockRows(rows);
        for (std::size_t i = 0; i < rows.size(); ++i) renumber(rows[i], static_cast<int>(i) + 1, prefix);
        return rows;
    }

private:
    const AssemblyDocument& doc_;
    std::map<DefinitionId, Unit> cache_;
    std::map<OccurrencePath, Change> changes_;
};

void totals(Bom& bom, const std::vector<std::pair<DefinitionId, int>>& parts, BomBuilder& b) {
    bom.totalMass = 0.0;
    for (const auto& [id, n] : parts) {
        const Unit u = b.unit(id).value();
        const BomBuilder::Change c = b.changeOfDefinition(id);
        bom.totalVolume += u.volume * n + c.volume;
        bom.totalParts += n;
        if (bom.totalMass && u.mass) *bom.totalMass += *u.mass * n + c.mass;
        else bom.totalMass.reset();
    }
}

}  // namespace

Result<Bom> flatBom(const AssemblyDocument& document) {
    BomBuilder b(document);
    if (auto s = b.collectMachining(); !s) return s.error();
    std::vector<std::pair<DefinitionId, int>> parts;
    if (auto s = b.countParts(document.root(), 1, parts); !s) return s.error();
    Bom bom;
    int pos = 0;
    for (const auto& [id, n] : parts) {
        auto u = b.unit(id);
        if (!u) return u.error();
        const BomBuilder::Change c = b.changeOfDefinition(id);
        Unit machined = u.value();
        machined.volume += c.volume / n;
        if (machined.mass) *machined.mass += c.mass / n;
        BomRow r = b.row(id, n, 0, machined);
        r.position = ++pos;
        r.positionPath = std::to_string(pos);
        bom.rows.push_back(std::move(r));
    }
    mergeStockRows(bom.rows);
    for (std::size_t i = 0; i < bom.rows.size(); ++i) renumber(bom.rows[i], static_cast<int>(i) + 1, {});
    totals(bom, parts, b);
    return bom;
}

Result<Bom> structuredBom(const AssemblyDocument& document) {
    BomBuilder b(document);
    if (auto s = b.collectMachining(); !s) return s.error();
    std::vector<std::pair<DefinitionId, int>> parts;
    if (auto s = b.countParts(document.root(), 1, parts); !s) return s.error();
    for (const auto& [id, n] : parts)
        if (auto u = b.unit(id); !u) return u.error();
    Bom bom;
    auto rows = b.levelRows(document.root(), 0, {});
    if (!rows) return rows.error();
    bom.rows = std::move(rows).value();
    totals(bom, parts, b);
    return bom;
}

void addStockTotals(const std::vector<BomRow>& rows, int multiplier, std::vector<StockTotal>& totals) {
    for (const BomRow& r : rows) {
        for (const StockPiece& p : r.stock) {
            const int pieces = p.quantity * r.quantity * multiplier;
            auto it = std::find_if(totals.begin(), totals.end(),
                                   [&](const StockTotal& t) { return t.profile == p.profile && t.material == r.material; });
            if (it == totals.end()) it = totals.insert(totals.end(), {p.profile, r.material, 0.0, 0, 0.0});
            it->length += p.length * pieces;
            it->pieces += pieces;
            it->mass += p.linearMass * p.length * 1e-3 * pieces;
        }
        addStockTotals(r.children, multiplier * r.quantity, totals);
    }
    std::sort(totals.begin(), totals.end(), [](const StockTotal& a, const StockTotal& b) {
        return std::tie(a.profile, a.material) < std::tie(b.profile, b.material);
    });
}

Result<std::vector<StockTotal>> stockTotals(const AssemblyDocument& document) {
    auto bom = structuredBom(document);
    if (!bom) return bom.error();
    std::vector<StockTotal> totals;
    addStockTotals(bom.value().rows, 1, totals);
    return totals;
}

namespace {

void addRow(std::vector<ConfigurationBomRow>& rows, const BomRow& r, std::size_t column, std::size_t columns) {
    // Одна строка на определение; определения с теми же видом, обозначением, наименованием,
    // материалом и объёмом — одна строка (встроенная деталь в двух исполнениях внешней
    // подсборки — разные определения одной и той же детали).
    auto same = [&](const ConfigurationBomRow& x) {
        if (x.definition == r.definition) return true;
        return x.kind == r.kind && x.designation == r.designation && x.name == r.name && x.material == r.material && x.stock == r.stock &&
               std::abs(x.unitVolume - r.unitVolume) <= 1e-9 * std::max(1.0, std::abs(r.unitVolume)) &&
               x.unitMass.has_value() == r.unitMass.has_value() &&
               (!x.unitMass || std::abs(*x.unitMass - *r.unitMass) <= 1e-12 * std::max(1.0, *r.unitMass));
    };
    auto it = std::find_if(rows.begin(), rows.end(), same);
    if (it == rows.end()) {
        ConfigurationBomRow n;
        n.definition = r.definition;
        n.kind = r.kind;
        n.designation = r.designation;
        n.name = r.name;
        n.material = r.material;
        n.stock = r.stock;
        n.quantities.assign(columns, 0);
        n.unitVolume = r.unitVolume;
        n.unitMass = r.unitMass;
        rows.push_back(std::move(n));
        it = rows.end() - 1;
    }
    it->quantities[column] += r.quantity;
}

}  // namespace

Result<ConfigurationBom> configurationBom(const AssemblyDocument& document, const LoadOptions& options) {
    AssemblyDocument work = document;
    const AssemblyConfigurationTable table = work.configurationTable();
    ConfigurationBom out;
    const std::size_t n = std::max<std::size_t>(table.rows.size(), 1);
    ActivationOptions quiet;
    quiet.solve = false;
    for (std::size_t i = 0; i < n; ++i) {
        ConfigurationBomColumn col;
        if (!table.rows.empty()) {
            const AssemblyConfiguration& r = table.rows[i];
            auto a = work.activateConfiguration(r.designation, options, quiet);
            if (!a) return Error{a.error().code, "configuration '" + r.designation + "': " + a.error().message};
            col.designation = r.designation;
            col.fullDesignation = work.configurationFullDesignation(i);
            col.name = r.name;
        } else {
            col.designation = col.fullDesignation = work.configurationProperties().designation;
            col.name = work.configurationProperties().name;
        }
        auto structured = structuredBom(work);
        if (!structured) return Error{structured.error().code, (col.designation.empty() ? std::string() : "configuration '" + col.designation + "': ") + structured.error().message};
        auto flat = flatBom(work);
        if (!flat) return flat.error();
        // A frame without a designation has no specification of its own: its members are listed here.
        std::function<void(const BomRow&, int)> add = [&](const BomRow& r, int multiplier) {
            if (r.frame && r.designation.empty()) {
                for (const BomRow& c : r.children) add(c, multiplier * r.quantity);
                return;
            }
            BomRow copy = r;
            copy.quantity = r.quantity * multiplier;
            addRow(out.rows, copy, i, n);
        };
        for (const BomRow& r : structured.value().rows) add(r, 1);
        col.structured = structured.value().rows;
        for (const BomRow& r : flat.value().rows) addRow(out.parts, r, i, n);
        col.totalMass = flat.value().totalMass;
        col.totalVolume = flat.value().totalVolume;
        col.totalParts = flat.value().totalParts;
        out.configurations.push_back(std::move(col));
    }
    return out;
}

}  // namespace bendcore::assembly_v2
