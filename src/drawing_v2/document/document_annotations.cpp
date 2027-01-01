// DrawingDocument::update, sheet phases 5-7: dimensions, roughness, tolerances, datums,
// positions and tables of the sheet.

#include "document_internal.hpp"
#include "items/item_kind.hpp"

namespace bendcore::drawing_v2::document {

Status DrawingDocument::updateDimensions(UpdateCtx& u, SheetCtx& c) {
    return items::resolveStage(items::ResolveStage::Dimensions, u, c);
}

Status DrawingDocument::updateMarks(UpdateCtx& u, SheetCtx& c) {
    return items::resolveStage(items::ResolveStage::Marks, u, c);
}

Status DrawingDocument::updatePositions(UpdateCtx& u, SheetCtx& c) {
    return items::resolveStage(items::ResolveStage::Positions, u, c);
}

Status DrawingDocument::updateAutoPositions(UpdateCtx& u, SheetCtx& c) {
    SheetDef& sd = c.sd;
    ComputedSheet& cs = c.cs;
    auto& indexOf = c.indexOf;
    auto& reg = c.reg;
    auto& manualDefinitions = c.manualDefinitions;
    auto& arrangedManual = c.arrangedManual;
    const ModelSnapshot& model = u.model;
    UpdateReport& report = u.report;
    annotations::AnnotationStyle& style = u.style;
    const annotations::Specification* spec = u.spec;
    // Затем автоматические (ГОСТ 2.109): составная часть без ручной позиции получает одну позицию
    // на листе — на первом виде с autoBalloons, где она видна (видимыми линиями, фигурой сечения,
    // условным изображением подшипника); скрытая на них — на ближайшем к первому такому виду
    // разрезе листа, где видна. Полки каждого вида разносятся на одну линию (arrangeBalloons).
    {
        std::vector<std::size_t> autoViews;
        for (std::size_t vi = 0; vi < cs.views.size(); ++vi)
            if (cs.views[vi].def.autoBalloons) autoViews.push_back(vi);
        if (!autoViews.empty() && model.kind != ModelKind::Assembly)
            return invalid("sheet '" + sd.id + "', view '" + cs.views[autoViews[0]].id + "': positions need an assembly model");
        std::vector<std::map<assembly_v2::DefinitionId, std::vector<Point2>>> shown(cs.views.size());
        if (model.kind == ModelKind::Assembly && spec)
            for (std::size_t vi = 0; vi < cs.views.size(); ++vi) shown[vi] = shownParts(model, *spec, cs.views[vi]);
        // Группы позиций по видам: кандидаты автоматических и ручных «разнесённых» позиций.
        struct Group {
            std::vector<annotations::BalloonCandidate> cands;
            std::vector<std::optional<std::size_t>> manual;  // индекс в cs.manualBalloons или автоматическая
            BalloonReport report;
            bool reported = false;
        };
        std::vector<Group> groups(cs.views.size());
        for (std::size_t vi = 0; vi < cs.views.size(); ++vi) {
            groups[vi].report.sheet = sd.id;
            groups[vi].report.view = cs.views[vi].id;
            groups[vi].reported = cs.views[vi].def.autoBalloons;
        }
        std::set<assembly_v2::DefinitionId> assigned;
        std::vector<assembly_v2::DefinitionId> pending;
        if (!autoViews.empty()) {
            for (const annotations::SpecSectionData& sec : spec->sections)
                for (const annotations::SpecItem& it : sec.items) {
                    if (!it.definition || it.position <= 0 || manualDefinitions.count(*it.definition)) continue;
                    bool placed = false;
                    for (std::size_t vi : autoViews) {
                        auto f = shown[vi].find(*it.definition);
                        if (f == shown[vi].end()) continue;
                        groups[vi].cands.push_back({*it.definition, it.position, f->second});
                        groups[vi].manual.push_back(std::nullopt);
                        placed = true;
                        break;
                    }
                    if (!placed) pending.push_back(*it.definition);
                }
        }
        // Скрытые — через ближайший разрез листа, где составная часть видна.
        Group* first = autoViews.empty() ? nullptr : &groups[autoViews[0]];
        for (assembly_v2::DefinitionId def : pending) {
            const Box2 fb = cs.views[autoViews[0]].sheetView.sheetBounds();
            const Point2 fc{0.5 * (fb.minX + fb.maxX), 0.5 * (fb.minY + fb.maxY)};
            std::optional<std::size_t> bestView;
            double bestDist = 1e300;
            for (std::size_t vi = 0; vi < cs.views.size(); ++vi) {
                const ComputedView& v = cs.views[vi];
                const bool isSection = v.kind == ViewKind::Section || !v.def.localSections.empty() || v.def.halfSection.has_value() || v.def.cutaway.has_value();
                if (!isSection || !shown[vi].count(def)) continue;
                const Box2 b = v.sheetView.sheetBounds();
                const double d = std::hypot(0.5 * (b.minX + b.maxX) - fc.x, 0.5 * (b.minY + b.maxY) - fc.y);
                if (d < bestDist) {
                    bestDist = d;
                    bestView = vi;
                }
            }
            if (!bestView) {
                first->report.withoutBalloon.push_back(def);
                continue;
            }
            groups[*bestView].cands.push_back({def, *spec->positionOf(def), shown[*bestView].at(def)});
            groups[*bestView].manual.push_back(std::nullopt);
            if (&groups[*bestView] != first) first->report.movedTo.emplace_back(def, cs.views[*bestView].id);
            groups[*bestView].reported = true;
        }
        for (const auto& [mi, viewId] : arrangedManual) {
            const std::size_t vi = indexOf.at(viewId);
            const annotations::Balloon& b = *cs.manualBalloons[mi];
            // Точка на выбранном ребре — первая; допустимы и другие точки изображения части на
            // этом виде (линии, фигуры сечения), если с ними выноски не пересекаются.
            std::vector<Point2> targets{b.target};
            if (auto f = shown[vi].find(b.definition); f != shown[vi].end())
                for (const Point2& t : f->second)
                    if (std::hypot(t.x - b.target.x, t.y - b.target.y) > 0.5) targets.push_back(t);
            groups[vi].cands.push_back({b.definition, std::stoi(b.text), std::move(targets)});
            groups[vi].manual.push_back(mi);
        }
        // Препятствия для полок: размеры и размеры резьбы листа, ручные позиции с полкой в
        // заданной точке, автоматические позиции с перенесённой полкой и полки видов,
        // разнесённых раньше.
        annotations::BalloonObstacles obstacles;
        for (const DimensionResult& r : cs.dimensions)
            if (r.state == DimensionState::Ok) annotations::addDimensionObstacles(obstacles, r.geometry, style);
        for (const DimensionResult& r : cs.threadNotes)
            if (r.state == DimensionState::Ok) annotations::addDimensionObstacles(obstacles, r.geometry, style);
        // Обозначения разрезов и выносных элементов (буквы, стрелки, штрихи), надписи видов,
        // знаки шероховатости, допусков и баз: полки на них не ставятся, выноски их обходят.
        {
            std::map<std::string, const ComputedView*> byId;
            for (const ComputedView& v : cs.views) byId[v.id] = &v;
            auto scratch = Drawing::create(cs.sheet, settings_.lineThickness);
            if (scratch) {
                Drawing& sd2 = scratch.value();
                RenderOptions ro;
                if (ensureViewLayers(sd2, ro))
                    for (const ComputedView& v : cs.views)
                        (void)renderViewMarks(sd2, v, byId, ro, style.font);  // ошибка обозначения — в render()
                for (const Entity& e : sd2.entities()) addEntityObstacles(obstacles, e, style.font);
            }
            for (const auto* list : {&cs.roughness, &cs.tolerances, &cs.datums})
                for (const auto& g : *list)
                    if (g) addSymbolObstacles(obstacles, *g, style.font);
        }
        auto addBalloonObstacle = [&](const annotations::Balloon& b) {
            obstacles.boxes.push_back(annotations::balloonShelfBox(b, {}, style));
            obstacles.lines.push_back({b.target, b.at});
        };
        {
            std::set<std::size_t> arrangedIdx;
            for (const auto& am : arrangedManual) arrangedIdx.insert(am.first);
            for (std::size_t i = 0; i < cs.manualBalloons.size(); ++i)
                if (cs.manualBalloons[i] && !arrangedIdx.count(i)) addBalloonObstacle(*cs.manualBalloons[i]);
        }
        // Автоматические позиции с полкой, перенесённой мышью (ViewDef::balloonShelves): полка —
        // в сохранённой точке, точка выноски — ближайшая к ней из точек изображения части.
        for (std::size_t vi = 0; vi < cs.views.size(); ++vi) {
            Group& g = groups[vi];
            const std::map<assembly_v2::DefinitionId, Point2>& moved = cs.views[vi].def.balloonShelves;
            if (moved.empty()) continue;
            Group rest;
            for (std::size_t k = 0; k < g.cands.size(); ++k) {
                auto f = moved.find(g.cands[k].definition);
                if (g.manual[k] || f == moved.end()) {
                    rest.cands.push_back(g.cands[k]);
                    rest.manual.push_back(g.manual[k]);
                    continue;
                }
                annotations::Balloon b;
                b.definition = g.cands[k].definition;
                b.at = f->second;
                b.target = g.cands[k].targets.front();
                for (const Point2& t : g.cands[k].targets)
                    if (std::hypot(t.x - b.at.x, t.y - b.at.y) < std::hypot(b.target.x - b.at.x, b.target.y - b.at.y)) b.target = t;
                b.text = std::to_string(g.cands[k].number);
                g.report.placed.emplace_back(g.cands[k].number, b.definition);
                g.reported = true;
                addBalloonObstacle(b);
                cs.balloons.push_back(std::move(b));
                cs.balloonViews.push_back(cs.views[vi].id);
                cs.balloonMoved.push_back(true);
            }
            g.cands = std::move(rest.cands);
            g.manual = std::move(rest.manual);
        }
        for (std::size_t vi = 0; vi < cs.views.size(); ++vi) {
            Group& g = groups[vi];
            const ComputedView& cv = cs.views[vi];
            if (g.cands.empty()) {
                // Silent when every part already has a manual position on this sheet.
                if (cv.def.autoBalloons && (manualDefinitions.empty() || !g.report.withoutBalloon.empty()) &&
                    g.report.movedTo.empty() && g.report.placed.empty())
                    report.warnings.push_back("sheet '" + sd.id + "', view '" + cv.id + "': no assembly part is visible for positions");
                if (g.reported) report.balloons.push_back(std::move(g.report));
                continue;
            }
            annotations::BalloonArrangeOptions ao;
            ao.line = cv.def.balloonLine;
            const Box2 vb = cv.sheetView.sheetBounds();
            ao.view = {vb.minX, vb.minY, vb.maxX, vb.maxY};
            ao.area = {reg.frame.x0 + 5.0, reg.frame.y0 + 5.0, reg.frame.x1 - 5.0, reg.frame.y1 - 5.0};
            ao.style = style;
            ao.obstacles = obstacles;
            // Изображения других видов листа: полки на них не ставятся, выноски их не пересекают.
            for (std::size_t vj = 0; vj < cs.views.size(); ++vj) {
                if (vj == vi) continue;
                const Box2 ob = cs.views[vj].sheetView.sheetBounds();
                if (!ob.empty) ao.obstacles.boxes.push_back({ob.minX, ob.minY, ob.maxX, ob.maxY});
            }
            auto arranged = annotations::arrangeBalloons(g.cands, ao);
            if (!arranged) {
                report.warnings.push_back("sheet '" + sd.id + "', view '" + cv.id + "': " + arranged.error().message);
                if (g.reported) report.balloons.push_back(std::move(g.report));
                continue;
            }
            const annotations::BalloonArrangement& ar = arranged.value();
            g.report.line = ar.line;
            g.report.lineCount = ar.lineCount;
            g.report.outOfOrder = ar.outOfOrder;
            g.report.ordered = ar.ordered;
            g.report.crossings = ar.crossings;
            g.report.shelfHits = ar.shelfHits;
            if (ar.crossings > 0)
                report.warnings.push_back("sheet '" + sd.id + "', view '" + cv.id + "': " + std::to_string(ar.crossings) +
                                          " crossing leader line(s) remain");
            if (!ar.outOfOrder.empty()) {
                std::string list;
                for (int num : ar.outOfOrder) list += (list.empty() ? "" : ", ") + std::to_string(num);
                report.warnings.push_back("sheet '" + sd.id + "', view '" + cv.id + "': positions out of order (otherwise leaders cross): " +
                                          list);
            }
            if (ar.shelfHits > 0)
                report.warnings.push_back("sheet '" + sd.id + "', view '" + cv.id + "': " + std::to_string(ar.shelfHits) +
                                          " position shelf(s) overlap dimensions");
            for (std::size_t k = 0; k < ar.balloons.size(); ++k) {
                addBalloonObstacle(ar.balloons[k]);
                if (g.manual[k]) {
                    cs.manualBalloons[*g.manual[k]]->at = ar.balloons[k].at;
                    cs.manualBalloons[*g.manual[k]]->target = ar.balloons[k].target;
                    continue;
                }
                g.report.placed.emplace_back(g.cands[k].number, ar.balloons[k].definition);
                cs.balloons.push_back(ar.balloons[k]);
                cs.balloonViews.push_back(cv.id);
                cs.balloonMoved.push_back(false);
            }
            g.reported = g.reported || !g.report.placed.empty();
            if (g.reported) report.balloons.push_back(std::move(g.report));
        }
    }
    if (sd.partsList) {
        if (model.kind != ModelKind::Assembly) return invalid("sheet '" + sd.id + "': a parts list needs an assembly model");
        cs.specification = *spec;
    }
    return std::monostate{};
}

}  // namespace bendcore::drawing_v2::document
