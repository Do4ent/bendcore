// Формат файла документа чертежа ("bendcore-drawing", версия 2, миграция с версии 1) и
// документа спецификации ("bendcore-specification", версия 1). docs/drawing/DRAWING_DOCUMENT.md,
// раздел «Формат файла».

#include "serialization_common.hpp"

#include <nlohmann/json.hpp>

#include <cmath>
#include <cstdint>
#include <fstream>
#include <limits>
#include <sstream>

namespace bendcore::drawing_v2::document {

using nlohmann::json;
using namespace views;

using namespace ser;


// ------------------------------------------------------------------ чертёж

Result<std::string> DrawingDocument::toJson() const {
    json j;
    j["format"] = "bendcore-drawing";
    j["version"] = kFormatVersion;
    // v4: "models" is the list; "model" repeats models[0] for readers of formats 2 and 3.
    j["model"] = linkJson(models_.front());
    j["models"] = json::array();
    for (const ModelLink& link : models_) j["models"].push_back(linkJson(link));
    j["settings"] = {{"lineThickness", settings_.lineThickness},
                     {"projection", enumName(settings_.projection, kProj)},
                     {"viewGap", settings_.viewGap},
                     {"margin", settings_.margin},
                     {"maxScale", scaleJson(settings_.maxScale)},
                     {"reducedAxonometry", settings_.reducedAxonometry},
                     {"textFont", toString(settings_.textFont)}};
    if (settings_.sheetStyle != SheetStyle::Eskd) j["settings"]["sheetStyle"] = enumName(settings_.sheetStyle, kSheetStyles);
    {
        // Групповой чертёж ГОСТ 2.113 — только не по умолчанию (прежние версии файл прочтут).
        const GroupDrawingSettings& g = settings_.group;
        const GroupDrawingSettings def;
        if (g.enabled != def.enabled || g.mass != def.mass || g.material != def.material || !g.headers.empty())
            j["settings"]["group"] = {{"enabled", g.enabled}, {"mass", g.mass}, {"material", g.material}, {"headers", g.headers}};
    }
    // Разметка зон — только включённая (прежние версии файл прочтут).
    if (settings_.specificationMassInNote) j["settings"]["specificationMassInNote"] = true;
    if (settings_.zones.enabled || settings_.zones.fieldLength != kZoneFieldLength)
        j["settings"]["zones"] = {{"enabled", settings_.zones.enabled}, {"fieldLength", settings_.zones.fieldLength}};
    if (const auto& e = settings_.assemblyExplode) {
        j["settings"]["assemblyExplode"] = {{"name", e->name}, {"index", e->index}};
        if (e->progress) j["settings"]["assemblyExplode"]["progress"] = *e->progress;
    }
    json sheets = json::array();
    for (const SheetDef& s : sheets_) {
        json js;
        js["id"] = s.id;
        js["format"] = {{"base", enumName(s.format.base, kFormats)},
                        {"multiplier", s.format.multiplier},
                        {"orientation", enumName(s.format.orientation, kOrient)}};
        js["scale"] = scaleJson(s.scale);
        js["title"] = titleJson(s.title);
        isoTitleJson(js["title"], s.title);
        json vs = json::array();
        for (const ViewDef& v : s.views) {
            vs.push_back(viewToJson(v));
        }
        js["views"] = std::move(vs);
        itemsToJson(s, js);
        sheets.push_back(std::move(js));
    }
    j["sheets"] = std::move(sheets);
    return j.dump(1);
}

Result<DrawingDocument> DrawingDocument::fromJson(std::string_view text, int* loadedVersion) {
    json j = json::parse(text.begin(), text.end(), nullptr, false);
    if (j.is_discarded()) return Error{ErrorCode::ParseError, "drawing: not a JSON document"};
    try {
        if (str(j, "format") != "bendcore-drawing") return Error{ErrorCode::ParseError, "drawing: not a bendcore-drawing file"};
        const json& ver = field(j, "version");
        if (!ver.is_number_integer()) fail("'version' must be an integer");
        const int version = int(integerOf(ver, "version", std::numeric_limits<int>::min(), std::numeric_limits<int>::max()));
        if (version > kFormatVersion)
            return Error{ErrorCode::Unsupported, "drawing: file version " + std::to_string(version) + " is newer than " +
                                                     std::to_string(kFormatVersion)};
        if (version < 1) fail("unknown version " + std::to_string(version));
        if (loadedVersion) *loadedVersion = version;
        DrawingDocument d;
        if (version == 1) {
            // Миграция v1 → v2: модель — строка пути и "modelKind".
            d.models_.front().path = str(j, "model");
            d.models_.front().kind = enumValue(field(j, "modelKind"), kModelKinds, "model kind");
            d.models_.front().resultHash = str(j, "modelHash");
        } else if (version < 4 || !j.contains("models")) {
            // v2, v3 (and a v4 file written without the list): the single "model" object.
            d.models_.front() = linkFrom(field(j, "model"));
        } else {
            // v4: "models" is the list; "model" is its first entry, kept for older readers. When
            // the file has both, "model" is read (and checked) too and stands for models[0], so
            // that a hand edit of the main model is not lost.
            const json& list = j.at("models");
            if (!list.is_array() || list.empty()) fail("'models' must be a non-empty array");
            d.models_.clear();
            for (const json& jl : list) d.models_.push_back(linkFrom(jl));
            if (j.contains("model")) d.models_.front() = linkFrom(j.at("model"));
        }
        if (j.contains("settings")) {
            const json& s = j.at("settings");
            d.settings_.lineThickness = num(s, "lineThickness", 0.5);
            if (s.contains("projection")) d.settings_.projection = enumValue(s.at("projection"), kProj, "projection");
            d.settings_.viewGap = num(s, "viewGap", 30);
            d.settings_.margin = num(s, "margin", 15);
            if (s.contains("maxScale") && !s.at("maxScale").is_null()) d.settings_.maxScale = *scaleFrom(s.at("maxScale"));
            d.settings_.reducedAxonometry = flag(s, "reducedAxonometry", true);
            if (s.contains("textFont")) d.settings_.textFont = textFontFrom(s.at("textFont"));
            if (s.contains("sheetStyle")) d.settings_.sheetStyle = enumValue(s.at("sheetStyle"), kSheetStyles, "sheet style");
            if (s.contains("group")) {
                const json& g = s.at("group");
                if (!g.is_object()) fail("'group' must be an object");
                d.settings_.group.enabled = flag(g, "enabled", false);
                d.settings_.group.mass = flag(g, "mass", true);
                d.settings_.group.material = flag(g, "material", false);
                d.settings_.group.headers = g.value("headers", std::map<std::string, std::string>{});
            }
            d.settings_.specificationMassInNote = flag(s, "specificationMassInNote", false);
            if (s.contains("assemblyExplode")) {
                if (version < 3) fail("the exploded view of the assembly needs format version 3");
                const json& e = s.at("assemblyExplode");
                if (!e.is_object()) fail("'assemblyExplode' must be an object");
                AssemblyExplodeSetting setting;
                setting.name = str(e, "name");
                const int index = integer(e, "index", 0);
                if (index < 0) fail("assemblyExplode: the view index must not be negative");
                setting.index = static_cast<std::uint32_t>(index);
                if (e.contains("progress")) {
                    setting.progress = num(e, "progress", 0.0);
                    if (!(*setting.progress >= 0.0)) fail("assemblyExplode: the progress must not be negative");
                }
                d.settings_.assemblyExplode = std::move(setting);
            }
            if (s.contains("zones")) {
                const json& z = s.at("zones");
                if (!z.is_object()) fail("'zones' must be an object");
                d.settings_.zones.enabled = flag(z, "enabled", false);
                d.settings_.zones.fieldLength = num(z, "fieldLength", kZoneFieldLength);
                if (!(d.settings_.zones.fieldLength >= 25.0 && d.settings_.zones.fieldLength <= 75.0))
                    fail("zones: the field length must be 25..75 mm");
            }
        }
        for (const json& js : field(j, "sheets")) {
            SheetDef s;
            s.id = str(js, "id");
            if (version == 1) {
                s.format = formatFromV1(str(js, "format"));
            } else {
                const json& f = field(js, "format");
                s.format.base = enumValue(field(f, "base"), kFormats, "sheet format");
                s.format.multiplier = integer(f, "multiplier", 1);
                s.format.orientation = enumValue(field(f, "orientation"), kOrient, "orientation");
            }
            if (js.contains("scale")) s.scale = scaleFrom(js.at("scale"));
            if (js.contains("title")) s.title = titleFrom(js.at("title"));
            for (const json& jv : field(js, "views")) {
                s.views.push_back(viewFromJson(jv, version));
            }
            itemsFromJson(js, s, version);
            d.sheets_.push_back(std::move(s));
        }
        if (auto st = d.validate(); !st) return Error{ErrorCode::ParseError, st.error().message};
        return d;
    } catch (const ParseFailure& e) {
        return Error{ErrorCode::ParseError, "drawing: " + e.message};
    } catch (const json::exception& e) {
        return Error{ErrorCode::ParseError, std::string("drawing: ") + e.what()};
    } catch (const std::exception& e) {
        return Error{ErrorCode::ParseError, std::string("drawing: ") + e.what()};
    }
}

Status DrawingDocument::saveFile(const std::string& path) const {
    auto text = toJson();
    if (!text) return text.error();
    auto n = saveToFile(path, text.value());
    if (!n) return n.error();
    return okStatus();
}

Result<DrawingDocument> DrawingDocument::loadFile(const std::string& path, int* loadedVersion) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return Error{ErrorCode::IoError, "drawing: cannot open '" + path + "'"};
    std::ostringstream s;
    s << in.rdbuf();
    return fromJson(s.str(), loadedVersion);
}

