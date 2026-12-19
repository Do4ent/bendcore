// Saved sections and measurements of the part document (docs/modeling/PART_DOCUMENT.md,
// "Сохранённые сечения и измерения"). They live outside the feature tree (no rebuild), are
// recorded for undo, and are evaluated against the final shape on demand: a measurement finds
// its elements again through topological naming, a section resolves its datum plane.

#include "part_document_internal.hpp"

#include <bendcore/kernel/measure.hpp>

#include <TopoDS.hxx>
#include <gp_Dir.hxx>
#include <gp_Pln.hxx>
#include <gp_Pnt.hxx>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace bendcore::modeling {

namespace {

Status fail(ErrorCode code, std::string message) { return Status::failure(code, std::move(message)); }

// An element found again, or why it is not found: `detail` is the reason shown to the user
// (empty: found).
struct Found {
    std::size_t index = 0;
    std::string name;
    std::string detail;
};

kernel::Result<MeasurementResult> make(const char* unit, double value, std::vector<kernel::Point3> points) {
    MeasurementResult r;
    r.value = value;
    r.unit = unit;
    r.points = std::move(points);
    return r;
}

template <class T>
kernel::Result<MeasurementResult> fromKernel(const kernel::Result<T>& r) {
    return kernel::Result<MeasurementResult>::failure(r.error().code, r.error().message);
}

}  // namespace

const char* toString(MeasurementType type) noexcept {
    switch (type) {
        case MeasurementType::Distance: return "distance";
        case MeasurementType::Angle: return "angle";
        case MeasurementType::Radius: return "radius";
        case MeasurementType::Area: return "area";
        case MeasurementType::Length: return "length";
    }
    return "distance";
}

std::optional<MeasurementType> measurementTypeFromString(std::string_view text) noexcept {
    for (MeasurementType t : {MeasurementType::Distance, MeasurementType::Angle, MeasurementType::Radius,
                              MeasurementType::Area, MeasurementType::Length}) {
        if (text == toString(t)) return t;
    }
    return std::nullopt;
}

std::size_t measurementOperands(MeasurementType type) noexcept {
    return type == MeasurementType::Distance || type == MeasurementType::Angle ? 2 : 1;
}

const char* measurementUnit(MeasurementType type) noexcept {
    switch (type) {
        case MeasurementType::Angle: return "deg";
        case MeasurementType::Area: return "mm2";
        default: return "mm";
    }
}

kernel::Result<MeasurementResult> measureElements(MeasurementType type, const TopoDS_Shape& a, const TopoDS_Shape* b) {
    using R = kernel::Result<MeasurementResult>;
    if (a.IsNull() || (measurementOperands(type) == 2 && (!b || b->IsNull())))
        return R::failure(ErrorCode::InvalidInput, measurementOperands(type) == 2 ? "this measurement needs two elements" : "this measurement needs one element");
    switch (type) {
        case MeasurementType::Length: {
            if (a.ShapeType() != TopAbs_EDGE) return R::failure(ErrorCode::InvalidInput, "a length is measured on an edge");
            auto r = kernel::edgeLength(TopoDS::Edge(a));
            if (!r) return fromKernel(r);
            return make("mm", r.value().length, {r.value().start, r.value().end, r.value().middle});
        }
        case MeasurementType::Area: {
            if (a.ShapeType() != TopAbs_FACE) return R::failure(ErrorCode::InvalidInput, "an area is measured on a face");
            auto r = kernel::faceArea(TopoDS::Face(a));
            if (!r) return fromKernel(r);
            return make("mm2", r.value().area, {r.value().centroid});
        }
        case MeasurementType::Radius: {
            auto r = kernel::radiusOf(a);
            if (!r) return fromKernel(r);
            auto out = make("mm", r.value().radius, {r.value().center, r.value().pointOnElement});
            out.value().diameter = r.value().diameter;
            return out;
        }
        case MeasurementType::Distance: {
            auto r = kernel::minimumDistance(a, *b);
            if (!r) return fromKernel(r);
            return make("mm", r.value().distance, {r.value().pointOnFirst, r.value().pointOnSecond});
        }
        case MeasurementType::Angle: {
            if (a.ShapeType() == TopAbs_FACE && b->ShapeType() == TopAbs_FACE) {
                auto r = kernel::angleBetweenFaces(TopoDS::Face(a), TopoDS::Face(*b));
                if (!r) return fromKernel(r);
                return make("deg", r.value().degrees, {r.value().vertex, r.value().pointOnFirst, r.value().pointOnSecond});
            }
            if (a.ShapeType() == TopAbs_EDGE && b->ShapeType() == TopAbs_EDGE) {
                auto r = kernel::angleBetweenEdges(TopoDS::Edge(a), TopoDS::Edge(*b));
                if (!r) return fromKernel(r);
                return make("deg", r.value().degrees, {r.value().vertex, r.value().pointOnFirst, r.value().pointOnSecond});
            }
            return R::failure(ErrorCode::InvalidInput, "an angle is measured between two faces or two edges");
        }
    }
    return R::failure(ErrorCode::InvalidInput, "unknown measurement type");
}

