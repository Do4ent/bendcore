// DrawingDocument::render: the sheets of the computed drawing.

#include "document_internal.hpp"

namespace bendcore::drawing_v2::document {

Result<std::vector<Drawing>> DrawingDocument::render(const TrueTypeFont* font) const {
    if (computed_.empty() || computed_.size() != sheets_.size()) return invalid("drawing render: the document is not updated");
    const TextMetrics* metrics = textMetrics(font);
    annotations::AnnotationStyle style;
    style.font = metrics;
    style.referenceMark = referenceMarkOf(settings_.sheetStyle);
    std::vector<Drawing> out;
    for (std::size_t si = 0; si < computed_.size(); ++si) {
        const ComputedSheet& cs = computed_[si];
        const SheetDef& sd = sheets_[si];
        auto dr = Drawing::create(cs.sheet, settings_.lineThickness);
        if (!dr) return dr.error();
        Drawing d = std::move(dr).value();
        d.setTextFont(settings_.textFont);
        // Рамка и основная надпись: ЕСКД (ГОСТ 2.104, формы 1 и 2а) или ISO 5457 + ISO 7200.
        IsoFrameOptions io;
        io.font = metrics;
        FrameOptions fo;
        fo.form = si == 0 ? TitleBlockForm::Form1 : TitleBlockForm::Form2a;
        fo.font = metrics;
        Result<TitleBlockLayout> lay = settings_.sheetStyle == SheetStyle::Iso7200 ? addIsoFrameAndTitleBlock(d, cs.isoTitle, io)
                                                                                 : addFrameAndTitleBlock(d, cs.title, fo);
        if (!lay) return Error{lay.error().code, "sheet '" + cs.id + "': " + lay.error().message};
        if (cs.zones) {
            // Разметка зон: ЕСКД — в полосе 5 мм у края листа (поля рамки), ISO 5457 — 10 мм, без
            // штрихов на осях (там метки центрирования).
            const bool iso = settings_.sheetStyle == SheetStyle::Iso7200;
            std::optional<Point2> axes;
            if (iso) axes = Point2{cs.sheet.widthMm / 2.0, cs.sheet.heightMm / 2.0};
            auto zm = zoneMarkingGeometry(*cs.zones, lay.value().sheet, iso ? kIso5457Margin : 5.0, axes);
            if (!zm) return Error{zm.error().code, "sheet '" + cs.id + "': " + zm.error().message};
            if (auto st = addZoneMarking(d, zm.value(), metrics); !st) return Error{st.error().code, "sheet '" + cs.id + "': " + st.error().message};
        }
        // Подложки DXF — первыми после рамки: виды и аннотации ложатся поверх (underlay.hpp).
        for (const UnderlayItem& u : sd.underlays)
            if (auto st = addUnderlay(d, u, metrics); !st) return Error{st.error().code, "sheet '" + cs.id + "': " + st.error().message};
        if (auto st = ensureViewLayers(d); !st) return st.error();
        std::map<std::string, const ComputedView*> byId;
        for (const ComputedView& cv : cs.views) byId[cv.id] = &cv;
        for (const ComputedView& cv : cs.views) {
            RenderOptions ro;
            ro.hidden = cv.def.hidden && cv.kind != ViewKind::Flat;
            auto fail = [&](const Error& e) { return Error{e.code, "sheet '" + cs.id + "', view '" + cv.id + "': " + e.message}; };
            if (auto st = renderView(d, cv.sheetView, ro); !st) return fail(st.error());
            if (cv.section) {
                std::vector<HatchMaterial> materials;
                for (std::size_t ri = 0; ri < cv.section->regions.size(); ++ri) {
                    const int owner = ri < cv.section->regionOwner.size() ? cv.section->regionOwner[ri] : 0;
                    materials.push_back(owner >= 0 && std::size_t(owner) < cv.ownerMaterials.size() ? cv.ownerMaterials[std::size_t(owner)]
                                                                                                 : HatchMaterial::Metal);
                }
                if (auto h = renderSectionHatch(d, cv.sheetView, *cv.section, 0.0, ro, materials); !h) return fail(h.error());
                if (!cv.section->breakLines.empty())
                    if (auto st = renderBreakLines(d, cv.sheetView, *cv.section, ro); !st) return fail(st.error());
            }
            if (!cv.centers.marks.empty() || !cv.centers.axes.empty()) {
                if (auto st = renderCenterLines(d, cv.sheetView, cv.centers, ro); !st) return fail(st.error());
            }
            if (!cv.threads.empty()) {
                if (auto st = annotations::renderThreads(d, cv.sheetView, cv.threads, ro); !st) return fail(st.error());
            }
            if (!cv.welds.empty()) {
                // Обозначения швов ГОСТ 2.312: точка привязки шва -> плоскость вида -> лист.
                auto marks = annotations::weldMarks(cv.welds, [&](const gp_Pnt& p) {
                    return cv.sheetView.toSheet(cv.sheetView.view.frame.project(views::Vec3{p.X(), p.Y(), p.Z()}));
                });
                if (!marks) return fail(marks.error());
                for (const annotations::SymbolGeometry& g : marks.value())
                    if (auto st = annotations::renderSymbol(d, g); !st) return fail(st.error());
            }
            if (!cv.gears.empty()) {
                if (auto st = annotations::renderGears(d, cv.sheetView, cv.gears, ro); !st) return fail(st.error());
            }
            if (!cv.bearings.empty()) {
                if (auto st = annotations::renderBearings(d, cv.sheetView, cv.bearings, ro, cv.def.bearingSymbol); !st)
                    return fail(st.error());
            }
            for (const std::vector<Point2>& line : cv.explodeLines) {
                // ГОСТ 2.303: линии перемещения при разнесении — тонкая штрихпунктирная.
                for (std::size_t k = 1; k < line.size(); ++k) {
                    const Point2 a = cv.sheetView.toSheet(line[k - 1]), b = cv.sheetView.toSheet(line[k]);
                    if (std::hypot(b.x - a.x, b.y - a.y) < 1e-6) continue;
                    if (auto st = d.add(Entity{LineSeg{a, b}, ro.centerLayer, LineType::DashDotThin}); !st) return fail(st.error());
                }
            }
            if (!cv.bendLines.empty()) {
                auto leaders = annotations::renderBendLines(d, cv.sheetView, cv.bendLines, ro, metrics);
                if (!leaders) return fail(leaders.error());
            }
            if (auto st = renderViewMarks(d, cv, byId, ro, metrics); !st) return fail(st.error());
            if (cv.kind == ViewKind::Detail) {
                if (auto st = renderDetailBoundary(d, cv.sheetView, cv.def.detailCenter, cv.def.detailRadius, ro); !st)
                    return fail(st.error());
            }
        }
        for (std::size_t di = 0; di < cs.dimensions.size(); ++di) {
            if (cs.dimensions[di].state != DimensionState::Ok) continue;
            if (auto st = annotations::renderDimension(d, cs.dimensions[di], style); !st)
                return Error{st.error().code, "sheet '" + cs.id + "', dimension '" + sd.dimensions[di].id + "': " + st.error().message};
        }
        for (std::size_t ti = 0; ti < cs.threadNotes.size(); ++ti) {
            if (cs.threadNotes[ti].state != DimensionState::Ok) continue;
            if (auto st = annotations::renderDimension(d, cs.threadNotes[ti], style); !st)
                return Error{st.error().code, "sheet '" + cs.id + "', thread '" + sd.threadNotes[ti].id + "': " + st.error().message};
        }
        for (const auto* list : {&cs.roughness, &cs.tolerances, &cs.datums}) {
            for (const auto& g : *list) {
                if (!g) continue;
                if (auto st = annotations::renderSymbol(d, *g, style); !st) return st.error();
            }
        }
        Rect cornerFrame = lay.value().frame;
        double tableTop = cornerFrame.y1;  // верх очередной таблицы в правом верхнем углу
        if (!cs.gearTable.empty()) {
            auto table = annotations::addGearTable(d, lay.value().frame, cs.gearTable, metrics);
            if (!table) return Error{table.error().code, "sheet '" + cs.id + "', gear table: " + table.error().message};
            cornerFrame.x1 = table.value().box.x0;  // знак «остальное» — левее таблицы
            tableTop = table.value().box.y0 - 3.0;
        }
        // Таблица гибов развёртки и таблицы отверстий (ГОСТ 2.109): стопкой под таблицей венца.
        if (cs.bendTable) {
            auto table = annotations::addTable(d, lay.value().frame, tableTop, *cs.bendTable, metrics);
            if (!table) return Error{table.error().code, "sheet '" + cs.id + "', bend table: " + table.error().message};
            cornerFrame.x1 = std::min(cornerFrame.x1, table.value().box.x0);
            tableTop = table.value().box.y0 - 3.0;
        }
        for (std::size_t hi = 0; hi < cs.holeTables.size(); ++hi) {
            if (!cs.holeTables[hi]) continue;
            const annotations::HoleTable& ht = *cs.holeTables[hi];
            const annotations::HoleTableDef& def = sd.holeTables[hi];
            if (def.marks) {
                RenderOptions ro;
                auto marks = annotations::renderHoleMarks(d, byId.at(def.view)->sheetView, ht, ro, metrics);
                if (!marks) return Error{marks.error().code, "sheet '" + cs.id + "', hole table '" + def.id + "': " + marks.error().message};
            }
            auto table = annotations::addTable(d, lay.value().frame, tableTop, ht.spec, metrics);
            if (!table) return Error{table.error().code, "sheet '" + cs.id + "', hole table '" + def.id + "': " + table.error().message};
            cornerFrame.x1 = std::min(cornerFrame.x1, table.value().box.x0);
            tableTop = table.value().box.y0 - 3.0;
        }
        if (sd.roughnessRemainder) {
            auto g = annotations::roughnessRemainder(cornerFrame, *sd.roughnessRemainder, style);
            if (!g) return g.error();
            if (auto st = annotations::renderSymbol(d, g.value(), style); !st) return st.error();
        }
        for (const annotations::Balloon& b : cs.balloons) {
            auto g = annotations::balloonGeometry(b, {}, style);
            if (!g) return g.error();
            if (auto st = annotations::renderSymbol(d, g.value(), style); !st) return st.error();
        }
        for (std::size_t i = 0; i < cs.manualBalloons.size(); ++i) {
            if (!cs.manualBalloons[i]) continue;
            auto g = annotations::balloonGeometry(*cs.manualBalloons[i], {}, style);
            if (!g) return Error{g.error().code, "sheet '" + cs.id + "', position '" + sd.balloons[i].id + "': " + g.error().message};
            if (auto st = annotations::renderSymbol(d, g.value(), style); !st) return st.error();
        }
        TitleBlockLayout above = lay.value();
        if (sd.partsList && cs.specification) {
            annotations::PartsListOptions po;
            po.font = metrics;
            auto table = annotations::addPartsList(d, lay.value(), *cs.specification, po);
            if (!table) return Error{table.error().code, "sheet '" + cs.id + "', parts list: " + table.error().message};
            above.titleBlock.y1 = table.value().y1;
        }
        if (si == 0 && group_) {
            // Таблица исполнений ГОСТ 2.113 над основной надписью (и перечнем), правым краем к ней.
            auto table = annotations::addGroupTable(d, {above.titleBlock.x1, above.titleBlock.y1}, lay.value().frame, group_->table,
                                                    groupTableOptions(metrics));
            if (!table) return Error{table.error().code, "sheet '" + cs.id + "', group table: " + table.error().message};
            above.titleBlock.y1 = table.value().box.y1;
        }
        if (!sd.technicalRequirements.empty()) {
            auto tr = annotations::addTechnicalRequirements(d, above, sd.technicalRequirements, {}, style);
            if (!tr) return Error{tr.error().code, "sheet '" + cs.id + "', technical requirements: " + tr.error().message};
        }
        out.push_back(std::move(d));
    }
    return out;
}

}  // namespace bendcore::drawing_v2::document
