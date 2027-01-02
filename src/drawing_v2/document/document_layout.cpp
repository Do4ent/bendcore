// DrawingDocument::update, sheet phases: bend and hole tables, layout and scales (GOST 2.302),
// title block (GOST 2.104).

#include "document_internal.hpp"
#include "items/item_kind.hpp"
#include "items/table_placement.hpp"

namespace bendcore::drawing_v2::document {

Status DrawingDocument::updateTables(UpdateCtx& u, SheetCtx& c) {
    ComputedSheet& cs = c.cs;
    auto& tablesHeight = c.tablesHeight;
    // Таблицы гибов развёртки и отверстий (до компоновки: высота резервируется в правом верхнем
    // углу листа, docs/drawing/SHEET_METAL_VIEWS.md).
    cs.bendTable.reset();
    cs.holeTables.clear();
    cs.coordinateTables.clear();
    cs.holeNotes.clear();
    cs.tableColumnWidths.clear();
    cs.tableFlows.clear();
    cs.freeTables.clear();
    cs.carriedTables.clear();
    cs.carriedTableHeight = 0.0;
    tablesHeight = 0.0;
    c.tableColumns = TableColumns{};
    c.groupTableRoom = c.si == 0 && group_ ? annotations::groupTableHeight(group_->table, groupTableOptions(u.style.font)) : 0.0;
    if (auto st = items::beginTableColumns(u, c); !st) return st;
    if (auto st = items::resolveStage(items::ResolveStage::Tables, u, c); !st) return st;
    cs.tableColumnWidths = c.tableColumns.width;
    items::locateFreeTables(u, c);
    return std::monostate{};
}

Status DrawingDocument::updateLayout(UpdateCtx& u, SheetCtx& c) {
    SheetDef& sd = c.sd;
    const std::size_t si = c.si;
    ComputedSheet& cs = c.cs;
    auto& projected = c.projected;
    auto& tablesHeight = c.tablesHeight;
    auto& anyGroup = c.anyGroup;
    auto& hasSecondary = c.hasSecondary;
    auto& reg = c.reg;
    auto& group = c.group;
    auto& pg = c.pg;
    auto& secondary = c.secondary;
    auto& secScale = c.secScale;
    auto& secAnchor = c.secAnchor;
    UpdateReport& report = u.report;
    annotations::AnnotationStyle& style = u.style;
    // 3. Компоновка.
    // Лист без главного вида (только развёртки) размещает виды в области группы целиком.
    anyGroup = std::any_of(sd.views.begin(), sd.views.end(), [](const ViewDef& v) { return isGroupView(v); });
    hasSecondary = false;
    for (const ViewDef& v : sd.views) hasSecondary = hasSecondary || (!isGroupView(v) && !isOverlay(v) && anyGroup);
    const double groupTableRoom = c.groupTableRoom;
    reg = computeRegions(cs.sheet, sd, settings_, hasSecondary, style, groupTableRoom, tablesHeight,
                         items::tablesBandHeight(c.tableColumns));
    if (!reg.group.valid()) return invalid("sheet '" + sd.id + "': no room for views on the sheet");

    for (const ViewDef& v : sd.views)
        if (isGroupView(v)) group.push_back(&v);
    if (group.empty()) {
        // Лист без видов: масштаб графы 6 — заданный или 1:1.
        pg.scale = sd.scale ? *sd.scale : ScaleRatio{1, 1};
    } else {
        std::vector<ScaleRatio> candidates = sd.scale ? std::vector<ScaleRatio>{*sd.scale} : scalesUpTo(settings_.maxScale);
        bool placedOk = false;
        for (const ScaleRatio& s : candidates) {
            std::map<std::string, SheetView> placed;
            Box2 all;
            for (const ViewDef* v : group) {
                SheetView sv = sheetViewOf(*v, projected[v->id], s.value(), {0, 0});
                if (v->kind != ViewKind::Base) sv.anchor = alignedAnchor(placed.at(v->parent), sv, *v->side, settings_.viewGap);
                Box2 b = sv.sheetBounds();
                if (v->kind == ViewKind::Section) b = inflate(b, kLabelRoom);
                all.add({b.minX, b.minY});
                all.add({b.maxX, b.maxY});
                placed.emplace(v->id, std::move(sv));
            }
            const bool fits = all.width() <= reg.group.w() && all.height() <= reg.group.h();
            if (!fits && !sd.scale) continue;
            if (!fits) report.warnings.push_back("sheet '" + sd.id + "': views at " + s.label() + " exceed the view area");
            Point2 c{0.5 * (reg.group.x0 + reg.group.x1), 0.5 * (reg.group.y0 + reg.group.y1)};
            const ViewDef* base = group.front();
            if (base->position) c = *base->position;
            const double dx = c.x - 0.5 * (all.minX + all.maxX), dy = c.y - 0.5 * (all.minY + all.maxY);
            pg.scale = s;
            for (auto& [id, sv] : placed) pg.anchors[id] = {sv.anchor.x + dx, sv.anchor.y + dy};
            placedOk = true;
            break;
        }
        if (!placedOk) return invalid("sheet '" + sd.id + "': the views do not fit the sheet at any GOST 2.302 scale");
    }
    cs.scale = pg.scale;

    // Виды вне проекционной связи. Без положения — столбцом в своей области (ячейка на вид);
    // масштаб без явного значения уменьшается до помещающегося в ячейку. С явным положением
    // (ViewDef::position) вид не ограничивается ячейкой: центр — заданная точка, масштаб —
    // заданный (или масштаб листа). Явный масштаб не уменьшается и без положения; выход за
    // ячейку, перекрытие видов, основной надписи и рамки — предупреждения (проверка ниже).
    for (const ViewDef& v : sd.views)
        if (!isGroupView(v) && !isOverlay(v)) secondary.push_back(&v);
    if (!secondary.empty()) {
        Rect2 area = reg.secondary.valid() && anyGroup ? reg.secondary : reg.group;
        std::size_t cells = 0;
        for (const ViewDef* v : secondary) cells += v->position ? 0 : 1;
        const double slotH = area.h() / double(std::max<std::size_t>(cells, 1));
        std::size_t k = 0;  // номер ячейки
        for (const ViewDef* vp : secondary) {
            const ViewDef& v = *vp;
            const ProjectedView& pv = projected[v.id];
            const double factor =
                v.kind == ViewKind::Axonometric ? axonometricFactor(v.axonometry, settings_.reducedAxonometry) : 1.0;
            const double room = v.kind == ViewKind::Axonometric ? 0.0 : kLabelRoom;
            ScaleRatio want = pg.scale;
            if (v.scale) {
                want = *v.scale;
            } else if (v.kind == ViewKind::Detail) {
                // Ближайший масштаб ряда не меньше удвоенного масштаба листа.
                for (auto it = gostScales().rbegin(); it != gostScales().rend(); ++it) {
                    if (it->value() >= 2.0 * pg.scale.value() - 1e-12) {
                        want = *it;
                        break;
                    }
                }
            }
            ScaleRatio chosen = want;
            Point2 c;
            if (v.position) {
                c = *v.position;
            } else {
                const Rect2 slot{area.x0, area.y1 - slotH * double(k + 1), area.x1, area.y1 - slotH * double(k)};
                ++k;
                auto fitsAt = [&](const ScaleRatio& s) {
                    const double sc = s.value() * factor;
                    if (v.breaks.empty() && v.crop.empty())
                        return pv.bounds.width() * sc <= slot.w() && pv.bounds.height() * sc + room <= slot.h();
                    const Box2 b = sheetViewOf(v, pv, sc, {0, 0}).sheetBounds();
                    return b.width() <= slot.w() && b.height() + room <= slot.h();
                };
                if (!fitsAt(want)) {
                    if (v.scale) {
                        report.warnings.push_back("sheet '" + sd.id + "': view '" + v.id + "' at " + want.label() +
                                                  " does not fit its cell; set its position on the sheet");
                    } else {
                        bool found = false;
                        for (const ScaleRatio& s : gostScales()) {
                            if (s.value() > want.value() + 1e-12) continue;
                            if (fitsAt(s)) {
                                chosen = s;
                                found = true;
                                break;
                            }
                        }
                        if (!found) return invalid("sheet '" + sd.id + "': view '" + v.id + "' does not fit its area");
                    }
                }
                c = {0.5 * (slot.x0 + slot.x1), 0.5 * (slot.y0 + slot.y1)};
            }
            secScale[v.id] = {chosen.value() * factor, chosen};
            secAnchor[v.id] = v.breaks.empty() && v.crop.empty()
                                  ? anchorForCenter(pv, chosen.value() * factor, c, room)
                                  : anchorForCenter(sheetViewOf(v, pv, chosen.value() * factor, {0, 0}), c, room);
        }
    }
    // A1d: overlaid sections - the scale of the marking view, the centre of the figure (the middle of its bounding box) at the trace
    // of the plane: the projection of the plane point onto the marking view. They come after their views are placed.
    for (const ViewDef& v : sd.views) {
        if (!isOverlay(v)) continue;
        const ProjectedView& pv = projected[v.id];
        const ProjectedView& mark = projected.at(v.markView);
        double scale = 1.0;
        ScaleRatio ratio = pg.scale;
        Point2 anchor{0, 0};
        const auto markDef = std::find_if(sd.views.begin(), sd.views.end(), [&](const ViewDef& w) { return w.id == v.markView; });
        if (isGroupView(*markDef)) {
            scale = pg.scale.value();
            anchor = pg.anchors.at(v.markView);
        } else {
            scale = secScale.at(v.markView).first;
            ratio = secScale.at(v.markView).second;
            anchor = secAnchor.at(v.markView);
        }
        const Point2 trace = sheetViewOf(*markDef, mark, scale, anchor).toSheet(mark.frame.project(v.planePoint));
        secScale[v.id] = {scale, ratio};
        secAnchor[v.id] = anchorForCenter(pv, scale, trace, 0.0);
    }
    return std::monostate{};
}

TitleValues DrawingDocument::titleValuesOf(const SheetDef& sd, const ModelSnapshot& model) const {
    TitleValues v;
    // Деталь: свойства документа детали поверх записанных в чертеже; графы листа — поверх всего.
    const ModelProperties mp =
        model.kind == ModelKind::Part ? titleProperties(models_.front().properties, model.documentProperties) : model.properties;
    v.designation = !sd.title.designation.empty() ? sd.title.designation
                                                   : (mp.designation + (model.kind == ModelKind::Assembly && !mp.designation.empty() ? " СБ" : ""));
    v.name = !sd.title.name.empty() ? sd.title.name : mp.name;
    v.material = !sd.title.material.empty() ? sd.title.material : (model.kind == ModelKind::Part ? mp.material : "");
    v.mass = !sd.title.mass.empty() ? sd.title.mass : (model.massKg ? formatMass(*model.massKg) : "");
    if (group_) {
        // Групповой чертёж: обозначение и наименование базового исполнения; масса и материал,
        // различающиеся у исполнений, — «См. табл.» (значения — в таблице исполнений).
        const ConfigurationSnapshot& base = model.configurations.front();
        if (sd.title.designation.empty() && !group_->baseDesignation.empty()) v.designation = group_->baseDesignation;
        if (sd.title.name.empty() && !base.name.empty()) v.name = base.name;
        auto inTable = [&](const char* key) {
            return std::any_of(group_->columns.begin(), group_->columns.end(), [&](const GroupColumn& c) { return c.key == key; });
        };
        bool massDiffers = false, materialDiffers = false;
        for (const ConfigurationSnapshot& c : model.configurations) {
            massDiffers = massDiffers || (c.massKg && base.massKg ? formatMass(*c.massKg) != formatMass(*base.massKg)
                                                                  : c.massKg.has_value() != base.massKg.has_value());
            materialDiffers = materialDiffers || c.material != base.material;
        }
        if (sd.title.mass.empty() && massDiffers) v.mass = inTable("mass") ? "См. табл." : "";
        if (sd.title.material.empty()) v.material = materialDiffers ? "См. табл." : base.material;
    }
    v.organization = !sd.title.organization.empty() ? sd.title.organization : mp.organization;
    v.developer = !sd.title.developer.surname.empty() ? sd.title.developer.surname : mp.developer;
    return v;
}

Status DrawingDocument::updateTitleBlock(UpdateCtx& u, SheetCtx& c) {
    SheetDef& sd = c.sd;
    ComputedSheet& cs = c.cs;
    const ModelSnapshot& model = u.model;
    // 8. Основная надпись.
    TitleBlockData& td = cs.title;
    const TitleValues values = titleValuesOf(sd, model);
    td.designation = values.designation;
    td.name = values.name;
    td.material = values.material;
    td.mass = values.mass;
    td.litera = sd.title.litera;
    td.organization = values.organization;
    td.developer = sd.title.developer;
    td.developer.surname = values.developer;
    td.checker = sd.title.checker;
    td.techControl = sd.title.techControl;
    td.normControl = sd.title.normControl;
    td.approver = sd.title.approver;
    td.scale = cs.scale.label();
    td.sheet = cs.index;
    td.sheets = cs.count;
    // Основная надпись ISO 7200: общие поля — из граф ЕСКД, остальные — из TitleFields.
    Iso7200Data& iso = cs.isoTitle;
    iso.language = sd.title.language.empty() ? "ru" : sd.title.language;
    const bool ru = iso.language.compare(0, 2, "ru") == 0;
    iso.legalOwner = td.organization;
    iso.identification = td.designation;
    iso.title = td.name;
    iso.documentType = !sd.title.documentType.empty()
                           ? sd.title.documentType
                           : (model.kind == ModelKind::Assembly ? (ru ? "Сборочный чертёж" : "Assembly drawing")
                                                                : (ru ? "Чертёж детали" : "Detail drawing"));
    iso.documentStatus = sd.title.documentStatus;
    iso.revision = sd.title.revision;
    iso.issueDate = sd.title.issueDate;
    iso.sheet = cs.index;
    iso.sheets = cs.count;
    iso.creator = td.developer.surname;
    iso.approver = td.approver.surname;
    iso.department = sd.title.department;
    iso.scale = td.scale;
    iso.projection = settings_.projection == ProjectionMethod::FirstAngle ? ProjectionSymbol::FirstAngle : ProjectionSymbol::ThirdAngle;
    return std::monostate{};
}

}  // namespace bendcore::drawing_v2::document
