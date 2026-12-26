// Sheet items of a drawing file: dimensions, signs, positions, tables, notes, underlays.

#include "serialization_common.hpp"

namespace bendcore::drawing_v2::document {
using namespace ser;

namespace ser {

void itemsToJson(const SheetDef& s, json& js) {
    json ds = json::array();
    for (const DimensionItem& d : s.dimensions) {
        const auto& def = d.def;
        ds.push_back({{"id", d.id},
                      {"view", d.view},
                      {"type", enumName(def.type, kDimTypes)},
                      {"anchors", anchorsJson(def.anchors)},
                      {"offsetFrom", anchorsJson(def.offsetFrom)},
                      {"offset", def.offset},
                      {"leaderAngleDeg", def.leaderAngleDeg},
                      {"textShift", def.textShift},
                      {"textOverride", def.textOverride ? json(*def.textOverride) : json(nullptr)},
                      {"tolerance", def.tolerance ? json(def.tolerance->label()) : json(nullptr)},
                      {"toleranceDisplay", enumName(def.toleranceDisplay, kTolDisp)},
                      {"prefix", def.prefix},
                      {"suffix", def.suffix},
                      {"decimals", def.decimals},
                      {"lastValue", d.lastValue ? json(*d.lastValue) : json(nullptr)}});
        if (!d.groupLetter.empty()) ds.back()["groupLetter"] = d.groupLetter;
        // Справочный размер и дополнительный угол — только если заданы: файлы без полей
        // читаются как прежде (обычный размер).
        if (def.reference) ds.back()["reference"] = true;
        if (def.supplementary) ds.back()["supplementary"] = true;
        if (!d.measurement.empty()) ds.back()["measurement"] = d.measurement;
        if (!d.group.empty()) {
            ds.back()["group"] = d.group;
            ds.back()["groupMode"] = toString(d.groupMode);
            if (d.groupMode == DimensionGroupMode::Baseline) ds.back()["groupSpacing"] = d.groupSpacing;
        }
    }
    js["dimensions"] = std::move(ds);
    json rs = json::array();
    for (const RoughnessItem& r : s.roughness)
        rs.push_back({{"id", r.id}, {"view", r.view}, {"edge", refJson(r.edge)}, {"at", r.at}, {"spec", roughJson(r.spec)}});
    js["roughness"] = std::move(rs);
    json ts = json::array();
    for (const ToleranceItem& t : s.tolerances)
        ts.push_back({{"id", t.id}, {"view", t.view}, {"edge", refJson(t.edge)}, {"at", t.at},
                      {"characteristic", enumName(t.frame.characteristic, kGeomChars)},
                      {"tolerance", t.frame.tolerance}, {"diameterZone", t.frame.diameterZone},
                      {"datums", t.frame.datums}});
    js["tolerances"] = std::move(ts);
    json dms = json::array();
    for (const DatumItem& dm : s.datums)
        dms.push_back({{"id", dm.id}, {"view", dm.view}, {"edge", refJson(dm.edge)}, {"at", dm.at}, {"letter", dm.letter}});
    js["datums"] = std::move(dms);
    if (!s.balloons.empty()) {
        json bs = json::array();
        for (const BalloonItem& b : s.balloons)
        {
            json jb = {{"id", b.id}, {"view", b.view}, {"edge", refJson(b.edge)}, {"at", b.at ? pt(*b.at) : json(nullptr)}};
            if (b.arranged) jb["arranged"] = true;
            bs.push_back(std::move(jb));
        }
        js["balloons"] = std::move(bs);
    }
    if (!s.threadNotes.empty()) {
        json tn = json::array();
        for (const ThreadNoteItem& t : s.threadNotes)
            tn.push_back({{"id", t.id}, {"view", t.view}, {"face", refJson(t.face)}, {"offset", t.def.offset},
                          {"toleranceField", t.def.toleranceField}, {"leaderAngleDeg", t.def.leaderAngleDeg},
                          {"textShift", t.def.textShift}});
        for (std::size_t i = 0; i < s.threadNotes.size(); ++i)
            if (s.threadNotes[i].def.leader) {
                tn[i]["leader"] = true;
                tn[i]["leaderLength"] = s.threadNotes[i].def.leaderLength;
            }
        js["threadNotes"] = std::move(tn);
    }
    if (s.gearTable)
        js["gearTable"] = {{"gear", s.gearTable->gear},
                           {"accuracy", s.gearTable->accuracy},
                           {"matingTeeth", s.gearTable->matingTeeth},
                           {"matingDesignation", s.gearTable->matingDesignation},
                           {"centerDistance", s.gearTable->centerDistance},
                           {"commonNormal", s.gearTable->commonNormal}};
    // Таблица гибов развёртки и таблицы отверстий — необязательные поля (версия формата не меняется).
    if (s.bendTable) js["bendTable"] = {{"view", s.bendTable->view}};
    if (!s.holeTables.empty()) {
        json hs = json::array();
        for (const annotations::HoleTableDef& h : s.holeTables) {
            json jh = {{"id", h.id}, {"view", h.view}, {"marking", enumName(h.marking, kHoleMarkings)},
                       {"threadTolerance", h.threadTolerance}, {"decimals", h.decimals}, {"marks", h.marks}};
            if (h.face) jh["face"] = refJson(*h.face);
            if (h.origin) jh["origin"] = anchorsJson({*h.origin});
            if (h.originShift.x != 0.0 || h.originShift.y != 0.0) jh["originShift"] = pt(h.originShift);
            hs.push_back(std::move(jh));
        }
        js["holeTables"] = std::move(hs);
    }
    js["roughnessRemainder"] = s.roughnessRemainder ? roughJson(*s.roughnessRemainder) : json(nullptr);
    js["technicalRequirements"] = s.technicalRequirements;
    js["partsList"] = s.partsList;
    if (!s.underlays.empty()) {
        json us = json::array();
        for (const UnderlayItem& u : s.underlays) us.push_back(underlayJson(u));
        js["underlays"] = std::move(us);
    }
}

void itemsFromJson(const json& js, SheetDef& s, int version) {
        if (js.contains("dimensions")) {
            for (const json& jd : js.at("dimensions")) {
                DimensionItem di;
                di.id = str(jd, "id");
                di.view = str(jd, "view");
                auto& def = di.def;
                def.type = enumValue(field(jd, "type"), kDimTypes, "dimension type");
                def.anchors = anchorsFrom(field(jd, "anchors"), version);
                if (jd.contains("offsetFrom")) def.offsetFrom = anchorsFrom(jd.at("offsetFrom"), version);
                def.offset = num(jd, "offset", 10);
                def.leaderAngleDeg = num(jd, "leaderAngleDeg", 45);
                def.textShift = num(jd, "textShift", 0);
                if (jd.contains("textOverride") && !jd.at("textOverride").is_null())
                    def.textOverride = jd.at("textOverride").get<std::string>();
                if (jd.contains("tolerance") && !jd.at("tolerance").is_null()) {
                    auto t = annotations::parseToleranceClass(jd.at("tolerance").get<std::string>());
                    if (!t) fail(t.error().message);
                    def.tolerance = t.value();
                }
                if (jd.contains("toleranceDisplay"))
                    def.toleranceDisplay = enumValue(jd.at("toleranceDisplay"), kTolDisp, "tolerance display");
                def.prefix = str(jd, "prefix");
                def.suffix = str(jd, "suffix");
                def.decimals = integer(jd, "decimals", 2);
                if (jd.contains("lastValue") && !jd.at("lastValue").is_null()) di.lastValue = jd.at("lastValue").get<double>();
                di.groupLetter = str(jd, "groupLetter");
                def.reference = flag(jd, "reference", false);
                def.supplementary = flag(jd, "supplementary", false);
                di.measurement = str(jd, "measurement");
                if (def.reference && def.tolerance) fail("dimension '" + di.id + "': a reference dimension has no tolerance");
                if (def.supplementary && def.type != annotations::DimensionType::Angle)
                    fail("dimension '" + di.id + "': only an angle can be supplementary");
                di.group = str(jd, "group");
                if (!di.group.empty()) {
                    const std::string mode = str(jd, "groupMode");
                    if (mode == "baseline") di.groupMode = DimensionGroupMode::Baseline;
                    else if (mode == "chain" || mode.empty()) di.groupMode = DimensionGroupMode::Chain;
                    else fail("unknown dimension group mode '" + mode + "'");
                    di.groupSpacing = num(jd, "groupSpacing", 7.0);
                    if (!(di.groupSpacing >= 7.0 - 1e-9)) fail("dimension group spacing must be at least 7 mm (GOST 2.307)");
                }
                s.dimensions.push_back(std::move(di));
            }
        }
        if (js.contains("roughness")) {
            for (const json& jr : js.at("roughness")) {
                RoughnessItem r;
                r.id = str(jr, "id");
                r.view = str(jr, "view");
                if (version == 1) {
                    r.edge.name = str(jr, "edge");
                    r.edge.kind = modeling::ElementKind::Edge;
                } else {
                    r.edge = refFrom(field(jr, "edge"));
                }
                r.at = num(jr, "at", 0.5);
                r.spec = roughFrom(field(jr, "spec"));
                s.roughness.push_back(std::move(r));
            }
        }
        // Допуски формы и базы (необязательны: файлы версии 2 без них читаются).
        if (js.contains("tolerances")) {
            for (const json& jt : js.at("tolerances")) {
                ToleranceItem t;
                t.id = str(jt, "id");
                t.view = str(jt, "view");
                t.edge = refFrom(field(jt, "edge"));
                t.at = num(jt, "at", 0.5);
                t.frame.characteristic = enumValue(field(jt, "characteristic"), kGeomChars, "geometric characteristic");
                t.frame.tolerance = str(jt, "tolerance");
                t.frame.diameterZone = flag(jt, "diameterZone", false);
                if (jt.contains("datums")) t.frame.datums = jt.at("datums").get<std::vector<std::string>>();
                s.tolerances.push_back(std::move(t));
            }
        }
        if (js.contains("datums")) {
            for (const json& jdm : js.at("datums")) {
                DatumItem dm;
                dm.id = str(jdm, "id");
                dm.view = str(jdm, "view");
                dm.edge = refFrom(field(jdm, "edge"));
                dm.at = num(jdm, "at", 0.5);
                dm.letter = str(jdm, "letter");
                s.datums.push_back(std::move(dm));
            }
        }
        if (js.contains("balloons")) {
            for (const json& jb : js.at("balloons")) {
                BalloonItem b;
                b.id = str(jb, "id");
                b.view = str(jb, "view");
                b.edge = refFrom(field(jb, "edge"));
                if (jb.contains("at") && !jb.at("at").is_null()) b.at = ptFrom(jb.at("at"));
                b.arranged = flag(jb, "arranged", false);
                s.balloons.push_back(std::move(b));
            }
        }
        if (js.contains("threadNotes")) {
            for (const json& jt : js.at("threadNotes")) {
                ThreadNoteItem t;
                t.id = str(jt, "id");
                t.view = str(jt, "view");
                t.face = refFrom(field(jt, "face"));
                t.def.offset = num(jt, "offset", 10.0);
                if (jt.contains("toleranceField")) t.def.toleranceField = str(jt, "toleranceField");
                t.def.leaderAngleDeg = num(jt, "leaderAngleDeg", 45.0);
                t.def.textShift = num(jt, "textShift", 0.0);
                t.def.leader = flag(jt, "leader", false);
                t.def.leaderLength = num(jt, "leaderLength", 12.0);
                s.threadNotes.push_back(std::move(t));
            }
        }
        if (js.contains("gearTable") && !js.at("gearTable").is_null()) {
            const json& jg = js.at("gearTable");
            annotations::GearTableDef g;
            const int index = integer(jg, "gear", 0);
            if (index < 0) fail("'gear' must be a non-negative integer");
            g.gear = static_cast<std::size_t>(index);
            if (jg.contains("accuracy")) g.accuracy = str(jg, "accuracy");
            g.matingTeeth = integer(jg, "matingTeeth", 0);
            if (jg.contains("matingDesignation")) g.matingDesignation = str(jg, "matingDesignation");
            g.centerDistance = num(jg, "centerDistance", 0.0);
            g.commonNormal = flag(jg, "commonNormal", true);
            s.gearTable = std::move(g);
        }
        if (js.contains("bendTable") && !js.at("bendTable").is_null()) s.bendTable = BendTableDef{str(js.at("bendTable"), "view")};
        if (js.contains("holeTables")) {
            for (const json& jh : js.at("holeTables")) {
                annotations::HoleTableDef h;
                h.id = str(jh, "id");
                h.view = str(jh, "view");
                if (jh.contains("marking")) h.marking = enumValue(jh.at("marking"), kHoleMarkings, "hole marking");
                if (jh.contains("face") && !jh.at("face").is_null()) h.face = refFrom(jh.at("face"));
                if (jh.contains("origin") && !jh.at("origin").is_null()) {
                    auto as = anchorsFrom(jh.at("origin"), version);
                    if (as.size() != 1) fail("hole table origin must be a single anchor");
                    h.origin = as.front();
                }
                if (jh.contains("originShift")) h.originShift = ptFrom(jh.at("originShift"));
                if (jh.contains("threadTolerance")) h.threadTolerance = str(jh, "threadTolerance");
                h.decimals = integer(jh, "decimals", 2);
                h.marks = flag(jh, "marks", true);
                s.holeTables.push_back(std::move(h));
            }
        }
        if (js.contains("roughnessRemainder") && !js.at("roughnessRemainder").is_null())
            s.roughnessRemainder = roughFrom(js.at("roughnessRemainder"));
        if (js.contains("technicalRequirements"))
            s.technicalRequirements = js.at("technicalRequirements").get<std::vector<std::string>>();
        s.partsList = flag(js, "partsList", false);
        if (js.contains("underlays"))
            for (const json& ju : js.at("underlays")) s.underlays.push_back(underlayFrom(ju));
}

}  // namespace ser

}  // namespace bendcore::drawing_v2::document
