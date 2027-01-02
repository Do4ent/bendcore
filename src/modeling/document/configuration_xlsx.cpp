// Таблица параметров детали в XLSX (Office Open XML SpreadsheetML): запись одного листа и чтение
// первого листа книги (docs/modeling/PART_DOCUMENT.md, «Таблица параметров»). Без сторонних
// библиотек: ZIP — kernel::writeZip / readZip, XML — собственный разбор нужного подмножества.

#include <bendcore/kernel/mesh_export.hpp>
#include <bendcore/modeling/configuration_table.hpp>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace bendcore::modeling {

using kernel::ErrorCode;
using Error = kernel::Error;

namespace {

// ---------------------------------------------------------------- запись

std::string xmlEscape(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (char c : text) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            default: out += c;
        }
    }
    return out;
}

// Символы, которых нет в XML 1.0, заменяются пробелом (табуляция, перевод строки и возврат каретки
// допустимы).
std::string xmlSafe(std::string_view text) {
    std::string out(text);
    for (char& c : out) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (u < 0x20 && u != '\t' && u != '\n' && u != '\r') c = ' ';
    }
    return out;
}

std::string columnLetters(std::size_t index) {  // 0 → A, 25 → Z, 26 → AA
    std::string out;
    for (std::size_t n = index + 1; n > 0; n = (n - 1) / 26) out.insert(out.begin(), static_cast<char>('A' + (n - 1) % 26));
    return out;
}

// Число в том виде, как его записывает Excel: -?цифры[.цифры][E±цифры], без ведущих нулей.
bool isCanonicalNumber(const std::string& s) {
    std::size_t i = 0;
    if (i < s.size() && s[i] == '-') ++i;
    const std::size_t intStart = i;
    while (i < s.size() && s[i] >= '0' && s[i] <= '9') ++i;
    const std::size_t intLen = i - intStart;
    if (intLen == 0) return false;
    if (intLen > 1 && s[intStart] == '0') return false;
    if (intLen > 15) return false;  // Excel хранит 15 значащих цифр: длинные коды остаются строками
    if (i < s.size() && s[i] == '.') {
        ++i;
        const std::size_t fracStart = i;
        while (i < s.size() && s[i] >= '0' && s[i] <= '9') ++i;
        if (i == fracStart || i - fracStart > 15) return false;
    }
    if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
        ++i;
        if (i < s.size() && (s[i] == '+' || s[i] == '-')) ++i;
        const std::size_t expStart = i;
        while (i < s.size() && s[i] >= '0' && s[i] <= '9') ++i;
        if (i == expStart) return false;
    }
    return i == s.size();
}

constexpr std::size_t kMaxRows = 1048576;
constexpr std::size_t kMaxColumns = 16384;

const char* kContentTypes =
    "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
    "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
    "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
    "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
    "<Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/>"
    "<Override PartName=\"/xl/worksheets/sheet1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/>"
    "<Override PartName=\"/xl/styles.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.styles+xml\"/>"
    "</Types>";

const char* kRootRels =
    "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
    "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
    "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"xl/workbook.xml\"/>"
    "</Relationships>";

const char* kWorkbook =
    "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
    "<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" "
    "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"
    "<sheets><sheet name=\"Configurations\" sheetId=\"1\" r:id=\"rId1\"/></sheets></workbook>";

const char* kWorkbookRels =
    "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
    "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
    "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"worksheets/sheet1.xml\"/>"
    "<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/>"
    "</Relationships>";

// Стиль 0 — обычный, стиль 1 — полужирный (заголовок).
const char* kStyles =
    "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
    "<styleSheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
    "<fonts count=\"2\"><font><sz val=\"11\"/><name val=\"Calibri\"/></font><font><b/><sz val=\"11\"/><name val=\"Calibri\"/></font></fonts>"
    "<fills count=\"2\"><fill><patternFill patternType=\"none\"/></fill><fill><patternFill patternType=\"gray125\"/></fill></fills>"
    "<borders count=\"1\"><border><left/><right/><top/><bottom/><diagonal/></border></borders>"
    "<cellStyleXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/></cellStyleXfs>"
    "<cellXfs count=\"2\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\"/>"
    "<xf numFmtId=\"0\" fontId=\"1\" fillId=\"0\" borderId=\"0\" xfId=\"0\" applyFont=\"1\"/></cellXfs>"
    "<cellStyles count=\"1\"><cellStyle name=\"Normal\" xfId=\"0\" builtinId=\"0\"/></cellStyles>"
    "</styleSheet>";