// ------------------------------------------------------------------ спецификация

Result<std::string> SpecificationDocument::toJson() const {
    json j;
    j["format"] = "bendcore-specification";
    j["version"] = kFormatVersion;
    j["model"] = linkJson(model_);
    j["title"] = titleJson(title_);
    json sections = json::object();
    for (const auto& [k, v] : settings_.sections) sections[k] = enumName(v, kSpecSections);
    json docs = json::array();
    for (const auto& d : settings_.documents) docs.push_back(specItemJson(d));
    j["settings"] = {{"formats", settings_.formats},
                     {"notes", settings_.notes},
                     {"sections", sections},
                     {"documents", docs},
                     {"addAssemblyDrawing", settings_.addAssemblyDrawing},
                     {"assemblyDrawingFormat", settings_.assemblyDrawingFormat},
                     {"reservePositions", settings_.reservePositions},
                     {"dissolvedAssemblies", settings_.dissolved},
                     {"textFont", toString(settings_.textFont)}};
    if (settings_.massInNote) j["settings"]["massInNote"] = true;
    if (settings_.group.enabled || settings_.group.layout != annotations::GroupSpecLayout::Columns ||
        !settings_.group.columnHeaders.empty())
        j["settings"]["group"] = {{"enabled", settings_.group.enabled},
                                  {"layout", annotations::toString(settings_.group.layout)},
                                  {"columnHeaders", settings_.group.columnHeaders}};
    return j.dump(1);
}

