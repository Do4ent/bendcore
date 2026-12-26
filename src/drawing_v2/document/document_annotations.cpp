// DrawingDocument::update, sheet phases 5-7: dimensions, roughness, tolerances, datums,
// positions and tables of the sheet.

#include "document_internal.hpp"

namespace bendcore::drawing_v2::document {

Status DrawingDocument::updateDimensions(UpdateCtx& u, SheetCtx& c) {
    SheetDef& sd = c.sd;
    ComputedSheet& cs = c.cs;
    auto& indexOf = c.indexOf;
    UpdateReport& report = u.report;
    annotations::AnnotationStyle& style = u.style;
    const ModelBinding& binding = u.binding;
    // 5. Размеры: перепривязка ссылок к новой форме и пересчёт по виду. Группы цепочкой и
    // от базы сначала перестраиваются по текущему положению своих точек (ГОСТ 2.307).
    {
        std::map<std::string, std::vector<std::size_t>> groups;
        for (std::size_t di = 0; di < sd.dimensions.size(); ++di)
            if (!sd.dimensions[di].group.empty()) groups[sd.dimensions[di].group].push_back(di);
        for (const auto& [gid, idx] : groups) {
            DimensionItem& head = sd.dimensions[idx.front()];
            const annotations::DimensionType type = head.def.type;
            if (type != annotations::DimensionType::Horizontal && type != annotations::DimensionType::Vertical) continue;
            bool same = true;
            for (std::size_t di : idx)
                same = same && sd.dimensions[di].view == head.view && sd.dimensions[di].def.type == type &&
                       sd.dimensions[di].groupMode == head.groupMode && sd.dimensions[di].def.anchors.size() == 2;
            std::vector<Anchor> pts = head.def.offsetFrom;
            if (!same || pts.size() < 2 || !indexOf.count(head.view)) continue;
            const ComputedView& gv = cs.views[indexOf.at(head.view)];
            auto coord = [&](Anchor a) -> std::optional<double> {
                if (!annotations::rebindRef(a.ref, binding).ok) return std::nullopt;
                auto p = annotations::anchorPoint(a, binding, gv.sheetView.view);
                if (!p) return std::nullopt;
                return type == annotations::DimensionType::Horizontal ? p.value().x : p.value().y;
            };
            if (head.groupMode == DimensionGroupMode::Chain) {
                if (idx.size() + 1 != pts.size()) continue;  // звено удалено — пары не перестраиваются
                std::vector<std::pair<double, std::size_t>> order;
                for (std::size_t k = 0; k < pts.size(); ++k) {
                    auto c = coord(pts[k]);
                    if (!c) break;
                    order.emplace_back(*c, k);
                }
                if (order.size() != pts.size()) continue;  // висячая точка — размер сообщит сам
                std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
                for (std::size_t k = 0; k < idx.size(); ++k)
                    sd.dimensions[idx[k]].def.anchors = {pts[order[k].second], pts[order[k + 1].second]};
            } else {
                auto base = coord(pts.front());
                if (!base) continue;
                // Меньший размер — на ближнюю к контуру линию: линии группы (|offset|) остаются
                // те же, по ним заново раздаются размеры в порядке длины.
                std::vector<std::pair<double, std::size_t>> order;
                std::vector<double> lines;
                for (std::size_t di : idx) {
                    auto c = coord(sd.dimensions[di].def.anchors[1]);
                    if (!c) break;
                    order.emplace_back(std::abs(*c - *base), di);
                    lines.push_back(std::abs(sd.dimensions[di].def.offset));
                }
                if (order.size() != idx.size()) continue;
                std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
                std::sort(lines.begin(), lines.end());
                const double sign = head.def.offset >= 0 ? 1.0 : -1.0;
                for (std::size_t r = 0; r < order.size(); ++r) sd.dimensions[order[r].second].def.offset = sign * lines[r];
            }
        }
    }
    cs.dimensions.resize(sd.dimensions.size());
    for (std::size_t di = 0; di < sd.dimensions.size(); ++di) {
        DimensionItem& item = sd.dimensions[di];
        const ComputedView& cv = cs.views[indexOf.at(item.view)];
        DimensionReport dr;
        dr.sheet = sd.id;
        dr.id = item.id;
        dr.oldValue = item.lastValue;
        annotations::DimensionDef def = item.def;
        def.letter = groupLetterOf(sd.id, item.id);
        std::string broken;
        modeling::ResolveMethod worst = modeling::ResolveMethod::Exact;
        auto rebindAll = [&](std::vector<Anchor>& anchors) {
            for (Anchor& a : anchors) {
                const std::string label = a.ref.persistent.name.empty() ? "unnamed element" : "'" + a.ref.persistent.name + "'";
                auto rb = annotations::rebindRef(a.ref, binding);
                if (rank(rb.method) > rank(worst)) worst = rb.method;
                if (!rb.ok && broken.empty()) broken = "reference " + label + " is broken: " + rb.detail;
            }
        };
        rebindAll(def.anchors);
        rebindAll(def.offsetFrom);
        dr.method = worst;
        DimensionResult res;
        if (!broken.empty()) {
            res.state = DimensionState::Dangling;
            res.reason = broken;
        } else {
            auto ev = annotations::evaluateDimension(def, binding, cv.sheetView, style);
            if (!ev) return Error{ev.error().code, "sheet '" + sd.id + "', dimension '" + item.id + "': " + ev.error().message};
            res = std::move(ev).value();
            // Ссылки «следуют» за элементами: сохраняются новые имена и сигнатуры.
            item.def.anchors = def.anchors;
            item.def.offsetFrom = def.offsetFrom;
            // Точки контура сечения следуют за линиями сечения: подсказка — найденная точка.
            if (res.state == DimensionState::Ok) {
                for (auto* list : {&item.def.anchors, &item.def.offsetFrom})
                    for (Anchor& a : *list)
                        if (a.kind == annotations::AnchorKind::Section)
                            if (auto p = annotations::anchorPoint(a, binding, cv.sheetView.view)) a.at = p.value();
            }
        }
        dr.state = res.state;
        dr.reason = res.reason;
        if (res.state == DimensionState::Ok) {
            dr.newValue = res.value;
            dr.changed = item.lastValue && std::abs(*item.lastValue - res.value) > 1e-9;
            if (dr.changed) {
                report.stale.push_back(sd.id + "/" + item.id + ": " + annotations::formatNumber(*item.lastValue, 4) +
                                       " → " + annotations::formatNumber(res.value, 4));
            }
            item.lastValue = res.value;
        } else {
            report.dangling.push_back(sd.id + "/" + item.id + ": " + res.reason);
        }
        report.dimensions.push_back(dr);
        cs.dimensions[di] = std::move(res);
    }
    return std::monostate{};
}

Status DrawingDocument::updateMarks(UpdateCtx& u, SheetCtx& c) {
    SheetDef& sd = c.sd;
    ComputedSheet& cs = c.cs;
    auto& indexOf = c.indexOf;
    UpdateReport& report = u.report;
    annotations::AnnotationStyle& style = u.style;
    const ModelBinding& binding = u.binding;

    // Самый длинный видимый прямолинейный участок изображения ребра edge на виде, концы
    // упорядочены так, что левая сторона направления a→b — снаружи вида (от центра габарита).
    struct EdgePlacement {
        Point2 a, b, tip, outward;  // outward — единичная нормаль наружу
        double angleDeg = 0.0;
    };
    auto placeOnEdge = [&](const ComputedView& cv, modeling::TopoReference& edge, double at,
                           std::string& reason) -> std::optional<EdgePlacement> {
        ModelRef ref;
        ref.kind = annotations::RefKind::Edge;
        ref.persistent = edge;
        auto rb = annotations::rebindRef(ref, binding);
        if (!rb.ok) {
            reason = "reference is broken: " + rb.detail;
            return std::nullopt;
        }
        std::optional<LinePick> best;
        for (const ViewEdge& e : cv.sheetView.view.edges) {
            if (e.visibility != Visibility::Visible || !e.edgeIndex || *e.edgeIndex != ref.index) continue;
            if (auto p = straightPiece(e.curve); p && (!best || p->length > best->length)) best = p;
        }
        if (!best) {
            reason = "edge is not shown as a straight visible line in view '" + cv.id + "'";
            return std::nullopt;
        }
        edge = ref.persistent;
        EdgePlacement pl;
        pl.a = cv.sheetView.toSheet(best->a);
        pl.b = cv.sheetView.toSheet(best->b);
        const Box2 vb = cv.sheetView.sheetBounds();
        const Point2 c{0.5 * (vb.minX + vb.maxX), 0.5 * (vb.minY + vb.maxY)};
        const Point2 mid{0.5 * (pl.a.x + pl.b.x), 0.5 * (pl.a.y + pl.b.y)};
        if (-(pl.b.y - pl.a.y) * (mid.x - c.x) + (pl.b.x - pl.a.x) * (mid.y - c.y) < 0) std::swap(pl.a, pl.b);
        const double t = std::clamp(at, 0.0, 1.0);
        pl.tip = {pl.a.x + t * (pl.b.x - pl.a.x), pl.a.y + t * (pl.b.y - pl.a.y)};
        const double len = std::hypot(pl.b.x - pl.a.x, pl.b.y - pl.a.y);
        pl.outward = {-(pl.b.y - pl.a.y) / len, (pl.b.x - pl.a.x) / len};
        pl.angleDeg = std::atan2(pl.b.y - pl.a.y, pl.b.x - pl.a.x) * 180.0 / 3.14159265358979323846;
        return pl;
    };

    // 6. Знаки шероховатости на изображениях рёбер.
    for (RoughnessItem& ri : sd.roughness) {
        const ComputedView& cv = cs.views[indexOf.at(ri.view)];
        ModelRef ref;
        ref.kind = annotations::RefKind::Edge;
        ref.persistent = ri.edge;
        auto rb = annotations::rebindRef(ref, binding);
        std::optional<LinePick> best;
        if (rb.ok) {
            for (const ViewEdge& e : cv.sheetView.view.edges) {
                if (e.visibility != Visibility::Visible || !e.edgeIndex || *e.edgeIndex != ref.index) continue;
                if (auto p = straightPiece(e.curve); p && (!best || p->length > best->length)) best = p;
            }
        }
        if (!rb.ok || !best) {
            report.dangling.push_back(sd.id + "/" + ri.id + ": " +
                                      (rb.ok ? "edge is not shown as a straight visible line in view '" + ri.view + "'"
                                             : "reference is broken: " + rb.detail));
            cs.roughness.emplace_back(std::nullopt);
            continue;
        }
        ri.edge = ref.persistent;
        Point2 a = cv.sheetView.toSheet(best->a), b = cv.sheetView.toSheet(best->b);
        // Знак — с левой стороны направления линии; сторона выбирается наружу от центра вида.
        const Box2 vb = cv.sheetView.sheetBounds();
        const Point2 c{0.5 * (vb.minX + vb.maxX), 0.5 * (vb.minY + vb.maxY)};
        const Point2 mid{0.5 * (a.x + b.x), 0.5 * (a.y + b.y)};
        const double leftX = -(b.y - a.y), leftY = b.x - a.x;
        if (leftX * (mid.x - c.x) + leftY * (mid.y - c.y) < 0) std::swap(a, b);
        const double t = std::clamp(ri.at, 0.0, 1.0);
        const Point2 tip{a.x + t * (b.x - a.x), a.y + t * (b.y - a.y)};
        const double ang = std::atan2(b.y - a.y, b.x - a.x) * 180.0 / 3.14159265358979323846;
        // Знак, параметр которого читался бы «вверх ногами» (линия, обращённая наружу вниз или
        // влево вниз), ставится на полке линии-выноски со стрелкой на линии поверхности
        // (ГОСТ 2.309, ГОСТ 2.316).
        const bool readable = ang > -90.0 + 1e-9 && ang <= 90.0 + 1e-9;
        if (readable) {
            auto sign = annotations::roughnessSign(tip, ang, ri.spec, style);
            if (!sign) return Error{sign.error().code, "sheet '" + sd.id + "', roughness '" + ri.id + "': " + sign.error().message};
            cs.roughness.emplace_back(std::move(sign).value());
        } else {
            const double len = std::hypot(leftX, leftY);
            const double nx = leftX / len * (leftX * (mid.x - c.x) + leftY * (mid.y - c.y) < 0 ? -1.0 : 1.0);
            const double ny = leftY / len * (leftX * (mid.x - c.x) + leftY * (mid.y - c.y) < 0 ? -1.0 : 1.0);
            // Выноска наружу на 10 мм и вбок под 45°, полка вправо длиной 2,5·H знака.
            const double out = 10.0;
            const Point2 knee{tip.x + out * nx + out * 0.7, tip.y + out * ny};
            const double shelf = 2.5 * ri.spec.heightFactor * style.textHeight;
            auto lead = annotations::frameLeader({knee, tip}, style);
            if (!lead) return lead.error();
            annotations::SymbolGeometry g = std::move(lead).value();
            g.lines.push_back({knee, {knee.x + shelf, knee.y}});
            auto sign = annotations::roughnessSign({knee.x + 0.3 * shelf, knee.y}, 0.0, ri.spec, style);
            if (!sign) return Error{sign.error().code, "sheet '" + sd.id + "', roughness '" + ri.id + "': " + sign.error().message};
            g.append(sign.value());
            cs.roughness.emplace_back(std::move(g));
        }
    }

    // 6а. Допуски формы и расположения (ГОСТ 2.308): рамка снаружи вида на расстоянии 12 мм
    // от линии, соединительная линия от ближней стороны рамки к линии со стрелкой.
    for (ToleranceItem& ti : sd.tolerances) {
        const ComputedView& cv = cs.views[indexOf.at(ti.view)];
        std::string reason;
        auto pl = placeOnEdge(cv, ti.edge, ti.at, reason);
        if (!pl) {
            report.dangling.push_back(sd.id + "/" + ti.id + ": " + reason);
            cs.tolerances.emplace_back(std::nullopt);
            continue;
        }
        auto fail = [&](const Error& e) { return Error{e.code, "sheet '" + sd.id + "', tolerance '" + ti.id + "': " + e.message}; };
        // Пробная рамка в начале координат — для габарита.
        auto probe = annotations::featureControlFrame({0, 0}, ti.frame, style);
        if (!probe) return fail(probe.error());
        const double fw = probe.value().box.width(), fh = probe.value().box.height();
        const double out = 12.0;
        const Point2 knee{pl->tip.x + out * pl->outward.x, pl->tip.y + out * pl->outward.y};
        // Рамка — горизонтально; конец соединительной линии — середина ближней к линии стороны.
        Point2 origin, attach;
        if (std::abs(pl->outward.y) >= std::abs(pl->outward.x)) {
            origin = {knee.x - 0.5 * fw, pl->outward.y > 0 ? knee.y : knee.y - fh};
            attach = {knee.x, pl->outward.y > 0 ? origin.y : origin.y + fh};
        } else {
            origin = {pl->outward.x > 0 ? knee.x : knee.x - fw, knee.y - 0.5 * fh};
            attach = {pl->outward.x > 0 ? origin.x : origin.x + fw, knee.y};
        }
        auto frame = annotations::featureControlFrame(origin, ti.frame, style);
        if (!frame) return fail(frame.error());
        auto lead = annotations::frameLeader({attach, pl->tip}, style);
        if (!lead) return fail(lead.error());
        annotations::SymbolGeometry g = std::move(frame).value().geometry;
        g.append(lead.value());
        cs.tolerances.emplace_back(std::move(g));
    }
    // 6б. Обозначения баз (ГОСТ 2.308): треугольник на линии снаружи вида.
    for (DatumItem& di : sd.datums) {
        const ComputedView& cv = cs.views[indexOf.at(di.view)];
        std::string reason;
        auto pl = placeOnEdge(cv, di.edge, di.at, reason);
        if (!pl) {
            report.dangling.push_back(sd.id + "/" + di.id + ": " + reason);
            cs.datums.emplace_back(std::nullopt);
            continue;
        }
        auto g = annotations::datumSymbol(pl->tip, pl->angleDeg, di.letter, 5.0, style);
        if (!g) return Error{g.error().code, "sheet '" + sd.id + "', datum '" + di.id + "': " + g.error().message};
        cs.datums.emplace_back(std::move(g).value());
    }
    return std::monostate{};
}

Status DrawingDocument::updatePositions(UpdateCtx& u, SheetCtx& c) {
    SheetDef& sd = c.sd;
    ComputedSheet& cs = c.cs;
    auto& indexOf = c.indexOf;
    auto& manualDefinitions = c.manualDefinitions;
    auto& arrangedManual = c.arrangedManual;
    auto& edgePosition = c.edgePosition;
    const ModelSnapshot& model = u.model;
    UpdateReport& report = u.report;
    annotations::AnnotationStyle& style = u.style;
    const ModelBinding& binding = u.binding;
    const std::vector<modeling::ThreadInfo>& threadInfos = u.threadInfos;
    const annotations::Specification* spec = u.spec;
    // 7. Позиции по спецификации (ГОСТ 2.109). Сначала ручные: точка выноски на видимой линии
    // выбранного ребра, номер — позиция детали, которой принадлежит ребро.
    // Определение с позицией для каждого ребра (0 — нет): деталь или подсборка-сборочная единица.
    if (model.kind == ModelKind::Assembly && spec) {
        edgePosition.assign(model.edgeOwner.size(), assembly_v2::DefinitionId(0));
        for (std::uint32_t e = 0; e < edgePosition.size(); ++e)
            if (auto o = positionOwner(model, e, *spec)) edgePosition[e] = *o;
    }
    if (!sd.balloons.empty() && model.kind != ModelKind::Assembly)
        return invalid("sheet '" + sd.id + "': positions need an assembly model");
    for (BalloonItem& bi : sd.balloons) {
        const ComputedView& cv = cs.views[indexOf.at(bi.view)];
        ModelRef ref;
        ref.kind = annotations::RefKind::Edge;
        ref.persistent = bi.edge;
        auto rb = annotations::rebindRef(ref, binding);
        std::optional<std::pair<Point2, double>> best;
        if (rb.ok) {
            for (const ViewEdge& e : cv.sheetView.view.edges) {
                if (e.visibility != Visibility::Visible || !e.edgeIndex || *e.edgeIndex != ref.index) continue;
                auto p = pickPoint(e.curve);
                if (p && (!best || p->second > best->second)) best = p;
            }
        }
        std::optional<int> position;
        std::optional<assembly_v2::DefinitionId> owner;
        if (rb.ok) {
            owner = positionOwner(model, ref.index, *spec);
            if (owner) position = spec->positionOf(*owner);
        }
        if (!rb.ok || !best || !position) {
            report.dangling.push_back(sd.id + "/" + bi.id + ": " +
                                      (!rb.ok   ? "reference is broken: " + rb.detail
                                       : !best ? "edge is not shown as a visible line in view '" + bi.view + "'"
                                               : "the part of the edge has no position in the specification"));
            cs.manualBalloons.emplace_back(std::nullopt);
            continue;
        }
        bi.edge = ref.persistent;
        annotations::Balloon b;
        b.definition = *owner;
        b.target = cv.sheetView.toSheet(best->first);
        b.at = bi.at && !bi.arranged ? *bi.at : Point2{b.target.x + 12.0, b.target.y + 8.0};
        b.text = std::to_string(*position);
        manualDefinitions.insert(*owner);
        if (bi.arranged) arrangedManual.push_back({cs.manualBalloons.size(), bi.view});
        cs.manualBalloons.emplace_back(std::move(b));
    }
    // Таблица параметров зубчатого венца (ГОСТ 2.403) по венцу модели.
    cs.gearTable.clear();
    if (sd.gearTable) {
        if (sd.gearTable->gear >= model.gears.size())
            return invalid("sheet '" + sd.id + "': gear table refers to gear #" + std::to_string(sd.gearTable->gear + 1) +
                           ", the model has " + std::to_string(model.gears.size()));
        auto rows = annotations::gearTableRows(model.gears[sd.gearTable->gear].gear, *sd.gearTable);
        if (!rows) return Error{rows.error().code, "sheet '" + sd.id + "', gear table: " + rows.error().message};
        cs.gearTable = std::move(rows).value();
    }
    // Размеры резьбы: грань по ссылке → резьба на виде → размер с обозначением (ГОСТ 2.311, п. 5).
    cs.threadNotes.clear();
    for (ThreadNoteItem& tn : sd.threadNotes) {
        const ComputedView& cv = cs.views[indexOf.at(tn.view)];
        ModelRef ref;
        ref.kind = annotations::RefKind::Face;
        ref.persistent = tn.face;
        auto rb = annotations::rebindRef(ref, binding);
        const annotations::ThreadImage* image = nullptr;
        if (rb.ok) {
            for (const annotations::ThreadImage& t : cv.threads) {
                if (std::find(t.faces.begin(), t.faces.end(), ref.index) != t.faces.end()) image = &t;
            }
        }
        DimensionResult res;
        if (!image || image->aspect == annotations::ThreadAspect::Oblique) {
            res.state = DimensionState::Dangling;
            const bool isThread = rb.ok && std::any_of(threadInfos.begin(), threadInfos.end(),
                                                       [&](const modeling::ThreadInfo& t) { return t.face == ref.index; });
            res.reason = !rb.ok      ? "reference is broken: " + rb.detail
                         : !isThread ? "the face carries no thread"
                         : image     ? "thread dimensions are not placed on an axonometric view '" + tn.view + "'"
                                     : "the thread is not shown in view '" + tn.view + "'";
            report.dangling.push_back(sd.id + "/" + tn.id + ": " + res.reason);
        } else {
            auto r = annotations::threadDimension(*image, cv.sheetView, tn.def, style);
            if (!r) return Error{r.error().code, "sheet '" + sd.id + "', thread '" + tn.id + "': " + r.error().message};
            res = std::move(r).value();
            tn.face = ref.persistent;
        }
        cs.threadNotes.push_back(std::move(res));
    }
    return std::monostate{};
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
                const bool isSection = v.kind == ViewKind::Section || !v.def.localSections.empty();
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