const char* toString(SectionAxis axis) noexcept {
    switch (axis) {
        case SectionAxis::X: return "X";
        case SectionAxis::Y: return "Y";
        case SectionAxis::Z: return "Z";
        case SectionAxis::Datum: return "datum";
    }
    return "X";
}

std::optional<SectionAxis> sectionAxisFromString(std::string_view text) noexcept {
    for (SectionAxis a : {SectionAxis::X, SectionAxis::Y, SectionAxis::Z, SectionAxis::Datum}) {
        if (text == toString(a)) return a;
    }
    return std::nullopt;
}

std::string nextSavedId(const std::string& prefix, const std::vector<std::string>& taken) {
    for (int k = 1;; ++k) {
        char buf[16];
        std::snprintf(buf, sizeof buf, "%03d", k);
        const std::string candidate = prefix + buf;
        if (std::find(taken.begin(), taken.end(), candidate) == taken.end()) return candidate;
    }
}

// ------------------------------------------------------------------------------------ sections

namespace {

std::vector<std::string> sectionIds(const std::vector<SavedSection>& v) {
    std::vector<std::string> out;
    for (const auto& s : v) out.push_back(s.id);
    return out;
}

}  // namespace

Result<std::string> PartDocument::addSection(SavedSection section) {
    using R = Result<std::string>;
    if (!std::isfinite(section.offset)) return R::failure(ErrorCode::InvalidInput, "section offset must be finite");
    if (section.axis == SectionAxis::Datum) {
        auto f = feature(section.datum);
        if (!f) return R::failure(ErrorCode::InvalidInput, "no datum feature '" + section.datum + "'");
        if (!f.value().datum || !f.value().datum->plane)
            return R::failure(ErrorCode::InvalidInput, "feature '" + section.datum + "' is not a datum plane");
    } else {
        section.datum.clear();
    }
    if (section.id.empty()) {
        section.id = nextSavedId("Section", sectionIds(sections_));
    } else if (std::any_of(sections_.begin(), sections_.end(), [&](const SavedSection& s) { return s.id == section.id; })) {
        return R::failure(ErrorCode::InvalidInput, "section '" + section.id + "' already exists");
    }
    if (section.name.empty()) section.name = section.id;
    State before = captureState();
    const std::string id = section.id;
    sections_.push_back(std::move(section));
    recordEdit("add section " + id, std::move(before));
    return id;
}

Status PartDocument::editSection(const std::string& id, SavedSection section) {
    auto it = std::find_if(sections_.begin(), sections_.end(), [&](const SavedSection& s) { return s.id == id; });
    if (it == sections_.end()) return fail(ErrorCode::InvalidInput, "no section '" + id + "'");
    if (!std::isfinite(section.offset)) return fail(ErrorCode::InvalidInput, "section offset must be finite");
    if (section.axis == SectionAxis::Datum) {
        auto f = feature(section.datum);
        if (!f || !f.value().datum || !f.value().datum->plane)
            return fail(ErrorCode::InvalidInput, "feature '" + section.datum + "' is not a datum plane");
    } else {
        section.datum.clear();
    }
    section.id = id;
    if (section.name.empty()) section.name = id;
    State before = captureState();
    *std::find_if(sections_.begin(), sections_.end(), [&](const SavedSection& s) { return s.id == id; }) = std::move(section);
    recordEdit("edit section " + id, std::move(before));
    return std::monostate{};
}

