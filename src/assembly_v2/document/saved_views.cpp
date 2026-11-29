// Сохранённые сечения и измерения сборки (docs/assembly/ASSEMBLY_DOCUMENT.md, раздел 15).
// Сечение — плоскость X, Y или Z мировой СК; измерение — вид и ссылки на элементы деталей
// (путь вхождений и имя элемента), значение берётся из мировой формы при каждом чтении.

#include <bendcore/assembly_v2/assembly_document.hpp>

#include <TopoDS_Shape.hxx>

#include <algorithm>
#include <cmath>

namespace bendcore::assembly_v2 {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

namespace {

Status fail(ErrorCode code, std::string message) { return Status::failure(code, std::move(message)); }

// Why a reference no longer resolves; `detail` is the text shown to the user.
struct Why {
    std::string detail;
};

Status checkSection(const modeling::SavedSection& s) {
    if (s.axis == modeling::SectionAxis::Datum)
        return fail(ErrorCode::Unsupported, "an assembly has no datum planes: the section plane is X, Y or Z");
    if (!std::isfinite(s.offset)) return fail(ErrorCode::InvalidInput, "section offset must be finite");
    return std::monostate{};
}

}  // namespace

Result<TopoDS_Shape> AssemblyDocument::worldElementOf(const GeometryRef& ref) const {
    auto index = resolveIndex(ref);
    if (!index) return index.error();
    const Occurrence* leaf = findOccurrence(ref.path.back());
    if (!leaf) return Error{ErrorCode::InvalidInput, "occurrence " + std::to_string(ref.path.back()) + " no longer exists"};
    if (leaf->suppressed) return Error{ErrorCode::InvalidInput, "component '" + leaf->name + "' is suppressed"};
    const Definition& d = definitions_[leaf->definition];
    TopoDS_Shape shape;
    if (ref.element.kind == modeling::ElementKind::Face) shape = d.topology->faces()[index.value()].face;
    else if (ref.element.kind == modeling::ElementKind::Edge) shape = d.topology->edges()[index.value()].edge;
    else shape = d.topology->vertices()[index.value()].vertex;
    auto world = worldPlacement(ref.path);
    if (!world) return world.error();
    return shape.Moved(toLocation(world.value()));
}

Result<std::string> AssemblyDocument::addSection(modeling::SavedSection section) {
    if (auto st = checkSection(section); !st) return st.error();
    section.datum.clear();
    if (section.id.empty()) {
        std::vector<std::string> taken;
        for (const auto& s : sections_) taken.push_back(s.id);
        section.id = modeling::nextSavedId("Section", taken);
    } else if (std::any_of(sections_.begin(), sections_.end(), [&](const modeling::SavedSection& s) { return s.id == section.id; })) {
        return Error{ErrorCode::InvalidInput, "section '" + section.id + "' already exists"};
    }
    if (section.name.empty()) section.name = section.id;
    const std::string id = section.id;
    sections_.push_back(std::move(section));
    return id;
}

Status AssemblyDocument::editSection(const std::string& id, modeling::SavedSection section) {
    auto it = std::find_if(sections_.begin(), sections_.end(), [&](const modeling::SavedSection& s) { return s.id == id; });
    if (it == sections_.end()) return fail(ErrorCode::InvalidInput, "no section '" + id + "'");
    if (auto st = checkSection(section); !st) return st;
    section.datum.clear();
    section.id = id;
    if (section.name.empty()) section.name = id;
    *it = std::move(section);
    return std::monostate{};
}

Status AssemblyDocument::removeSection(const std::string& id) {
    auto it = std::find_if(sections_.begin(), sections_.end(), [&](const modeling::SavedSection& s) { return s.id == id; });
    if (it == sections_.end()) return fail(ErrorCode::InvalidInput, "no section '" + id + "'");
    sections_.erase(it);
    return std::monostate{};
}

Result<modeling::SectionPlane> AssemblyDocument::sectionPlane(const std::string& id) const {
    auto it = std::find_if(sections_.begin(), sections_.end(), [&](const modeling::SavedSection& s) { return s.id == id; });
    if (it == sections_.end()) return Error{ErrorCode::InvalidInput, "no section '" + id + "'"};
    modeling::SectionPlane p;
    const int k = it->axis == modeling::SectionAxis::X ? 0 : it->axis == modeling::SectionAxis::Y ? 1 : 2;
    p.origin[k] = it->offset;
    p.normal[k] = it->flip ? -1.0 : 1.0;
    return p;
}

Result<std::string> AssemblyDocument::addMeasurement(modeling::MeasurementType type, GeometryRef a,
                                                     std::optional<GeometryRef> b, std::string label) {
    if (modeling::measurementOperands(type) == 2 && !b)
        return Error{ErrorCode::InvalidInput, "this measurement needs two elements"};
    if (modeling::measurementOperands(type) == 1) b.reset();
    // The index of an element is replaced by its name when the part has an element map, so that
    // the reference survives a replacement of the geometry.
    auto named = [&](GeometryRef& ref) -> Status {
        auto index = resolveIndex(ref);
        if (!index) return index.error();
        auto def = terminalDefinition(ref.path);
        const Definition& d = definitions_[def.value()];
        if (d.elementMap && index.value() < d.elementMap->count(ref.element.kind)) {
            ref.element.name = d.elementMap->record(ref.element.kind, index.value()).name;
            ref.element.index.reset();
        } else {
            ref.element.index = index.value();
            ref.element.name.clear();
        }
        ref.instance.reset();
        return std::monostate{};
    };
    if (auto st = named(a); !st) return st.error();
    if (b) {
        if (auto st = named(*b); !st) return st.error();
    }
    SavedAssemblyMeasurement m;
    {
        std::vector<std::string> taken;
        for (const auto& e : measurements_) taken.push_back(e.id);
        m.id = modeling::nextSavedId("Measure", taken);
    }
    m.label = label.empty() ? m.id : std::move(label);
    m.type = type;
    m.a = std::move(a);
    m.b = std::move(b);
    m.unit = modeling::measurementUnit(type);
    auto ea = worldElementOf(m.a);
    if (!ea) return ea.error();
    TopoDS_Shape eb;
    if (m.b) {
        auto r = worldElementOf(*m.b);
        if (!r) return r.error();
        eb = r.value();
    }
    auto r = modeling::measureElements(type, ea.value(), m.b ? &eb : nullptr);
    if (!r) return r.error();
    m.value = r.value().value;
    const std::string id = m.id;
    measurements_.push_back(std::move(m));
    return id;
}

Status AssemblyDocument::removeMeasurement(const std::string& id) {
    auto it = std::find_if(measurements_.begin(), measurements_.end(), [&](const SavedAssemblyMeasurement& m) { return m.id == id; });
    if (it == measurements_.end()) return fail(ErrorCode::InvalidInput, "no measurement '" + id + "'");
    measurements_.erase(it);
    return std::monostate{};
}

Status AssemblyDocument::setMeasurementLabel(const std::string& id, const std::string& label) {
    auto it = std::find_if(measurements_.begin(), measurements_.end(), [&](const SavedAssemblyMeasurement& m) { return m.id == id; });
    if (it == measurements_.end()) return fail(ErrorCode::InvalidInput, "no measurement '" + id + "'");
    it->label = label.empty() ? id : label;
    return std::monostate{};
}

std::vector<AssemblyMeasurementInfo> AssemblyDocument::measurements() const {
    std::vector<AssemblyMeasurementInfo> out;
    for (std::size_t index = 0; index < measurements_.size(); ++index) {
        const SavedAssemblyMeasurement m = measurements_[index];
        AssemblyMeasurementInfo info;
        info.saved = m;
        info.value = m.value;
        info.unit = m.unit;
        auto ea = worldElementOf(m.a);
        Result<TopoDS_Shape> eb = TopoDS_Shape();
        if (m.b) eb = worldElementOf(*m.b);
        if (!ea || !eb) {
            Why why;
            why.detail = !ea ? "element A: " + ea.error().message : "element B: " + eb.error().message;
            info.dangling = true;
            info.reason = why.detail;
            out.push_back(std::move(info));
            continue;
        }
        TopoDS_Shape second = eb.value();
        auto r = modeling::measureElements(m.type, ea.value(), m.b ? &second : nullptr);
        if (!r) {
            Why why;
            why.detail = "the elements can no longer be measured: " + r.error().message;
            info.dangling = true;
            info.reason = why.detail;
        } else {
            info.value = r.value().value;
            info.unit = r.value().unit;
            // The last value found stays in the document while the measurement is dangling.
            measurements_[index].value = info.value;
            measurements_[index].unit = info.unit;
            info.points = std::move(r.value().points);
            info.diameter = r.value().diameter;
        }
        out.push_back(std::move(info));
    }
    return out;
}

}  // namespace bendcore::assembly_v2
