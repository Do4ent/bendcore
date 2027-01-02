// Документ чертежа: проверка определений, обновление по модели (виды через кэш, компоновка,
// масштабы ГОСТ 2.302, переразрешение ссылок размеров и знаков, позиции по спецификации,
// основная надпись) и вывод листов. docs/drawing/DRAWING_DOCUMENT.md.

#include "document_internal.hpp"

namespace bendcore::drawing_v2::document {


Status DrawingDocument::setAutoBalloon(const std::string& sheet, const std::string& view, assembly_v2::DefinitionId definition,
                                      std::optional<Point2> at) {
    SheetDef* sd = findSheet(sheet);
    if (!sd) return invalid("move position shelf: no sheet '" + sheet + "'");
    auto v = std::find_if(sd->views.begin(), sd->views.end(), [&](const ViewDef& x) { return x.id == view; });
    if (v == sd->views.end()) return invalid("move position shelf: no view '" + view + "' on sheet '" + sheet + "'");
    if (at && (!std::isfinite(at->x) || !std::isfinite(at->y))) return invalid("move position shelf: the point is not finite");
    if (!at) {
        v->balloonShelves.erase(definition);
        return okStatus();
    }
    // Позиция могла быть перенесена на этот вид с вида с autoBalloons (скрытая часть на разрезе).
    if (!v->autoBalloons && std::none_of(sd->views.begin(), sd->views.end(), [](const ViewDef& x) { return x.autoBalloons; }))
        return invalid("move position shelf: view '" + view + "' has no positions by the specification");
    v->balloonShelves[definition] = *at;
    return okStatus();
}

Result<std::size_t> DrawingDocument::arrangeBalloons(const std::string& sheet, const std::string& view) {
    SheetDef* sd = findSheet(sheet);
    if (!sd) return invalid("arrange positions: no sheet '" + sheet + "'");
    if (!view.empty() && std::none_of(sd->views.begin(), sd->views.end(), [&](const ViewDef& v) { return v.id == view; }))
        return invalid("arrange positions: no view '" + view + "' on sheet '" + sheet + "'");
    std::size_t n = 0;
    for (BalloonItem& b : sd->balloons) {
        if (!view.empty() && b.view != view) continue;
        b.arranged = true;
        b.at.reset();
        ++n;
    }
    // Полки автоматических позиций, перенесённые мышью, возвращаются на линию полок.
    for (ViewDef& v : sd->views)
        if (view.empty() || v.id == view) {
            n += v.balloonShelves.size();
            v.balloonShelves.clear();
        }
    return n;
}

Result<annotations::ArrangeResult> DrawingDocument::arrangeDimensions(const ModelSnapshot& model, const std::string& sheet,
                                                                      const std::string& view,
                                                                      const annotations::ArrangeOptions& options) {
    if (!computed()) return invalid("arrange dimensions: the drawing is not updated");
    SheetDef* sd = findSheet(sheet);
    const ComputedSheet* cs = nullptr;
    for (const ComputedSheet& c : computed_)
        if (c.id == sheet) cs = &c;
    if (!sd || !cs) return invalid("arrange dimensions: no sheet '" + sheet + "'");
    const ComputedView* cv = nullptr;
    for (const ComputedView& v : cs->views)
        if (v.id == view) cv = &v;
    if (!cv) return invalid("arrange dimensions: no view '" + view + "' on sheet '" + sheet + "'");
    if (model.shape.isNull() || !model.named) return invalid("arrange dimensions: empty model snapshot");
    auto bindingR = model.historyNames ? ModelBinding::fromNamedShape(*model.named) : ModelBinding::fromShape(model.shape);
    if (!bindingR) return bindingR.error();
    annotations::AnnotationStyle style;
    style.font = textMetrics(font_);
    style.referenceMark = referenceMarkOf(settings_.sheetStyle);
    std::vector<std::size_t> items;
    std::vector<annotations::DimensionDef> defs;
    for (std::size_t i = 0; i < sd->dimensions.size(); ++i) {
        if (sd->dimensions[i].view != view) continue;
        items.push_back(i);
        defs.push_back(sd->dimensions[i].def);
        defs.back().letter = groupLetterOf(sd->id, sd->dimensions[i].id);
    }
    auto r = annotations::arrangeDimensions(defs, bindingR.value(), cv->sheetView, style, options);
    if (!r) return r.error();
    // Размеры групп (цепочка, от базы): общий отсчёт offsetFrom возвращается, offset пересчитывается
    // так, чтобы размерная линия осталась там, куда её поставила компоновка; звенья цепочки — на
    // одной линии (самой дальней из поставленных), порядок линий от базы — при обновлении.
    auto linePos = [&](const annotations::DimensionDef& def) -> std::optional<double> {
        auto ev = annotations::evaluateDimension(def, bindingR.value(), cv->sheetView, style);
        if (!ev || ev.value().state != DimensionState::Ok || ev.value().geometry.dimensionLines.empty()) return std::nullopt;
        const LineSeg& l = ev.value().geometry.dimensionLines.front();
        return def.type == annotations::DimensionType::Horizontal ? l.a.y : l.a.x;
    };
    std::map<std::string, std::vector<std::size_t>> groups;  // группа → индексы в items
    for (std::size_t k = 0; k < items.size(); ++k) {
        DimensionItem& it = sd->dimensions[items[k]];
        annotations::DimensionDef def = r.value().defs[k];
        if (!it.group.empty() && !it.def.offsetFrom.empty() &&
            (def.type == annotations::DimensionType::Horizontal || def.type == annotations::DimensionType::Vertical)) {
            const auto want = linePos(def);
            annotations::DimensionDef g = def;
            g.offsetFrom = it.def.offsetFrom;
            const auto p0 = linePos(g);
            annotations::DimensionDef g1 = g;
            g1.offset += 1.0;
            const auto p1 = linePos(g1);
            if (want && p0 && p1 && std::abs(*p1 - *p0) > 1e-9) {
                g.offset += (*want - *p0) / (*p1 - *p0);
                def = g;
                groups[it.group].push_back(k);
            }
        }
        it.def = def;
    }
    for (const auto& [gid, ks] : groups) {
        DimensionItem& head = sd->dimensions[items[ks.front()]];
        if (head.groupMode != DimensionGroupMode::Chain) continue;
        double far = 0.0;
        for (std::size_t k : ks) {
            const double o = sd->dimensions[items[k]].def.offset;
            if (std::abs(o) > std::abs(far)) far = o;
        }
        for (std::size_t k : ks) sd->dimensions[items[k]].def.offset = far;
    }
    for (std::size_t k = 0; k < items.size(); ++k) r.value().defs[k] = sd->dimensions[items[k]].def;
    return r;
}

const char* toString(DimensionGroupMode mode) noexcept {
    return mode == DimensionGroupMode::Baseline ? "baseline" : mode == DimensionGroupMode::Ordinate ? "ordinate" : "chain";
}

Status DrawingDocument::moveDimension(const ModelSnapshot& model, const std::string& sheet, const std::string& id, Point2 target) {
    if (!computed()) return invalid("move dimension: the drawing is not updated");
    if (!std::isfinite(target.x) || !std::isfinite(target.y)) return invalid("move dimension: the point is not finite");
    SheetDef* sd = findSheet(sheet);
    const ComputedSheet* cs = nullptr;
    for (const ComputedSheet& c : computed_)
        if (c.id == sheet) cs = &c;
    if (!sd || !cs) return invalid("move dimension: no sheet '" + sheet + "'");
    auto it = std::find_if(sd->dimensions.begin(), sd->dimensions.end(), [&](const DimensionItem& d) { return d.id == id; });
    if (it == sd->dimensions.end()) return invalid("move dimension: no dimension '" + id + "' on sheet '" + sheet + "'");
    const ComputedView* cv = nullptr;
    for (const ComputedView& v : cs->views)
        if (v.id == it->view) cv = &v;
    if (!cv) return invalid("move dimension: no view '" + it->view + "' on sheet '" + sheet + "'");
    if (model.shape.isNull() || !model.named) return invalid("move dimension: empty model snapshot");
    auto bindingR = model.historyNames ? ModelBinding::fromNamedShape(*model.named) : ModelBinding::fromShape(model.shape);
    if (!bindingR) return bindingR.error();
    annotations::AnnotationStyle style;
    style.font = textMetrics(font_);
    style.referenceMark = referenceMarkOf(settings_.sheetStyle);
    annotations::DimensionDef lettered = it->def;
    lettered.letter = groupLetterOf(sheet, id);  // ширина надписи группового чертежа — по букве
    auto moved = annotations::moveDimensionTo(lettered, bindingR.value(), cv->sheetView, target, style);
    if (!moved) return moved.error();
    const double delta = moved.value().offset - it->def.offset;
    if (it->group.empty()) {
        it->def = std::move(moved).value();
        it->def.letter.clear();
        return okStatus();
    }
    // Группа: все размерные линии — на ту же величину; сторона изображения не меняется.
    std::vector<DimensionItem*> members;
    for (DimensionItem& d : sd->dimensions)
        if (d.group == it->group) members.push_back(&d);
    double minAbs = 1e300;
    for (const DimensionItem* d : members) minAbs = std::min(minAbs, std::abs(d->def.offset));
    const double sign = it->def.offset >= 0 ? 1.0 : -1.0;
    double step = delta * sign;  // приращение |offset|
    // Как у одиночного размера (moveDimensionTo): линия, перешедшая бы через точки привязки на
    // другую сторону, остаётся на прежней стороне в 2 мм.
    if (minAbs + step <= 0.0) step = 2.0 - minAbs;
    for (DimensionItem* d : members) d->def.offset += (d->def.offset >= 0 ? 1.0 : -1.0) * step;
    it->def.textShift = moved.value().textShift;
    return okStatus();
}

const char* toString(ViewKind kind) noexcept {
    switch (kind) {
        case ViewKind::Base: return "base";
        case ViewKind::Projected: return "projected";
        case ViewKind::Axonometric: return "axonometric";
        case ViewKind::Section: return "section";
        case ViewKind::Detail: return "detail";
        case ViewKind::Auxiliary: return "auxiliary";
        case ViewKind::Flat: return "flat";
    }
    return "base";
}

const char* toString(SheetStyle style) noexcept { return style == SheetStyle::Iso7200 ? "iso7200" : "eskd"; }

annotations::ReferenceMark referenceMarkOf(SheetStyle style) noexcept {
    return style == SheetStyle::Iso7200 ? annotations::ReferenceMark::Parentheses : annotations::ReferenceMark::Asterisk;
}

std::size_t DrawingDocument::setProjectionMethod(views::ProjectionMethod method) {
    if (settings_.projection == method) return 0;
    settings_.projection = method;
    std::size_t moved = 0;
    for (SheetDef& sd : sheets_)
        for (ViewDef& v : sd.views) {
            if (!v.side || (v.kind != ViewKind::Projected && v.kind != ViewKind::Section)) continue;
            switch (*v.side) {
                case SheetSide::Above: v.side = SheetSide::Below; break;
                case SheetSide::Below: v.side = SheetSide::Above; break;
                case SheetSide::LeftOf: v.side = SheetSide::RightOf; break;
                case SheetSide::RightOf: v.side = SheetSide::LeftOf; break;
            }
            ++moved;
        }
    return moved;
}

SheetDef* DrawingDocument::findSheet(const std::string& id) {
    for (SheetDef& s : sheets_)
        if (s.id == id) return &s;
    return nullptr;
}

StalenessReport DrawingDocument::checkModel(const ModelSnapshot& model) const {
    StalenessReport r;
    r.storedHash = models_.front().resultHash;
    r.currentHash = hashHex(model.contentHash);
    r.modelChanged = r.storedHash != r.currentHash;
    if (r.modelChanged) {
        for (const SheetDef& s : sheets_) {
            for (const ViewDef& v : s.views) r.staleViews.push_back(s.id + "/" + v.id);
            for (const DimensionItem& d : s.dimensions) r.dimensions.push_back(s.id + "/" + d.id);
        }
    }
    return r;
}


std::map<std::uint32_t, std::string> DrawingDocument::positionZones() const {
    std::map<std::uint32_t, std::string> out;
    const TextMetrics* metrics = textMetrics(font_);
    annotations::AnnotationStyle style;
    style.font = metrics;
    style.referenceMark = referenceMarkOf(settings_.sheetStyle);
    for (const ComputedSheet& cs : computed_) {
        if (!cs.zones) continue;
        auto put = [&](const annotations::Balloon& b) {
            if (out.count(b.definition)) return;
            // Центр номера позиции: подпись полки (над полкой) или кружка.
            Point2 p = b.at;
            if (auto g = annotations::balloonGeometry(b, {}, style); g && !g.value().labels.empty()) {
                const annotations::DimensionLabel& l = g.value().labels.front();
                p = {l.position.x, l.position.y + l.height / 2.0};
            }
            out[b.definition] = zoneOf(*cs.zones, p);
        };
        for (const annotations::Balloon& b : cs.balloons) put(b);
        for (const auto& b : cs.manualBalloons)
            if (b) put(*b);
    }
    return out;
}

const TextMetrics* DrawingDocument::textMetrics(const TrueTypeFont* trueType) const {
    if (settings_.textFont == TextFont::Gost2304) return &gostStrokeFont();
    return trueType;
}

}  // namespace bendcore::drawing_v2::document
