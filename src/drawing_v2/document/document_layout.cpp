// DrawingDocument::update, sheet phases: bend and hole tables, layout and scales (GOST 2.302),
// title block (GOST 2.104).

#include "document_internal.hpp"

namespace bendcore::drawing_v2::document {

Status DrawingDocument::updateTables(UpdateCtx& u, SheetCtx& c) {
    SheetDef& sd = c.sd;
    ComputedSheet& cs = c.cs;
    auto& frames = c.frames;
    auto& indexOf = c.indexOf;
    auto& projected = c.projected;
    auto& tablesHeight = c.tablesHeight;
    const ModelSnapshot& model = u.model;
    UpdateReport& report = u.report;
    const ModelBinding& binding = u.binding;
    const std::vector<modeling::ThreadInfo>& threadInfos = u.threadInfos;

    // Таблицы гибов развёртки и отверстий (до компоновки: высота резервируется в правом верхнем
    // углу листа, docs/drawing/SHEET_METAL_VIEWS.md).
    cs.bendTable.reset();
    cs.holeTables.clear();
    tablesHeight = 0.0;
    if (sd.bendTable) {
        const ViewDef& bv = sd.views[indexOf.at(sd.bendTable->view)];
        const auto lines = annotations::flatBendLines(model.flat->pattern, frames.at(bv.id), bv.flatFlip);
        if (lines.empty()) {
            report.warnings.push_back("sheet '" + sd.id + "': the flat pattern has no bends, the bend table is not drawn");
        } else {
            cs.bendTable = annotations::bendTableSpec(lines);
            tablesHeight += annotations::tableHeight(*cs.bendTable) + 3.0;
        }
    }
    for (annotations::HoleTableDef& ht : sd.holeTables) {
        const ViewDef& hv = sd.views[indexOf.at(ht.view)];
        const bool flatView = hv.kind == ViewKind::Flat;
        const std::string tag = sd.id + "/" + ht.id;
        std::optional<kernel::TopologyIndex> flatTopology;
        if (flatView) {
            auto tp = kernel::TopologyIndex::build(kernel::Shape(model.flat->pattern.shape));
            if (!tp) return Error{tp.error().code, "sheet '" + sd.id + "', hole table '" + ht.id + "': " + tp.error().message};
            flatTopology = std::move(tp).value();
        }
        const kernel::TopologyIndex& topo = flatView ? *flatTopology : binding.topology();
        const std::vector<modeling::ThreadInfo> noThreads;
        annotations::HoleRecognitionOptions ro;
        ro.threadTolerance = ht.threadTolerance;
        ro.decimals = ht.decimals;
        if (ht.face) {
            ModelRef ref;
            ref.kind = annotations::RefKind::Face;
            ref.persistent = *ht.face;
            const auto rb = annotations::rebindRef(ref, binding);
            if (!rb.ok) {
                report.dangling.push_back(tag + ": reference is broken: " + rb.detail);
                cs.holeTables.emplace_back(std::nullopt);
                continue;
            }
            ro.face = ref.index;
            ht.face = ref.persistent;
        }
        auto rec = annotations::recognizeHoles(topo, flatView ? noThreads : threadInfos, frames.at(hv.id), ro);
        if (!rec) return Error{rec.error().code, "sheet '" + sd.id + "', hole table '" + ht.id + "': " + rec.error().message};
        if (rec.value().holes.empty()) {
            report.dangling.push_back(tag + ": no round holes on " + (ht.face ? "the face" : "the faces turned to the viewer of view '" + ht.view + "'"));
            cs.holeTables.emplace_back(std::nullopt);
            continue;
        }
        if (rec.value().skipped > 0)
            report.warnings.push_back("sheet '" + sd.id + "', hole table '" + ht.id + "': " + std::to_string(rec.value().skipped) +
                                      " non-round contour(s) are not in the table");
        Point2 origin = annotations::defaultHoleOrigin(rec.value(), topo, frames.at(hv.id));
        if (ht.origin) {
            auto rb = annotations::rebindRef(ht.origin->ref, binding);
            auto pt = rb.ok ? annotations::anchorPoint(*ht.origin, binding, projected.at(hv.id)) : Result<Point2>(Error{ErrorCode::OperationFailed, rb.detail});
            if (!pt) {
                report.dangling.push_back(tag + ": the origin point is lost: " + pt.error().message);
                cs.holeTables.emplace_back(std::nullopt);
                continue;
            }
            origin = pt.value();
        }
        origin = {origin.x + ht.originShift.x, origin.y + ht.originShift.y};
        auto table = annotations::buildHoleTable(rec.value(), ht.marking, origin, ht.decimals);
        if (!table) return Error{table.error().code, "sheet '" + sd.id + "', hole table '" + ht.id + "': " + table.error().message};
        tablesHeight += annotations::tableHeight(table.value().spec) + 3.0;
        cs.holeTables.emplace_back(std::move(table).value());
    }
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
    for (const ViewDef& v : sd.views) hasSecondary = hasSecondary || (!isGroupView(v) && anyGroup);
    const double groupTableRoom = si == 0 && group_ ? annotations::groupTableHeight(group_->table, groupTableOptions(style.font)) : 0.0;
    reg = computeRegions(cs.sheet, sd, settings_, hasSecondary, style, groupTableRoom, tablesHeight);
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
                SheetView sv{projected[v->id], s.value(), {0, 0}};
                if (v->kind != ViewKind::Base) sv.anchor = alignedAnchor(placed.at(v->parent), projected[v->id], s.value(), *v->side, settings_.viewGap);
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
        if (!isGroupView(v)) secondary.push_back(&v);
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
                    return pv.bounds.width() * sc <= slot.w() && pv.bounds.height() * sc + room <= slot.h();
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
            secAnchor[v.id] = anchorForCenter(pv, chosen.value() * factor, c, room);
        }
    }
    return std::monostate{};
}