Status PartDocument::removeSection(const std::string& id) {
    auto it = std::find_if(sections_.begin(), sections_.end(), [&](const SavedSection& s) { return s.id == id; });
    if (it == sections_.end()) return fail(ErrorCode::InvalidInput, "no section '" + id + "'");
    State before = captureState();
    sections_.erase(it);
    recordEdit("remove section " + id, std::move(before));
    return std::monostate{};
}

std::vector<SectionInfo> PartDocument::sections() const {
    std::vector<SectionInfo> out;
    for (const SavedSection& s : sections_) {
        SectionInfo info;
        info.saved = s;
        double sign = s.flip ? -1.0 : 1.0;
        if (s.axis == SectionAxis::Datum) {
            auto f = feature(s.datum);
            if (!f) {
                Found why;
                why.detail = "datum plane '" + s.datum + "' no longer exists";
                info.dangling = true;
                info.reason = why.detail;
            } else if (!f.value().datum || !f.value().datum->plane) {
                Found why;
                why.detail = "'" + s.datum + "' is not a datum plane (" + toString(f.value().state) + ")";
                info.dangling = true;
                info.reason = why.detail;
            } else {
                const gp_Pln& p = *f.value().datum->plane;
                const gp_Dir n = p.Axis().Direction();
                const gp_Pnt o = p.Location();
                info.plane.origin = {o.X() + n.X() * s.offset, o.Y() + n.Y() * s.offset, o.Z() + n.Z() * s.offset};
                info.plane.normal = {sign * n.X(), sign * n.Y(), sign * n.Z()};
            }
        } else {
            const int k = s.axis == SectionAxis::X ? 0 : s.axis == SectionAxis::Y ? 1 : 2;
            info.plane.origin[k] = s.offset;
            info.plane.normal[k] = sign;
        }
        out.push_back(std::move(info));
    }
    return out;
}

// -------------------------------------------------------------------------------- measurements

namespace {

std::vector<std::string> measureIds(const std::vector<SavedMeasurement>& v) {
    std::vector<std::string> out;
    for (const auto& m : v) out.push_back(m.id);
    return out;
}

Found findElement(const TopoReference& ref, const NamedShape& shape, const char* which) {
    Found f;
    if (shape.isNull()) {
        f.detail = std::string("element ") + which + " '" + ref.name + "': the part has no body";
        return f;
    }
    Resolution r = resolveReference(ref, shape);
    if (r.method == ResolveMethod::Broken || r.indices.empty()) {
        f.detail = std::string("element ") + which + " '" + ref.name + "' is gone: " + r.detail;
        return f;
    }
    if (r.indices.size() != 1) {
        f.detail = std::string("element ") + which + " '" + ref.name + "' now matches " + std::to_string(r.indices.size()) +
                    " elements";
        return f;
    }
    f.index = r.indices[0];
    f.name = r.names.empty() ? ref.name : r.names[0];
    return f;
}

}  // namespace

