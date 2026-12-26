// Hole series (B3, docs/assembly/ASSEMBLY_FEATURES.md): one axis through a stack of parts, a
// hole operation (HoleWizard) in the document of every part, linked to the series.

#include <bendcore/assembly_v2/assembly_document.hpp>

#include "cylinders.hpp"

#include <bendcore/modeling/features.hpp>
#include <bendcore/modeling/hole_standards.hpp>
#include <bendcore/modeling/thread_standards.hpp>

#include <BRepAdaptor_Surface.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepClass_FaceClassifier.hxx>
#include <BRepTools.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <TopoDS.hxx>
#include <gp_Pln.hxx>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

namespace bendcore::assembly_v2 {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

namespace {

constexpr double kOnAxis = 1e-4;       // mm: a hole this close to the axis is coaxial
constexpr double kDiameter = 2e-3;     // mm
constexpr double kMinCoverage = 5.0;   // rad: a hole, not a groove

std::string number(double v) {
    char buf[40];
    std::snprintf(buf, sizeof buf, "%.12g", std::abs(v) < 1e-9 ? 0.0 : v);
    return buf;
}

std::string axisStamp(const Vec3& p, const Vec3& d) {
    std::string out;
    for (double v : {p.x(), p.y(), p.z(), d.x(), d.y(), d.z()}) {
        char buf[32];
        std::snprintf(buf, sizeof buf, "%.6f;", std::abs(v) < 5e-7 ? 0.0 : v);
        out += buf;
    }
    return out;
}

// Diameter of the hole the series needs in a part of the role: the clearance diameter or the tap drill.
Result<double> seriesDiameter(const HoleSeriesSpec& spec, SeriesHoleRole role) {
    if (role == SeriesHoleRole::Clearance) return modeling::clearanceDiameter(spec.standard, spec.thread, spec.row);
    auto size = modeling::threadSize(modeling::ThreadFamily::Metric, std::to_string(spec.thread), spec.pitch);
    if (!size) return size.error();
    return size.value().drill;
}

struct LocalGroup {
    std::size_t face = 0;  // index of a face of the group in MapShapes order
    double t0 = 0.0, t1 = 0.0;  // extent along the axis from the start point
    double radius = 0.0;
};

// Coaxial holes of a part (part frame).
std::vector<LocalGroup> coaxialHoles(const TopoDS_Shape& shape, const Vec3& p, const Vec3& d) {
    std::vector<LocalGroup> out;
    for (const detail::CylinderGroup& g : detail::findCylinderGroups(shape, true, kMinCoverage)) {
        if (g.direction.cross(d).norm() > 1e-6 || detail::distanceToLine(g.point, p, d) > kOnAxis) continue;
        const double a = (g.point + g.direction * g.tMin - p).dot(d), b = (g.point + g.direction * g.tMax - p).dot(d);
        out.push_back({g.faces.front(), std::min(a, b), std::max(a, b), g.radius});
    }
    return out;
}

struct PlanarCap {
    std::uint32_t face = 0;  // MapShapes index
    double t = 0.0;
};

// Planar faces of the part crossed by the axis (within their outer wire, so an existing hole does
// not hide them) with the outward normal facing `facing` (-d: entry faces, +d: exit faces).
std::vector<PlanarCap> capsOnAxis(const TopoDS_Shape& shape, const Vec3& p, const Vec3& d, const Vec3& facing) {
    std::vector<PlanarCap> out;
    TopTools_IndexedMapOfShape faces;
    TopExp::MapShapes(shape, TopAbs_FACE, faces);
    for (int i = 1; i <= faces.Extent(); ++i) {
        const TopoDS_Face face = TopoDS::Face(faces(i));
        BRepAdaptor_Surface s(face, true);
        if (s.GetType() != GeomAbs_Plane) continue;
        gp_Dir n = s.Plane().Axis().Direction();
        if (!s.Plane().Position().Direct()) n.Reverse();
        if (face.Orientation() == TopAbs_REVERSED) n.Reverse();
        const Vec3 nv(n.X(), n.Y(), n.Z());
        if ((nv - facing).norm() > 1e-6) continue;
        const gp_Pnt o = s.Plane().Location();
        const double t = (Vec3(o.X(), o.Y(), o.Z()) - p).dot(nv) / d.dot(nv);
        const Vec3 q = p + d * t;
        BRepBuilderAPI_MakeFace outer(s.Plane(), BRepTools::OuterWire(face), true);
        if (!outer.IsDone()) continue;
        BRepClass_FaceClassifier cls(outer.Face(), gp_Pnt(q.x(), q.y(), q.z()), 1e-6);
        if (cls.State() != TopAbs_IN) continue;
        out.push_back({static_cast<std::uint32_t>(i - 1), t});
    }
    std::sort(out.begin(), out.end(), [](const PlanarCap& a, const PlanarCap& b) { return a.t < b.t; });
    return out;
}

std::uint32_t topologyIndex(const Definition& d, std::uint32_t mapIndex, bool& ok) {
    TopTools_IndexedMapOfShape faces;
    TopExp::MapShapes(d.shape, TopAbs_FACE, faces);
    ok = true;
    if (auto i = d.topology->faceIndex(faces(static_cast<int>(mapIndex) + 1))) return *i;
    ok = false;
    return 0;
}

Error invalid(const std::string& what) { return Error{ErrorCode::InvalidInput, what}; }

}  // namespace

const HoleSeries* AssemblyDocument::findHoleSeries(const std::string& id) const {
    for (const HoleSeries& s : series_)
        if (s.id == id) return &s;
    return nullptr;
}

Status AssemblyDocument::removeSeriesOperations(const std::vector<HoleSeriesMember>& members,
                                                const std::vector<HoleSeriesMember>& keep) {
    for (const HoleSeriesMember& m : members) {
        if (m.featureId.empty() || !hasDefinition(m.definition)) continue;
        if (std::any_of(keep.begin(), keep.end(),
                        [&](const HoleSeriesMember& k) { return k.definition == m.definition && k.featureId == m.featureId; }))
            continue;
        auto part = partDocumentOf(m.definition);
        if (!part) return part.error();
        if (!part.value().feature(m.featureId)) continue;  // already deleted in the part
        if (auto st = part.value().removeFeature(m.featureId); !st) return st;
        if (auto r = commitPartInContext(m.definition, part.value()); !r) return r.error();
    }
    return std::monostate{};
}

Status AssemblyDocument::writeSeries(HoleSeries& series, const std::vector<HoleSeriesMember>& old) {
    const HoleSeriesSpec& spec = series.spec;
    if (spec.parts.empty()) return invalid("hole series: select the parts of the stack");
    for (std::size_t i = 0; i < spec.parts.size(); ++i)
        for (std::size_t j = i + 1; j < spec.parts.size(); ++j)
            if (spec.parts[i] == spec.parts[j]) return invalid("hole series: a part is listed twice");
    if (spec.thread <= 0 || !std::isfinite(spec.pitch) || spec.pitch < 0.0 || !std::isfinite(spec.threadDepth) || spec.threadDepth < 0.0)
        return invalid("hole series: the thread size, pitch and depth must be positive");
    if (spec.row < 1 || spec.row > 3) return invalid("hole series: the clearance row must be 1, 2 or 3");
    auto frame = resolvePlacement(spec.start);
    if (!frame) return frame.error();
    const Vec3 origin = frame.value().origin, direction = -frame.value().normal;

    std::vector<HoleSeriesMember> members;
    for (std::size_t i = 0; i < spec.parts.size(); ++i) {
        const OccurrencePath& path = spec.parts[i];
        const SeriesHoleRole role =
            spec.tappedLast && i + 1 == spec.parts.size() ? SeriesHoleRole::Tapped : SeriesHoleRole::Clearance;
        auto def = terminalDefinition(path);
        if (!def) return def.error();
        const Definition& d = geom(def.value());
        if (d.kind != DefinitionKind::Part || !d.topology) return invalid("hole series: '" + d.name + "' is not a part with geometry");
        if (!d.partDocument)
            return invalid("hole series: part '" + d.name + "' has no part document, an operation cannot be written into it");
        auto diameter = seriesDiameter(spec, role);
        if (!diameter) return diameter.error();
        auto world = worldPlacement(path);
        if (!world) return world.error();
        const Transform toPart = world.value().inverse();
        const Vec3 p = toPart.applyToPoint(origin), dir = toPart.applyToDirection(direction).normalized();

        HoleSeriesMember member;
        member.path = path;
        member.role = role;
        member.definition = d.id;
        member.stamp = axisStamp(p, dir);
        for (const HoleSeriesMember& m : old)
            if (m.path == path && m.definition == d.id) member.featureId = m.featureId;

        auto part = partDocumentOf(d.id);
        if (!part) return part.error();
        if (!member.featureId.empty() && !part.value().feature(member.featureId)) member.featureId.clear();

        if (member.featureId.empty()) {
            // An existing hole on the axis is taken as it is (its diameter must be the needed one).
            const std::vector<LocalGroup> holes = coaxialHoles(d.shape, p, dir);
            if (!holes.empty()) {
                const auto match = std::find_if(holes.begin(), holes.end(), [&](const LocalGroup& g) {
                    return std::abs(2.0 * g.radius - diameter.value()) <= kDiameter;
                });
                if (match == holes.end())
                    return invalid("hole series: part '" + d.name + "' already has a hole of diameter " +
                                   number(2.0 * holes.front().radius) + " mm on the axis, the series needs " +
                                   number(diameter.value()) + " mm");
                members.push_back(std::move(member));
                continue;
            }
        }
        // The entry face: the first face on the axis that looks back at the head side.
        const std::vector<PlanarCap> entry = capsOnAxis(d.shape, p, dir, -dir);
        if (entry.empty()) return invalid("hole series: the axis does not cross a flat face of part '" + d.name + "'");
        bool known = false;
        const std::uint32_t index = topologyIndex(d, entry.front().face, known);
        if (!known || !d.elementMap) return invalid("hole series: part '" + d.name + "' has no element names");
        const modeling::ElementRecord& record = d.elementMap->record(modeling::ElementKind::Face, index);
        const std::vector<modeling::TopoReference> face{{record.name, modeling::ElementKind::Face, record.signature}};
        const Vec3 q = p + dir * entry.front().t;

        std::map<std::string, std::string> parameters{{"thread", std::to_string(spec.thread)},
                                                      {"pitch", number(spec.pitch)},
                                                      {"x", number(q.x())},
                                                      {"y", number(q.y())},
                                                      {"z", number(q.z())}};
        const bool blind = role == SeriesHoleRole::Tapped && spec.threadDepth > 0.0;
        if (blind) parameters["threadLength"] = number(spec.threadDepth);
        const std::map<std::string, std::string> options{
            {"kind", role == SeriesHoleRole::Tapped ? "tapped" : "clearance"},
            {"source", "table"},
            {"clearanceStandard", spec.standard},
            {"clearanceRow", std::to_string(spec.row)},
            {"threadStandard", "metric"},
            {"end", blind ? "blind" : "through"}};
        modeling::PartDocument& doc = part.value();
        if (member.featureId.empty()) {
            modeling::FeatureSpec fs;
            fs.type = "HoleWizard";
            fs.label = spec.name.empty() ? "Hole series M" + std::to_string(spec.thread) : spec.name;
            fs.parameters = parameters;
            fs.options = options;
            fs.references = {{"face", face}};
            auto id = doc.addFeature(std::move(fs));
            if (!id) return id.error();
            member.featureId = id.value();
        } else {
            for (const auto& [name, value] : parameters)
                if (auto st = doc.setParameter(member.featureId, name, value); !st) return st;
            for (const auto& [name, value] : options)
                if (auto st = doc.setOption(member.featureId, name, value); !st) return st;
            if (auto st = doc.setReferences(member.featureId, "face", face); !st) return st;
        }
        if (auto st = doc.setSeriesLink(member.featureId, series.id,
                                        role == SeriesHoleRole::Tapped ? "tapped" : "clearance");
            !st)
            return st;
        if (auto r = commitPartInContext(d.id, doc); !r) return r.error();
        members.push_back(std::move(member));
    }
    if (auto st = removeSeriesOperations(old, members); !st) return st;
    series.members = std::move(members);
    return std::monostate{};
}

Result<std::string> AssemblyDocument::addHoleSeries(const HoleSeriesSpec& spec) {
    HoleSeries series;
    for (int n = 1;; ++n) {
        char id[32];
        std::snprintf(id, sizeof id, "HoleSeries%03d", n);
        if (!findHoleSeries(id)) {
            series.id = id;
            break;
        }
    }
    series.spec = spec;
    if (series.spec.start.face) storeByName(*series.spec.start.face);
    AssemblyDocument backup = *this;
    Status st = std::monostate{};
    try {
        st = writeSeries(series, {});
    } catch (const Standard_Failure& e) {
        st = Status::failure(ErrorCode::OperationFailed, std::string("OCCT exception in the hole series: ") + e.what());
    }
    if (!st) {
        *this = std::move(backup);
        return st.error();
    }
    series_.push_back(series);
    return series.id;
}

Status AssemblyDocument::updateHoleSeries(const std::string& id, const HoleSeriesSpec& spec) {
    const HoleSeries* found = findHoleSeries(id);
    if (!found) return invalid("no hole series " + id);
    HoleSeries series = *found;
    AssemblyDocument backup = *this;
    const std::vector<HoleSeriesMember> old = series.members;
    series.spec = spec;
    if (series.spec.start.face) storeByName(*series.spec.start.face);
    Status st = std::monostate{};
    try {
        if (series.fastener) {
            for (OccurrenceId o : series.fastener->occurrences)
                if (findOccurrence(o))
                    if (auto r = removeOccurrence(o); !r) st = r;
            series.fastener->occurrences.clear();
        }
        if (st) st = writeSeries(series, old);
    } catch (const Standard_Failure& e) {
        st = Status::failure(ErrorCode::OperationFailed, std::string("OCCT exception in the hole series: ") + e.what());
    }
    if (!st) {
        *this = std::move(backup);
        return st;
    }
    for (HoleSeries& s : series_)
        if (s.id == id) s = series;
    return std::monostate{};
}

Status AssemblyDocument::removeHoleSeries(const std::string& id) {
    const HoleSeries* found = findHoleSeries(id);
    if (!found) return invalid("no hole series " + id);
    const HoleSeries series = *found;
    AssemblyDocument backup = *this;
    Status st = std::monostate{};
    if (series.fastener)
        for (OccurrenceId o : series.fastener->occurrences)
            if (st && findOccurrence(o)) st = removeOccurrence(o);
    std::erase_if(series_, [&](const HoleSeries& s) { return s.id == id; });
    // Operations shared with another series (the same part twice) stay.
    std::vector<HoleSeriesMember> keep;
    for (const HoleSeries& s : series_) keep.insert(keep.end(), s.members.begin(), s.members.end());
    if (st) st = removeSeriesOperations(series.members, keep);
    if (!st) {
        *this = std::move(backup);
        return st;
    }
    return std::monostate{};
}

Result<bool> AssemblyDocument::holeSeriesStale(const std::string& id) const {
    const HoleSeries* s = findHoleSeries(id);
    if (!s) return Error{ErrorCode::InvalidInput, "no hole series " + id};
    auto frame = resolvePlacement(s->spec.start);
    if (!frame) return true;
    for (const HoleSeriesMember& m : s->members) {
        auto world = worldPlacement(m.path);
        if (!world) return true;
        const Transform toPart = world.value().inverse();
        if (axisStamp(toPart.applyToPoint(frame.value().origin),
                      toPart.applyToDirection(-frame.value().normal).normalized()) != m.stamp)
            return true;
    }
    return false;
}

Result<SeriesStack> AssemblyDocument::holeSeriesStack(const std::string& id) const {
    const HoleSeries* s = findHoleSeries(id);
    if (!s) return Error{ErrorCode::InvalidInput, "no hole series " + id};
    auto frame = resolvePlacement(s->spec.start);
    if (!frame) return frame.error();
    SeriesStack stack;
    stack.point = frame.value().origin;
    stack.direction = -frame.value().normal;
    try {
        for (const HoleSeriesMember& m : s->members) {
            auto def = terminalDefinition(m.path);
            auto world = worldPlacement(m.path);
            if (!def) return def.error();
            if (!world) return world.error();
            const Definition& d = geom(def.value());
            const Transform toPart = world.value().inverse();
            const Vec3 p = toPart.applyToPoint(stack.point), dir = toPart.applyToDirection(stack.direction).normalized();
            auto diameter = seriesDiameter(s->spec, m.role);
            if (!diameter) return diameter.error();
            SeriesStackPart part;
            part.path = m.path;
            part.entry = std::numeric_limits<double>::max();
            part.exit = std::numeric_limits<double>::lowest();
            std::optional<std::size_t> holeFace;
            for (const LocalGroup& g : coaxialHoles(d.shape, p, dir)) {
                if (std::abs(2.0 * g.radius - diameter.value()) > kDiameter) continue;
                part.entry = std::min(part.entry, g.t0);
                part.exit = std::max(part.exit, g.t1);
                if (!holeFace) holeFace = g.face;
            }
            if (!holeFace) return Error{ErrorCode::InvalidInput, "hole series: part '" + d.name + "' has no hole on the axis"};
            auto ref = [&](std::uint32_t mapIndex) -> std::optional<GeometryRef> {
                bool ok = false;
                const std::uint32_t i = topologyIndex(d, mapIndex, ok);
                if (!ok) return std::nullopt;
                return GeometryRef{m.path, ElementRef::face(i), EntityUse::Auto};
            };
            auto hole = ref(static_cast<std::uint32_t>(*holeFace));
            if (!hole) return Error{ErrorCode::InvalidInput, "hole series: the hole face of '" + d.name + "' is not indexed"};
            part.hole = *hole;
            auto capAt = [&](const Vec3& facing, double t) -> std::optional<GeometryRef> {
                for (const PlanarCap& c : capsOnAxis(d.shape, p, dir, facing))
                    if (std::abs(c.t - t) < 1e-4) return ref(c.face);
                return std::nullopt;
            };
            auto entry = capAt(-dir, part.entry);
            if (!entry) return Error{ErrorCode::InvalidInput, "hole series: the hole of '" + d.name + "' has no flat entry face"};
            part.entryFace = *entry;
            part.exitFace = capAt(dir, part.exit);
            stack.parts.push_back(std::move(part));
        }
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, std::string("OCCT exception in the hole series: ") + e.what()};
    }
    return stack;
}

Status AssemblyDocument::setHoleSeriesAutoUpdate(const std::string& id, bool autoUpdate) {
    for (HoleSeries& s : series_) {
        if (s.id != id) continue;
        s.autoUpdate = autoUpdate;
        if (!autoUpdate) s.updateError.clear();
        return std::monostate{};
    }
    return invalid("no hole series " + id);
}

Status AssemblyDocument::setHoleSeriesUpdateError(const std::string& id, std::string message) {
    for (HoleSeries& s : series_) {
        if (s.id != id) continue;
        s.updateError = std::move(message);
        return std::monostate{};
    }
    return invalid("no hole series " + id);
}

Status AssemblyDocument::setSeriesFastener(const std::string& id, std::optional<SeriesFastener> fastener) {
    for (HoleSeries& s : series_) {
        if (s.id != id) continue;
        s.fastener = std::move(fastener);
        return std::monostate{};
    }
    return invalid("no hole series " + id);
}

}  // namespace bendcore::assembly_v2
