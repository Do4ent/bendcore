// Table of a dimension chain for a drawing: CSV and a drawing sheet (docs/assembly/TOLERANCE_CHAINS.md).

#include <bendcore/assembly_v2/tolerance_chains.hpp>
#include <bendcore/drawing_v2/export.hpp>
#include <bendcore/drawing_v2/sheet.hpp>
#include <bendcore/drawing_v2/sheet_tables.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace bendcore::assembly_v2 {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

namespace {

std::string number(double v, int digits, bool russian, bool sign = false) {
    char buffer[64];
    if (std::abs(v) < 0.5 * std::pow(10.0, -digits)) v = 0.0;
    std::snprintf(buffer, sizeof buffer, sign && v > 0 ? "+%.*f" : "%.*f", digits, v);
    std::string s = buffer;
    if (russian) std::replace(s.begin(), s.end(), '.', ',');
    return s;
}

struct Table {
    std::vector<std::string> header;
    std::vector<std::vector<std::string>> rows;
};

// Planar and angular chains (F10): the columns "xi" and "Unit" follow the tolerance; the angular tolerances of the
// links are rows of their own (the limits in degrees, xi' in mm per radian). The table of a linear chain is not
// changed.
Table nonLinearTable(const ToleranceChain& chain, const ChainEvaluation& e, bool ru) {
    Table t;
    t.header = ru ? std::vector<std::string>{"№", "Звено", "Вид", "Номинал", "Верхн. откл.", "Нижн. откл.", "Допуск",
                                            "ξ", "Ед.", "Вклад max-min, %", "Вклад вероятн., %"}
                  : std::vector<std::string>{"No.", "Link", "Kind", "Nominal", "Upper dev.", "Lower dev.", "Tolerance",
                                             "xi", "Unit", "Share max-min, %", "Share prob., %"};
    const bool angular = e.type == ChainType::Angular;
    const int nominalDigits = angular ? 4 : 3;
    for (std::size_t i = 0; i < e.links.size(); ++i) {
        const ChainLinkResult& l = e.links[i];
        std::string name = l.name;
        if (name.empty()) name = (ru ? "Звено " : "Link ") + std::to_string(i + 1);
        t.rows.push_back({std::to_string(i + 1), name,
                          l.coefficient < 0.0 ? (ru ? "уменьшающее" : "decreasing") : (ru ? "увеличивающее" : "increasing"),
                          number(l.nominal, nominalDigits, ru), number(l.upper, 4, ru, true), number(l.lower, 4, ru, true),
                          number(l.tolerance, 4, ru), number(l.coefficient, 4, ru), e.unit,
                          number(l.shareMaxMin, 1, ru), number(l.shareProbabilistic, 1, ru)});
    }
    for (const ChainAngleTerm& a : e.angleTerms)
        t.rows.push_back({"", (ru ? "Угловой допуск звена " : "Angular tolerance of link ") + std::to_string(a.link + 1),
                          ru ? "угловое" : "angular", "", number(a.upper, 4, ru, true), number(a.lower, 4, ru, true),
                          number(a.upper - a.lower, 4, ru), number(a.coefficient, 4, ru), "deg",
                          number(a.shareMaxMin, 1, ru), number(a.shareProbabilistic, 1, ru)});
    auto closing = [&](const std::string& name, const ChainMethodResult& m) {
        t.rows.push_back({"", name, ru ? "замыкающее" : "closing", number(e.nominal, nominalDigits, ru),
                          number(m.upper, 4, ru, true), number(m.lower, 4, ru, true), number(m.tolerance, 4, ru), "",
                          e.unit, "", ""});
    };
    closing(ru ? "АΔ, максимум-минимум" : "Closing, max-min", e.calculation.maxMin);
    closing((ru ? "АΔ, вероятностный, t = " : "Closing, probabilistic, t = ") + number(chain.risk, 2, ru),
            e.calculation.probabilistic);
    if (chain.required && e.outPercent) {
        t.rows.push_back({"", ru ? "Заданный допуск" : "Required", "", "", number(chain.required->upper, 4, ru, true),
                          number(chain.required->lower, 4, ru, true),
                          number(chain.required->upper - chain.required->lower, 4, ru), "", e.unit, "", ""});
        t.rows.push_back({"", ru ? "Выход за допуск, %" : "Out of tolerance, %", "", number(*e.outPercent, 4, ru), "", "",
                          "", "", "", "", ""});
    }
    return t;
}

Table table(const ToleranceChain& chain, const ChainEvaluation& e, bool ru) {
    if (chain.type != ChainType::Linear) return nonLinearTable(chain, e, ru);
    Table t;
    t.header = ru ? std::vector<std::string>{"№", "Звено", "Вид", "Номинал, мм", "Верхн. откл., мм",
                                            "Нижн. откл., мм", "Допуск, мм", "Вклад max-min, %", "Вклад вероятн., %"}
                  : std::vector<std::string>{"No.", "Link", "Kind", "Nominal, mm", "Upper dev., mm",
                                             "Lower dev., mm", "Tolerance, mm", "Share max-min, %", "Share prob., %"};
    for (std::size_t i = 0; i < e.links.size(); ++i) {
        const ChainLinkResult& l = e.links[i];
        std::string name = l.name;
        if (name.empty() && i < chain.links.size() && chain.links[i].mate != 0)
            name = (ru ? "Сопряжение " : "Mate ") + std::to_string(chain.links[i].mate);
        t.rows.push_back({std::to_string(i + 1), name,
                          l.direction > 0 ? (ru ? "увеличивающее" : "increasing") : (ru ? "уменьшающее" : "decreasing"),
                          number(l.nominal, 3, ru), number(l.upper, 4, ru, true), number(l.lower, 4, ru, true),
                          number(l.tolerance, 4, ru), number(l.shareMaxMin, 1, ru), number(l.shareProbabilistic, 1, ru)});
    }
    auto closing = [&](const std::string& name, const ChainMethodResult& m) {
        t.rows.push_back({"", name, ru ? "замыкающее" : "closing", number(e.nominal, 3, ru), number(m.upper, 4, ru, true),
                          number(m.lower, 4, ru, true), number(m.tolerance, 4, ru), "", ""});
    };
    closing(ru ? "АΔ, максимум-минимум" : "Closing, max-min", e.calculation.maxMin);
    closing((ru ? "АΔ, вероятностный, t = " : "Closing, probabilistic, t = ") + number(chain.risk, 2, ru),
            e.calculation.probabilistic);
    if (chain.required && e.outPercent) {
        t.rows.push_back({"", ru ? "Заданный допуск" : "Required", "", "", number(chain.required->upper, 4, ru, true),
                          number(chain.required->lower, 4, ru, true),
                          number(chain.required->upper - chain.required->lower, 4, ru), "", ""});
        t.rows.push_back({"", ru ? "Выход за допуск, %" : "Out of tolerance, %", "", number(*e.outPercent, 4, ru), "",
                          "", "", "", ""});
    }
    return t;
}

std::string csvCell(const std::string& s) {
    if (s.find_first_of(",\"\n\r") == std::string::npos) return s;
    std::string out = "\"";
    for (char c : s) {
        if (c == '"') out += '"';
        out += c;
    }
    return out + "\"";
}

}  // namespace