// ---------------------------------------------------------------- чтение: разбор XML

struct Attr {
    std::string name;  // без префикса пространства имён
    std::string value;
};

struct XmlHandler {
    std::function<void(const std::string& name, const std::vector<Attr>& attrs)> start;
    std::function<void(const std::string& name)> end;
    std::function<void(const std::string& text)> text;
};

std::string localName(std::string_view n) {
    const auto colon = n.rfind(':');
    return std::string(colon == std::string_view::npos ? n : n.substr(colon + 1));
}

void appendUtf8(std::string& out, std::uint32_t cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

std::string xmlUnescape(std::string_view s) {
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '&') {
            out += s[i];
            continue;
        }
        const std::size_t semi = s.find(';', i);
        if (semi == std::string_view::npos || semi - i > 10) {
            out += s[i];
            continue;
        }
        const std::string_view ent = s.substr(i + 1, semi - i - 1);
        if (ent == "amp") out += '&';
        else if (ent == "lt") out += '<';
        else if (ent == "gt") out += '>';
        else if (ent == "quot") out += '"';
        else if (ent == "apos") out += '\'';
        else if (!ent.empty() && ent[0] == '#') {
            const bool hex = ent.size() > 1 && (ent[1] == 'x' || ent[1] == 'X');
            const std::string digits(ent.substr(hex ? 2 : 1));
            char* endp = nullptr;
            const unsigned long cp = std::strtoul(digits.c_str(), &endp, hex ? 16 : 10);
            if (digits.empty() || *endp != '\0' || cp > 0x10FFFF) {
                out += s[i];
                continue;
            }
            appendUtf8(out, static_cast<std::uint32_t>(cp));
        } else {
            out += s[i];
            continue;
        }
        i = semi;
    }
    return out;
}