Status DrawingDocument::updateTitleBlock(UpdateCtx& u, SheetCtx& c) {
    SheetDef& sd = c.sd;
    ComputedSheet& cs = c.cs;
    const ModelSnapshot& model = u.model;
    // 8. Основная надпись.
    TitleBlockData& td = cs.title;
    // Деталь: свойства документа детали поверх записанных в чертеже; графы листа — поверх всего.
    const ModelProperties mp =
        model.kind == ModelKind::Part ? titleProperties(models_.front().properties, model.documentProperties) : model.properties;
    td.designation = !sd.title.designation.empty() ? sd.title.designation
                                                   : (mp.designation + (model.kind == ModelKind::Assembly && !mp.designation.empty() ? " СБ" : ""));
    td.name = !sd.title.name.empty() ? sd.title.name : mp.name;
    td.material = !sd.title.material.empty() ? sd.title.material : (model.kind == ModelKind::Part ? mp.material : "");
    td.mass = !sd.title.mass.empty() ? sd.title.mass : (model.massKg ? formatMass(*model.massKg) : "");
    if (group_) {
        // Групповой чертёж: обозначение и наименование базового исполнения; масса и материал,
        // различающиеся у исполнений, — «См. табл.» (значения — в таблице исполнений).
        const ConfigurationSnapshot& base = model.configurations.front();
        if (sd.title.designation.empty() && !group_->baseDesignation.empty()) td.designation = group_->baseDesignation;
        if (sd.title.name.empty() && !base.name.empty()) td.name = base.name;
        auto inTable = [&](const char* key) {
            return std::any_of(group_->columns.begin(), group_->columns.end(), [&](const GroupColumn& c) { return c.key == key; });
        };
        bool massDiffers = false, materialDiffers = false;
        for (const ConfigurationSnapshot& c : model.configurations) {
            massDiffers = massDiffers || (c.massKg && base.massKg ? formatMass(*c.massKg) != formatMass(*base.massKg)
                                                                  : c.massKg.has_value() != base.massKg.has_value());
            materialDiffers = materialDiffers || c.material != base.material;
        }
        if (sd.title.mass.empty() && massDiffers) td.mass = inTable("mass") ? "См. табл." : "";
        if (sd.title.material.empty()) td.material = materialDiffers ? "См. табл." : base.material;
    }
    td.litera = sd.title.litera;
    td.organization = !sd.title.organization.empty() ? sd.title.organization : mp.organization;
    td.developer = sd.title.developer;
    if (td.developer.surname.empty()) td.developer.surname = mp.developer;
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