std::string toleranceChainCsv(const AssemblyDocument&, const ToleranceChain& chain, const ChainEvaluation& e,
                              bool russian) {
    const Table t = table(chain, e, russian);
    std::string out;
    auto line = [&](const std::vector<std::string>& cells) {
        for (std::size_t i = 0; i < cells.size(); ++i) out += (i ? "," : "") + csvCell(cells[i]);
        out += "\r\n";
    };
    line(t.header);
    for (const auto& r : t.rows) line(r);
    return out;
}

Result<std::string> toleranceChainSheet(const ToleranceChain& chain, const ChainEvaluation& e, ChainSheetFormat format,
                                        bool russian) {
    if (!e.ok()) return Error{ErrorCode::InvalidInput, "the tolerance chain has problems: no table for the drawing"};
    namespace dv = drawing_v2;
    const Table t = table(chain, e, russian);
    dv::annotations::TableSpec spec;
    spec.caption = (russian ? "Размерная цепь " : "Dimension chain ") + chain.name;
    spec.header = t.header;
    spec.rows = t.rows;
    spec.textHeight = 2.5;
    spec.rowHeight = 6.0;
    spec.groupStarts = {e.links.size() + e.angleTerms.size()};
    for (const dv::GostFormat base : {dv::GostFormat::A3, dv::GostFormat::A2, dv::GostFormat::A1}) {
        auto sheet = dv::gostSheet(base, 1, dv::Orientation::Landscape);
        if (!sheet) return sheet.error();
        auto drawing = dv::Drawing::create(sheet.value());
        if (!drawing) return drawing.error();
        drawing.value().setTextFont(dv::TextFont::Gost2304);
        const dv::Rect frame{20.0, 5.0, sheet.value().widthMm - 5.0, sheet.value().heightMm - 5.0};
        auto layout = dv::annotations::addTable(drawing.value(), frame, frame.y1 - 10.0, spec);
        if (!layout) {
            if (base == dv::GostFormat::A1) return layout.error();
            continue;
        }
        return format == ChainSheetFormat::Dxf ? dv::writeDxf(drawing.value()) : dv::writeSvg(drawing.value());
    }
    return Error{ErrorCode::InvalidInput, "the table of the tolerance chain does not fit a drawing sheet"};
}

}  // namespace bendcore::assembly_v2
