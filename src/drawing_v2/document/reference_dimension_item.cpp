// Справочный размер документа чертежа из сохранённого измерения модели (ГОСТ 2.307, ISO 129-1).
// docs/drawing/ANNOTATIONS.md, «Справочные размеры из измерений модели»;
// docs/drawing/DRAWING_DOCUMENT.md, «Размеры».

#include <bendcore/drawing_v2/drawing_document.hpp>

#include <algorithm>
#include <cmath>
#include <set>

namespace bendcore::drawing_v2::document {

namespace {

Error invalid(std::string message) { return Error{ErrorCode::InvalidInput, std::move(message)}; }

// Пункт технических требований ЕСКД для справочных размеров (ГОСТ 2.307-2011, разд. 4).
constexpr const char* kReferenceNote = "* Размеры для справок.";

}  // namespace

Result<std::string> DrawingDocument::addReferenceDimension(const ModelSnapshot& model, const ReferenceDimensionRequest& rq) {
    if (!computed()) return invalid("reference dimension: the drawing is not updated");
    SheetDef* sd = findSheet(rq.sheet);
    const ComputedSheet* cs = nullptr;
    for (const ComputedSheet& c : computed_)
        if (c.id == rq.sheet) cs = &c;
    if (!sd || !cs) return invalid("reference dimension: no sheet '" + rq.sheet + "'");
    const ComputedView* cv = nullptr;
    for (const ComputedView& v : cs->views)
        if (v.id == rq.view) cv = &v;
    if (!cv) return invalid("reference dimension: no view '" + rq.view + "' on sheet '" + rq.sheet + "'");
    if (!std::isfinite(rq.offset)) return invalid("reference dimension: the offset is not finite");
    auto mit = std::find_if(model.measurements.begin(), model.measurements.end(),
                            [&](const ModelMeasurement& m) { return m.id == rq.measurement; });
    if (mit == model.measurements.end()) return invalid("reference dimension: the model has no measurement '" + rq.measurement + "'");
    const ModelMeasurement& mm = *mit;
    if (mm.dangling) return invalid("reference dimension: measurement '" + mm.id + "' is dangling: " + mm.reason);
    if (!mm.unresolved.empty())
        return Error{ErrorCode::Unsupported, "reference dimension: measurement '" + mm.id + "': " + mm.unresolved};

    std::set<std::string> used;
    for (const SheetDef& s : sheets_)
        for (const DimensionItem& d : s.dimensions) used.insert(d.id);
    std::string id = rq.id;
    if (id.empty()) {
        for (int n = 1; id.empty(); ++n)
            if (!used.count("D" + std::to_string(n))) id = "D" + std::to_string(n);
    } else if (used.count(id)) {
        return invalid("reference dimension: dimension '" + id + "' already exists");
    }

    if (model.shape.isNull() || !model.named) return invalid("reference dimension: empty model snapshot");
    auto binding = model.historyNames ? annotations::ModelBinding::fromNamedShape(*model.named)
                                      : annotations::ModelBinding::fromShape(model.shape);
    if (!binding) return binding.error();
    annotations::MeasuredElements me;
    me.type = mm.type;
    me.value = mm.value;
    me.diameter = mm.diameter;
    for (const kernel::Point3& p : mm.points) me.points.push_back({p[0], p[1], p[2]});
    for (const ModelMeasurement::Element& e : mm.elements) {
        auto r = binding.value().ref(e.kind, e.index);
        if (!r) return r.error();
        me.elements.push_back(std::move(r).value());
    }
    annotations::AnnotationStyle style;
    style.font = textMetrics(font_);
    style.referenceMark = referenceMarkOf(settings_.sheetStyle);
    annotations::ReferenceDimensionOptions options;
    options.diameter = rq.diameter;
    options.offset = mm.type == modeling::MeasurementType::Angle && !(rq.offset > 0) ? 15.0 : rq.offset;
    auto rd = annotations::referenceDimension(me, binding.value(), cv->sheetView, style, options);
    if (!rd) {
        return Error{rd.error().code, "reference dimension from measurement '" + (mm.label.empty() ? mm.id : mm.label) +
                                          "' on view '" + rq.view + "': " + rd.error().message};
    }
    DimensionItem item;
    item.id = id;
    item.view = rq.view;
    item.def = std::move(rd.value().def);
    item.lastValue = rd.value().viewValue;
    item.measurement = mm.id;
    sd->dimensions.push_back(std::move(item));
    if (settings_.sheetStyle == SheetStyle::Eskd &&
        std::none_of(sd->technicalRequirements.begin(), sd->technicalRequirements.end(),
                     [](const std::string& t) { return t.find("Размеры для справок") != std::string::npos; }))
        sd->technicalRequirements.push_back(kReferenceNote);
    return id;
}

}  // namespace bendcore::drawing_v2::document
