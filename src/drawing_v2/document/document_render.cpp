// DrawingDocument::render: the sheets of the computed drawing.

#include "document_internal.hpp"
#include "items/item_kind.hpp"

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
        std::map<std::string, const ComputedView*> byId;
        for (const ComputedView& cv : cs.views) byId[cv.id] = &cv;
        items::RenderEnv env{d, cs, sd, metrics, style, lay.value(), byId, lay.value().frame, lay.value().frame.y1 - cs.carriedTableHeight};
        // Подложки DXF — первыми после рамки: виды и аннотации ложатся поверх (underlay.hpp).
        if (auto st = items::renderSlot(items::RenderSlot::Underlays, env); !st) return st.error();
        if (auto st = ensureViewLayers(d); !st) return st.error();
        for (const ComputedView& cv : cs.views) {
            RenderOptions ro;
            ro.hidden = cv.def.hidden && cv.kind != ViewKind::Flat && !cv.def.halfSection;  // A1e: no hidden lines in a half section
            ro.thinOutline = isOverlay(cv.def);  // A1d: the outline of an overlaid section is solid thin
            auto fail = [&](const Error& e) { return Error{e.code, "sheet '" + cs.id + "', view '" + cv.id + "': " + e.message}; };
            // A view with breaks or a crop contour: the picture is drawn with the linear transform and cut afterwards
            // (views::applyViewCuts); weld marks have leaders and texts, so they are placed on the broken picture directly.
            const bool cut = cv.sheetView.cut();
            SheetView flat = cv.sheetView;
            flat.breaks.clear();
            flat.crop.clear();
            const std::size_t first = d.entities().size();
            auto renderWelds = [&]() -> Status {
                if (cv.welds.empty()) return okStatus();
                // Обозначения швов ГОСТ 2.312: точка привязки шва -> плоскость вида -> лист.
                auto marks = annotations::weldMarks(cv.welds, [&](const gp_Pnt& p) {
                    return cv.sheetView.toSheet(cv.sheetView.view.frame.project(views::Vec3{p.X(), p.Y(), p.Z()}));
                });
                if (!marks) return marks.error();
                for (const annotations::SymbolGeometry& g : marks.value())
                    if (auto st = annotations::renderSymbol(d, g); !st) return st;
                return okStatus();
            };
            if (auto st = renderView(d, flat, ro); !st) return fail(st.error());
            if (cv.section) {
                std::vector<HatchMaterial> materials;
                for (std::size_t ri = 0; ri < cv.section->regions.size(); ++ri) {
                    const int owner = ri < cv.section->regionOwner.size() ? cv.section->regionOwner[ri] : 0;
                    materials.push_back(owner >= 0 && std::size_t(owner) < cv.ownerMaterials.size() ? cv.ownerMaterials[std::size_t(owner)]
                                                                                                 : HatchMaterial::Metal);
                }
                if (auto h = renderSectionHatch(d, flat, *cv.section, 0.0, ro, materials, cv.hatchOverrides, cv.def.blackenBelow); !h) return fail(h.error());
                if (!cv.section->breakLines.empty())
                    if (auto st = renderBreakLines(d, flat, *cv.section, ro); !st) return fail(st.error());
            }
            if (!cv.centers.marks.empty() || !cv.centers.axes.empty()) {
                if (auto st = renderCenterLines(d, flat, cv.centers, ro); !st) return fail(st.error());
            }
            if (cv.halfSectionAxis) {
                if (auto st = renderHalfSectionAxis(d, flat, cv.halfSectionAxis->first, cv.halfSectionAxis->second, ro); !st)
                    return fail(st.error());
            }
            if (!cv.threads.empty()) {
                if (auto st = annotations::renderThreads(d, flat, cv.threads, ro); !st) return fail(st.error());
            }
            if (!cut) {
                if (auto st = renderWelds(); !st) return fail(st.error());
            }
            if (!cv.gears.empty()) {
                if (auto st = annotations::renderGears(d, flat, cv.gears, ro); !st) return fail(st.error());
            }
            if (!cv.bearings.empty()) {
                if (auto st = annotations::renderBearings(d, flat, cv.bearings, ro, cv.def.bearingSymbol); !st)
                    return fail(st.error());
            }
            if (!cv.fasteners.empty()) {
                if (auto st = annotations::renderFasteners(d, flat, cv.fasteners, ro); !st) return fail(st.error());
            }
            if (!cv.springs.empty()) {
                if (auto st = annotations::renderSprings(d, flat, cv.springs, ro); !st) return fail(st.error());
            }
            for (const std::vector<Point2>& line : cv.explodeLines) {
                // ГОСТ 2.303: линии перемещения при разнесении — тонкая штрихпунктирная.
                for (std::size_t k = 1; k < line.size(); ++k) {
                    const Point2 a = flat.toSheet(line[k - 1]), b = flat.toSheet(line[k]);
                    if (std::hypot(b.x - a.x, b.y - a.y) < 1e-6) continue;
                    if (auto st = d.add(Entity{LineSeg{a, b}, ro.centerLayer, LineType::DashDotThin}); !st) return fail(st.error());
                }
            }
            if (!cv.bendLines.empty()) {
                auto leaders = annotations::renderBendLines(d, flat, cv.bendLines, ro, metrics);
                if (!leaders) return fail(leaders.error());
            }
            if (cut) {
                if (auto st = applyViewCuts(d, first, cv.sheetView, ro); !st) return fail(st.error());
                if (auto st = renderViewBreakLines(d, cv.sheetView, ro); !st) return fail(st.error());
                if (auto st = renderWelds(); !st) return fail(st.error());
            }
            if (auto st = renderViewMarks(d, cv, byId, ro, metrics); !st) return fail(st.error());
            if (cv.kind == ViewKind::Detail) {
                if (auto st = renderDetailBoundary(d, cv.sheetView, cv.def.detailCenter, cv.def.detailRadius, ro); !st)
                    return fail(st.error());
            }
        }
        if (auto st = items::renderSlot(items::RenderSlot::Marks, env); !st) return st.error();
        if (auto st = items::renderSlot(items::RenderSlot::Tables, env); !st) return st.error();
        if (sd.roughnessRemainder) {
            auto g = annotations::roughnessRemainder(env.cornerFrame, *sd.roughnessRemainder, style);
            if (!g) return g.error();
            if (auto st = annotations::renderSymbol(d, g.value(), style); !st) return st.error();
        }
        if (auto st = items::renderSlot(items::RenderSlot::Positions, env); !st) return st.error();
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
        if (const auto requirements = effectiveRequirements(sd); !requirements.empty()) {
            auto tr = annotations::addTechnicalRequirements(d, above, requirements, {}, style);
            if (!tr) return Error{tr.error().code, "sheet '" + cs.id + "', technical requirements: " + tr.error().message};
        }
        out.push_back(std::move(d));
    }
    return out;
}

}  // namespace bendcore::drawing_v2::document