Result<std::string> PartDocument::addMeasurement(MeasurementType type, TopoReference a, std::optional<TopoReference> b,
                                                 std::string label) {
    using R = Result<std::string>;
    if (measurementOperands(type) == 2 && !b)
        return R::failure(ErrorCode::InvalidInput, "this measurement needs two elements");
    if (measurementOperands(type) == 1) b.reset();
    SavedMeasurement m;
    m.id = nextSavedId("Measure", measureIds(measurements_));
    m.label = label.empty() ? m.id : std::move(label);
    m.type = type;
    m.a = std::move(a);
    m.b = std::move(b);
    m.unit = measurementUnit(type);
    // Measure now: an invalid request (angle between curved faces, a dangling reference) is
    // refused instead of being stored.
    const NamedShape shape = finalShape();
    Found fa = findElement(m.a, shape, "A");
    if (!fa.detail.empty()) return R::failure(ErrorCode::InvalidInput, fa.detail);
    Found fb;
    if (m.b) {
        fb = findElement(*m.b, shape, "B");
        if (!fb.detail.empty()) return R::failure(ErrorCode::InvalidInput, fb.detail);
    }
    const TopoDS_Shape ea = shape.element(m.a.kind, fa.index);
    TopoDS_Shape eb;
    if (m.b) eb = shape.element(m.b->kind, fb.index);
    auto r = measureElements(type, ea, m.b ? &eb : nullptr);
    if (!r) return R::failure(r.error().code, r.error().message);
    m.value = r.value().value;
    State before = captureState();
    const std::string id = m.id;
    measurements_.push_back(std::move(m));
    recordEdit("add measurement " + id, std::move(before));
    return id;
}

Status PartDocument::removeMeasurement(const std::string& id) {
    auto it = std::find_if(measurements_.begin(), measurements_.end(), [&](const SavedMeasurement& m) { return m.id == id; });
    if (it == measurements_.end()) return fail(ErrorCode::InvalidInput, "no measurement '" + id + "'");
    State before = captureState();
    measurements_.erase(it);
    recordEdit("remove measurement " + id, std::move(before));
    return std::monostate{};
}

Status PartDocument::setMeasurementLabel(const std::string& id, const std::string& label) {
    auto it = std::find_if(measurements_.begin(), measurements_.end(), [&](const SavedMeasurement& m) { return m.id == id; });
    if (it == measurements_.end()) return fail(ErrorCode::InvalidInput, "no measurement '" + id + "'");
    State before = captureState();
    it->label = label.empty() ? id : label;
    recordEdit("rename measurement " + id, std::move(before));
    return std::monostate{};
}

std::vector<MeasurementInfo> PartDocument::measurements() const {
    std::vector<MeasurementInfo> out;
    if (measurements_.empty()) return out;
    const NamedShape shape = finalShape();
    for (const SavedMeasurement& m : measurements_) {
        MeasurementInfo info;
        info.saved = m;
        info.value = m.value;
        info.unit = m.unit;
        Found fa = findElement(m.a, shape, "A");
        Found fb;
        if (m.b) fb = findElement(*m.b, shape, "B");
        if (!fa.detail.empty() || !fb.detail.empty()) {
            info.dangling = true;
            info.reason = !fa.detail.empty() ? fa.detail : fb.detail;
            if (!fa.detail.empty() && !fb.detail.empty()) info.reason += "; " + fb.detail;
            out.push_back(std::move(info));
            continue;
        }
        info.nameA = fa.name;
        info.indexA = fa.index;
        info.nameB = fb.name;
        info.indexB = fb.index;
        const TopoDS_Shape ea = shape.element(m.a.kind, fa.index);
        TopoDS_Shape eb;
        if (m.b) eb = shape.element(m.b->kind, fb.index);
        auto r = measureElements(m.type, ea, m.b ? &eb : nullptr);
        if (!r) {
            Found why;
            why.detail = "the elements can no longer be measured: " + r.error().message;
            info.dangling = true;
            info.reason = why.detail;
        } else {
            info.value = r.value().value;
            info.unit = r.value().unit;
            info.points = std::move(r.value().points);
            info.diameter = r.value().diameter;
        }
        out.push_back(std::move(info));
    }
    return out;
}

void PartDocument::refreshMeasurementValues() {
    if (measurements_.empty()) return;
    const std::vector<MeasurementInfo> now = measurements();
    for (std::size_t i = 0; i < now.size() && i < measurements_.size(); ++i) {
        if (now[i].dangling) continue;
        measurements_[i].value = now[i].value;
        measurements_[i].unit = now[i].unit;
    }
}

}  // namespace bendcore::modeling