// Разбор XML событиями: теги, атрибуты, текст (с подстановкой сущностей), CDATA; объявления,
// комментарии и инструкции пропускаются. Ошибка — текст причины.
std::string parseXml(std::string_view xml, const XmlHandler& h) {
    std::size_t i = 0;
    std::vector<std::string> stack;
    while (i < xml.size()) {
        if (xml[i] != '<') {
            const std::size_t next = xml.find('<', i);
            const std::size_t end = next == std::string_view::npos ? xml.size() : next;
            if (h.text && !stack.empty()) h.text(xmlUnescape(xml.substr(i, end - i)));
            i = end;
            continue;
        }
        if (xml.compare(i, 4, "<!--") == 0) {
            const std::size_t e = xml.find("-->", i + 4);
            if (e == std::string_view::npos) return "unterminated comment";
            i = e + 3;
        } else if (xml.compare(i, 9, "<![CDATA[") == 0) {
            const std::size_t e = xml.find("]]>", i + 9);
            if (e == std::string_view::npos) return "unterminated CDATA";
            if (h.text && !stack.empty()) h.text(std::string(xml.substr(i + 9, e - i - 9)));
            i = e + 3;
        } else if (xml.compare(i, 2, "<?") == 0) {
            const std::size_t e = xml.find("?>", i + 2);
            if (e == std::string_view::npos) return "unterminated instruction";
            i = e + 2;
        } else if (xml.compare(i, 2, "<!") == 0) {
            const std::size_t e = xml.find('>', i + 2);
            if (e == std::string_view::npos) return "unterminated declaration";
            i = e + 1;
        } else if (xml.compare(i, 2, "</") == 0) {
            const std::size_t e = xml.find('>', i + 2);
            if (e == std::string_view::npos) return "unterminated end tag";
            std::string name = localName(xml.substr(i + 2, e - i - 2));
            while (!name.empty() && std::isspace(static_cast<unsigned char>(name.back()))) name.pop_back();
            if (stack.empty() || stack.back() != name) return "mismatched end tag </" + name + ">";
            stack.pop_back();
            if (h.end) h.end(name);
            i = e + 1;
        } else {
            std::size_t j = i + 1;
            while (j < xml.size() && !std::isspace(static_cast<unsigned char>(xml[j])) && xml[j] != '>' && xml[j] != '/') ++j;
            const std::string name = localName(xml.substr(i + 1, j - i - 1));
            if (name.empty()) return "empty tag name";
            std::vector<Attr> attrs;
            bool selfClosing = false;
            for (;;) {
                while (j < xml.size() && std::isspace(static_cast<unsigned char>(xml[j]))) ++j;
                if (j >= xml.size()) return "unterminated tag <" + name + ">";
                if (xml[j] == '>') {
                    ++j;
                    break;
                }
                if (xml[j] == '/') {
                    selfClosing = true;
                    ++j;
                    continue;
                }
                const std::size_t ns = j;
                while (j < xml.size() && xml[j] != '=' && xml[j] != '>' && xml[j] != '/' && !std::isspace(static_cast<unsigned char>(xml[j]))) ++j;
                const std::string an = localName(xml.substr(ns, j - ns));
                while (j < xml.size() && std::isspace(static_cast<unsigned char>(xml[j]))) ++j;
                if (j >= xml.size() || xml[j] != '=') return "attribute '" + an + "' of <" + name + "> has no value";
                ++j;
                while (j < xml.size() && std::isspace(static_cast<unsigned char>(xml[j]))) ++j;
                if (j >= xml.size() || (xml[j] != '"' && xml[j] != '\'')) return "attribute '" + an + "' of <" + name + "> is not quoted";
                const char q = xml[j++];
                const std::size_t vs = j;
                while (j < xml.size() && xml[j] != q) ++j;
                if (j >= xml.size()) return "unterminated attribute '" + an + "'";
                attrs.push_back({an, xmlUnescape(xml.substr(vs, j - vs))});
                ++j;
            }
            if (h.start) h.start(name, attrs);
            if (selfClosing) {
                if (h.end) h.end(name);
            } else {
                stack.push_back(name);
            }
            i = j;
        }
    }
    if (!stack.empty()) return "unclosed tag <" + stack.back() + ">";
    return {};
}

std::string attrOf(const std::vector<Attr>& attrs, const char* name) {
    for (const Attr& a : attrs) {
        if (a.name == name) return a.value;
    }
    return {};
}

// «B12» → столбец 1 (с нуля); nullopt — не ссылка.
std::optional<std::size_t> columnOfRef(const std::string& ref) {
    std::size_t col = 0, i = 0;
    for (; i < ref.size() && std::isalpha(static_cast<unsigned char>(ref[i])); ++i) {
        col = col * 26 + static_cast<std::size_t>(std::toupper(static_cast<unsigned char>(ref[i])) - 'A' + 1);
        if (col > kMaxColumns) return std::nullopt;
    }
    if (i == 0 || col == 0) return std::nullopt;
    return col - 1;
}

const std::string* findEntry(const std::vector<kernel::ZipEntry>& entries, const std::string& name) {
    for (const auto& e : entries) {
        if (e.name == name) return &e.data;
    }
    return nullptr;
}

// Путь части относительно папки xl/ (Target связи) в имя записи ZIP.
std::string partName(const std::string& target) {
    if (!target.empty() && target[0] == '/') return target.substr(1);
    return "xl/" + target;
}

}  // namespace

