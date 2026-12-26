// Parameter fields of the generators, their normalisation and the report text / CSV.

#include "internal.hpp"

#include <bendcore/assembly_v2/keys.hpp>

#include <algorithm>
#include <cstdio>
#include <limits>
#include <sstream>

namespace bendcore::assembly_v2::generators {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;
using nlohmann::json;

const char* toString(GeneratorKind kind) noexcept {
    switch (kind) {
        case GeneratorKind::Shaft: return "shaft";
        case GeneratorKind::VBelt: return "vbelt";
        case GeneratorKind::Chain: return "chain";
        case GeneratorKind::Spring: return "spring";
        case GeneratorKind::BoltedJoint: return "boltedJoint";
        case GeneratorKind::SpurGear: return "spurGear";
        case GeneratorKind::BevelGear: return "bevelGear";
        case GeneratorKind::WormGear: return "wormGear";
    }
    return "shaft";
}

std::vector<GeneratorKind> allKinds() {
    return {GeneratorKind::Shaft,       GeneratorKind::VBelt,    GeneratorKind::Chain,     GeneratorKind::Spring,
            GeneratorKind::BoltedJoint, GeneratorKind::SpurGear, GeneratorKind::BevelGear, GeneratorKind::WormGear};
}

std::optional<GeneratorKind> kindFromString(std::string_view text) noexcept {
    for (const GeneratorKind k : allKinds())
        if (text == toString(k)) return k;
    return std::nullopt;
}

std::string kindTitle(GeneratorKind kind, bool russian) {
    switch (kind) {
        case GeneratorKind::Shaft: return russian ? "Вал" : "Shaft";
        case GeneratorKind::VBelt: return russian ? "Клиноремённая передача" : "V-belt drive";
        case GeneratorKind::Chain: return russian ? "Цепная передача" : "Roller chain drive";
        case GeneratorKind::Spring: return russian ? "Пружина сжатия" : "Compression spring";
        case GeneratorKind::BoltedJoint: return russian ? "Болтовое соединение" : "Bolted joint";
        case GeneratorKind::SpurGear: return russian ? "Цилиндрическая зубчатая передача" : "Cylindrical gear pair";
        case GeneratorKind::BevelGear: return russian ? "Коническая передача" : "Bevel gear pair";
        case GeneratorKind::WormGear: return russian ? "Червячная передача" : "Worm gear drive";
    }
    return {};
}

namespace {

Field number(std::string key, std::string ru, std::string en, std::string unit, double value) {
    return {std::move(key), FieldType::Number, std::move(ru), std::move(en), std::move(unit), value, {}, {}};
}
Field text(std::string key, std::string ru, std::string en, std::string value) {
    return {std::move(key), FieldType::Text, std::move(ru), std::move(en), {}, 0.0, std::move(value), {}};
}
Field choice(std::string key, std::string ru, std::string en, std::string value, std::vector<std::string> options) {
    return {std::move(key), FieldType::Choice, std::move(ru), std::move(en), {}, 0.0, std::move(value), std::move(options)};
}

}  // namespace

std::vector<Field> fields(GeneratorKind kind) {
    switch (kind) {
        case GeneratorKind::Shaft:
            return {text("steps", "Ступени d×L; …", "Steps d×L; …", "30×40; 40×100; 30×40"),
                    text("supports", "Опоры x1; x2", "Supports x1; x2", "20; 160"),
                    text("forces", "Силы x,Fy,Fz; … (Н)", "Forces x,Fy,Fz; … (N)", "90,-3000,0"),
                    number("torque", "Крутящий момент", "Torque", "N·m", 100),
                    number("torqueFrom", "Момент: от x", "Torque from x", "mm", 90),
                    number("torqueTo", "Момент: до x", "Torque to x", "mm", 160),
                    text("grooves", "Канавки x,ширина,глубина; …", "Grooves x,width,depth; …", ""),
                    text("keyways", "Шпоночные пазы x,длина; …", "Keyways x,length; …", "70,40"),
                    number("chamfer", "Фаска на торцах", "End chamfer", "mm", 1),
                    number("sigmaB", "Предел прочности σв", "Tensile strength", "MPa", 750),
                    number("elasticity", "Модуль упругости E", "Young modulus", "MPa", 210000),
                    number("safety", "Требуемый запас [S]", "Required safety factor", "", 1.5)};
        case GeneratorKind::VBelt:
            return {choice("section", "Сечение ремня", "Belt section", "A", {"Z", "A", "B", "C", "D", "E"}),
                    number("d1", "Расчётный диаметр шкива 1", "Pitch diameter of pulley 1", "mm", 125),
                    number("d2", "Расчётный диаметр шкива 2", "Pitch diameter of pulley 2", "mm", 250),
                    number("centerDistance", "Желаемое межосевое расстояние", "Desired center distance", "mm", 400),
                    number("power", "Мощность", "Power", "kW", 4),
                    number("speed", "Частота вращения шкива 1", "Speed of pulley 1", "rpm", 1450),
                    number("serviceFactor", "Коэффициент режима Cp", "Service factor", "", 1.2),
                    number("powerPerBelt", "Мощность на ремень P0 (0 — оценка)", "Power per belt (0: estimate)", "kW", 0),
                    number("bore1", "Отверстие шкива 1", "Bore of pulley 1", "mm", 28),
                    number("bore2", "Отверстие шкива 2", "Bore of pulley 2", "mm", 35),
                    number("hubDiameter1", "Диаметр ступицы шкива 1 (0 — без ступицы)", "Hub diameter of pulley 1 (0: none)", "mm", 0),
                    number("hubLength1", "Длина ступицы шкива 1", "Hub length of pulley 1", "mm", 0),
                    choice("keyway1", "Шпоночный паз шкива 1", "Keyway of pulley 1", "none", {"none", "key"}),
                    number("hubDiameter2", "Диаметр ступицы шкива 2 (0 — без ступицы)", "Hub diameter of pulley 2 (0: none)", "mm", 0),
                    number("hubLength2", "Длина ступицы шкива 2", "Hub length of pulley 2", "mm", 0),
                    choice("keyway2", "Шпоночный паз шкива 2", "Keyway of pulley 2", "none", {"none", "key"})};
        case GeneratorKind::Chain: {
            std::vector<std::string> sizes;
            for (const detail::ChainSize& s : detail::chainSizes()) sizes.emplace_back(s.designation);
            return {choice("chain", "Цепь ГОСТ 13568", "Chain GOST 13568", "ПР-12,7-18,2", std::move(sizes)),
                    number("z1", "Число зубьев z1", "Teeth z1", "", 19),
                    number("z2", "Число зубьев z2", "Teeth z2", "", 38),
                    number("centerDistance", "Желаемое межосевое расстояние", "Desired center distance", "mm", 450),
                    number("power", "Мощность", "Power", "kW", 3),
                    number("speed", "Частота вращения z1", "Speed of sprocket 1", "rpm", 400),
                    number("serviceFactor", "Коэффициент эксплуатации Kэ", "Service factor", "", 1.3),
                    number("safety", "Требуемый запас [s]", "Required safety factor", "", 8),
                    number("bore1", "Отверстие звёздочки 1", "Bore of sprocket 1", "mm", 25),
                    number("bore2", "Отверстие звёздочки 2", "Bore of sprocket 2", "mm", 30),
                    number("hubDiameter1", "Диаметр ступицы звёздочки 1 (0 — без ступицы)", "Hub diameter of sprocket 1 (0: none)", "mm", 0),
                    number("hubLength1", "Длина ступицы звёздочки 1", "Hub length of sprocket 1", "mm", 0),
                    choice("keyway1", "Шпоночный паз звёздочки 1", "Keyway of sprocket 1", "none", {"none", "key"}),
                    number("hubDiameter2", "Диаметр ступицы звёздочки 2 (0 — без ступицы)", "Hub diameter of sprocket 2 (0: none)", "mm", 0),
                    number("hubLength2", "Длина ступицы звёздочки 2", "Hub length of sprocket 2", "mm", 0),
                    choice("keyway2", "Шпоночный паз звёздочки 2", "Keyway of sprocket 2", "none", {"none", "key"})};
        }
        case GeneratorKind::Spring:
            return {number("wire", "Диаметр проволоки d", "Wire diameter", "mm", 4),
                    number("mean", "Средний диаметр D", "Mean diameter", "mm", 32),
                    number("coils", "Число рабочих витков n", "Working coils", "", 8),
                    number("supportCoils", "Число опорных витков", "End coils", "", 2),
                    number("freeLength", "Длина свободная H0", "Free length", "mm", 90),
                    number("preload", "Деформация предварительная s1", "Preload deflection", "mm", 10),
                    number("working", "Деформация рабочая s2", "Working deflection", "mm", 30),
                    number("shearModulus", "Модуль сдвига G", "Shear modulus", "MPa", 78500),
                    number("sigmaB", "Предел прочности проволоки Rm", "Wire tensile strength", "MPa", 1700),
                    choice("springClass", "Класс (ГОСТ 13764)", "Class (GOST 13764)", "II", {"I", "II", "III"}),
                    choice("state", "Длина модели", "Model length", "working", {"free", "preload", "working"}),
                    number("washer", "Толщина опорных шайб", "Seat washer thickness", "mm", 3)};
        case GeneratorKind::BoltedJoint:
            return {choice("standard", "Крепёж", "Fasteners", "iso", {"iso", "gost"}),
                    choice("size", "Резьба", "Thread", "12", {"6", "8", "10", "12", "16", "20", "24"}),
                    choice("strengthClass", "Класс прочности", "Strength class", "auto",
                           {"auto", "4.6", "4.8", "5.6", "5.8", "6.8", "8.8", "9.8", "10.9", "12.9"}),
                    number("axial", "Осевая нагрузка FA", "Axial load", "N", 10000),
                    number("transverse", "Поперечная нагрузка FQ", "Transverse load", "N", 2000),
                    number("t1", "Толщина детали 1", "Plate 1 thickness", "mm", 12),
                    number("t2", "Толщина детали 2", "Plate 2 thickness", "mm", 12),
                    number("plateSize", "Ширина деталей", "Plate width", "mm", 50),
                    number("muJoint", "Трение в стыке", "Joint friction", "", 0.15),
                    number("muThread", "Трение в резьбе", "Thread friction", "", 0.12),
                    number("muHead", "Трение под гайкой", "Under-head friction", "", 0.12),
                    number("tightening", "Коэффициент затяжки αA", "Tightening factor", "", 1.6),
                    number("embedding", "Обмятие стыков fz", "Embedding", "µm", 11),
                    number("loadFactor", "Коэффициент ввода нагрузки n", "Load introduction factor", "", 0.5),
                    number("safety", "Требуемый запас по текучести", "Required safety against yield", "", 1.0),
                    number("bearingPressure", "Допускаемое давление под головкой", "Permissible bearing pressure", "MPa", 700)};
        case GeneratorKind::SpurGear:
            return {number("module", "Модуль m", "Module m", "mm", 3),
                    number("z1", "Число зубьев шестерни z1", "Pinion teeth z1", "", 20),
                    number("z2", "Число зубьев колеса z2", "Wheel teeth z2", "", 60),
                    number("helix", "Угол наклона зубьев β (0 — прямозубая)", "Helix angle (0: spur)", "deg", 0),
                    choice("hand", "Направление зуба шестерни", "Pinion hand", "right", {"right", "left"}),
                    number("x1", "Коэффициент смещения x1", "Profile shift x1", "", 0),
                    number("x2", "Коэффициент смещения x2", "Profile shift x2", "", 0),
                    number("width", "Ширина венца bw", "Face width", "mm", 30),
                    number("bore1", "Отверстие шестерни", "Pinion bore", "mm", 20),
                    number("bore2", "Отверстие колеса", "Wheel bore", "mm", 40),
                    number("power", "Мощность", "Power", "kW", 5),
                    number("speed", "Частота вращения шестерни", "Pinion speed", "rpm", 960),
                    number("KA", "Коэффициент внешней нагрузки KA", "Application factor KA", "", 1),
                    number("KHv", "KHv (динамический)", "KHv (dynamic)", "", 1.1),
                    number("KHbeta", "KHβ (распределение по ширине)", "KHbeta (face load)", "", 1.1),
                    number("KHalpha", "KHα (распределение между зубьями)", "KHalpha (transverse load)", "", 1),
                    number("KFv", "KFv (динамический)", "KFv (dynamic)", "", 1.2),
                    number("KFbeta", "KFβ (распределение по ширине)", "KFbeta (face load)", "", 1.15),
                    number("KFalpha", "KFα (распределение между зубьями)", "KFalpha (transverse load)", "", 1),
                    number("sigmaHlim1", "Предел контактной выносливости σHlim шестерни", "Contact endurance limit, pinion", "MPa", 1000),
                    number("sigmaHlim2", "Предел контактной выносливости σHlim колеса", "Contact endurance limit, wheel", "MPa", 900),
                    number("sigmaFlim1", "Предел изгибной выносливости σFlim шестерни", "Bending endurance limit, pinion", "MPa", 600),
                    number("sigmaFlim2", "Предел изгибной выносливости σFlim колеса", "Bending endurance limit, wheel", "MPa", 550),
                    number("SHmin", "Требуемый запас [SH]", "Required contact safety [SH]", "", 1.1),
                    number("SFmin", "Требуемый запас [SF]", "Required bending safety [SF]", "", 1.7)};
        case GeneratorKind::BevelGear:
            return {number("module", "Внешний окружной модуль me", "Outer transverse module me", "mm", 4),
                    number("z1", "Число зубьев шестерни z1", "Pinion teeth z1", "", 18),
                    number("z2", "Число зубьев колеса z2", "Wheel teeth z2", "", 36),
                    number("width", "Ширина венца b", "Face width", "mm", 24),
                    number("x1", "Смещение шестерни x1 (колеса −x1)", "Pinion shift x1 (wheel: -x1)", "", 0),
                    number("bore1", "Отверстие шестерни", "Pinion bore", "mm", 16),
                    number("bore2", "Отверстие колеса", "Wheel bore", "mm", 25),
                    number("shaftAngle", "Угол между осями Σ", "Shaft angle Sigma", "deg", 90),
                    number("helix", "Средний угол наклона зуба βm (0 — прямозубая)", "Mean spiral angle (0: straight)", "deg", 0),
                    choice("hand", "Направление зуба шестерни", "Pinion hand", "right", {"right", "left"})};
        case GeneratorKind::WormGear:
            return {number("module", "Осевой модуль m", "Axial module m", "mm", 4),
                    number("q", "Коэффициент диаметра червяка q", "Worm diameter factor q", "", 10),
                    choice("z1", "Число заходов червяка z1", "Worm starts z1", "2", {"1", "2", "4"}),
                    number("z2", "Число зубьев колеса z2", "Wheel teeth z2", "", 30),
                    number("x", "Коэффициент смещения x", "Shift coefficient x", "", 0),
                    choice("hand", "Направление витков", "Thread hand", "right", {"right", "left"}),
                    number("width", "Ширина венца колеса b2 (0 — по расчёту)", "Wheel face width (0: calculated)", "mm", 0),
                    number("length", "Длина нарезки червяка b1 (0 — по расчёту)", "Worm thread length (0: calculated)", "mm", 0),
                    number("bore1", "Отверстие червяка (0 — сплошной)", "Worm bore (0: solid)", "mm", 0),
                    number("bore2", "Отверстие колеса", "Wheel bore", "mm", 30)};
    }
    return {};
}

namespace detail {

Params::Params(GeneratorKind kind, const std::string& textValue) {
    json given = textValue.empty() ? json::object() : json::parse(textValue, nullptr, false);
    if (given.is_discarded() || !given.is_object()) throw InputError("generator parameters must be a JSON object");
    const std::vector<Field> schema = fields(kind);
    values_ = json::object();
    for (const Field& f : schema) {
        const bool present = given.contains(f.key);
        if (f.type == FieldType::Number) {
            double v = f.number;
            if (present) {
                if (!given[f.key].is_number()) throw InputError("generator parameter '" + f.key + "' must be a number");
                v = given[f.key].get<double>();
                if (!std::isfinite(v)) throw InputError("generator parameter '" + f.key + "' must be a number");
            }
            values_[f.key] = v;
        } else {
            std::string v = f.text;
            if (present) {
                if (!given[f.key].is_string()) throw InputError("generator parameter '" + f.key + "' must be a string");
                v = given[f.key].get<std::string>();
            }
            if (f.type == FieldType::Choice && std::find(f.options.begin(), f.options.end(), v) == f.options.end())
                throw InputError("generator parameter '" + f.key + "' has no option '" + v + "'");
            values_[f.key] = v;
        }
    }
    for (const auto& [key, value] : given.items())
        if (!values_.contains(key)) throw InputError("unknown generator parameter '" + key + "'");
}

double Params::num(const std::string& key) const { return values_.at(key).get<double>(); }
double Params::positive(const std::string& key) const {
    const double v = num(key);
    if (!(v > 0.0)) throw InputError("generator parameter '" + key + "' must be > 0");
    return v;
}
double Params::nonNegative(const std::string& key) const {
    const double v = num(key);
    if (v < 0.0) throw InputError("generator parameter '" + key + "' must be >= 0");
    return v;
}
int Params::integer(const std::string& key, int min, int max) const {
    const double v = num(key);
    if (v != std::floor(v) || v < min || v > max)
        throw InputError("generator parameter '" + key + "' must be a whole number from " + std::to_string(min) + " to " + std::to_string(max));
    return static_cast<int>(v);
}
std::string Params::str(const std::string& key) const { return values_.at(key).get<std::string>(); }

std::vector<std::vector<double>> parseRows(const std::string& textValue, const std::string& what, std::size_t min,
                                           std::size_t max) {
    std::string s = textValue;
    // "×" (UTF-8), 'x', 'X' and '*' separate the numbers of one row like a comma.
    for (std::size_t at = s.find("×"); at != std::string::npos; at = s.find("×")) s.replace(at, std::string("×").size(), ",");
    for (char& c : s)
        if (c == 'x' || c == 'X' || c == '*') c = ',';
    std::vector<std::vector<double>> rows;
    std::stringstream all(s);
    std::string part;
    while (std::getline(all, part, ';')) {
        if (part.find_first_not_of(" \t\r\n") == std::string::npos) continue;
        std::vector<double> row;
        std::stringstream items(part);
        std::string item;
        while (std::getline(items, item, ',')) {
            std::size_t used = 0;
            double v = 0.0;
            try {
                v = std::stod(item, &used);
            } catch (const std::exception&) {
                throw InputError("cannot read a number in " + what);
            }
            if (item.find_first_not_of(" \t\r\n", used) != std::string::npos || !std::isfinite(v))
                throw InputError("cannot read a number in " + what);
            row.push_back(v);
        }
        if (row.size() < min || row.size() > max) throw InputError("wrong number of values in a row of " + what);
        rows.push_back(std::move(row));
    }
    return rows;
}

std::string formatNumber(double value) {
    if (!std::isfinite(value)) return "—";
    char buf[48];
    std::snprintf(buf, sizeof buf, "%.6g", value == 0.0 ? 0.0 : value);
    return buf;
}

}  // namespace detail

Result<std::string> normalizeParams(GeneratorKind kind, const std::string& textValue) {
    try {
        return detail::Params(kind, textValue).canonical();
    } catch (const detail::InputError& e) {
        return Error{ErrorCode::InvalidInput, e.message};
    }
}

// ---------------------------------------------------------------- hubs and keyways

namespace detail {

Hub readHub(const Params& p, const std::string& wheel, double bore, double rim) {
    Hub hub;
    hub.diameter = p.nonNegative("hubDiameter" + wheel);
    hub.length = p.nonNegative("hubLength" + wheel);
    if ((hub.diameter > 0) != (hub.length > 0)) throw InputError("a hub needs both its diameter and its length");
    if (p.str("keyway" + wheel) == "key") {
        const auto depths = fasteners::keySeatDepths(bore);
        if (!depths) throw InputError("there is no key size for this bore (GOST 23360 covers 6 to 110 mm)");
        hub.keyB = depths.value().b;
        hub.keyT2 = depths.value().t2;
    }
    const double needed = bore + 2 * hub.keyT2 + 4;
    if (hub.length > 0 && (hub.diameter < needed || hub.diameter > rim)) throw InputError("the hub diameter does not fit the wheel");
    if (hub.keyway() && needed > rim) throw InputError("the keyway does not fit the wheel");
    return hub;
}

double keywayArea(double bore, double b, double t2) {
    const double r = bore / 2;
    return b * (r + t2) - ((b / 2) * std::sqrt(r * r - b * b / 4) + r * r * std::asin(b / (2 * r)));
}

void hubRows(Builder& b, const Hub& hub, double bore, const std::string& wheel) {
    if (hub.length > 0) {
        b.row("hubDiameter" + wheel, "Диаметр ступицы " + wheel, "Hub diameter " + wheel, hub.diameter, "mm");
        b.row("hubLength" + wheel, "Длина ступицы " + wheel, "Hub length " + wheel, hub.length, "mm");
    }
    if (hub.keyway()) {
        b.row("keyWidth" + wheel, "Ширина шпоночного паза " + wheel, "Keyway width " + wheel, hub.keyB, "mm");
        b.row("keyDepth" + wheel, "Глубина паза во втулке t2 " + wheel, "Keyway depth in the hub t2 " + wheel, hub.keyT2, "mm");
        b.row("keyArea" + wheel, "Площадь паза " + wheel, "Keyway area " + wheel, keywayArea(bore, hub.keyB, hub.keyT2), "mm²");
    }
}

}  // namespace detail

// ---------------------------------------------------------------- report

const ReportRow* Report::find(std::string_view key) const {
    for (const ReportSection& s : sections)
        for (const ReportRow& r : s.rows)
            if (r.key == key) return &r;
    return nullptr;
}

double Report::value(std::string_view key) const {
    const ReportRow* r = find(key);
    return r && r->value ? *r->value : std::numeric_limits<double>::quiet_NaN();
}

bool Report::hasWarnings() const {
    return std::any_of(notes.begin(), notes.end(), [](const ReportNote& n) { return n.severity == "warning"; });
}

std::string reportText(const Report& report, bool russian) {
    std::string out = (russian ? report.titleRu : report.titleEn) + "\n";
    for (const ReportSection& s : report.sections) {
        out += "\n" + (russian ? s.titleRu : s.titleEn) + "\n";
        for (const ReportRow& r : s.rows) {
            out += "  " + (russian ? r.labelRu : r.labelEn) + ": " + (r.value ? detail::formatNumber(*r.value) : r.text);
            if (!r.unit.empty()) out += " " + r.unit;
            out += "\n";
        }
    }
    if (!report.notes.empty()) out += russian ? "\nЗамечания\n" : "\nNotes\n";
    for (const ReportNote& n : report.notes) out += "  - " + (russian ? n.ru : n.en) + "\n";
    return out;
}

std::string reportCsv(const Report& report, bool russian) {
    auto cell = [](const std::string& v) {
        if (v.find_first_of(";\"\n") == std::string::npos) return v;
        std::string q = "\"";
        for (const char c : v) {
            if (c == '"') q += '"';
            q += c;
        }
        return q + "\"";
    };
    std::string out = russian ? "Раздел;Ключ;Величина;Значение;Единица\n" : "Section;Key;Quantity;Value;Unit\n";
    for (const ReportSection& s : report.sections)
        for (const ReportRow& r : s.rows)
            out += cell(russian ? s.titleRu : s.titleEn) + ";" + cell(r.key) + ";" + cell(russian ? r.labelRu : r.labelEn) + ";" +
                   cell(r.value ? detail::formatNumber(*r.value) : r.text) + ";" + cell(r.unit) + "\n";
    for (const ReportNote& n : report.notes)
        out += cell(russian ? "Замечания" : "Notes") + ";" + n.severity + ";" + cell(russian ? n.ru : n.en) + ";;\n";
    return out;
}

Result<Report> calculate(GeneratorKind kind, const std::string& paramsJson) {
    try {
        const detail::Params p(kind, paramsJson);
        switch (kind) {
            case GeneratorKind::Shaft: return detail::calculateShaft(p).report;
            case GeneratorKind::VBelt: return detail::calculateVBelt(p).report;
            case GeneratorKind::Chain: return detail::calculateChain(p).report;
            case GeneratorKind::Spring: return detail::calculateSpring(p).report;
            case GeneratorKind::BoltedJoint: return detail::calculateBolt(p).report;
            case GeneratorKind::SpurGear: return detail::calculateSpur(p).report;
            case GeneratorKind::BevelGear: return detail::calculateBevel(p).report;
            case GeneratorKind::WormGear: return detail::calculateWorm(p).report;
        }
        return Error{ErrorCode::InvalidInput, "unknown generator"};
    } catch (const detail::InputError& e) {
        return Error{ErrorCode::InvalidInput, e.message};
    }
}

}  // namespace bendcore::assembly_v2::generators