Result<SpecificationDocument> SpecificationDocument::fromJson(std::string_view text) {
    json j = json::parse(text.begin(), text.end(), nullptr, false);
    if (j.is_discarded()) return Error{ErrorCode::ParseError, "specification: not a JSON document"};
    try {
        if (str(j, "format") != "bendcore-specification")
            return Error{ErrorCode::ParseError, "specification: not a bendcore-specification file"};
        const int version = int(integerOf(field(j, "version"), "version", std::numeric_limits<int>::min(), std::numeric_limits<int>::max()));
        if (version > kFormatVersion)
            return Error{ErrorCode::Unsupported, "specification: file version " + std::to_string(version) + " is newer"};
        SpecificationDocument d;
        d.model_ = linkFrom(field(j, "model"));
        if (d.model_.kind != ModelKind::Assembly) fail("a specification references an assembly");
        if (j.contains("title")) d.title_ = titleFrom(j.at("title"));
        const json& s = field(j, "settings");
        d.settings_.formats = s.value("formats", std::map<std::string, std::string>{});
        d.settings_.notes = s.value("notes", std::map<std::string, std::string>{});
        if (s.contains("sections"))
            for (const auto& [k, v] : s.at("sections").items()) d.settings_.sections[k] = enumValue(v, kSpecSections, "section");
        if (s.contains("documents")) {
            for (const json& x : s.at("documents")) {
                annotations::SpecItem it;
                it.format = str(x, "format");
                it.designation = str(x, "designation");
                it.name = str(x, "name");
                it.note = str(x, "note");
                d.settings_.documents.push_back(std::move(it));
            }
        }
        d.settings_.addAssemblyDrawing = flag(s, "addAssemblyDrawing", true);
        d.settings_.assemblyDrawingFormat = str(s, "assemblyDrawingFormat", "А3");
        d.settings_.reservePositions = integer(s, "reservePositions", 0);
        d.settings_.massInNote = flag(s, "massInNote", false);
        d.settings_.dissolved = s.value("dissolvedAssemblies", std::set<std::string>{});
        if (s.contains("textFont")) d.settings_.textFont = textFontFrom(s.at("textFont"));
        if (s.contains("group")) {
            const json& g = s.at("group");
            if (!g.is_object()) fail("'group' must be an object");
            d.settings_.group.enabled = flag(g, "enabled", false);
            const std::string layout = str(g, "layout", "columns");
            if (layout == "columns") d.settings_.group.layout = annotations::GroupSpecLayout::Columns;
            else if (layout == "variableData") d.settings_.group.layout = annotations::GroupSpecLayout::VariableData;
            else fail("unknown group specification layout '" + layout + "'");
            d.settings_.group.columnHeaders = g.value("columnHeaders", std::vector<std::string>{});
        }
        return d;
    } catch (const ParseFailure& e) {
        return Error{ErrorCode::ParseError, "specification: " + e.message};
    } catch (const std::exception& e) {
        return Error{ErrorCode::ParseError, std::string("specification: ") + e.what()};
    }
}

}  // namespace bendcore::drawing_v2::document