kernel::Result<std::string> configurationTableToXlsx(const ConfigurationTable& table) {
    using R = kernel::Result<std::string>;
    const std::size_t columns = table.columns.size() + 2;
    const std::size_t rowCount = table.rows.size() + 1;
    if (columns > kMaxColumns || rowCount > kMaxRows) {
        return R::failure(ErrorCode::InvalidInput, "the table does not fit a worksheet (16384 columns, 1048576 rows)");
    }
    std::string sheet =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
        "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
        "<sheetViews><sheetView workbookViewId=\"0\"><pane ySplit=\"1\" topLeftCell=\"A2\" activePane=\"bottomLeft\" state=\"frozen\"/>"
        "</sheetView></sheetViews><sheetFormatPr defaultRowHeight=\"15\"/><cols><col min=\"1\" max=\"" +
        std::to_string(columns) + "\" width=\"18\" customWidth=\"1\"/></cols><sheetData>";
    auto cell = [&](std::size_t row, std::size_t col, const std::string& text, bool header, bool numeric) {
        if (text.empty()) return;
        const std::string ref = columnLetters(col) + std::to_string(row);
        if (numeric) {
            sheet += "<c r=\"" + ref + "\"><v>" + text + "</v></c>";
        } else {
            sheet += "<c r=\"" + ref + "\" t=\"inlineStr\"" + (header ? " s=\"1\"" : "") + "><is><t xml:space=\"preserve\">" +
                     xmlEscape(xmlSafe(text)) + "</t></is></c>";
        }
    };
    sheet += "<row r=\"1\">";
    cell(1, 0, "designation", true, false);
    cell(1, 1, "name", true, false);
    for (std::size_t k = 0; k < table.columns.size(); ++k) cell(1, k + 2, columnTitle(table.columns[k]), true, false);
    sheet += "</row>";
    for (std::size_t r = 0; r < table.rows.size(); ++r) {
        const Configuration& row = table.rows[r];
        const std::size_t n = r + 2;
        sheet += "<row r=\"" + std::to_string(n) + "\">";
        cell(n, 0, row.designation, false, false);
        cell(n, 1, row.name, false, false);
        for (std::size_t k = 0; k < table.columns.size(); ++k) {
            const std::string& text = k < row.cells.size() ? row.cells[k] : std::string();
            const bool numeric = table.columns[k].kind == ConfigurationColumnKind::Variable && isCanonicalNumber(text);
            cell(n, k + 2, text, false, numeric);
        }
        sheet += "</row>";
    }
    sheet += "</sheetData></worksheet>";
    std::vector<kernel::ZipEntry> entries = {
        {"[Content_Types].xml", kContentTypes},   {"_rels/.rels", kRootRels},
        {"xl/workbook.xml", kWorkbook},           {"xl/_rels/workbook.xml.rels", kWorkbookRels},
        {"xl/styles.xml", kStyles},               {"xl/worksheets/sheet1.xml", std::move(sheet)},
    };
    return kernel::writeZip(entries, kernel::zipDefaultMethod());
}

