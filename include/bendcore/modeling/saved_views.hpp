#pragma once

// Saved sections and measurements of a part or assembly document (docs/ui/KERNEL_VIEWPORT.md,
// "Сохранённые сечения и измерения"). Both are optional document fields: a file without them
// loads as before, a document with them is written with a newer format version.
//
// A section is a named cutting plane (X, Y or Z of the document, or a datum plane of a part,
// moved by an offset). A measurement keeps the type and the elements measured; the elements are
// found again by topological naming (modeling/naming.hpp) at every evaluation, so the value
// follows the model; an element that cannot be found makes the measurement dangling with the
// reason, and the last value is kept.

#include <bendcore/kernel/result.hpp>
#include <bendcore/kernel/shape.hpp>

#include <TopoDS_Shape.hxx>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace bendcore::modeling {

enum class MeasurementType { Distance, Angle, Radius, Area, Length };

const char* toString(MeasurementType type) noexcept;
std::optional<MeasurementType> measurementTypeFromString(std::string_view text) noexcept;
// Elements the type needs: 2 for distance and angle, 1 otherwise.
std::size_t measurementOperands(MeasurementType type) noexcept;
// "mm", "mm2" or "deg".
const char* measurementUnit(MeasurementType type) noexcept;

struct MeasurementResult {
    double value = 0.0;
    std::string unit;
    std::vector<kernel::Point3> points;  // what to draw (docs/kernel/ANALYSIS.md)
    double diameter = 0.0;               // radius only
};

// Measures elements already placed in the frame of the document. `b` is null for the types
// with one element. Errors as of kernel/measure.hpp (InvalidInput, Unsupported).
kernel::Result<MeasurementResult> measureElements(MeasurementType type, const TopoDS_Shape& a, const TopoDS_Shape* b);

// ---- sections

enum class SectionAxis { X, Y, Z, Datum };

const char* toString(SectionAxis axis) noexcept;
std::optional<SectionAxis> sectionAxisFromString(std::string_view text) noexcept;

struct SavedSection {
    std::string id;       // "Section001"
    std::string name;     // shown in the list; empty at creation: the id
    SectionAxis axis = SectionAxis::X;
    std::string datum;    // part, axis == Datum: id of a datum plane feature
    double offset = 0.0;  // mm: the plane X/Y/Z = offset, or the datum plane moved along its normal
    bool flip = false;    // keep the other side
    bool visible = true;  // on: the model is cut at the plane
};

// Plane in the frame of the document: points with (p - origin) . normal <= 0 stay.
struct SectionPlane {
    kernel::Point3 origin{};
    kernel::Point3 normal{};
};

// Name for an unnamed section / measurement: "<prefix><NNN>" not in `taken`.
std::string nextSavedId(const std::string& prefix, const std::vector<std::string>& taken);

}  // namespace bendcore::modeling
