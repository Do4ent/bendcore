// DrawingDocument::update: model-wide preparation, the loop over sheets and the report.

#include "document_internal.hpp"

namespace bendcore::drawing_v2::document {

Result<UpdateReport> DrawingDocument::update(const ModelLoader& loader, ViewCache& cache,
                                             const annotations::Specification* spec) {
    if (!loader) return invalid("drawing update: no model loader");
    ModelLink link = models_.front();
    link.withConfigurations = settings_.group.enabled && models_.front().kind == ModelKind::Part;
    auto snap = loader(link);
    if (!snap) return snap.error();
    if (snap.value().kind != models_.front().kind)
        return invalid(std::string("drawing update: the link expects a ") + toString(models_.front().kind) + " model");
    return update(snap.value(), cache, spec);
}


Result<UpdateReport> DrawingDocument::update(const ModelSnapshot& model, ViewCache& cache,
                                             const annotations::Specification* specIn) {
    if (auto st = validate(); !st) return st.error();
    if (model.shape.isNull() || !model.named) return invalid("drawing update: empty model snapshot");
    if (model.kind != models_.front().kind)
        return invalid(std::string("drawing update: the document references a ") + toString(models_.front().kind) +
                       " but the snapshot is a " + toString(model.kind));

    UpdateReport report;
    report.previousHash = models_.front().resultHash;
    report.currentHash = hashHex(model.contentHash);
    report.modelChanged = report.previousHash != report.currentHash;

    annotations::AnnotationStyle style;
    style.font = textMetrics(font_);
    style.referenceMark = referenceMarkOf(settings_.sheetStyle);

    // Привязка размеров: деталь — имена из истории операций, сборка — только сигнатуры.
    auto bindingR = model.historyNames ? ModelBinding::fromNamedShape(*model.named) : ModelBinding::fromShape(model.shape);
    if (!bindingR) return bindingR.error();
    const ModelBinding& binding = bindingR.value();

    // Условная резьба модели (атрибуты «thread.*» граней, docs/modeling/FEATURES.md).
    const std::vector<modeling::ThreadInfo> threadInfos = modeling::threadsOf(*model.named);

    // Спецификация для позиций сборочного чертежа.
    std::optional<annotations::Specification> ownSpec;
    const annotations::Specification* spec = specIn;
    if (model.kind == ModelKind::Assembly && !spec) {
        auto built = annotations::buildSpecification(*model.assembly);
        if (!built) return built.error();
        ownSpec = std::move(built).value();
        spec = &*ownSpec;
    }

    // Групповой чертёж ГОСТ 2.113: значения размеров в каждом исполнении и буквы различающихся.
    group_.reset();
    std::vector<std::string> groupWarnings;
    if (settings_.group.enabled) {
        if (model.kind != ModelKind::Part) {
            groupWarnings.push_back("group drawing: only a part drawing can be a group drawing (GOST 2.113)");
        } else if (model.configurations.empty()) {
            groupWarnings.push_back("group drawing: the part has no configuration table");
        } else {
            auto g = computeGroup(model, cache);
            if (!g) return g.error();
            group_ = std::move(g).value();
        }
    }

    // Буквы обозначений разрезов и выносных элементов по всему чертежу (ГОСТ 2.316).
    std::map<std::pair<std::size_t, std::string>, std::string> letters;
    {
        std::set<std::string> used;
        for (const SheetDef& s : sheets_)
            for (const ViewDef& v : s.views)
                if ((v.kind == ViewKind::Section || v.kind == ViewKind::Detail || v.kind == ViewKind::Auxiliary) && !v.letter.empty())
                    used.insert(v.letter);
        int next = 0;
        for (std::size_t si = 0; si < sheets_.size(); ++si) {
            for (const ViewDef& v : sheets_[si].views) {
                if (v.kind != ViewKind::Section && v.kind != ViewKind::Detail && v.kind != ViewKind::Auxiliary) continue;
                if (isOverlay(v)) continue;  // an overlaid section has no letter (A1d)
                std::string l = v.letter;
                while (l.empty()) {
                    std::string cand = designationLetter(next++);
                    if (!used.count(cand)) l = cand;
                    if (next > 100) return invalid("drawing update: too many designations");
                }
                used.insert(l);
                letters[{si, v.id}] = l;
            }
        }
    }

    const ViewCacheStats statsBefore = cache.stats();
    std::size_t sectionsComputed = 0, sectionsCached = 0;

    std::vector<ComputedSheet> out;
    out.reserve(sheets_.size());
    const int sheetCount = int(sheets_.size());
    UpdateCtx u{model, cache, report, style, binding, threadInfos, spec, letters, sectionsComputed, sectionsCached, sheetCount,
                settings_, [this](const std::string& sheet, const std::string& id) { return groupLetterOf(sheet, id); },
                [this, &model](const SheetDef& sd) { return titleValuesOf(sd, model); }};
    for (std::size_t si = 0; si < sheets_.size(); ++si) {
        SheetCtx c(sheets_[si], si);
        if (auto st = updateSheetBegin(u, c); !st) return st.error();
        if (auto st = updateOrientations(u, c); !st) return st.error();
        if (auto st = updateViewRequests(u, c); !st) return st.error();
        if (auto st = updateTables(u, c); !st) return st.error();
        if (auto st = updateLayout(u, c); !st) return st.error();
        if (auto st = updateComputedViews(u, c); !st) return st.error();
        if (auto st = updateDimensions(u, c); !st) return st.error();
        if (auto st = updateMarks(u, c); !st) return st.error();
        if (auto st = updatePositions(u, c); !st) return st.error();
        if (auto st = updateAutoPositions(u, c); !st) return st.error();
        if (auto st = updateTitleBlock(u, c); !st) return st.error();
        out.push_back(std::move(c.cs));
    }
    for (std::string& w : groupWarnings) report.warnings.push_back(std::move(w));
    if (settings_.sheetStyle == SheetStyle::Eskd && settings_.projection == ProjectionMethod::ThirdAngle)
        report.warnings.push_back("third-angle projection (ISO 128-30, method A) is not provided by GOST 2.305; "
                                  "the ESKD title block has no projection symbol - use the ISO 7200 sheet style");
    const ViewCacheStats statsAfter = cache.stats();
    report.viewsComputed = (statsAfter.computed - statsBefore.computed) + sectionsComputed;
    report.viewsFromCache = (statsAfter.hits - statsBefore.hits) + (statsAfter.joined - statsBefore.joined) + sectionsCached;
    if (report.modelChanged) ++models_.front().revision;
    models_.front().resultHash = report.currentHash;
    report.revision = models_.front().revision;
    computed_ = std::move(out);
    return report;
}

}  // namespace bendcore::drawing_v2::document
