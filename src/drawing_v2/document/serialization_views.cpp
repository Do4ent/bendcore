// Views of a drawing file (docs/drawing/DRAWING_DOCUMENT.md, "File format").

#include "serialization_common.hpp"

namespace bendcore::drawing_v2::document {
using namespace ser;

namespace ser {

json viewToJson(const ViewDef& v) {
    json jv{{"id", v.id},
            {"kind", enumName(v.kind, kViewKinds)},
            {"toward", vec(v.toward)},
            {"right", vec(v.right)},
            {"parent", v.parent},
            {"side", v.side ? json(enumName(*v.side, kSides)) : json(nullptr)},
            {"axonometry", enumName(v.axonometry, kAxo)},
            {"planePoint", vec(v.planePoint)},
            {"sectionKind", enumName(v.sectionKind, kSecKinds)},
            {"markView", v.markView},
            {"detailCenter", pt(v.detailCenter)},
            {"detailRadius", v.detailRadius},
            {"letter", v.letter},
            {"scale", scaleJson(v.scale)},
            {"position", v.position ? pt(*v.position) : json(nullptr)},
            {"hidden", v.hidden},
            {"centerLines", v.centerLines},
            {"threads", v.threads},
            {"welds", v.welds},
            {"gears", v.gears},
            {"autoBalloons", v.autoBalloons},
            {"method", enumName(v.method, kHlr)},
            {"autoMethod", v.autoMethod}};
    // Optional fields: older files do not have them. Only `fasteners` and `springs` are tied to a format version (v6, and a reader of an older version rejects them).
    if (!v.bearings) jv["bearings"] = false;
    if (v.fasteners) jv["fasteners"] = true;  // v6
    if (v.springs) jv["springs"] = true;      // v6
    if (!v.centerSuppressed.empty()) {        // v8 (kFmtManualCenters)
        json cs = json::array();
        for (const modeling::TopoReference& r : v.centerSuppressed) cs.push_back(refJson(r));
        jv["centerSuppressed"] = std::move(cs);
    }
    if (v.rotated) jv["rotated"] = true;
    if (v.flatRotation != 0) jv["flatRotation"] = v.flatRotation;
    if (v.flatFlip) jv["flatFlip"] = true;
    if (!v.bendLines) jv["bendLines"] = false;
    if (v.bearingSymbol == annotations::BearingSymbol::RollingElement) jv["bearingSymbol"] = "rollingElement";
    if (v.hatchMaterial) jv["hatchMaterial"] = toString(*v.hatchMaterial);
    if (v.blackenBelow) jv["blackenBelow"] = *v.blackenBelow;  // v9 (kFmtSectionsStage)
    if (v.ribsUnhatched) jv["ribsUnhatched"] = true;          // v9 (kFmtSectionsStage)
    if (!v.ribFaces.empty()) {                                // v9 (kFmtSectionsStage)
        json rf = json::array();
        for (const modeling::TopoReference& r : v.ribFaces) rf.push_back(refJson(r));
        jv["ribFaces"] = std::move(rf);
    }
    if (v.model != 0) jv["model"] = v.model;  // v4: index into the "models" list (0 is implied)
    if (v.balloonLine != annotations::BalloonLine::Auto) jv["balloonLine"] = annotations::toString(v.balloonLine);
    if (!v.balloonShelves.empty()) {
        json bs = json::array();
        for (const auto& [def, at] : v.balloonShelves) bs.push_back({{"definition", def}, {"at", pt(at)}});
        jv["balloonShelves"] = std::move(bs);
    }
    if (!v.sectionPath.empty()) {  // v9 (kFmtSectionsStage)
        json sp = json::array();
        for (const Point2& p : v.sectionPath) sp.push_back(pt(p));
        jv["sectionPath"] = std::move(sp);
    }
    if (v.sectionFlip) jv["sectionFlip"] = true;  // v9 (kFmtSectionsStage)
    if (v.sectionOverlay) jv["sectionOverlay"] = true;               // v9 (kFmtSectionsStage)
    if (v.sectionRotation != 0.0) jv["sectionRotation"] = v.sectionRotation;  // v9 (kFmtSectionsStage)
    if (v.halfSection) {  // v9 (kFmtSectionsStage)
        json hs = {{"point", vec(v.halfSection->point)}};
        if (v.halfSection->horizontal) hs["horizontal"] = true;
        if (v.halfSection->flip) hs["flip"] = true;
        jv["halfSection"] = std::move(hs);
    }
    if (v.cutaway) {  // v9 (kFmtSectionsStage)
        jv["cutaway"] = {{"point", vec(v.cutaway->point)}, {"a", vec(v.cutaway->a)}, {"b", vec(v.cutaway->b)}};
    }
    if (!v.stepPoints.empty()) {
        json sp = json::array();
        for (const Vec3& p : v.stepPoints) sp.push_back(vec(p));
        jv["stepPoints"] = std::move(sp);
    }
    if (!v.localSections.empty()) {
        json ls = json::array();
        for (const LocalSection& c : v.localSections) {
            json pts = json::array();
            for (const Point2& p : c.boundary.points) pts.push_back(pt(p));
            json lj = {{"points", std::move(pts)}, {"spline", c.boundary.spline}, {"depth", c.depth}};
            if (c.breakStyle == BreakStyle::Zigzag) lj["breakStyle"] = "zigzag";  // v9 (kFmtSectionsStage)
            ls.push_back(std::move(lj));
        }
        jv["localSections"] = std::move(ls);
    }
    if (!v.breaks.empty()) {  // kFmtBrokenViews
        json bs = json::array();
        for (const views::ViewBreak& b : v.breaks) {
            json bj = {{"axis", b.axis == views::BreakAxis::X ? "x" : "y"}, {"from", b.from}, {"to", b.to},
                       {"style", b.style == views::ViewBreakStyle::Straight ? "straight" : b.style == views::ViewBreakStyle::Zigzag ? "zigzag" : "wavy"}};
            if (b.gap) bj["gap"] = *b.gap;
            bs.push_back(std::move(bj));
        }
        jv["breaks"] = std::move(bs);
    }
    if (!v.crop.empty()) {  // kFmtBrokenViews
        json cp = json::array();
        for (const Point2& p : v.crop) cp.push_back(pt(p));
        jv["crop"] = std::move(cp);
    }
    return jv;
}

ViewDef viewFromJson(const json& jv, int version) {
        ViewDef v;
        v.id = str(jv, "id");
        v.kind = enumValue(field(jv, "kind"), kViewKinds, "view kind");
        if (jv.contains("toward")) v.toward = vecFrom(jv.at("toward"));
        if (jv.contains("right")) v.right = vecFrom(jv.at("right"));
        v.parent = str(jv, "parent");
        if (jv.contains("side") && !jv.at("side").is_null()) v.side = enumValue(jv.at("side"), kSides, "side");
        if (jv.contains("axonometry")) v.axonometry = enumValue(jv.at("axonometry"), kAxo, "axonometry");
        if (jv.contains("planePoint")) v.planePoint = vecFrom(jv.at("planePoint"));
        if (jv.contains("sectionKind")) v.sectionKind = enumValue(jv.at("sectionKind"), kSecKinds, "section kind");
        v.markView = str(jv, "markView");
        if (jv.contains("detailCenter")) v.detailCenter = ptFrom(jv.at("detailCenter"));
        v.detailRadius = num(jv, "detailRadius", 0);
        v.letter = str(jv, "letter");
        if (jv.contains("scale")) {
            // v1: масштаб вида — число (масштабный коэффициент).
            if (version == 1 && jv.at("scale").is_number()) {
                const double k = jv.at("scale").get<double>();
                bool found = false;
                for (const ScaleRatio& g : gostScales())
                    if (std::abs(g.value() - k) < 1e-9) v.scale = g, found = true;
                if (!found) fail("v1 view scale is not in the GOST 2.302 series");
            } else {
                v.scale = scaleFrom(jv.at("scale"));
            }
        }
        if (jv.contains("position") && !jv.at("position").is_null()) v.position = ptFrom(jv.at("position"));
        v.hidden = flag(jv, "hidden", true);
        v.centerLines = flag(jv, "centerLines", true);
        v.threads = flag(jv, "threads", true);
        v.welds = flag(jv, "welds", true);
        v.gears = flag(jv, "gears", true);
        v.rotated = flag(jv, "rotated", false);
        v.flatRotation = integer(jv, "flatRotation", 0);
        v.flatFlip = flag(jv, "flatFlip", false);
        v.bendLines = flag(jv, "bendLines", true);
        v.autoBalloons = flag(jv, "autoBalloons", false);
        v.bearings = flag(jv, "bearings", true);
        for (const char* key : {"fasteners", "springs"})
            if (jv.contains(key) && version < 6) fail(std::string("view flag '") + key + "' needs format version 6");
        v.fasteners = flag(jv, "fasteners", false);
        v.springs = flag(jv, "springs", false);
        if (jv.contains("centerSuppressed")) {
            if (version < kFmtManualCenters) fail("hidden centre lines need format version " + std::to_string(kFmtManualCenters));
            if (!jv.at("centerSuppressed").is_array()) fail("centerSuppressed must be an array");
            for (const json& r : jv.at("centerSuppressed")) {
                v.centerSuppressed.push_back(refFrom(r));
                if (v.centerSuppressed.back().kind == modeling::ElementKind::Vertex) fail("centerSuppressed refers to a face or an edge");
            }
        }
        if (jv.contains("bearingSymbol")) {
            const std::string bsym = jv.at("bearingSymbol").is_string() ? jv.at("bearingSymbol").get<std::string>() : "";
            if (bsym == "diagonals") v.bearingSymbol = annotations::BearingSymbol::Diagonals;
            else if (bsym == "rollingElement") v.bearingSymbol = annotations::BearingSymbol::RollingElement;
            else fail("unknown bearing symbol '" + bsym + "'");
        }
        if (jv.contains("balloonLine")) {
            const std::string bl = jv.at("balloonLine").is_string() ? jv.at("balloonLine").get<std::string>() : "";
            bool known = false;
            for (auto l : {annotations::BalloonLine::Auto, annotations::BalloonLine::Right, annotations::BalloonLine::Left,
                           annotations::BalloonLine::Above, annotations::BalloonLine::Below})
                if (bl == annotations::toString(l)) {
                    v.balloonLine = l;
                    known = true;
                }
            if (!known) fail("unknown balloon line '" + bl + "'");
        }
        if (jv.contains("balloonShelves")) {
            const json& bs = jv.at("balloonShelves");
            if (!bs.is_array()) fail("balloonShelves must be an array");
            for (const json& jb : bs) {
                if (!jb.is_object() || !jb.contains("definition") || !jb.at("definition").is_number_unsigned())
                    fail("balloonShelves: definition must be a non-negative integer");
                v.balloonShelves[jb.at("definition").get<std::uint32_t>()] = ptFrom(field(jb, "at"));
            }
        }
        if (jv.contains("method")) v.method = enumValue(jv.at("method"), kHlr, "HLR method");
        v.autoMethod = flag(jv, "autoMethod", false);
        if (jv.contains("hatchMaterial") && !jv.at("hatchMaterial").is_null()) {
            const json& hm = jv.at("hatchMaterial");
            const auto m = hm.is_string() ? hatchMaterialFromString(hm.get<std::string>()) : std::nullopt;
            if (!m) fail("unknown hatch material (metal, nonmetal, wood, glass, concrete, liquid, stone, ceramic, soil)");
            if (isSectionsStageMaterial(*m) && version < kFmtSectionsStage)
                fail("this hatch material needs format version " + std::to_string(kFmtSectionsStage));
            v.hatchMaterial = *m;
        }
        if (jv.contains("blackenBelow") && !jv.at("blackenBelow").is_null()) {
            if (version < kFmtSectionsStage) fail("blackening of narrow sections needs format version " + std::to_string(kFmtSectionsStage));
            v.blackenBelow = num(jv, "blackenBelow", 0.0);
        }
        if (jv.contains("ribsUnhatched")) {
            if (version < kFmtSectionsStage) fail("ribs left unhatched need format version " + std::to_string(kFmtSectionsStage));
            v.ribsUnhatched = flag(jv, "ribsUnhatched", false);
        }
        if (jv.contains("ribFaces")) {
            if (version < kFmtSectionsStage) fail("ribs left unhatched need format version " + std::to_string(kFmtSectionsStage));
            if (!jv.at("ribFaces").is_array()) fail("ribFaces must be an array");
            for (const json& r : jv.at("ribFaces")) {
                v.ribFaces.push_back(refFrom(r));
                if (v.ribFaces.back().kind != modeling::ElementKind::Face) fail("ribFaces refers to a face");
            }
        }
        if (jv.contains("sectionPath")) {
            if (version < kFmtSectionsStage) fail("a broken section needs format version " + std::to_string(kFmtSectionsStage));
            if (!jv.at("sectionPath").is_array()) fail("sectionPath must be an array of [x, y] points");
            for (const json& p : jv.at("sectionPath")) v.sectionPath.push_back(ptFrom(p));
        }
        if (jv.contains("sectionFlip")) {
            if (version < kFmtSectionsStage) fail("a broken section needs format version " + std::to_string(kFmtSectionsStage));
            v.sectionFlip = flag(jv, "sectionFlip", false);
        }
        if (jv.contains("sectionOverlay")) {
            if (version < kFmtSectionsStage) fail("an overlaid section needs format version " + std::to_string(kFmtSectionsStage));
            v.sectionOverlay = flag(jv, "sectionOverlay", false);
        }
        if (jv.contains("sectionRotation")) {
            if (version < kFmtSectionsStage) fail("a turned section needs format version " + std::to_string(kFmtSectionsStage));
            v.sectionRotation = num(jv, "sectionRotation", 0.0);
        }
        if (jv.contains("halfSection")) {
            if (version < kFmtSectionsStage) fail("a half section needs format version " + std::to_string(kFmtSectionsStage));
            const json& jh = jv.at("halfSection");
            if (!jh.is_object()) fail("halfSection must be an object");
            views::HalfSection h;
            h.point = vecFrom(field(jh, "point"));
            h.horizontal = flag(jh, "horizontal", false);
            h.flip = flag(jh, "flip", false);
            v.halfSection = h;
        }
        if (jv.contains("stepPoints")) {
            if (!jv.at("stepPoints").is_array()) fail("stepPoints must be an array");
            for (const json& p : jv.at("stepPoints")) v.stepPoints.push_back(vecFrom(p));
        }
        if (jv.contains("model")) {
            if (version < 4) fail("view 'model' needs format version 4");
            v.model = std::size_t(integerOf(jv.at("model"), "model", 0, 1 << 20));
        }
        if (jv.contains("localSections")) {
            if (!jv.at("localSections").is_array()) fail("localSections must be an array");
            for (const json& jc : jv.at("localSections")) {
                LocalSection c;
                const json& pts = field(jc, "points");
                if (!pts.is_array()) fail("local section points must be an array");
                for (const json& p : pts) c.boundary.points.push_back(ptFrom(p));
                c.boundary.spline = flag(jc, "spline", false);
                c.depth = num(jc, "depth", 0);
                if (jc.contains("breakStyle")) {
                    if (version < kFmtSectionsStage) fail("a local section break style needs format version " + std::to_string(kFmtSectionsStage));
                    const std::string style = jc.at("breakStyle").is_string() ? jc.at("breakStyle").get<std::string>() : std::string();
                    if (style == "zigzag") c.breakStyle = BreakStyle::Zigzag;
                    else if (style == "wavy") c.breakStyle = BreakStyle::Wavy;
                    else fail("breakStyle must be 'wavy' or 'zigzag'");
                }
                v.localSections.push_back(std::move(c));
            }
            if (version < kFmtSectionsStage && v.kind != ViewKind::Base && v.kind != ViewKind::Projected)
                fail("local sections on this kind of view need format version " + std::to_string(kFmtSectionsStage));
        }
        if (jv.contains("cutaway")) {
            if (version < kFmtSectionsStage) fail("a cutaway needs format version " + std::to_string(kFmtSectionsStage));
            const json& jq = jv.at("cutaway");
            if (!jq.is_object()) fail("cutaway must be an object");
            views::Cutaway q;
            q.point = vecFrom(field(jq, "point"));
            q.a = vecFrom(field(jq, "a"));
            q.b = vecFrom(field(jq, "b"));
            v.cutaway = q;
        }
        if (jv.contains("breaks") || jv.contains("crop")) {
            if (version < kFmtBrokenViews) fail("broken views need format version " + std::to_string(kFmtBrokenViews));
        }
        if (jv.contains("breaks")) {
            if (!jv.at("breaks").is_array()) fail("breaks must be an array");
            for (const json& jb : jv.at("breaks")) {
                if (!jb.is_object()) fail("a break must be an object {axis, from, to, style, gap}");
                views::ViewBreak b;
                const json& axis = field(jb, "axis");
                const std::string a = axis.is_string() ? axis.get<std::string>() : std::string();
                if (a == "x") b.axis = views::BreakAxis::X;
                else if (a == "y") b.axis = views::BreakAxis::Y;
                else fail("the axis of a break must be 'x' or 'y'");
                b.from = num(jb, "from", 0.0);
                b.to = num(jb, "to", 0.0);
                if (jb.contains("style")) {
                    const std::string st = jb.at("style").is_string() ? jb.at("style").get<std::string>() : std::string();
                    if (st == "straight") b.style = views::ViewBreakStyle::Straight;
                    else if (st == "wavy") b.style = views::ViewBreakStyle::Wavy;
                    else if (st == "zigzag") b.style = views::ViewBreakStyle::Zigzag;
                    else fail("the style of a break must be 'straight', 'wavy' or 'zigzag'");
                }
                if (jb.contains("gap")) b.gap = num(jb, "gap", 0.0);
                v.breaks.push_back(b);
            }
        }
        if (jv.contains("crop")) {
            if (!jv.at("crop").is_array()) fail("crop must be an array of [x, y] points");
            for (const json& p : jv.at("crop")) v.crop.push_back(ptFrom(p));
        }
    return v;
}

}  // namespace ser

}  // namespace bendcore::drawing_v2::document