kernel::Result<ConfigurationTable> configurationTableFromXlsx(std::string_view xlsx) {
    using R = kernel::Result<ConfigurationTable>;
    auto zip = kernel::readZip(xlsx);
    if (!zip) return R::failure(zip.error().code, "XLSX: " + zip.error().message);
    const auto& entries = zip.value();

    // The first worksheet of the workbook: sheet r:id -> relationship target.
    std::string sheetPath;
    if (const std::string* wb = findEntry(entries, "xl/workbook.xml")) {
        std::string firstRid;
        std::string err = parseXml(*wb, {[&](const std::string& n, const std::vector<Attr>& a) {
                                             if (n == "sheet" && firstRid.empty()) firstRid = attrOf(a, "id");
                                         },
                                         nullptr, nullptr});
        if (!err.empty()) return R::failure(ErrorCode::ParseError, "XLSX: workbook.xml: " + err);
        if (const std::string* rels = findEntry(entries, "xl/_rels/workbook.xml.rels")) {
            err = parseXml(*rels, {[&](const std::string& n, const std::vector<Attr>& a) {
                                       if (n == "Relationship" && attrOf(a, "Id") == firstRid && !firstRid.empty()) {
                                           sheetPath = partName(attrOf(a, "Target"));
                                       }
                                   },
                                   nullptr, nullptr});
            if (!err.empty()) return R::failure(ErrorCode::ParseError, "XLSX: workbook.xml.rels: " + err);
        }
    }
    if (sheetPath.empty() || !findEntry(entries, sheetPath)) sheetPath = "xl/worksheets/sheet1.xml";
    const std::string* sheetXml = findEntry(entries, sheetPath);
    if (!sheetXml) return R::failure(ErrorCode::ParseError, "XLSX: the workbook has no worksheet");

    // Shared strings: <si> with <t> or rich <r><t> runs (phonetic runs <rPh> are skipped).
    std::vector<std::string> shared;
    if (const std::string* sst = findEntry(entries, "xl/sharedStrings.xml")) {
        bool inSi = false, inT = false;
        int phonetic = 0;
        std::string cur;
        std::string err = parseXml(*sst, {[&](const std::string& n, const std::vector<Attr>&) {
                                              if (n == "si") {
                                                  inSi = true;
                                                  cur.clear();
                                              } else if (n == "rPh") {
                                                  ++phonetic;
                                              } else if (n == "t" && inSi && phonetic == 0) {
                                                  inT = true;
                                              }
                                          },
                                          [&](const std::string& n) {
                                              if (n == "si") {
                                                  inSi = false;
                                                  shared.push_back(cur);
                                              } else if (n == "rPh") {
                                                  --phonetic;
                                              } else if (n == "t") {
                                                  inT = false;
                                              }
                                          },
                                          [&](const std::string& t) {
                                              if (inT) cur += t;
                                          }});
        if (!err.empty()) return R::failure(ErrorCode::ParseError, "XLSX: sharedStrings.xml: " + err);
    }

    // The cells of the sheet.
    std::map<std::size_t, SheetRow> rows;  // row number -> cells
    std::size_t rowNumber = 0, nextRow = 1;
    std::size_t colIndex = 0, nextCol = 0;
    std::string type, ref;
    std::string value;
    bool inCell = false, inV = false, inIs = false, inT = false;
    std::string problem;
    auto putCell = [&](std::string text) {
        SheetRow& row = rows[rowNumber];
        row.number = rowNumber;
        if (row.cells.size() <= colIndex) row.cells.resize(colIndex + 1);
        row.cells[colIndex] = std::move(text);
    };
    std::string err = parseXml(
        *sheetXml,
        {[&](const std::string& n, const std::vector<Attr>& a) {
             if (n == "row") {
                 const std::string r = attrOf(a, "r");
                 rowNumber = r.empty() ? nextRow : static_cast<std::size_t>(std::strtoull(r.c_str(), nullptr, 10));
                 if (rowNumber == 0 || rowNumber > kMaxRows) problem = "bad row number '" + r + "'";
                 nextRow = rowNumber + 1;
                 nextCol = 0;
             } else if (n == "c") {
                 inCell = true;
                 type = attrOf(a, "t");
                 ref = attrOf(a, "r");
                 value.clear();
                 if (auto c = columnOfRef(ref)) colIndex = *c;
                 else colIndex = nextCol;
                 nextCol = colIndex + 1;
             } else if (n == "v" && inCell) {
                 inV = true;
             } else if (n == "is" && inCell) {
                 inIs = true;
             } else if (n == "t" && inIs) {
                 inT = true;
             }
         },
         [&](const std::string& n) {
             if (n == "c" && inCell) {
                 inCell = false;
                 std::string text = value;
                 if (type == "s") {
                     const std::size_t idx = static_cast<std::size_t>(std::strtoull(value.c_str(), nullptr, 10));
                     if (value.empty() || idx >= shared.size()) {
                         problem = "cell " + ref + ": shared string " + value + " does not exist";
                         return;
                     }
                     text = shared[idx];
                 } else if (type == "b") {
                     text = value == "1" ? "1" : "0";
                 } else if (type == "e") {
                     problem = "cell " + ref + ": error value " + value;
                     return;
                 }
                 if (!text.empty()) putCell(std::move(text));
             } else if (n == "v") {
                 inV = false;
             } else if (n == "is") {
                 inIs = false;
             } else if (n == "t") {
                 inT = false;
             }
         },
         [&](const std::string& t) {
             if ((inV || inT) && inCell) value += t;
         }});
    if (!err.empty()) return R::failure(ErrorCode::ParseError, "XLSX: " + sheetPath + ": " + err);
    if (!problem.empty()) return R::failure(ErrorCode::ParseError, "XLSX: " + problem);
    std::vector<SheetRow> list;
    for (auto& [n, row] : rows) list.push_back(std::move(row));
    return configurationTableFromSheet(list);
}

}  // namespace bendcore::modeling
