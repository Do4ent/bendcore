// Drawing WebAssembly module: description (docs/ui/DRAWING_UI.md).

#include "drawing_internal.hpp"

namespace dw {

json tableJson(const an::TableSpec& t) {
    return {{"caption", t.caption}, {"header", t.header}, {"rows", t.rows}};
}

json viewDefJson(const dd::ViewDef& v) {
    json j = {{"id", v.id},
              {"kind", enumName(v.kind, kViewKinds)},
              {"parent", v.parent},
              {"side", v.side ? json(enumName(*v.side, kSides)) : json(nullptr)},
              {"toward", vec3Json(v.toward)},
              {"right", vec3Json(v.right)},
              {"scale", scaleJson(v.scale)},
              {"position", v.position ? pointJson(*v.position) : json(nullptr)},
              {"hidden", v.hidden},
              {"centerLines", v.centerLines},
              {"welds", v.welds},
              {"autoBalloons", v.autoBalloons},
              {"balloonLine", an::toString(v.balloonLine)},
              {"bearings", v.bearings},
              {"fasteners", v.fasteners},
              {"springs", v.springs},
              {"bearingSymbol", v.bearingSymbol == an::BearingSymbol::RollingElement ? "rollingElement" : "diagonals"},
              {"hatchMaterial", v.hatchMaterial ? json(vw::toString(*v.hatchMaterial)) : json(nullptr)},
              {"blackenBelow", v.blackenBelow ? json(*v.blackenBelow) : json(nullptr)},
              {"centerSuppressed", v.centerSuppressed.size()},
              {"ribsUnhatched", v.ribsUnhatched},
              {"ribFaces", v.ribFaces.size()}};
    if (v.kind == dd::ViewKind::Axonometric) j["axonometry"] = enumName(v.axonometry, kAxo);
    if (v.kind == dd::ViewKind::Section) {
        j["planePoint"] = vec3Json(v.planePoint);
        j["sectionKind"] = enumName(v.sectionKind, kSecKinds);
        j["markView"] = v.markView;
        json sp = json::array();
        for (const vw::Vec3& p : v.stepPoints) sp.push_back(vec3Json(p));
        j["stepPoints"] = sp;
        json path = json::array();
        for (const dv::Point2& p : v.sectionPath) path.push_back(pointJson(p));
        j["sectionPath"] = path;
        j["sectionFlip"] = v.sectionFlip;
        j["sectionOverlay"] = v.sectionOverlay;
        j["sectionRotation"] = v.sectionRotation;
    }
    // A1e (format v9): half view and half section; null when the view is whole.
    if (v.halfSection)
        j["halfSection"] = {{"point", vec3Json(v.halfSection->point)}, {"horizontal", v.halfSection->horizontal}, {"flip", v.halfSection->flip}};
    else
        j["halfSection"] = nullptr;
    // A1f (format v9): cutaway of a quarter; null when there is none.
    if (v.cutaway)
        j["cutaway"] = {{"point", vec3Json(v.cutaway->point)}, {"a", vec3Json(v.cutaway->a)}, {"b", vec3Json(v.cutaway->b)}};
    else
        j["cutaway"] = nullptr;
    json ls = json::array();
    for (const vw::LocalSection& c : v.localSections) {
        json pts = json::array();
        for (const dv::Point2& p : c.boundary.points) pts.push_back(pointJson(p));
        ls.push_back({{"points", pts}, {"spline", c.boundary.spline}, {"depth", c.depth},
                      {"breakStyle", c.breakStyle == vw::BreakStyle::Zigzag ? "zigzag" : "wavy"}});
    }
    j["localSections"] = ls;
    // W2-3 (kFmtBrokenViews): breaks and the crop contour; empty arrays when there are none.
    json breaks = json::array();
    for (const vw::ViewBreak& b : v.breaks)
        breaks.push_back({{"axis", b.axis == vw::BreakAxis::X ? "x" : "y"},
                          {"from", b.from},
                          {"to", b.to},
                          {"style", b.style == vw::ViewBreakStyle::Straight ? "straight" : b.style == vw::ViewBreakStyle::Zigzag ? "zigzag" : "wavy"},
                          {"gap", b.gapMm()}});
    j["breaks"] = std::move(breaks);
    json crop = json::array();
    for (const dv::Point2& p : v.crop) crop.push_back(pointJson(p));
    j["crop"] = std::move(crop);
    if (v.kind == dd::ViewKind::Detail) {
        j["detailCenter"] = pointJson(v.detailCenter);
        j["detailRadius"] = v.detailRadius;
    }
    if (v.kind == dd::ViewKind::Auxiliary) j["rotated"] = v.rotated;
    if (v.kind == dd::ViewKind::Flat) {
        j["flatRotation"] = v.flatRotation;
        j["flatFlip"] = v.flatFlip;
        j["bendLines"] = v.bendLines;
    }
    return j;
}

bool inGroup(const dd::ViewDef& v) { return v.kind == dd::ViewKind::Base || v.side.has_value(); }

std::string plainLabel(const std::string& label) {
    std::uint64_t serial = 0;
    return splitStepLabel(label, serial);
}

json historyJson(const Session& s) {
    return {{"canUndo", s.history.canUndo()}, {"canRedo", s.history.canRedo()},
            {"undoLabel", plainLabel(s.history.undoLabel())}, {"redoLabel", plainLabel(s.history.redoLabel())},
            {"undoDepth", s.history.undoDepth()}, {"redoDepth", s.history.redoDepth()}};
}

// Group drawing (GOST 2.113): settings and, after an update in group mode, the table of
// configurations (columns with their keys, rows, lettered dimensions).
json groupJson(const Session& s) {
    const dd::GroupDrawingSettings& g = s.doc.settings().group;
    json out = {{"enabled", g.enabled}, {"mass", g.mass}, {"material", g.material}, {"headers", g.headers},
                {"available", s.kind == dd::ModelKind::Part}, {"configurations", 0}, {"table", nullptr}};
    if (s.kind == dd::ModelKind::Part) out["configurations"] = s.part->configurationTable().rows.size();
    if (const dd::GroupDrawingResult* r = s.doc.groupDrawing()) {
        json columns = json::array();
        for (const dd::GroupColumn& c : r->columns)
            columns.push_back({{"key", c.key}, {"header", c.header}, {"defaultHeader", c.defaultHeader}});
        json dims = json::array();
        for (const dd::GroupDimension& d : r->dimensions) {
            json values = json::array();
            for (const auto& v : d.values) values.push_back(v ? json(*v) : json(nullptr));
            dims.push_back({{"sheet", d.sheet}, {"id", d.id}, {"letter", d.letter}, {"values", values}, {"texts", d.texts}});
        }
        out["table"] = {{"designations", r->designations}, {"baseDesignation", r->baseDesignation}, {"columns", columns},
                        {"rows", r->table.rows}, {"dimensions", dims}};
    }
    return out;
}

json describe(Session& s) {
    json sheets = json::array();
    const auto& computed = s.doc.computedSheets();
    for (std::size_t si = 0; si < s.doc.sheets().size(); ++si) {
        const dd::SheetDef& sd = s.doc.sheets()[si];
        const dd::ComputedSheet* cs = si < computed.size() ? &computed[si] : nullptr;
        json views = json::array();
        for (std::size_t vi = 0; vi < sd.views.size(); ++vi) {
            json v = viewDefJson(sd.views[vi]);
            v["inGroup"] = inGroup(sd.views[vi]);
            if (cs && vi < cs->views.size()) {
                const dd::ComputedView& cv = cs->views[vi];
                v["computedScale"] = scaleJson(cv.scale);
                v["label"] = cv.label;
                const vw::Box2 b = cv.sheetView.sheetBounds();
                v["bounds"] = {{"minX", b.minX}, {"minY", b.minY}, {"maxX", b.maxX}, {"maxY", b.maxY}};
                v["fromCache"] = cv.fromCache;
                if (cv.section) {
                    // Material symbols of the section figures (GOST 2.306), by part or set by hand.
                    std::set<std::string> used;
                    for (std::size_t ri = 0; ri < cv.section->regions.size(); ++ri) {
                        const int owner = ri < cv.section->regionOwner.size() ? cv.section->regionOwner[ri] : 0;
                        used.insert(vw::toString(owner >= 0 && std::size_t(owner) < cv.ownerMaterials.size()
                                                     ? cv.ownerMaterials[std::size_t(owner)]
                                                     : vw::HatchMaterial::Metal));
                    }
                    v["hatchMaterialsShown"] = used;
                    // Format v9: the whole figure and the hatched part (ribs and thin walls left unhatched are taken off), mm2 of the model.
                    v["sectionAreaMm2"] = cv.section->sectionArea;
                    v["hatchedAreaMm2"] = cv.hatchedAreaMm2();
                }
                // Designation letter of a section, a detail and an auxiliary view (an overlaid section has none).
                if (!cv.letter.empty()) v["letter"] = cv.letter;
                if (cv.kind == dd::ViewKind::Auxiliary) {
                    v["rotationDeg"] = cv.rotationDeg;
                    if (cv.arrow)
                        v["arrow"] = {{"tip", pointJson(cv.arrow->tip)}, {"tail", pointJson(cv.arrow->shaft.a)},
                                      {"direction", pointJson(cv.arrow->direction)}, {"letterPosition", pointJson(cv.arrow->letterPos)}};
                }
            }
            views.push_back(std::move(v));
        }
        json dims = json::array();
        for (std::size_t di = 0; di < sd.dimensions.size(); ++di) {
            const dd::DimensionItem& d = sd.dimensions[di];
            json j = {{"id", d.id},
                      {"view", d.view},
                      {"type", enumName(d.def.type, kDimTypes)},
                      {"offset", d.def.offset},
                      {"tolerance", d.def.tolerance ? json(d.def.tolerance->label()) : json(nullptr)},
                      {"toleranceDisplay", enumName(d.def.toleranceDisplay, kTolDisp)},
                      {"textOverride", d.def.textOverride ? json(*d.def.textOverride) : json(nullptr)},
                      {"decimals", d.def.decimals},
                      {"lastValue", d.lastValue ? json(*d.lastValue) : json(nullptr)},
                      {"group", d.group.empty() ? json(nullptr) : json(d.group)},
                      {"groupLetter", d.groupLetter},
                      // Reference dimension (GOST 2.307 «*», ISO 129-1 parentheses) and its source measurement.
                      {"reference", d.def.reference},
                      {"supplementary", d.def.supplementary},
                      {"measurement", d.measurement.empty() ? json(nullptr) : json(d.measurement)}};
            // The element of the model the dimension was made from (format v8), listed only when set.
            if (!d.source.empty()) j["source"] = {{"kind", d.source.kind}, {"nodeId", d.source.nodeId}, {"key", d.source.key}};
            // Level-2 fields (format v5), listed only when set.
            if (d.def.half) j["half"] = true;
            if (!d.def.prefix.empty()) j["prefix"] = d.def.prefix;  // W2-4: the diameter sign of a half dimension
            if (d.def.circleMode != an::CircleDistanceMode::Centers) j["circleMode"] = enumName(d.def.circleMode, kCircleModes);
            if (d.def.arrows != an::ArrowPlacement::Auto) j["arrows"] = enumName(d.def.arrows, kArrowPlacements);
            if (d.def.textPlacement != an::TextPlacement::Auto) j["textPlacement"] = enumName(d.def.textPlacement, kTextPlacements);
            if (d.def.ordinateY) j["ordinateY"] = true;
            if (d.def.notation != an::DimensionNotation::None) j["notation"] = enumName(d.def.notation, kNotations);
            if (!d.group.empty()) {
                j["groupMode"] = dd::toString(d.groupMode);
                j["groupSpacing"] = d.groupSpacing;
            }
            if (cs && di < cs->dimensions.size()) {
                const an::DimensionResult& r = cs->dimensions[di];
                j["state"] = r.state == an::DimensionState::Ok ? "ok" : "dangling";
                j["value"] = r.value;
                j["text"] = r.text;
                j["reason"] = r.reason;
                if (!r.geometry.labels.empty()) j["labelPosition"] = pointJson(r.geometry.labels.front().position);
                // Размерная линия (первый отрезок) — для проверки цепочки и шага от базы.
                if (!r.geometry.dimensionLines.empty())
                    j["dimensionLine"] = json::array({pointJson(r.geometry.dimensionLines.front().a), pointJson(r.geometry.dimensionLines.front().b)});
            }
            dims.push_back(std::move(j));
        }
        auto symbolState = [&](const std::vector<std::optional<an::SymbolGeometry>>* list, std::size_t i) -> json {
            if (!cs || i >= list->size()) return nullptr;
            return (*list)[i] ? "ok" : "dangling";
        };
        json rough = json::array();
        for (std::size_t i = 0; i < sd.roughness.size(); ++i) {
            const auto& r = sd.roughness[i];
            rough.push_back({{"id", r.id}, {"view", r.view}, {"at", r.at}, {"spec", roughJson(r.spec)},
                             {"state", symbolState(cs ? &cs->roughness : nullptr, i)}});
        }
        json tols = json::array();
        for (std::size_t i = 0; i < sd.tolerances.size(); ++i) {
            const auto& t = sd.tolerances[i];
            tols.push_back({{"id", t.id}, {"view", t.view}, {"at", t.at},
                            {"characteristic", enumName(t.frame.characteristic, kGeomChars)},
                            {"tolerance", t.frame.tolerance}, {"diameterZone", t.frame.diameterZone},
                            {"datums", t.frame.datums}, {"state", symbolState(cs ? &cs->tolerances : nullptr, i)}});
        }
        json datums = json::array();
        for (std::size_t i = 0; i < sd.datums.size(); ++i) {
            const auto& d = sd.datums[i];
            datums.push_back({{"id", d.id}, {"view", d.view}, {"at", d.at}, {"letter", d.letter},
                              {"state", symbolState(cs ? &cs->datums : nullptr, i)}});
        }
        // Every position shown on the sheet: automatic ones of the views (id null) and the manual
        // ones (id of the BalloonItem), with the number from the specification.
        json balloons = json::array();
        if (cs)
            for (std::size_t i = 0; i < cs->balloons.size(); ++i) {
                const an::Balloon& b = cs->balloons[i];
                balloons.push_back({{"id", nullptr},
                                    {"view", i < cs->balloonViews.size() ? json(cs->balloonViews[i]) : json(nullptr)},
                                    {"moved", i < cs->balloonMoved.size() && cs->balloonMoved[i]},
                                    {"definition", b.definition},
                                    {"text", b.text},
                                    {"at", pointJson(b.at)},
                                    {"target", pointJson(b.target)}});
            }
        json positions = json::array();
        for (std::size_t i = 0; i < sd.balloons.size(); ++i) {
            const auto& b = sd.balloons[i];
            json p = {{"id", b.id}, {"view", b.view}, {"at", b.at ? pointJson(*b.at) : json(nullptr)}, {"arranged", b.arranged}, {"state", nullptr}};
            if (cs && i < cs->manualBalloons.size()) {
                const auto& c = cs->manualBalloons[i];
                p["state"] = c ? "ok" : "dangling";
                if (c) {
                    p["definition"] = c->definition;
                    p["text"] = c->text;
                    p["target"] = pointJson(c->target);
                    p["shelf"] = pointJson(c->at);
                    balloons.push_back({{"id", b.id}, {"view", b.view}, {"definition", c->definition}, {"text", c->text}, {"at", pointJson(c->at)}, {"target", pointJson(c->target)}});
                }
            }
            positions.push_back(std::move(p));
        }
        json threadNotes = json::array();
        for (std::size_t i = 0; i < sd.threadNotes.size(); ++i) {
            const auto& t = sd.threadNotes[i];
            json tj = {{"id", t.id}, {"view", t.view}, {"toleranceField", t.def.toleranceField}, {"offset", t.def.offset},
                       {"leaderAngle", t.def.leaderAngleDeg}, {"leader", t.def.leader}, {"leaderLength", t.def.leaderLength}, {"state", nullptr}};
            if (cs && i < cs->threadNotes.size()) {
                const an::DimensionResult& r = cs->threadNotes[i];
                tj["state"] = r.state == an::DimensionState::Ok ? "ok" : "dangling";
                tj["text"] = r.text;
                tj["reason"] = r.reason;
                if (!r.geometry.labels.empty()) tj["labelPosition"] = pointJson(r.geometry.labels.front().position);
            }
            threadNotes.push_back(std::move(tj));
        }
        json bendTable = nullptr, holeTables = json::array();
        if (sd.bendTable) {
            bendTable = {{"view", sd.bendTable->view}, {"state", nullptr}};
            if (cs && cs->bendTable) {
                bendTable["state"] = "ok";
                bendTable["table"] = tableJson(*cs->bendTable);
            } else if (cs) {
                bendTable["state"] = "dangling";
            }
        }
        for (std::size_t i = 0; i < sd.holeTables.size(); ++i) {
            const an::HoleTableDef& h = sd.holeTables[i];
            json hj = {{"id", h.id}, {"view", h.view}, {"marking", enumName(h.marking, kHoleMarkings)}, {"marks", h.marks},
                       {"decimals", h.decimals}, {"threadTolerance", h.threadTolerance}, {"originShift", pointJson(h.originShift)},
                       {"hasFace", h.face.has_value()}, {"hasOrigin", h.origin.has_value()}, {"state", nullptr}};
            if (cs && i < cs->holeTables.size()) {
                hj["state"] = cs->holeTables[i] ? "ok" : "dangling";
                if (cs->holeTables[i]) {
                    hj["table"] = tableJson(cs->holeTables[i]->spec);
                    hj["count"] = cs->holeTables[i]->holes.size();
                    hj["origin"] = pointJson(cs->holeTables[i]->origin);
                }
            }
            holeTables.push_back(std::move(hj));
        }
        json coordinateTables = json::array(), holeNotes = json::array();
        for (std::size_t i = 0; i < sd.coordinateTables.size(); ++i) {
            const dd::CoordinateTableItem& c = sd.coordinateTables[i];
            json cj = {{"id", c.id}, {"view", c.view}, {"caption", c.def.caption}, {"decimals", c.def.decimals},
                       {"count", c.def.points.size()}, {"state", nullptr}};
            if (cs && i < cs->coordinateTables.size()) {
                cj["state"] = cs->coordinateTables[i] ? "ok" : "dangling";
                if (cs->coordinateTables[i]) {
                    cj["table"] = tableJson(cs->coordinateTables[i]->spec);
                    cj["origin"] = pointJson(cs->coordinateTables[i]->origin);
                }
            }
            coordinateTables.push_back(std::move(cj));
        }
        for (std::size_t i = 0; i < sd.holeNotes.size(); ++i) {
            const dd::HoleNotesItem& n = sd.holeNotes[i];
            json nj = {{"id", n.id}, {"view", n.view}, {"decimals", n.decimals}, {"threadTolerance", n.threadTolerance},
                       {"hasFace", n.face.has_value()}, {"state", nullptr}};
            if (cs && i < cs->holeNotes.size()) {
                nj["state"] = cs->holeNotes[i] ? "ok" : "dangling";
                if (cs->holeNotes[i]) {
                    json texts = json::array();
                    for (const an::SimplifiedHoleNote& note : an::simplifiedHoleNotes(*cs->holeNotes[i])) texts.push_back(note.text);
                    nj["notes"] = std::move(texts);
                }
            }
            holeNotes.push_back(std::move(nj));
        }
        // Manual centre lines and area hatching (v7): the state and, for the free ones, the points of the sheet that the editor drags.
        json centerItems = json::array(), areaHatches = json::array();
        for (std::size_t i = 0; i < sd.centerItems.size(); ++i) {
            const dd::CenterItem& c = sd.centerItems[i];
            json cj = {{"id", c.id}, {"view", c.view}, {"kind", dd::toString(c.kind)},
                       {"layer", c.layer}, {"radius", c.radiusOverride ? json(*c.radiusOverride) : json(nullptr)}, {"state", nullptr}};
            if (cs && i < cs->centerItems.size()) cj["state"] = cs->centerItems[i] ? "ok" : "dangling";
            if (c.kind == dd::CenterKind::Free && cs) {
                const auto it = std::find_if(cs->views.begin(), cs->views.end(), [&](const dd::ComputedView& v) { return v.id == c.view; });
                if (it != cs->views.end()) {
                    json pts = json::array();
                    for (const dv::Point2& p : c.free) pts.push_back(pointJson(it->sheetView.toSheet(p)));
                    cj["points"] = std::move(pts);
                }
            }
            centerItems.push_back(std::move(cj));
        }
        for (std::size_t i = 0; i < sd.areaHatches.size(); ++i) {
            const dd::AreaHatchItem& h = sd.areaHatches[i];
            json hj = {{"id", h.id}, {"view", h.view}, {"angle", h.angleDeg}, {"free", !h.seed},
                       {"spacing", h.spacing ? json(*h.spacing) : json(nullptr)},
                       {"shift", h.shift ? json(*h.shift) : json(nullptr)},
                       {"material", h.material ? json(vw::toString(*h.material)) : json(nullptr)}, {"layer", h.layer}, {"state", nullptr}};
            if (cs && i < cs->areaHatches.size()) {
                hj["state"] = cs->areaHatches[i] ? "ok" : "dangling";
                if (cs->areaHatches[i]) {
                    hj["area"] = cs->areaHatches[i]->areaMm2;
                    hj["usedSpacing"] = cs->areaHatches[i]->spacingMm;
                }
            }
            if (!h.seed && cs) {
                const auto it = std::find_if(cs->views.begin(), cs->views.end(), [&](const dd::ComputedView& v) { return v.id == h.view; });
                if (it != cs->views.end()) {
                    json pts = json::array();
                    for (const dv::Point2& p : h.loop) pts.push_back(pointJson(it->sheetView.toSheet(p)));
                    hj["points"] = std::move(pts);
                }
            }
            areaHatches.push_back(std::move(hj));
        }
        // Free geometry of the sheet (v10): the state, the points on the sheet (mm, resolved; the editor drags the free ones) and which of
        // them follow the model.
        json sheetShapes = json::array();
        for (std::size_t i = 0; i < sd.sheetShapes.size(); ++i) {
            const dd::SheetShapeItem& h = sd.sheetShapes[i];
            json anchored = json::array();
            for (const dd::ShapePoint& p : h.points) anchored.push_back(p.anchor.has_value());
            json pts = json::array();
            json state = nullptr;
            if (cs && i < cs->sheetShapes.size()) {
                state = cs->sheetShapes[i] ? "ok" : "dangling";
                if (cs->sheetShapes[i])
                    for (const dv::Point2& p : *cs->sheetShapes[i]) pts.push_back(pointJson(p));
            }
            sheetShapes.push_back({{"id", h.id}, {"view", h.view}, {"kind", dd::toString(h.kind)},
                                   {"lineType", shapeLineTypeName(h.lineType)},
                                   {"layer", h.layer}, {"closed", h.closed}, {"state", state}, {"points", std::move(pts)},
                                   {"anchored", std::move(anchored)}});
        }
        // Manual hatching of the figures of sections (v9): the state and the regions of the section it applies to.
        json sectionHatches = json::array();
        for (std::size_t i = 0; i < sd.sectionHatches.size(); ++i) {
            const dd::SectionHatchItem& h = sd.sectionHatches[i];
            const char* target = h.target == dd::SectionHatchTarget::Seed ? "seed" : h.target == dd::SectionHatchTarget::Part ? "part" : "view";
            json hj = {{"id", h.id}, {"view", h.view}, {"target", target}, {"part", h.part},
                       {"angle", h.angleDeg ? json(*h.angleDeg) : json(nullptr)},
                       {"spacing", h.spacing ? json(*h.spacing) : json(nullptr)},
                       {"shift", h.shift ? json(*h.shift) : json(nullptr)},
                       {"material", h.material ? json(vw::toString(*h.material)) : json(nullptr)},
                       {"hatched", h.hatched}, {"layer", h.layer}, {"state", nullptr}};
            if (cs && i < cs->sectionHatches.size()) {
                hj["state"] = cs->sectionHatches[i] ? "ok" : "dangling";
                if (cs->sectionHatches[i]) hj["regions"] = cs->sectionHatches[i]->regions;
            }
            sectionHatches.push_back(std::move(hj));
        }
        json generalTolerances = nullptr;
        if (sd.generalTolerances) {
            generalTolerances = {{"linear", std::string(1, an::classLetter(sd.generalTolerances->linear))},
                                 {"line", an::generalTolerancesLine(*sd.generalTolerances)}};
            if (sd.generalTolerances->withGeometric)
                generalTolerances["geometric"] = std::string(1, an::classLetter(sd.generalTolerances->geometric));
        }
        json sheet = {{"id", sd.id},
                      {"bendTable", bendTable},
                      {"holeTables", holeTables},
                      {"coordinateTables", coordinateTables},
                      {"holeNotes", holeNotes},
                      {"centerItems", centerItems},
                      {"areaHatches", areaHatches},
                      {"sectionHatches", sectionHatches},
                      {"sheetShapes", sheetShapes},
                      {"generalTolerances", generalTolerances},
                      {"format", enumName(sd.format.base, kFormats)},
                      {"multiplier", sd.format.multiplier},
                      {"orientation", enumName(sd.format.orientation, kOrient)},
                      {"scale", scaleJson(sd.scale)},
                      {"title", titleJson(sd.title)},
                      {"views", views},
                      {"dimensions", dims},
                      {"roughness", rough},
                      {"tolerances", tols},
                      {"datums", datums},
                      {"roughnessRemainder", sd.roughnessRemainder ? roughJson(*sd.roughnessRemainder) : json(nullptr)},
                      {"technicalRequirements", sd.technicalRequirements},
                      {"partsList", sd.partsList},
                      {"completenessIgnored", sd.completenessIgnored},
                      {"balloons", balloons},
                      {"positions", positions},
                      {"threadNotes", threadNotes}};
        json underlays = json::array();
        for (const dd::UnderlayItem& u : sd.underlays) underlays.push_back(underlayJson(u));
        sheet["underlays"] = std::move(underlays);
        sheet["freeTables"] = freeTablesJson(s, sd);
        if (cs) {
            sheet["name"] = cs->sheet.name;
            sheet["width"] = cs->sheet.widthMm;
            sheet["height"] = cs->sheet.heightMm;
            sheet["computedScale"] = scaleJson(cs->scale);
            const dv::TitleBlockData& td = cs->title;
            sheet["titleShown"] = {{"designation", td.designation}, {"name", td.name}, {"material", td.material},
                                   {"mass", td.mass}, {"scale", td.scale}, {"sheet", td.sheet}, {"sheets", td.sheets},
                                   {"organization", td.organization}, {"developer", td.developer.surname}};
            const dv::Iso7200Data& iso = cs->isoTitle;
            sheet["isoTitleShown"] = {{"legalOwner", iso.legalOwner}, {"identification", iso.identification}, {"title", iso.title},
                                      {"documentType", iso.documentType}, {"documentStatus", iso.documentStatus},
                                      {"revision", iso.revision}, {"issueDate", iso.issueDate}, {"sheet", iso.sheet},
                                      {"sheets", iso.sheets}, {"language", iso.language}, {"creator", iso.creator},
                                      {"approver", iso.approver}, {"department", iso.department}, {"scale", iso.scale},
                                      {"projectionSymbol", iso.projection == dv::ProjectionSymbol::ThirdAngle ? "thirdAngle" : "firstAngle"}};
        }
        sheets.push_back(std::move(sheet));
    }
    // Saved measurements of the shown model (part / assembly document): the source of reference
    // dimensions (addReferenceDimension).
    json measurements = json::array();
    if (s.shown)
        for (const dd::ModelMeasurement& mm : s.shown->measurements)
            measurements.push_back({{"id", mm.id},
                                    {"label", mm.label.empty() ? mm.id : mm.label},
                                    {"type", bendcore::modeling::toString(mm.type)},
                                    {"value", mm.value},
                                    {"diameter", mm.diameter},
                                    {"unit", mm.unit},
                                    {"dangling", mm.dangling},
                                    {"reason", mm.dangling ? mm.reason : mm.unresolved}});
    const dd::ModelLink& ml = s.doc.model();
    return {{"measurements", measurements},
            // Elements of the model the drawing can dimension (part): the panel "Model items" (W2-5).
            {"modelItems", s.shown ? modelItemsJson(*s.shown) : json({{"items", json::array()}, {"features", json::array()}})},
            {"model", {{"kind", dd::toString(ml.kind)}, {"path", ml.path}, {"resultHash", ml.resultHash},
                       {"revision", ml.revision}, {"properties", propertiesJson(ml.properties)}}},
            {"projection", enumName(s.doc.settings().projection, kProjection)},
            {"sheetStyle", enumName(s.doc.settings().sheetStyle, kSheetStyles)},
            {"zones", {{"enabled", s.doc.settings().zones.enabled}, {"fieldLength", s.doc.settings().zones.fieldLength}}},
            {"textFont", dv::toString(s.doc.settings().textFont)},
            {"dissolvedAssemblies", s.spec ? json(s.spec->settings().dissolved) : json::array()},
            {"specificationMassInNote", s.doc.settings().specificationMassInNote},
            {"assemblyExplode", s.doc.settings().assemblyExplode
                                    ? json({{"name", s.doc.settings().assemblyExplode->name},
                                            {"view", s.explode.explodedView ? json(*s.explode.explodedView) : json(nullptr)}})
                                    : json(nullptr)},
            {"group", groupJson(s)},
            {"groupSpecification", s.spec ? json({{"enabled", s.spec->settings().group.enabled},
                                                  {"layout", an::toString(s.spec->settings().group.layout)},
                                                  {"columnHeaders", s.spec->settings().group.columnHeaders}})
                                          : json(nullptr)},
            {"sheets", sheets},
            {"tableSheetsNeeded", s.lastReport.tableSheetsNeeded},
            {"history", historyJson(s)}};
}

}  // namespace dw
