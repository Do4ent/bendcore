// Стандартный крепёж (docs/assembly/FASTENERS.md, раздел 2). Размеры читаются из таблиц
// data/standards/*.json (standard_data.hpp, docs/assembly/STANDARD_DATA.md); в коде чисел таблиц нет.
// Статус сверки — поле verification таблицы.

#include <bendcore/assembly_v2/fasteners.hpp>

#include "table_access.hpp"

#include <algorithm>
#include <array>
#include <span>
#include <sstream>

namespace bendcore::assembly_v2::fasteners {

using kernel::ErrorCode;

namespace {

constexpr const char* kUnverified =
    "требует сверки с официальным изданием: значения записаны по памяти, доступа к тексту "
    "стандарта при составлении не было";

}  // namespace

const char* tableOf(FastenerStandard standard) noexcept {
    switch (standard) {
        case FastenerStandard::Gost7798: return "hex-bolt-gost7798";
        case FastenerStandard::Iso4014: return "hex-bolt-iso4014";
        case FastenerStandard::Iso4017: return "hex-bolt-iso4017";
        case FastenerStandard::Gost11738: return "socket-screw-gost11738";
        case FastenerStandard::Iso4762: return "socket-screw-iso4762";
        case FastenerStandard::Gost5915: return "hex-nut-gost5915";
        case FastenerStandard::Iso4032: return "hex-nut-iso4032";
        case FastenerStandard::Gost11371: return "plain-washer-gost11371";
        case FastenerStandard::Iso7089: return "plain-washer-iso7089";
        case FastenerStandard::Gost6402: return "spring-washer-gost6402";
        case FastenerStandard::Gost3128: return "parallel-pin-gost3128";
        case FastenerStandard::Iso2338: return "parallel-pin-iso2338";
    }
    return "hex-bolt-iso4014";
}

namespace {

// Row of nominal diameter d, or the Unsupported error that lists the sizes of the table.
kernel::Result<data::TableRow> lookup(FastenerStandard standard, int d) {
    const auto table = data::table(tableOf(standard));
    for (const data::TableRow& r : table->rows)
        if (r.number("d") == d) return r;
    std::ostringstream os;
    os << toString(standard) << ": size " << d << " is not in the table; available:";
    for (const data::TableRow& r : table->rows) os << ' ' << r.number("d");
    return kernel::Result<data::TableRow>::failure(ErrorCode::Unsupported, os.str());
}

template <typename Row>
kernel::Result<Row> wrongKind(FastenerStandard standard, const char* expected) {
    return kernel::Result<Row>::failure(ErrorCode::InvalidInput, std::string(toString(standard)) + " is a " +
                                                                     toString(kindOf(standard)) + ", not a " +
                                                                     expected);
}

}  // namespace

const char* toString(FastenerKind kind) noexcept {
    switch (kind) {
        case FastenerKind::HexBolt: return "HexBolt";
        case FastenerKind::SocketHeadScrew: return "SocketHeadScrew";
        case FastenerKind::HexNut: return "HexNut";
        case FastenerKind::PlainWasher: return "PlainWasher";
        case FastenerKind::SpringWasher: return "SpringWasher";
        case FastenerKind::ParallelPin: return "ParallelPin";
    }
    return "Unknown";
}

const char* toString(FastenerStandard standard) noexcept {
    switch (standard) {
        case FastenerStandard::Gost7798: return "ГОСТ 7798-70";
        case FastenerStandard::Iso4014: return "ISO 4014";
        case FastenerStandard::Iso4017: return "ISO 4017";
        case FastenerStandard::Gost11738: return "ГОСТ 11738-84";
        case FastenerStandard::Iso4762: return "ISO 4762";
        case FastenerStandard::Gost5915: return "ГОСТ 5915-70";
        case FastenerStandard::Iso4032: return "ISO 4032";
        case FastenerStandard::Gost11371: return "ГОСТ 11371-78";
        case FastenerStandard::Iso7089: return "ISO 7089";
        case FastenerStandard::Gost6402: return "ГОСТ 6402-70";
        case FastenerStandard::Gost3128: return "ГОСТ 3128-70";
        case FastenerStandard::Iso2338: return "ISO 2338";
    }
    return "Unknown";
}

FastenerKind kindOf(FastenerStandard standard) noexcept {
    switch (standard) {
        case FastenerStandard::Gost7798:
        case FastenerStandard::Iso4014:
        case FastenerStandard::Iso4017: return FastenerKind::HexBolt;
        case FastenerStandard::Gost11738:
        case FastenerStandard::Iso4762: return FastenerKind::SocketHeadScrew;
        case FastenerStandard::Gost5915:
        case FastenerStandard::Iso4032: return FastenerKind::HexNut;
        case FastenerStandard::Gost11371:
        case FastenerStandard::Iso7089: return FastenerKind::PlainWasher;
        case FastenerStandard::Gost6402: return FastenerKind::SpringWasher;
        case FastenerStandard::Gost3128:
        case FastenerStandard::Iso2338: return FastenerKind::ParallelPin;
    }
    return FastenerKind::HexBolt;
}

bool isGost(FastenerStandard standard) noexcept {
    switch (standard) {
        case FastenerStandard::Gost7798:
        case FastenerStandard::Gost11738:
        case FastenerStandard::Gost5915:
        case FastenerStandard::Gost11371:
        case FastenerStandard::Gost6402:
        case FastenerStandard::Gost3128: return true;
        default: return false;
    }
}

std::optional<FastenerStandard> counterpart(FastenerStandard standard) noexcept {
    switch (standard) {
        case FastenerStandard::Gost7798: return FastenerStandard::Iso4014;
        case FastenerStandard::Iso4014:
        case FastenerStandard::Iso4017: return FastenerStandard::Gost7798;
        case FastenerStandard::Gost11738: return FastenerStandard::Iso4762;
        case FastenerStandard::Iso4762: return FastenerStandard::Gost11738;
        case FastenerStandard::Gost5915: return FastenerStandard::Iso4032;
        case FastenerStandard::Iso4032: return FastenerStandard::Gost5915;
        case FastenerStandard::Gost11371: return FastenerStandard::Iso7089;
        case FastenerStandard::Iso7089: return FastenerStandard::Gost11371;
        case FastenerStandard::Gost3128: return FastenerStandard::Iso2338;
        case FastenerStandard::Iso2338: return FastenerStandard::Gost3128;
        case FastenerStandard::Gost6402: return std::nullopt;
    }
    return std::nullopt;
}

std::vector<FastenerStandard> allStandards() {
    return {FastenerStandard::Gost7798,  FastenerStandard::Iso4014,   FastenerStandard::Iso4017,
            FastenerStandard::Gost11738, FastenerStandard::Iso4762,   FastenerStandard::Gost5915,
            FastenerStandard::Iso4032,   FastenerStandard::Gost11371, FastenerStandard::Iso7089,
            FastenerStandard::Gost6402,  FastenerStandard::Gost3128,  FastenerStandard::Iso2338};
}

namespace {
const data::TableRow* pitchRow(const data::StandardTable& table, int d) {
    for (const data::TableRow& r : table.rows)
        if (r.number("d") == d) return &r;
    return nullptr;
}
}  // namespace

std::optional<double> coarsePitch(int nominalDiameter) noexcept {
    const auto table = data::table("thread-pitch-metric");
    const data::TableRow* r = pitchRow(*table, nominalDiameter);
    if (!r) return std::nullopt;
    return r->number("P");
}

double externalMinorDiameter(double d, double pitch) noexcept { return d - 1.226869 * pitch; }

std::vector<double> finePitches(int nominalDiameter) {
    const auto table = data::table("thread-pitch-metric");
    const data::TableRow* r = pitchRow(*table, nominalDiameter);
    return r ? r->finePitches : std::vector<double>{};
}

std::optional<std::string> finePitchStandard(FastenerStandard standard) {
    switch (standard) {
        case FastenerStandard::Iso4014: return std::string("ISO 8765");
        case FastenerStandard::Iso4017: return std::string("ISO 8676");
        case FastenerStandard::Iso4762: return std::string("ISO 12474");
        case FastenerStandard::Iso4032: return std::string("ISO 8673");
        case FastenerStandard::Gost7798:
        case FastenerStandard::Gost11738:
        case FastenerStandard::Gost5915: return std::string(toString(standard));
        default: return std::nullopt;
    }
}

std::vector<std::string> strengthClasses(FastenerStandard standard, int nominalDiameter) {
    // Classes belong to a row; for a diameter outside the table those of the next larger size apply
    // (ISO 898-1: 9.8 only up to M16).
    const auto table = data::table(tableOf(standard));
    const data::TableRow* row = nullptr;
    for (const data::TableRow& r : table->rows)
        if (r.number("d") >= nominalDiameter && (!row || r.number("d") < row->number("d"))) row = &r;
    if (!row)
        for (const data::TableRow& r : table->rows)
            if (!row || r.number("d") > row->number("d")) row = &r;
    return row ? row->strengthClasses : std::vector<std::string>{};
}

const char* strengthClassStandard(FastenerStandard standard) noexcept {
    switch (kindOf(standard)) {
        case FastenerKind::HexBolt:
        case FastenerKind::SocketHeadScrew: return isGost(standard) ? "ГОСТ 1759.4-87" : "ISO 898-1";
        case FastenerKind::HexNut: return isGost(standard) ? "ГОСТ 1759.5-87" : "ISO 898-2";
        default: return nullptr;
    }
}

TableInfo tableInfo(FastenerStandard standard) {
    const auto table = data::table(tableOf(standard));
    TableInfo info;
    info.standard = standard;
    info.verification = verificationText(table->verification, kUnverified);
    info.verified = table->verification.verified;
    info.source = table->source;
    for (const data::TableRow& r : table->rows) info.sizes.push_back(static_cast<int>(r.number("d")));
    return info;
}

kernel::Result<HexBoltRow> hexBoltRow(FastenerStandard standard, int d) {
    if (kindOf(standard) != FastenerKind::HexBolt) return wrongKind<HexBoltRow>(standard, "hex bolt");
    const auto r = lookup(standard, d);
    if (!r) return r.error();
    const data::TableRow& v = r.value();
    return HexBoltRow{d, v.number("P"), v.number("s"), v.number("k"), v.value("eMin")};
}

kernel::Result<SocketScrewRow> socketScrewRow(FastenerStandard standard, int d) {
    if (kindOf(standard) != FastenerKind::SocketHeadScrew) return wrongKind<SocketScrewRow>(standard, "socket head screw");
    const auto r = lookup(standard, d);
    if (!r) return r.error();
    const data::TableRow& v = r.value();
    return SocketScrewRow{d, v.number("P"), v.number("dk"), v.number("k"), v.number("s"), v.number("t")};
}

kernel::Result<HexNutRow> hexNutRow(FastenerStandard standard, int d) {
    if (kindOf(standard) != FastenerKind::HexNut) return wrongKind<HexNutRow>(standard, "hex nut");
    const auto r = lookup(standard, d);
    if (!r) return r.error();
    const data::TableRow& v = r.value();
    return HexNutRow{d, v.number("P"), v.number("s"), v.number("m"), v.value("eMin")};
}

kernel::Result<WasherRow> washerRow(FastenerStandard standard, int d) {
    if (kindOf(standard) != FastenerKind::PlainWasher) return wrongKind<WasherRow>(standard, "plain washer");
    const auto r = lookup(standard, d);
    if (!r) return r.error();
    const data::TableRow& v = r.value();
    return WasherRow{d, v.number("d1"), v.number("d2"), v.number("h")};
}

kernel::Result<SpringWasherRow> springWasherRow(FastenerStandard standard, int d) {
    if (standard != FastenerStandard::Gost6402) return wrongKind<SpringWasherRow>(standard, "spring washer");
    const auto r = lookup(standard, d);
    if (!r) return r.error();
    const data::TableRow& v = r.value();
    return SpringWasherRow{d, v.number("d1"), v.number("s"), v.number("b")};
}

kernel::Result<PinRow> pinRow(FastenerStandard standard, int d) {
    if (kindOf(standard) != FastenerKind::ParallelPin) return wrongKind<PinRow>(standard, "parallel pin");
    const auto r = lookup(standard, d);
    if (!r) return r.error();
    return PinRow{d, r.value().number("c")};
}

}  // namespace bendcore::assembly_v2::fasteners
