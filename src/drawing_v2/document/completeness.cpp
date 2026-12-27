// Completeness of the dimensioning of a sheet: which operations of the part have no dimension on it.
// docs/drawing/ANNOTATIONS.md, "Полнота".

#include "model_geometry_index.hpp"

#include <algorithm>
#include <cmath>
#include <set>

namespace bendcore::drawing_v2::document {

namespace {

// The operations whose result a dimension is expected for.
bool dimensionedType(const std::string& type) {
    static const std::set<std::string> kTypes = {"Extrude", "Revolve", "Hole", "Fillet", "Chamfer", "LinearPattern", "CircularPattern"};
    return kTypes.count(type) != 0;
}

}  // namespace

Result<CompletenessReport> DrawingDocument::completenessReport(const ModelSnapshot& model, const std::string& sheet) const {
    const SheetDef* sd = nullptr;
    for (const SheetDef& s : sheets_)
        if (s.id == sheet) sd = &s;
    if (!sd) return Error{ErrorCode::InvalidInput, "completeness: no sheet '" + sheet + "'"};
    if (model.kind != ModelKind::Part) return Error{ErrorCode::Unsupported, "completeness: only a part is checked"};
    if (model.shape.isNull() || !model.named) return Error{ErrorCode::InvalidInput, "completeness: empty model snapshot"};
    auto binding = model.historyNames ? annotations::ModelBinding::fromNamedShape(*model.named)
                                      : annotations::ModelBinding::fromShape(model.shape);
    if (!binding) return binding.error();
    const ModelGeometryIndex index(binding.value(), model);
    const auto featureOfRef = [&](const annotations::ModelRef& r) { return index.featureOf(r.kind, r.index); };

    std::set<std::string> covered;
    bool holeCover = false;  // a hole note, a hole table, a coordinate table: they cover the holes
    auto cover = [&](const std::string& id) {
        if (!id.empty()) covered.insert(id);
    };
    for (const DimensionItem& d : sd->dimensions) {
        for (const annotations::Anchor& a : d.def.anchors) cover(featureOfRef(a.ref));
        if (d.source.kind == "sketchDimension" || d.source.kind == "featureParameter") cover(d.source.nodeId);
    }
    if (!sd->holeNotes.empty() || !sd->holeTables.empty()) holeCover = true;
    for (const CoordinateTableItem& t : sd->coordinateTables) {
        holeCover = true;
        for (const annotations::Anchor& a : t.def.points) cover(featureOfRef(a.ref));
    }
    for (const ThreadNoteItem& t : sd->threadNotes) {
        if (model.named && model.historyNames)
            for (std::size_t i = 0; i < model.named->count(modeling::ElementKind::Face); ++i)
                if (model.named->record(modeling::ElementKind::Face, i).name == t.face.name) cover(model.named->record(modeling::ElementKind::Face, i).feature);
    }

    CompletenessReport report;
    report.ignored = sd->completenessIgnored;
    // The sketch an operation is made of covers it as well (a dimension of the sketch is a dimension of the operation).
    std::set<std::string> ignoredSet(sd->completenessIgnored.begin(), sd->completenessIgnored.end());
    for (const ModelSnapshot::FeatureEntry& f : model.features) {
        if (!dimensionedType(f.type) || ignoredSet.count(f.id)) continue;
        const bool isCovered = covered.count(f.id) || (!f.sketch.empty() && covered.count(f.sketch)) ||
                               (holeCover && f.type == "Hole");
        if (isCovered) continue;
        MissingDimension m;
        m.feature = f.id;
        m.type = f.type;
        m.label = f.label;
        m.text = "no dimension, note or table of the sheet stands on an element made by " + f.type + " '" + f.label + "'";
        report.missing.push_back(std::move(m));
    }
    // Dimensions that are not a parameter of the model (a derived or typed value).
    for (const DimensionItem& d : sd->dimensions) {
        if (!d.source.empty() || !d.measurement.empty()) continue;
        const double v = d.lastValue.value_or(std::nan(""));
        const bool known = std::any_of(model.items.begin(), model.items.end(), [&](const ModelItem& it) {
            return it.geometry != ModelItemGeometry::None && std::isfinite(v) && std::fabs(it.value - v) <= 1e-6 * std::max(1.0, std::fabs(v));
        });
        if (!known) report.withoutModelItem.push_back(d.id);
    }
    report.notChecked = {"tolerances", "roughness", "assembly", "sufficiency"};
    return report;
}

}  // namespace bendcore::drawing_v2::document
