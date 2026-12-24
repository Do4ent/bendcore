// Чек-лист сверки таблиц стандартных изделий (docs/qa/STANDARD_TABLES_CHECKLIST.md): печатает
// в stdout каждую строку и поле таблиц, заложенных в код библиотеки, — сверяющий человек
// сравнивает значение с официальным изданием. Значения берутся через те же функции, что строят
// модели; чек-лист не хранит своих чисел. Запуск — scripts/gen_standard_checklist.sh.

#include <bendcore/assembly_v2/keys.hpp>
#include <bendcore/assembly_v2/harness.hpp>
#include <bendcore/assembly_v2/piping.hpp>
#include <bendcore/assembly_v2/standard_parts.hpp>

#include <iostream>
#include <sstream>
#include <string>

using namespace bendcore::assembly_v2::fasteners;

namespace {

std::string number(double v) {
    std::ostringstream os;
    os.precision(10);
    os << v;
    std::string s = os.str();
    for (char& c : s)
        if (c == '.') c = ',';
    return s;
}

int counter = 0;
std::string standard;  // стандарт текущего раздела

void section(const std::string& title, const std::string& std_, const std::string& note = "") {
    standard = std_;
    std::cout << "\n## " << title << "\n\n";
    if (!note.empty()) std::cout << note << "\n\n";
    std::cout << "| № | Строка таблицы | Поле | Значение | Пункт стандарта | Сверено |\n|---|---|---|---|---|---|\n";
}

void item(const std::string& row, const std::string& field, const std::string& value) {
    std::cout << "| " << ++counter << " | " << row << " | " << field << " | " << value << " | " << standard
              << ", табл. размеров (п. ___) | [ ] |\n";
}
void item(const std::string& row, const std::string& field, double value) { item(row, field, number(value)); }

std::string joined(const std::vector<std::string>& v) {
    std::string s;
    for (const auto& x : v) s += (s.empty() ? "" : "; ") + x;
    return s;
}

void fasteners() {
    section("Шаг резьбы и классы прочности", "ISO 261 / ГОСТ 8724");
    for (int d = 1; d <= 64; ++d)
        if (auto p = coarsePitch(d)) {
            item("М" + std::to_string(d), "крупный шаг P", *p);
            std::vector<std::string> fine;
            for (double f : finePitches(d)) fine.push_back(number(f));
            if (!fine.empty()) item("М" + std::to_string(d), "мелкие шаги", joined(fine));
        }
    for (FastenerStandard s : allStandards()) {
        const TableInfo info = tableInfo(s);
        const std::string name = toString(s);
        section(name, name);
        for (int d : info.sizes) {
            const std::string row = "d = " + std::to_string(d);
            switch (kindOf(s)) {
                case FastenerKind::HexBolt: {
                    const HexBoltRow r = hexBoltRow(s, d).value();
                    item(row, "P", r.pitch);
                    item(row, "s", r.s);
                    item(row, "k", r.k);
                    if (r.eMin) item(row, "e min", *r.eMin);
                    break;
                }
                case FastenerKind::SocketHeadScrew: {
                    const SocketScrewRow r = socketScrewRow(s, d).value();
                    item(row, "P", r.pitch);
                    item(row, "dk", r.dk);
                    item(row, "k", r.k);
                    item(row, "s", r.s);
                    item(row, "t", r.t);
                    break;
                }
                case FastenerKind::HexNut: {
                    const HexNutRow r = hexNutRow(s, d).value();
                    item(row, "P", r.pitch);
                    item(row, "s", r.s);
                    item(row, "m", r.m);
                    if (r.eMin) item(row, "e min", *r.eMin);
                    break;
                }
                case FastenerKind::PlainWasher: {
                    const WasherRow r = washerRow(s, d).value();
                    item(row, "d1", r.d1);
                    item(row, "d2", r.d2);
                    item(row, "h", r.h);
                    break;
                }
                case FastenerKind::SpringWasher: {
                    const SpringWasherRow r = springWasherRow(s, d).value();
                    item(row, "d1", r.d1);
                    item(row, "s", r.s);
                    item(row, "b", r.b);
                    break;
                }
                case FastenerKind::ParallelPin: item(row, "c", pinRow(s, d).value().c); break;
            }
            const auto classes = strengthClasses(s, d);
            if (!classes.empty()) item(row, "классы прочности", joined(classes));
        }
    }
    section("Шпонки призматические", "ГОСТ 23360-78");
    for (const KeyRow& r : keyTable()) {
        const std::string row = "b×h = " + number(r.b) + "×" + number(r.h);
        item(row, "вал d свыше", r.dOver);
        item(row, "вал d до", r.dUpTo);
        item(row, "t1", r.t1);
        item(row, "t2", r.t2);
        item(row, "s min", r.sMin);
        item(row, "s max", r.sMax);
        item(row, "l min", r.lMin);
        item(row, "l max", r.lMax);
    }
    std::vector<std::string> lengths;
    for (double l : keyLengthSeries()) lengths.push_back(number(l));
    item("ряд длин", "l", joined(lengths));
}

// Families whose standards publish unit (or per 1000 pieces) masses of steel parts.
bool hasMassTable(StandardFamily family) {
    using F = StandardFamily;
    return family == F::SplitPinGost || family == F::SplitPinIso || family == F::RivetRoundHead ||
           family == F::RivetCountersunk || family == F::LockWasherTab || family == F::SetScrewCone ||
           family == F::SetScrewFlat || family == F::SetScrewDog || family == F::SetScrewCup ||
           family == F::CastleNut || family == F::WoodruffKey;
}

void standardParts() {
    for (const StandardFamilyInfo& info : standardFamilies()) {
        section("Стандартные изделия: " + info.id + " (" + info.standard + ")", info.standard, "Источник значений: " + info.source + ".");
        for (const std::string& key : standardDesignations(info.family)) {
            const auto dims = standardDimensions(info.family, key);
            if (!dims) {
                std::cerr << "no dimensions for " << info.id << " " << key << "\n";
                std::exit(1);
            }
            item(key, "обозначение типоразмера", key);
            for (const auto& [field, value] : dims.value()) item(key, field, value);
            if (info.family < StandardFamily::ORingGost) continue;
            std::vector<std::string> lengths;
            for (double l : standardLengths(info.family, key)) lengths.push_back(number(l));
            if (!lengths.empty()) item(key, "ряд длин", joined(lengths));
            if (!hasMassTable(info.family)) continue;
            const auto part = makeStandardPart(info.family, key);
            if (!part) {
                std::cerr << "no model for " << info.id << " " << key << ": " << part.error().message << "\n";
                std::exit(1);
            }
            std::ostringstream grams;
            grams.precision(4);
            grams << part.value().properties.mass * 1000;
            std::string field = "масса 1 шт. по модели, г (сверить с таблицей массы, допуск 2 %)";
            if (part.value().dimension("l")) field += ", l = " + number(*part.value().dimension("l"));
            std::string shown = grams.str();
            for (char& c : shown)
                if (c == '.') c = ',';
            item(key, field, shown);
        }
    }
}

}  // namespace

