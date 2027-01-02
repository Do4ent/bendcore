// DrawingDocument::update, sheet phases 1-4: view orientations, HLR and section requests,
// computed views (docs/drawing/DRAWING_DOCUMENT.md).

#include "document_internal.hpp"

namespace bendcore::drawing_v2::document {

Status DrawingDocument::updateSheetBegin(UpdateCtx& u, SheetCtx& c) {
    SheetDef& sd = c.sd;
    const std::size_t si = c.si;
    ComputedSheet& cs = c.cs;
    const int sheetCount = u.sheetCount;
    // ISO: основные форматы — ISO 216, кратные — удлинённые форматы ISO 5457 (табл. 2 и 3; размеры
    // те же, что у дополнительных форматов ГОСТ 2.301, табл. 2).
    auto sheetR = settings_.sheetStyle == SheetStyle::Iso7200
                      ? iso5457Sheet(int(sd.format.base), sd.format.multiplier, sd.format.orientation)
                      : gostSheet(sd.format.base, sd.format.multiplier, sd.format.orientation);
    if (!sheetR) return sheetR.error();
    cs.id = sd.id;
    cs.sheet = sheetR.value();
    cs.index = int(si) + 1;
    cs.count = sheetCount;
    if (settings_.zones.enabled) {
        // Зоны: ЕСКД — от осей рамки, русские буквы; ISO 5457 — от меток центрирования (осей
        // листа), латинские буквы.
        const bool iso = settings_.sheetStyle == SheetStyle::Iso7200;
        const Sheet& sh = cs.sheet;
        const Rect frame = iso ? Rect{kIso5457LeftMargin, kIso5457Margin, sh.widthMm - kIso5457Margin, sh.heightMm - kIso5457Margin}
                               : Rect{20.0, 5.0, sh.widthMm - 5.0, sh.heightMm - 5.0};
        const Point2 axis = iso ? Point2{sh.widthMm / 2.0, sh.heightMm / 2.0}
                                : Point2{(frame.x0 + frame.x1) / 2.0, (frame.y0 + frame.y1) / 2.0};
        auto grid = zoneGrid(Rect{0, 0, sh.widthMm, sh.heightMm}, frame, axis, iso ? ZoneLetters::Latin : ZoneLetters::Cyrillic, settings_.zones.fieldLength);
        if (!grid) return Error{grid.error().code, "sheet '" + sd.id + "': " + grid.error().message};
        cs.zones = std::move(grid).value();
    }
    return std::monostate{};
}

Status DrawingDocument::updateOrientations(UpdateCtx& u, SheetCtx& c) {
    SheetDef& sd = c.sd;
    auto& frames = c.frames;
    auto& indexOf = c.indexOf;
    auto& auxiliary = c.auxiliary;
    const ModelSnapshot& model = u.model;
    // 1. Ориентации видов.
    for (std::size_t vi = 0; vi < sd.views.size(); ++vi) {
        const ViewDef& v = sd.views[vi];
        indexOf[v.id] = vi;
        ViewFrame f;
        const std::string where = "sheet '" + sd.id + "', view '" + v.id + "'";
        switch (v.kind) {
            case ViewKind::Base: {
                auto fr = makeFrame(v.toward, v.right);
                if (!fr) return Error{fr.error().code, where + ": " + fr.error().message};
                f = fr.value();
                break;
            }
            case ViewKind::Projected: f = projectedFrame(frames.at(v.parent), *v.side, settings_.projection); break;
            case ViewKind::Axonometric: f = axonometricFrame(frames.at(v.parent), v.axonometry); break;
            case ViewKind::Section: {
                if (!v.sectionPath.empty()) {
                    // A1c: the orientation is the one of the first segment of the path (broken section, plane at an angle).
                    auto segs = brokenSectionSegments(frames.at(v.markView), v.sectionPath, v.sectionFlip);
                    if (!segs) return Error{segs.error().code, where + ": " + segs.error().message};
                    f = segs.value().front().frame;
                } else if (v.side) {
                    f = projectedFrame(frames.at(v.parent), *v.side, settings_.projection);
                } else {
                    auto fr = makeFrame(v.toward, v.right);
                    if (!fr) return Error{fr.error().code, where + ": " + fr.error().message};
                    f = fr.value();
                }
                break;
            }
            case ViewKind::Detail: f = frames.at(v.parent); break;
            case ViewKind::Auxiliary: {
                auto ax = auxiliaryViewFrame(frames.at(v.parent), v.toward, v.rotated);
                if (!ax) return Error{ax.error().code, where + ": " + ax.error().message};
                f = ax.value().frame;
                auxiliary[v.id] = ax.value();
                break;
            }
            case ViewKind::Flat: {
                if (!model.flat)
                    return invalid(where + ": " + (model.flatError.empty() ? "the model is not a sheet metal part: it has no flat pattern"
                                                                            : "no flat pattern: " + model.flatError));
                auto fr = annotations::flatPatternFrame(model.flat->pattern, {v.flatRotation, v.flatFlip});
                if (!fr) return Error{fr.error().code, where + ": " + fr.error().message};
                f = fr.value();
                break;
            }
        }
        if (v.kind == ViewKind::Section && v.sectionRotation != 0.0) {
            // A1d: the picture is turned counter-clockwise by the angle: the axes of the view roll round the sight the other way.
            const double a = v.sectionRotation * 3.14159265358979323846 / 180.0;
            const Vec3 up = f.up();
            f.right = std::cos(a) * f.right - std::sin(a) * up;
        }
        frames[v.id] = f;
    }
    return std::monostate{};
}

namespace {

// Cache key part of the local sections of a view (their geometry, depth and the line of the boundary).
std::uint64_t hashLocalSections(std::uint64_t key, const std::vector<LocalSection>& cuts) {
    for (const LocalSection& c : cuts) {
        key = fnvDouble(key, c.depth);
        const int sp = c.boundary.spline ? 1 : 0;
        key = fnv(key, &sp, sizeof sp);
        const int style = int(c.breakStyle);
        key = fnv(key, &style, sizeof style);
        for (const Point2& p : c.boundary.points) key = fnvDouble(fnvDouble(key, p.x), p.y);
        const std::size_t count = c.boundary.points.size();
        key = fnv(key, &count, sizeof count);
    }
    return key;
}

}  // namespace

Status DrawingDocument::updateViewRequests(UpdateCtx& u, SheetCtx& c) {
    SheetDef& sd = c.sd;
    auto& frames = c.frames;
    auto& pending = c.pending;
    auto& sections = c.sections;
    auto& cachedFlag = c.cachedFlag;
    auto& projected = c.projected;
    const ModelSnapshot& model = u.model;
    ViewCache& cache = u.cache;
    std::size_t& sectionsComputed = u.sectionsComputed;
    std::size_t& sectionsCached = u.sectionsCached;
    // 2. Запросы HLR (параллельно, через кэш) и разрезы (кэш документа).
    for (const ViewDef& v : sd.views) {
        HlrOptions ho;
        ho.method = v.method;
        // Развёртка — плоская пластина: невидимых линий нет (нижняя кромка совпадает с верхней).
        ho.hidden = v.kind == ViewKind::Flat ? false : v.hidden;
        if ((v.kind == ViewKind::Base || v.kind == ViewKind::Projected) && v.halfSection) {
            // A1e: half view and half section - a quarter of the body is cut out; hidden lines are not drawn. Cache key: the axis
            // point, its direction and the side (they change the shape of the result), the conventions of the assembly.
            ho.hidden = false;
            const ViewFrame& f = frames[v.id];
            const SectionParts parts = sectionParts(model, -1.0 * f.toward);
            std::uint64_t key = 1469598103934665603ull;
            key = fnv(key, &model.contentHash, sizeof model.contentHash);
            const std::uint64_t ph = viewParametersHash(f, ho);
            key = fnv(key, &ph, sizeof ph);
            const int tag = 0x48;  // 'H': half section
            key = fnv(key, &tag, sizeof tag);
            for (const double c : {v.halfSection->point.x, v.halfSection->point.y, v.halfSection->point.z}) key = fnvDouble(key, c);
            const int hz = v.halfSection->horizontal ? 1 : 0, fl = v.halfSection->flip ? 1 : 0;
            key = fnv(key, &hz, sizeof hz);
            key = fnv(key, &fl, sizeof fl);
            for (bool k : parts.keepWhole) key = fnv(key, &k, sizeof k);
            auto it = sectionCache_.find(key);
            if (it != sectionCache_.end()) {
                sections[v.id] = it->second;
                cachedFlag[v.id] = true;
                ++sectionsCached;
            } else {
                auto sec = halfSectionShape(model.shape, f, *v.halfSection, ho, parts);
                if (!sec) return Error{sec.error().code, "sheet '" + sd.id + "', view '" + v.id + "': " + sec.error().message};
                auto ptr = std::make_shared<const SectionView>(std::move(sec).value());
                if (sectionCache_.size() >= 64) sectionCache_.erase(sectionCache_.begin());
                sectionCache_[key] = ptr;
                sections[v.id] = ptr;
                cachedFlag[v.id] = false;
                ++sectionsComputed;
            }
        } else if ((v.kind == ViewKind::Base || v.kind == ViewKind::Projected || v.kind == ViewKind::Axonometric) && v.cutaway) {
            // A1f: cutaway of a quarter; an axonometric view hatches the two faces along the diagonals of the coordinate planes.
            const ViewFrame& f = frames[v.id];
            const SectionParts parts = sectionParts(model, -1.0 * f.toward);
            const bool diagonal = v.kind == ViewKind::Axonometric;
            std::uint64_t key = 1469598103934665603ull;
            key = fnv(key, &model.contentHash, sizeof model.contentHash);
            const std::uint64_t ph = viewParametersHash(f, ho);
            key = fnv(key, &ph, sizeof ph);
            const int tag = 0x51;  // 'Q': cutaway of a quarter
            key = fnv(key, &tag, sizeof tag);
            for (const Vec3& q : {v.cutaway->point, v.cutaway->a, v.cutaway->b})
                for (const double d : {q.x, q.y, q.z}) key = fnvDouble(key, d);
            const int dg = diagonal ? 1 : 0;
            key = fnv(key, &dg, sizeof dg);
            for (bool k : parts.keepWhole) key = fnv(key, &k, sizeof k);
            auto it = sectionCache_.find(key);
            if (it != sectionCache_.end()) {
                sections[v.id] = it->second;
                cachedFlag[v.id] = true;
                ++sectionsCached;
            } else {
                auto sec = cutawayShape(model.shape, f, *v.cutaway, diagonal, ho, parts);
                if (!sec) return Error{sec.error().code, "sheet '" + sd.id + "', view '" + v.id + "': " + sec.error().message};
                auto ptr = std::make_shared<const SectionView>(std::move(sec).value());
                if (sectionCache_.size() >= 64) sectionCache_.erase(sectionCache_.begin());
                sectionCache_[key] = ptr;
                sections[v.id] = ptr;
                cachedFlag[v.id] = false;
                ++sectionsComputed;
            }
        } else if ((v.kind == ViewKind::Base || v.kind == ViewKind::Projected || v.kind == ViewKind::Axonometric) && !v.localSections.empty()) {
            // Вид с местными разрезами (ГОСТ 2.305, разд. 6) — кэш документа. A1f: also an axonometric view.
            const ViewFrame& f = frames[v.id];
            const SectionParts parts = sectionParts(model, -1.0 * f.toward);
            std::uint64_t key = 1469598103934665603ull;
            key = fnv(key, &model.contentHash, sizeof model.contentHash);
            const std::uint64_t ph = viewParametersHash(f, ho);
            key = fnv(key, &ph, sizeof ph);
            const int tag = 0x4c;
            key = fnv(key, &tag, sizeof tag);
            key = hashLocalSections(key, v.localSections);
            for (bool k : parts.keepWhole) key = fnv(key, &k, sizeof k);
            auto it = sectionCache_.find(key);
            if (it != sectionCache_.end()) {
                sections[v.id] = it->second;
                cachedFlag[v.id] = true;
                ++sectionsCached;
            } else {
                auto sec = localSectionShape(model.shape, f, v.localSections, ho, parts);
                if (!sec) return Error{sec.error().code, "sheet '" + sd.id + "', view '" + v.id + "': " + sec.error().message};
                auto ptr = std::make_shared<const SectionView>(std::move(sec).value());
                if (sectionCache_.size() >= 64) sectionCache_.erase(sectionCache_.begin());
                sectionCache_[key] = ptr;
                sections[v.id] = ptr;
                cachedFlag[v.id] = false;
                ++sectionsComputed;
            }
        } else if (v.kind == ViewKind::Base || v.kind == ViewKind::Projected || v.kind == ViewKind::Axonometric ||
                   v.kind == ViewKind::Auxiliary || v.kind == ViewKind::Flat) {
            const ViewCacheStats b = cache.stats();
            const kernel::Shape flatShape = v.kind == ViewKind::Flat ? kernel::Shape(model.flat->pattern.shape) : kernel::Shape();
            pending[v.id] = cache.request(ViewRequest{v.kind == ViewKind::Flat ? flatShape : model.shape, frames[v.id], ho, v.autoMethod});
            const ViewCacheStats a = cache.stats();
            cachedFlag[v.id] = a.computed == b.computed;
        } else if (v.kind == ViewKind::Section && !v.sectionPath.empty()) {
            // A1c: broken section or section by a plane at an angle; the cache key holds the path, the flip and, per segment,
            // the conventions of the assembly (they depend on the sight).
            const ViewFrame& f = frames[v.id];
            const ViewFrame& mark = frames.at(v.markView);
            auto segs = brokenSectionSegments(mark, v.sectionPath, v.sectionFlip);
            if (!segs) return Error{segs.error().code, "sheet '" + sd.id + "', section '" + v.id + "': " + segs.error().message};
            std::vector<SectionParts> parts;
            for (const BrokenSegment& s : segs.value()) parts.push_back(sectionParts(model, s.sight));
            std::uint64_t key = 1469598103934665603ull;
            key = fnv(key, &model.contentHash, sizeof model.contentHash);
            const std::uint64_t ph = viewParametersHash(f, ho);
            key = fnv(key, &ph, sizeof ph);
            const int tag = 0x42;  // 'B': broken section
            key = fnv(key, &tag, sizeof tag);
            const int kind = int(v.sectionKind);
            key = fnv(key, &kind, sizeof kind);
            const int flip = v.sectionFlip ? 1 : 0;
            key = fnv(key, &flip, sizeof flip);
            for (const Point2& p : v.sectionPath) key = fnvDouble(fnvDouble(key, p.x), p.y);
            for (const double c : {mark.toward.x, mark.toward.y, mark.toward.z, mark.right.x, mark.right.y, mark.right.z}) key = fnvDouble(key, c);
            for (const SectionParts& sp : parts)
                for (bool k : sp.keepWhole) key = fnv(key, &k, sizeof k);
            auto it = sectionCache_.find(key);
            if (it != sectionCache_.end()) {
                sections[v.id] = it->second;
                cachedFlag[v.id] = true;
                ++sectionsCached;
            } else {
                auto sec = brokenSectionShape(model.shape, mark, v.sectionPath, v.sectionFlip, v.sectionKind, ho, parts);
                if (!sec) return Error{sec.error().code, "sheet '" + sd.id + "', section '" + v.id + "': " + sec.error().message};
                auto ptr = std::make_shared<const SectionView>(std::move(sec).value());
                if (sectionCache_.size() >= 64) sectionCache_.erase(sectionCache_.begin());
                sectionCache_[key] = ptr;
                sections[v.id] = ptr;
                cachedFlag[v.id] = false;
                ++sectionsComputed;
            }
        } else if (v.kind == ViewKind::Section && !v.localSections.empty()) {
            // A1f: local sections on a section by one plane - the depth is counted from the cutting plane.
            const ViewFrame& f = frames[v.id];
            const CuttingPlane plane{v.planePoint, -1.0 * f.toward};
            const SectionParts parts = sectionParts(model, plane.sight);
            std::uint64_t key = 1469598103934665603ull;
            key = fnv(key, &model.contentHash, sizeof model.contentHash);
            const std::uint64_t ph = viewParametersHash(f, ho);
            key = fnv(key, &ph, sizeof ph);
            const int tag = 0x53;  // 'S': local sections on a section
            key = fnv(key, &tag, sizeof tag);
            for (double d : {plane.point.x, plane.point.y, plane.point.z}) key = fnvDouble(key, d);
            key = hashLocalSections(key, v.localSections);
            for (bool k : parts.keepWhole) key = fnv(key, &k, sizeof k);
            auto it = sectionCache_.find(key);
            if (it != sectionCache_.end()) {
                sections[v.id] = it->second;
                cachedFlag[v.id] = true;
                ++sectionsCached;
            } else {
                auto sec = localSectionShape(model.shape, f, v.localSections, ho, parts, &plane);
                if (!sec) return Error{sec.error().code, "sheet '" + sd.id + "', section '" + v.id + "': " + sec.error().message};
                auto ptr = std::make_shared<const SectionView>(std::move(sec).value());
                if (sectionCache_.size() >= 64) sectionCache_.erase(sectionCache_.begin());
                sectionCache_[key] = ptr;
                sections[v.id] = ptr;
                cachedFlag[v.id] = false;
                ++sectionsComputed;
            }
        } else if (v.kind == ViewKind::Section) {
            const ViewFrame& f = frames[v.id];
            const CuttingPlane plane{v.planePoint, -1.0 * f.toward};
            std::uint64_t key = 1469598103934665603ull;
            key = fnv(key, &model.contentHash, sizeof model.contentHash);
            const std::uint64_t ph = viewParametersHash(f, ho);
            key = fnv(key, &ph, sizeof ph);
            for (double c : {plane.point.x, plane.point.y, plane.point.z}) key = fnvDouble(key, c);
            const int kind = int(v.sectionKind);
            key = fnv(key, &kind, sizeof kind);
            const SectionParts parts = sectionParts(model, plane.sight);
            for (bool k : parts.keepWhole) key = fnv(key, &k, sizeof k);
            // Ступенчатый разрез: уступы — вдоль следа на виде обозначения.
            Vec3 stepAxis{0, 0, 0};
            if (!v.stepPoints.empty()) {
                stepAxis = cross(plane.sight, frames.at(v.markView).toward);
                if (!(length(stepAxis) > 1e-9))
                    return invalid("sheet '" + sd.id + "', section '" + v.id + "': the planes are parallel to the view '" + v.markView + "'");
                for (const Vec3& p : v.stepPoints)
                    for (double c : {p.x, p.y, p.z}) key = fnvDouble(key, c);
            }
            auto it = sectionCache_.find(key);
            if (it != sectionCache_.end()) {
                sections[v.id] = it->second;
                cachedFlag[v.id] = true;
                ++sectionsCached;
            } else {
                std::vector<Vec3> pts{v.planePoint};
                pts.insert(pts.end(), v.stepPoints.begin(), v.stepPoints.end());
                auto sec = v.stepPoints.empty() ? sectionShape(model.shape, f, plane, v.sectionKind, ho, parts)
                                                : steppedSectionShape(model.shape, f, pts, stepAxis, v.sectionKind, ho, parts);
                if (!sec) return Error{sec.error().code, "sheet '" + sd.id + "', section '" + v.id + "': " + sec.error().message};
                auto ptr = std::make_shared<const SectionView>(std::move(sec).value());
                if (sectionCache_.size() >= 64) sectionCache_.erase(sectionCache_.begin());
                sectionCache_[key] = ptr;
                sections[v.id] = ptr;
                cachedFlag[v.id] = false;
                ++sectionsComputed;
            }
        }
    }
    for (const ViewDef& v : sd.views) {
        if (pending.count(v.id)) {
            ViewResultPtr res = pending[v.id].get();
            if (!res || !res->ok())
                return Error{res ? res->error().code : ErrorCode::OperationFailed,
                             "sheet '" + sd.id + "', view '" + v.id + "': " + (res ? res->error().message : "no result")};
            projected[v.id] = res->value();
            // Рёбра развёртки принадлежат форме развёртки, а не модели: индексы граней и рёбер модели
            // на них не ссылаются.
            if (v.kind == ViewKind::Flat)
                for (ViewEdge& e : projected[v.id].edges) {
                    e.edgeIndex.reset();
                    e.faceIndex.reset();
                }
        } else if (sections.count(v.id)) {
            projected[v.id] = sections[v.id]->view;
        } else if (v.kind == ViewKind::Detail) {
            auto dv = detailView(projected.at(v.parent), v.detailCenter, v.detailRadius);
            if (!dv) return Error{dv.error().code, "sheet '" + sd.id + "', detail '" + v.id + "': " + dv.error().message};
            projected[v.id] = std::move(dv).value();
            cachedFlag[v.id] = cachedFlag[v.parent];
        }
        if (projected[v.id].bounds.empty)
            return invalid("sheet '" + sd.id + "', view '" + v.id + "': the view has no geometry");
    }
    return std::monostate{};
}

Status DrawingDocument::updateComputedViews(UpdateCtx& u, SheetCtx& c) {
    SheetDef& sd = c.sd;
    const std::size_t si = c.si;
    ComputedSheet& cs = c.cs;
    auto& frames = c.frames;
    auto& indexOf = c.indexOf;
    auto& auxiliary = c.auxiliary;
    auto& sections = c.sections;
    auto& cachedFlag = c.cachedFlag;
    auto& projected = c.projected;
    auto& reg = c.reg;
    auto& pg = c.pg;
    auto& secScale = c.secScale;
    auto& secAnchor = c.secAnchor;
    const ModelSnapshot& model = u.model;
    UpdateReport& report = u.report;
    const ModelBinding& binding = u.binding;
    const std::vector<modeling::ThreadInfo>& threadInfos = u.threadInfos;
    auto& letters = u.letters;
    // 4. Вычисленные виды: масштаб, привязка, надписи, осевые.
    for (const ViewDef& v : sd.views) {
        ComputedView cv;
        cv.def = v;
        cv.id = v.id;
        cv.kind = v.kind;
        cv.fromCache = cachedFlag[v.id];
        if (isGroupView(v)) {
            cv.sheetView = sheetViewOf(v, projected[v.id], pg.scale.value(), pg.anchors.at(v.id));
            cv.scale = pg.scale;
        } else {
            cv.sheetView = sheetViewOf(v, projected[v.id], secScale[v.id].first, secAnchor[v.id]);
            cv.scale = secScale[v.id].second;
        }
        if (sections.count(v.id)) cv.section = sections[v.id];
        if (cv.section) {
            // Обозначение материала (ГОСТ 2.306, табл. 1): вручную для вида, иначе по детали —
            // у детали графа «Материал» листа, свойства документа детали, свойства чертежа; у
            // сборки — материал определения каждой дочерней формы.
            if (v.hatchMaterial) {
                const std::size_t n = model.kind == ModelKind::Assembly ? std::max<std::size_t>(1, model.childOwner.size()) : 1;
                cv.ownerMaterials.assign(n, *v.hatchMaterial);
            } else if (model.kind == ModelKind::Part) {
                const std::string material = !sd.title.material.empty()
                                                 ? sd.title.material
                                                 : titleProperties(models_.front().properties, model.documentProperties).material;
                cv.ownerMaterials.assign(1, hatchMaterialOf(material));
            } else if (model.assembly) {
                for (const assembly_v2::DefinitionId id : model.childOwner)
                    cv.ownerMaterials.push_back(hatchMaterialOf(model.assembly->definition(id).properties.material));
            }
            if (v.blackenBelow) {
                // Format v9: narrow figures are filled; fills closer than the minimum gap merge into one black area.
                std::vector<std::vector<std::vector<Point2>>> narrow;
                for (const auto& region : cv.section->regions) {
                    std::vector<std::vector<Point2>> loops;
                    for (const auto& loop : region) {
                        std::vector<Point2> l;
                        for (const Point2& p : loop) l.push_back(cv.sheetView.toSheet(p));
                        loops.push_back(std::move(l));
                    }
                    if (views::thinnestWidth(loops) < *v.blackenBelow) narrow.push_back(std::move(loops));
                }
                bool close = false;
                for (std::size_t a = 0; a < narrow.size() && !close; ++a)
                    for (std::size_t b = a + 1; b < narrow.size() && !close; ++b) close = views::regionGap(narrow[a], narrow[b]) < views::kBlackenMinGap;
                if (close) u.report.warnings.push_back(sd.id + "/" + v.id + ": narrow sections are closer than the minimum gap, the fills merge");
            }
        }
        if (v.kind == ViewKind::Auxiliary) {
            // ГОСТ 2.305, п. 5.4: буква над видом; масштаб — в скобках, если отличается от масштаба
            // листа (ГОСТ 2.316); поворот — знаком «повернуто» (п. 5.6) при выводе.
            cv.letter = letters.at({si, v.id});
            cv.label = cv.letter;
            if (std::abs(cv.scale.value() - pg.scale.value()) > 1e-12) cv.label += " (" + cv.scale.label() + ")";
            cv.rotationDeg = auxiliary.at(v.id).rotationDeg;
        }
        if (v.kind == ViewKind::Flat) {
            // ГОСТ 2.305 (надпись над видом): «Развёртка», масштаб в скобках, если отличается от
            // масштаба листа; линии сгиба — ГОСТ 2.303, табл. 1, п. 9.
            cv.label = annotations::flatViewLabel(cv.scale.label(), std::abs(cv.scale.value() - pg.scale.value()) > 1e-12);
            if (v.bendLines) cv.bendLines = annotations::flatBendLines(model.flat->pattern, frames[v.id], v.flatFlip);
        }
        if (isOverlay(v)) {
            // A1d: an overlaid section has neither a letter nor a label (GOST 2.305, sect. 7; not verified).
        } else if (v.kind == ViewKind::Section || v.kind == ViewKind::Detail) {
            cv.letter = letters.at({si, v.id});
            // ГОСТ 2.305: «А–А»; масштаб — в скобках, если отличается от масштаба листа;
            // выносной элемент — буква и масштаб всегда.
            if (v.kind == ViewKind::Section) {
                cv.label = cv.letter + "–" + cv.letter;
                if (std::abs(cv.scale.value() - pg.scale.value()) > 1e-12) cv.label += " (" + cv.scale.label() + ")";
            } else {
                cv.label = cv.letter + " (" + cv.scale.label() + ")";
            }
        }
        if (v.centerLines && v.kind != ViewKind::Axonometric && v.kind != ViewKind::Detail && !isOverlay(v)) {
            const kernel::Shape flatShape = v.kind == ViewKind::Flat ? kernel::Shape(model.flat->pattern.shape) : kernel::Shape();
            const kernel::Shape& src = v.kind == ViewKind::Section ? cv.section->remaining : v.kind == ViewKind::Flat ? flatShape : model.shape;
            // A1c: the centre lines of a broken section come from the strip of every segment, moved into the joined picture.
            auto cg = (v.kind == ViewKind::Section && !v.sectionPath.empty()) ? brokenCenterGeometry(*cv.section)
                                                                              : findCenterGeometry(src, frames[v.id]);
            if (!cg) return Error{cg.error().code, "sheet '" + sd.id + "', view '" + v.id + "': " + cg.error().message};
            cv.centers = std::move(cg).value();
            // Automatic marks and axes that the user hid (ViewDef::centerSuppressed, format v8): by the face or edge that made them.
            if (!v.centerSuppressed.empty()) {
                std::set<std::uint32_t> hiddenFaces, hiddenEdges;
                for (const modeling::TopoReference& r : v.centerSuppressed) {
                    ModelRef mr;
                    mr.kind = r.kind == modeling::ElementKind::Face ? annotations::RefKind::Face : annotations::RefKind::Edge;
                    mr.persistent = r;
                    const auto rb = annotations::rebindRef(mr, binding);
                    if (!rb.ok) {
                        report.dangling.push_back(sd.id + "/" + v.id + ": hidden centre line: reference is broken: " + rb.detail);
                        continue;
                    }
                    (r.kind == modeling::ElementKind::Face ? hiddenFaces : hiddenEdges).insert(mr.index);
                }
                suppressCenters(cv.centers, hiddenFaces, hiddenEdges);
            }
        }
        if (v.halfSection) {
            // A1e: the boundary of the two halves is the axis of symmetry; an automatic axis on the same line is not drawn twice.
            const auto axis = halfSectionAxis(frames[v.id], *v.halfSection, projected[v.id].bounds);
            cv.halfSectionAxis = axis;
            const double tol = 1e-3;
            const bool vertical = !v.halfSection->horizontal;
            std::erase_if(cv.centers.axes, [&](const AxisLine& a) {
                return vertical ? (std::abs(a.a.x - axis.first.x) < tol && std::abs(a.b.x - axis.first.x) < tol)
                                : (std::abs(a.a.y - axis.first.y) < tol && std::abs(a.b.y - axis.first.y) < tol);
            });
        }
        // Условная резьба модели (ГОСТ 2.311): ортогональные виды и разрезы; аксонометрия
        // (ГОСТ 2.317) — эллипс наружного диаметра; выносной элемент — изображение резьбы
        // вида-родителя, отсечённое окружностью элемента.
        // Зубчатые венцы (ГОСТ 2.402): виды сбоку и с торца и разрезы через ось; в разрезе
        // полоса зубьев не штрихуется.
        // Деталь сборки, которой принадлежит ребро вида: по ребру или грани модели, у контура
        // фигуры сечения без ссылки — по области сечения (до изменений условностями).
        const std::shared_ptr<const SectionView> originalSection = cv.section;
        const annotations::EdgeChildOf childOf = [&model, originalSection](const ViewEdge& e) -> std::optional<std::size_t> {
            return edgeChild(model, e, originalSection.get());
        };
        if (v.gears && !model.gears.empty() && v.kind != ViewKind::Axonometric && v.kind != ViewKind::Detail && v.kind != ViewKind::Flat) {
            std::optional<CuttingPlane> plane;
            if (v.kind == ViewKind::Section && v.stepPoints.empty() && v.sectionPath.empty() && v.localSections.empty())
                plane = CuttingPlane{v.planePoint, -1.0 * cv.sheetView.view.frame.toward};
            auto gi = annotations::gearImages(model.gears, cv.sheetView.view.frame, plane, {}, model.gearChild);
            if (!gi) return Error{gi.error().code, "sheet '" + sd.id + "', view '" + v.id + "': " + gi.error().message};
            cv.gears = std::move(gi).value();
            if (plane && model.kind == ModelKind::Assembly) {
                // Колесо, которое в разрезе не рассекается (вал-шестерня в продольном разрезе),
                // изображается как на виде.
                const SectionParts parts = sectionParts(model, plane->sight);
                for (annotations::GearImage& g : cv.gears)
                    if (g.child && *g.child < parts.keepWhole.size() && parts.keepWhole[*g.child]) g.section = false;
            }
            if (cv.section && std::any_of(cv.gears.begin(), cv.gears.end(), [](const auto& g) { return g.section; }))
                cv.section = std::make_shared<const SectionView>(annotations::withUncutTeeth(*cv.section, cv.gears));
            // Зацепление колёс сборки (ГОСТ 2.402): зуб шестерни — перед зубом колеса.
            if (model.kind == ModelKind::Assembly) {
                cv.gearMeshes = annotations::gearMeshes(cv.gears);
                if (!cv.gearMeshes.empty()) annotations::applyGearMesh(cv.sheetView.view.edges, cv.gears, cv.gearMeshes, childOf);
            }
        }
        // Подшипники качения в разрезе через ось — условно по ГОСТ 2.420 (не штрихуются).
        if (v.bearings && !model.bearings.empty() && v.kind == ViewKind::Section && v.stepPoints.empty() && v.sectionPath.empty() && v.localSections.empty() && cv.section) {
            const CuttingPlane plane{v.planePoint, -1.0 * cv.sheetView.view.frame.toward};
            cv.bearings = annotations::bearingImages(model.bearings, cv.sheetView.view.frame, plane);
            if (!cv.bearings.empty()) {
                cv.section = std::make_shared<const SectionView>(annotations::withConventionalBearings(*cv.section, cv.bearings, childOf));
                std::vector<std::size_t> bc;
                for (const auto& b : cv.bearings) bc.push_back(b.info.child);
                std::erase_if(cv.sheetView.view.edges, [&](const ViewEdge& e) {
                    const auto c = childOf(e);
                    return c && std::find(bc.begin(), bc.end(), *c) != bc.end();
                });
            }
        }
        // Outline images of standard fasteners (GOST 2.315) and compression springs (GOST 2.401): they replace the
        // model lines of those parts. A part is drawn when it has a visible edge on the view (in an axial section: when
        // its axis lies in the cutting plane), so a part hidden behind others does not appear.
        const bool outlineKind = v.kind == ViewKind::Base || v.kind == ViewKind::Projected || v.kind == ViewKind::Auxiliary ||
                                 (v.kind == ViewKind::Section && v.stepPoints.empty() && v.sectionPath.empty() && v.localSections.empty() && cv.section);
        if ((v.fasteners || v.springs) && outlineKind) {
            for (const std::string& w : model.fastenerWarnings)
                report.warnings.push_back("sheet '" + sd.id + "', view '" + v.id + "': " + w);
            const ViewFrame& fr = cv.sheetView.view.frame;
            const CuttingPlane cut{v.planePoint, -1.0 * fr.toward};
            const bool isSection = v.kind == ViewKind::Section;
            auto hasVisibleEdge = [&](std::size_t child) {
                return std::any_of(cv.sheetView.view.edges.begin(), cv.sheetView.view.edges.end(), [&](const ViewEdge& e) {
                    if (e.visibility != views::Visibility::Visible) return false;
                    const auto c = childOf(e);
                    return c && *c == child;
                });
            };
            std::vector<std::size_t> outlined;
            if (v.fasteners && !model.fasteners.empty()) {
                cv.fasteners = isSection ? annotations::fastenerImagesInSection(model.fasteners, fr, cut)
                                         : annotations::fastenerImages(model.fasteners, fr);
                if (!isSection)
                    std::erase_if(cv.fasteners, [&](const annotations::FastenerImage& i) { return !hasVisibleEdge(i.info.child); });
                for (const auto& i : cv.fasteners) outlined.push_back(i.info.child);
                if (cv.section && !cv.fasteners.empty())
                    cv.section = std::make_shared<const SectionView>(annotations::withUnsectionedFasteners(*cv.section, cv.fasteners, childOf));
            }
            if (v.springs && !model.springs.empty()) {
                cv.springs = isSection ? annotations::springImagesInSection(model.springs, fr, cut)
                                       : annotations::springImages(model.springs, fr);
                if (!isSection)
                    std::erase_if(cv.springs, [&](const annotations::SpringImage& i) { return !hasVisibleEdge(i.info.child); });
                for (const auto& i : cv.springs) outlined.push_back(i.info.child);
                if (cv.section && !cv.springs.empty())
                    cv.section = std::make_shared<const SectionView>(annotations::withUnsectionedSprings(*cv.section, cv.springs, childOf));
            }
            if (!outlined.empty()) {
                std::erase_if(cv.sheetView.view.edges, [&](const ViewEdge& e) {
                    const auto c = childOf(e);
                    return c && std::find(outlined.begin(), outlined.end(), *c) != outlined.end();
                });
            }
        }
        // A1b (format v9): ribs and thin walls of a longitudinal section are not hatched. Done after the conventions of assemblies
        // have changed the regions of the section; the lines where a rib meets the hatched part join the edges of the view.
        // A1c: the conventions of the assembly that change the regions (gear teeth, bearings, fasteners, springs) and the unhatched ribs
        // are made for one plane; a broken section or a plane at an angle gets the ordinary hatching and a warning. The regions of such a
        // section are never compressed, so the data kept by the index of a region (manual hatching, blackening) stays in place.
        const bool brokenSection = v.kind == ViewKind::Section && !v.sectionPath.empty();
        // A1f: the same for a section with local sections - the regions are those of the plane and of the floors of the pockets.
        const bool localOnSection = v.kind == ViewKind::Section && !v.localSections.empty();
        if (localOnSection) {
            const std::string tag = "sheet '" + sd.id + "', section '" + v.id + "': ";
            if (v.ribsUnhatched || !v.ribFaces.empty())
                report.warnings.push_back(tag + "ribs and thin walls of a section with local sections are hatched like the rest (not supported)");
            if ((v.gears && !model.gears.empty()) || (v.bearings && !model.bearings.empty()) || (v.fasteners && !model.fasteners.empty()) ||
                (v.springs && !model.springs.empty()))
                report.warnings.push_back(tag + "the conventional images of gears, bearings, fasteners and springs are not made in a section with local sections");
        }
        if (brokenSection) {
            const std::string tag = "sheet '" + sd.id + "', section '" + v.id + "': ";
            if (v.ribsUnhatched || !v.ribFaces.empty())
                report.warnings.push_back(tag + "ribs and thin walls of a broken section are hatched like the rest (not supported for a path)");
            if ((v.gears && !model.gears.empty()) || (v.bearings && !model.bearings.empty()) || (v.fasteners && !model.fasteners.empty()) ||
                (v.springs && !model.springs.empty()))
                report.warnings.push_back(tag + "the conventional images of gears, bearings, fasteners and springs are not made in a broken section");
        }
        if (cv.section && v.kind == ViewKind::Section && !brokenSection && !localOnSection && (v.ribsUnhatched || !v.ribFaces.empty())) {
            std::vector<std::uint32_t> faces = v.ribsUnhatched ? ribSideFaces(model) : std::vector<std::uint32_t>{};
            for (const modeling::TopoReference& r : v.ribFaces) {
                ModelRef mr;
                mr.kind = annotations::RefKind::Face;
                mr.persistent = r;
                const auto rb = annotations::rebindRef(mr, binding);
                if (!rb.ok) {
                    report.dangling.push_back(sd.id + "/" + v.id + ": rib face: reference is broken: " + rb.detail);
                    continue;
                }
                faces.push_back(std::uint32_t(mr.index));
            }
            std::vector<Vec3> planePoints{v.planePoint};
            planePoints.insert(planePoints.end(), v.stepPoints.begin(), v.stepPoints.end());
            auto split = splitRibRegions(*cv.section, model.shape, cv.sheetView.view.frame, planePoints, faces);
            if (!split) return Error{split.error().code, "sheet '" + sd.id + "', view '" + v.id + "': " + split.error().message};
            if (!split.value().splits.empty()) {
                SectionView ribbed = *cv.section;
                ribbed.splits = split.value().splits;
                ribbed.unhatchedAreaMm2 = split.value().unhatchedArea;
                cv.section = std::make_shared<const SectionView>(std::move(ribbed));
                for (ViewEdge& e : split.value().boundary) cv.sheetView.view.edges.push_back(std::move(e));
            }
        }
        // Траектории разнесённого вида: полилинии через центры компонентов, в координатах вида.
        if (!model.explodeLines.empty() && v.kind != ViewKind::Flat) {
            for (const assembly_v2::ExplodeLine& line : model.explodeLines) {
                std::vector<Point2> pl;
                for (const auto& p : line.points) pl.push_back(cv.sheetView.view.frame.project(views::Vec3{p.x(), p.y(), p.z()}));
                cv.explodeLines.push_back(std::move(pl));
            }
        }
        if (v.threads && !threadInfos.empty() && v.kind != ViewKind::Flat) {
            auto ti = annotations::threadImages(threadInfos, binding.topology(), cv.sheetView.view);
            if (!ti) return Error{ti.error().code, "sheet '" + sd.id + "', view '" + v.id + "': " + ti.error().message};
            cv.threads = std::move(ti).value();
            if (v.kind == ViewKind::Detail)
                for (annotations::ThreadImage& t : cv.threads) t.clip = annotations::ThreadClip{v.detailCenter, v.detailRadius};
        }
        if (v.welds && !model.welds.empty() &&
            (v.kind == ViewKind::Base || v.kind == ViewKind::Projected || v.kind == ViewKind::Auxiliary))
            cv.welds = model.welds;
        if (cv.sheetView.cut()) {
            if (auto st = checkViewCuts(cv.sheetView, v.hidden && !v.halfSection); !st)
                return Error{st.error().code, "sheet '" + sd.id + "', view '" + v.id + "': " + st.error().message};
        }
        cs.views.push_back(std::move(cv));
    }
    // Стрелки дополнительных видов на родительских видах (ГОСТ 2.305, п. 5.4).
    for (ComputedView& cv : cs.views) {
        if (cv.kind != ViewKind::Auxiliary) continue;
        const ComputedView& parent = cs.views[indexOf.at(cv.def.parent)];
        auto ar = viewArrowGeometry(parent.sheetView, auxiliary.at(cv.id).arrow, RenderOptions{}.letterHeight);
        if (!ar) return Error{ar.error().code, "sheet '" + sd.id + "', view '" + cv.id + "': " + ar.error().message};
        cv.arrow = ar.value();
    }
    // Проверка компоновки (предупреждения, не ошибки): изображения (с надписью «А–А» над
    // разрезом и выносным элементом) не перекрывают друг друга, основную надпись и не выходят
    // за рамку. Касание и перекрытие меньше 0,5 мм не считаются.
    {
        std::vector<Rect2> boxes;
        for (const ComputedView& cv : cs.views) {
            Box2 b = cv.sheetView.sheetBounds();
            if (!isOverlay(cv.def) && (cv.kind == ViewKind::Section || cv.kind == ViewKind::Detail || cv.kind == ViewKind::Auxiliary || cv.kind == ViewKind::Flat))
                b = inflate(b, kLabelRoom);
            boxes.push_back({b.minX, b.minY, b.maxX, b.maxY});
        }
        auto overlap = [](const Rect2& a, const Rect2& b) {
            return std::min(a.x1, b.x1) - std::max(a.x0, b.x0) > 0.5 && std::min(a.y1, b.y1) - std::max(a.y0, b.y0) > 0.5;
        };
        for (std::size_t i = 0; i < boxes.size(); ++i) {
            for (std::size_t j = i + 1; j < boxes.size(); ++j)
                if (overlap(boxes[i], boxes[j]) && !isOverlay(cs.views[i].def) && !isOverlay(cs.views[j].def))  // an overlaid section lies on its view by design
                    report.warnings.push_back("sheet '" + sd.id + "': views '" + cs.views[i].id + "' and '" +
                                              cs.views[j].id + "' overlap");
            if (overlap(boxes[i], reg.title))
                report.warnings.push_back("sheet '" + sd.id + "': view '" + cs.views[i].id + "' overlaps the title block");
            const Rect2& f = reg.frame;
            if (boxes[i].x0 < f.x0 - 1e-9 || boxes[i].y0 < f.y0 - 1e-9 || boxes[i].x1 > f.x1 + 1e-9 || boxes[i].y1 > f.y1 + 1e-9)
                report.warnings.push_back("sheet '" + sd.id + "': view '" + cs.views[i].id + "' goes beyond the drawing frame");
        }
    }
    // Секущая плоскость должна быть видна на виде обозначения следом.
    for (const ComputedView& cv : cs.views) {
        if (cv.kind != ViewKind::Section) continue;
        const ComputedView& mark = cs.views[indexOf.at(cv.def.markView)];
        if (!cv.def.sectionPath.empty()) continue;  // the path is given in the coordinates of the marking view: it is always visible there
        std::vector<Vec3> pts{cv.def.planePoint};
        pts.insert(pts.end(), cv.def.stepPoints.begin(), cv.def.stepPoints.end());
        for (const Vec3& p : pts) {
            const CuttingPlane plane{p, -1.0 * cv.sheetView.view.frame.toward};
            auto tr = cuttingTrace(mark.sheetView.view.frame, mark.sheetView.view.bounds, plane);
            if (!tr) return invalid("sheet '" + sd.id + "', section '" + cv.id + "': the plane cannot be marked on '" +
                                    mark.id + "': " + tr.error().message);
        }
    }
    return std::monostate{};
}

double ComputedView::hatchedAreaMm2() const {
    if (!section) return 0.0;
    double area = section->hatchedAreaMm2();
    // Regions that a manual item leaves unhatched: the area of the region (polygon by the even-odd rule) less its unhatched part
    // that is already taken off.
    for (std::size_t i = 0; i < section->regions.size() && i < hatchOverrides.size(); ++i) {
        if (hatchOverrides[i].hatched) continue;
        double whole = 0.0;
        for (const auto& loop : section->regions[i]) {
            double a = 0.0;
            for (std::size_t k = 0; k < loop.size(); ++k) {
                const Point2& p = loop[k];
                const Point2& q = loop[(k + 1) % loop.size()];
                a += p.x * q.y - q.x * p.y;
            }
            // Outer contours add, holes subtract: a contour inside an odd number of others is a hole.
            int depth = 0;
            for (std::size_t j = 0; j < section->regions[i].size(); ++j) {
                if (j == static_cast<std::size_t>(&loop - section->regions[i].data())) continue;
                const auto& other = section->regions[i][j];
                bool in = false;
                for (std::size_t m = 0, n = other.size() - 1; m < other.size(); n = m++)
                    if ((other[m].y > loop[0].y) != (other[n].y > loop[0].y) &&
                        loop[0].x < (other[n].x - other[m].x) * (loop[0].y - other[m].y) / (other[n].y - other[m].y) + other[m].x)
                        in = !in;
                if (in) ++depth;
            }
            whole += (depth % 2 == 0 ? 1.0 : -1.0) * std::abs(0.5 * a);
        }
        double rib = 0.0;
        for (const RegionSplit& sp : section->splits)
            if (sp.region == i) rib = sp.unhatchedArea;
        // W2-4: a foreshortened face of a cutaway counts with its area in the model.
        if (i < section->regionForeshortening.size()) whole /= section->regionForeshortening[i];
        area -= std::max(0.0, whole - rib);
    }
    return std::max(0.0, area);
}

}  // namespace bendcore::drawing_v2::document