// Pipelines (docs/assembly/PIPING.md): pipes, fittings and flanges.
void pipelines() {
    namespace p = bendcore::assembly_v2::piping;
    for (const p::PipeStandard s : p::allPipeStandards()) {
        section(std::string("Трубы ") + p::standardName(s), p::standardName(s));
        for (const p::PipeSize& size : p::pipeSizes(s))
            item(size.key, "D; s; Ду", number(size.D) + "; " + number(size.s) + "; " + std::to_string(size.dn));
    }
    section("Отводы: радиус гиба по наружному диаметру", "ГОСТ 17375-2001");
    for (const p::ElbowRow& r : p::elbowTable()) item("D " + number(r.D), "R", r.R);
    section("Тройники: размеры C и M", "ГОСТ 17376-2001");
    for (const p::TeeRow& r : p::teeTable()) item("D " + number(r.D), "C; M", number(r.C) + "; " + number(r.M));
    section("Переходы: длина H по большему диаметру", "ГОСТ 17378-2001");
    for (const p::ReducerRow& r : p::reducerTable()) item("D " + number(r.D), "H", r.H);
    section("Заглушки: высота H", "ГОСТ 17379-2001");
    for (const p::CapRow& r : p::capTable()) item("D " + number(r.D), "H", r.H);
    section("Фланцы приварные плоские, тип 01", "ГОСТ 33259-2015");
    for (const p::FlangeRow& r : p::flangeTable())
        item("Ду" + std::to_string(r.dn) + " PN" + std::to_string(r.pn), "D; D1; b; d; n",
             number(r.D) + "; " + number(r.D1) + "; " + number(r.b) + "; " + number(r.d) + "; " + std::to_string(r.n));
}

// Wires of harnesses (docs/assembly/HARNESS.md) and the packing coefficient.
void harnessTables() {
    namespace h = bendcore::assembly_v2::harness;
    section("Провода жгута: наружный диаметр изолированного провода по сечению", "ГОСТ 6323-79 (провода ПВ), уточнить марку");
    for (const h::WireSize& w : h::wireTable()) item("сечение " + number(w.section) + " мм²", "наружный диаметр, мм", w.diameter);
    section("Жгут: расчётные коэффициенты", "ОСТ/ТУ предприятия, источник не определён");
    item("плотная укладка", "k в D = k·√(Σd²)", h::kDefaultPacking);
    item("изгиб жгута", "минимальный радиус / диаметр", h::kDefaultMinBendFactor);
    item("кабель", "толщина оболочки по умолчанию, мм", h::kDefaultJacket);
}

int main() {
    std::cout << "# Чек-лист сверки таблиц стандартных изделий\n\n"
                 "Файл создан `scripts/gen_standard_checklist.sh` из таблиц в коде — вручную не править. Все значения\n"
                 "записаны по памяти без доступа к текстам стандартов (`verified = false`). Сверяющий сравнивает\n"
                 "значение с действующей редакцией стандарта, вписывает номер пункта (таблицы) и ставит отметку.\n"
                 "Расхождения исправляются в `src/assembly_v2/fasteners/` (трубопроводы — `src/assembly_v2/piping/tables.cpp`), затем чек-лист создаётся заново.\n";
    fasteners();
    standardParts();
    pipelines();
    harnessTables();
    std::cout << "\nВсего значений: " << counter << ".\n";
    return 0;
}
