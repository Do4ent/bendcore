// Assembly features: cut, hole, fillet, chamfer on the components of an assembly (B3,
// docs/assembly/ASSEMBLY_FEATURES.md). The part documents are not touched: the machined shape of
// a component is derived from its definition and the placements, and cached by both.

#include <bendcore/assembly_v2/assembly_document.hpp>

#include <bendcore/kernel/shape.hpp>
#include <bendcore/modeling/features.hpp>
#include <bendcore/modeling/part_features.hpp>
#include <bendcore/modeling/part_sketch.hpp>

#include <BRepTools.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepBndLib.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepGProp.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCone.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <NCollection_List.hxx>
#include <Standard_Failure.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Iterator.hxx>
#include <gp_Ax2.hxx>
#include <gp_Ax3.hxx>
#include <gp_Trsf.hxx>
#include <gp_Pln.hxx>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace bendcore::assembly_v2 {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

const char* toString(AssemblyFeatureKind kind) noexcept {
    switch (kind) {
        case AssemblyFeatureKind::Cut: return "cut";
        case AssemblyFeatureKind::Hole: return "hole";
        case AssemblyFeatureKind::Fillet: return "fillet";
        case AssemblyFeatureKind::Chamfer: return "chamfer";
    }
    return "cut";
}

std::optional<AssemblyFeatureKind> assemblyFeatureKindFromString(std::string_view text) noexcept {
    for (auto k : {AssemblyFeatureKind::Cut, AssemblyFeatureKind::Hole, AssemblyFeatureKind::Fillet,
                   AssemblyFeatureKind::Chamfer})
        if (text == toString(k)) return k;
    return std::nullopt;
}

namespace {

constexpr double kVolumeChange = 1e-9;  // relative volume change below which a feature did nothing

bool hasPrefix(const OccurrencePath& path, const OccurrencePath& prefix) {
    return !prefix.empty() && prefix.size() <= path.size() && std::equal(prefix.begin(), prefix.end(), path.begin());
}

void addNumber(std::string& key, double v) {
    char buf[32];
    // 1e-7 mm: positions that differ by less give the same shape.
    std::snprintf(buf, sizeof buf, "%.7f;", std::abs(v) < 5e-8 ? 0.0 : v);
    key += buf;
}

double volumeOf(const TopoDS_Shape& shape) {
    GProp_GProps props;
    BRepGProp::VolumeProperties(shape, props);
    return std::abs(props.Mass());
}

gp_Pnt pnt(const Vec3& v) { return gp_Pnt(v.x(), v.y(), v.z()); }
gp_Dir dir(const Vec3& v) { return gp_Dir(v.x(), v.y(), v.z()); }

// Largest distance from `origin` along `axis` of the corners of the bounding box of `shape`.
double reach(const TopoDS_Shape& shape, const Vec3& origin, const Vec3& axis) {
    Bnd_Box box;
    BRepBndLib::Add(shape, box);
    if (box.IsVoid()) return 1.0;
    double x0, y0, z0, x1, y1, z1;
    box.Get(x0, y0, z0, x1, y1, z1);
    double far = 0.0;
    for (int k = 0; k < 8; ++k) {
        const Vec3 c(k & 1 ? x1 : x0, k & 2 ? y1 : y0, k & 4 ? z1 : z0);
        far = std::max(far, (c - origin).dot(axis));
    }
    return far + 1.0;
}

// Tool solids of a cut or hole in the frame of a part; `frame` is already in that frame.
std::vector<TopoDS_Shape> tools(const AssemblyFeature& f, const PlacementFrame& frame, const TopoDS_Shape& target) {
    const Vec3 axis = -frame.normal;  // into the material
    const double depth = f.depth > 0.0 ? f.depth : reach(target, frame.origin, axis);
    std::vector<TopoDS_Shape> out;
    const gp_Ax2 ax(pnt(frame.origin), dir(axis), dir(frame.x));
    if (f.kind == AssemblyFeatureKind::Cut) {
        if (f.profile == CutProfile::Circle) {
            out.push_back(BRepPrimAPI_MakeCylinder(ax, f.width / 2.0, depth).Shape());
        } else {
            // Box of MakeBox(gp_Ax2): X along the X axis, Y = axis x X, Z along the axis.
            const Vec3 y = axis.cross(frame.x);
            const Vec3 corner = frame.origin - frame.x * (f.width / 2.0) - y * (f.height / 2.0);
            out.push_back(BRepPrimAPI_MakeBox(gp_Ax2(pnt(corner), dir(axis), dir(frame.x)), f.width, f.height, depth).Shape());
        }
        return out;
    }
    out.push_back(BRepPrimAPI_MakeCylinder(ax, f.diameter / 2.0, depth).Shape());
    if (f.holeType == AssemblyHoleType::Counterbore) {
        out.push_back(BRepPrimAPI_MakeCylinder(ax, f.headDiameter / 2.0, f.headDepth).Shape());
    } else if (f.holeType == AssemblyHoleType::Countersink) {
        const double half = f.headAngle * 3.14159265358979323846 / 360.0;
        const double h = (f.headDiameter - f.diameter) / 2.0 / std::tan(half);
        out.push_back(BRepPrimAPI_MakeCone(ax, f.headDiameter / 2.0, f.diameter / 2.0, h).Shape());
    }
    return out;
}

// A boolean result holding one solid is that solid (its sub-shapes, and the history, stay).
TopoDS_Shape unwrap(const TopoDS_Shape& shape) {
    if (shape.ShapeType() != TopAbs_COMPOUND) return shape;
    TopoDS_Iterator it(shape);
    if (!it.More()) return shape;
    const TopoDS_Shape first = it.Value();
    it.Next();
    return it.More() ? shape : unwrap(first);
}

std::string parameterKey(const AssemblyFeature& f) {
    std::string key = f.id + ":" + toString(f.kind) + ";";
    for (double v : {f.width, f.height, f.diameter, f.depth, f.headDiameter, f.headDepth, f.headAngle, f.radius, f.distance})
        addNumber(key, v);
    key += std::to_string(int(f.profile)) + "," + std::to_string(int(f.holeType)) + ";";
    if (f.kind == AssemblyFeatureKind::Cut && f.profile == CutProfile::Sketch && f.sketch)
        key += modeling::sketchDataToJson(*f.sketch) + ";";
    return key;
}

Error bad(const std::string& what) { return Error{ErrorCode::InvalidInput, what}; }

Status checkSizes(const AssemblyFeature& f) {
    auto positive = [](double v) { return std::isfinite(v) && v > 0.0; };
    if (!std::isfinite(f.depth) || f.depth < 0.0) return bad("assembly feature: the depth must be >= 0 (0 - through all)");
    switch (f.kind) {
        case AssemblyFeatureKind::Cut:
            if (f.profile == CutProfile::Sketch) {
                if (!f.sketch) return bad("assembly feature: the cut by a sketch has no sketch");
                break;
            }
            if (!positive(f.width) || (f.profile == CutProfile::Rectangle && !positive(f.height)))
                return bad("assembly feature: the sizes of the cut must be > 0");
            break;
        case AssemblyFeatureKind::Hole:
            if (!positive(f.diameter)) return bad("assembly feature: the hole diameter must be > 0");
            if (f.holeType != AssemblyHoleType::Simple && !(positive(f.headDiameter) && f.headDiameter > f.diameter))
                return bad("assembly feature: the counterbore or countersink diameter must exceed the hole diameter");
            if (f.holeType == AssemblyHoleType::Counterbore && !positive(f.headDepth))
                return bad("assembly feature: the counterbore depth must be > 0");
            if (f.holeType == AssemblyHoleType::Countersink && !(f.headAngle > 0.0 && f.headAngle < 180.0))
                return bad("assembly feature: the countersink angle must be between 0 and 180 degrees");
            break;
        case AssemblyFeatureKind::Fillet:
            if (!positive(f.radius)) return bad("assembly feature: the fillet radius must be > 0");
            break;
        case AssemblyFeatureKind::Chamfer:
            if (!positive(f.distance)) return bad("assembly feature: the chamfer distance must be > 0");
            break;
    }
    return std::monostate{};
}

bool usesEdges(AssemblyFeatureKind k) { return k == AssemblyFeatureKind::Fillet || k == AssemblyFeatureKind::Chamfer; }

bool usesSketch(const AssemblyFeature& f) { return f.kind == AssemblyFeatureKind::Cut && f.profile == CutProfile::Sketch; }

// The prism of a sketch profile: extruded by the part document itself (sketch solver, regions with
// islands), then shifted to z in [-depth, 0].
Result<TopoDS_Shape> buildSketchTool(const modeling::SketchData& sketch, double depth) {
    const Error open = bad("assembly feature: the profile of the cut must be a closed contour");
    modeling::PartDocument part(modeling::partRegistry());
    modeling::FeatureSpec sk;
    sk.type = "Sketch";
    sk.id = "Profile";
    sk.options = {{"plane", "XY"}};
    sk.sketch = sketch;
    modeling::FeatureSpec ex;
    ex.type = "Extrude";
    ex.id = "Tool";
    ex.links = {{"sketch", "Profile"}};
    char distance[40];
    std::snprintf(distance, sizeof distance, "%.12g", depth);
    ex.parameters = {{"distance", distance}};
    if (auto id = part.addFeature(std::move(sk)); !id) return id.error();
    if (auto id = part.addFeature(std::move(ex)); !id) return id.error();
    if (!part.rebuild().failed.empty()) return open;
    auto data = partDataFromDocument(static_cast<const modeling::PartDocument&>(part));
    if (!data) return data.error();
    const TopoDS_Shape shape = data.value().shape;
    if (shape.IsNull() || !TopExp_Explorer(shape, TopAbs_SOLID).More()) return open;
    gp_Trsf down;
    down.SetTranslation(gp_Vec(0.0, 0.0, -depth));
    return shape.Moved(TopLoc_Location(down));
}

}  // namespace

std::uint32_t assemblyFeatureNumber(std::string_view id) noexcept {
    constexpr std::string_view prefix = "AsmFeature";
    if (id.size() <= prefix.size() || id.substr(0, prefix.size()) != prefix || id.size() > prefix.size() + 9) return 0;
    std::uint32_t n = 0;
    for (char ch : id.substr(prefix.size())) {
        if (ch < '0' || ch > '9') return 0;
        n = n * 10 + static_cast<std::uint32_t>(ch - '0');
    }
    return assemblyFeatureId(n) == id ? n : 0;
}

std::string assemblyFeatureId(std::uint32_t number) {
    char id[32];
    std::snprintf(id, sizeof id, "AsmFeature%03u", static_cast<unsigned>(number));
    return id;
}

double* assemblyFeatureParameter(AssemblyFeature& f, std::string_view name) noexcept {
    const bool cut = f.kind == AssemblyFeatureKind::Cut, hole = f.kind == AssemblyFeatureKind::Hole;
    if ((cut || hole) && name == "depth") return &f.depth;
    if ((cut || hole) && name == "u") return &f.placement.u;
    if ((cut || hole) && name == "v") return &f.placement.v;
    if (cut && name == "width" && f.profile != CutProfile::Sketch) return &f.width;
    if (cut && name == "height" && f.profile == CutProfile::Rectangle) return &f.height;
    if (hole && name == "diameter") return &f.diameter;
    if (hole && name == "headDiameter" && f.holeType != AssemblyHoleType::Simple) return &f.headDiameter;
    if (hole && name == "headDepth" && f.holeType == AssemblyHoleType::Counterbore) return &f.headDepth;
    if (hole && name == "headAngle" && f.holeType == AssemblyHoleType::Countersink) return &f.headAngle;
    if (f.kind == AssemblyFeatureKind::Fillet && name == "radius") return &f.radius;
    if (f.kind == AssemblyFeatureKind::Chamfer && name == "distance") return &f.distance;
    return nullptr;
}

Result<TopoDS_Shape> AssemblyDocument::sketchTool(const modeling::SketchData& sketch, const std::string& json,
                                                  double depth) const {
    std::string key = json;
    key += '|';
    addNumber(key, depth);
    if (const auto it = sketchToolCache_.find(key); it != sketchToolCache_.end()) return it->second;
    auto shape = buildSketchTool(sketch, depth);
    if (!shape) return shape;
    if (sketchToolCache_.size() >= 64) sketchToolCache_.clear();
    sketchToolCache_[key] = shape.value();
    return shape;
}

Status AssemblyDocument::checkAssemblyFeatureSizes(const std::string& id) const {
    for (const AssemblyFeature& f : features_)
        if (f.id == id) return checkSizes(f);
    return Status::failure(ErrorCode::InvalidInput, "no assembly feature " + id);
}

Result<PlacementFrame> AssemblyDocument::resolvePlacement(const FeaturePlacement& placement) const {
    PlacementFrame frame{placement.origin, placement.normal, placement.xAxis};
    if (placement.face) {
        const GeometryRef& ref = *placement.face;
        auto world = worldPlacement(ref.path);
        auto def = terminalDefinition(ref.path);
        auto idx = resolveIndex(ref);
        if (!world || !def || !idx) return Error{ErrorCode::InvalidInput, "assembly feature: the placement face is gone"};
        const Definition& d = geom(def.value());
        const TopoDS_Shape element = elementAt(*d.topology, modeling::ElementKind::Face, idx.value());
        const TopoDS_Face face = TopoDS::Face(element);
        BRepAdaptor_Surface surface(face, false);
        if (surface.GetType() != GeomAbs_Plane)
            return Error{ErrorCode::InvalidInput, "assembly feature: the placement face must be planar"};
        gp_Dir n = surface.Plane().Axis().Direction();
        if (face.Orientation() == TopAbs_REVERSED) n.Reverse();
        // The anchor is the middle of the outer boundary in the parameters of the plane, not the centroid:
        // holes and pockets inside the face (the series writes one into this very face) must not move it.
        double umin = 0.0, umax = 0.0, vmin = 0.0, vmax = 0.0;
        BRepTools::UVBounds(face, BRepTools::OuterWire(face), umin, umax, vmin, vmax);
        const gp_Pnt c = surface.Value(0.5 * (umin + umax), 0.5 * (vmin + vmax));
        const gp_Dir xd = surface.Plane().XAxis().Direction();
        const Transform& w = world.value();
        frame.normal = w.applyToDirection(Vec3(n.X(), n.Y(), n.Z()));
        frame.x = w.applyToDirection(Vec3(xd.X(), xd.Y(), xd.Z()));
        frame.origin = w.applyToPoint(Vec3(c.X(), c.Y(), c.Z()));
    }
    if (!(frame.normal.norm() > 1e-9) || !frame.normal.allFinite() || !frame.origin.allFinite())
        return Error{ErrorCode::InvalidInput, "assembly feature: the direction of the feature is zero"};
    frame.normal.normalize();
    frame.x -= frame.normal * frame.x.dot(frame.normal);
    if (!(frame.x.norm() > 1e-9)) frame.x = frame.normal.unitOrthogonal();
    frame.x.normalize();
    frame.origin += frame.x * placement.u + frame.normal.cross(frame.x) * placement.v;
    return frame;
}

Status AssemblyDocument::machine(std::vector<PlacedOccurrence>& parts, std::vector<MachinedPart>* machined,
                                 std::map<std::string, AssemblyFeatureStatus>* status) const {
    try {
        // Frames of the cuts and holes in the world at the current positions.
        std::map<std::string, PlacementFrame> frames;
        std::map<std::string, std::string> frameErrors;
        for (const AssemblyFeature& f : features_) {
            if (status) (*status)[f.id].id = f.id;
            if (f.suppressed || usesEdges(f.kind)) continue;
            auto frame = resolvePlacement(f.placement);
            if (frame) frames[f.id] = frame.value();
            else frameErrors[f.id] = frame.error().message;
        }
        auto note = [&](const std::string& id, const std::string& message) {
            if (!status) return;
            std::vector<std::string>& m = (*status)[id].messages;
            if (std::find(m.begin(), m.end(), message) == m.end()) m.push_back(message);
        };
        for (const auto& [id, message] : frameErrors) note(id, message);

        for (PlacedOccurrence& part : parts) {
            if (part.skeleton || part.shape.IsNull()) continue;
            struct Step {
                const AssemblyFeature* feature;
                PlacementFrame frame;              // cut, hole: in the part
                std::vector<std::uint32_t> edges;  // fillet, chamfer: indices in the definition
            };
            std::vector<Step> steps;
            const Transform toPart = part.world.inverse();
            std::string key = std::to_string(part.definition) + "/" + std::to_string(geom(part.definition).revision) + "|";
            for (const AssemblyFeature& f : features_) {
                if (f.suppressed) continue;
                Step step{&f, {}, {}};
                if (usesEdges(f.kind)) {
                    for (const GeometryRef& e : f.edges) {
                        if (e.path != part.path) continue;
                        auto idx = resolveIndex(e);
                        if (idx) step.edges.push_back(idx.value());
                        else note(f.id, "assembly feature: the edge is gone");
                    }
                    if (step.edges.empty()) continue;
                    key += parameterKey(f);
                    for (std::uint32_t i : step.edges) key += std::to_string(i) + ",";
                } else {
                    if (!frames.count(f.id) ||
                        std::none_of(f.targets.begin(), f.targets.end(), [&](const OccurrencePath& t) { return hasPrefix(part.path, t); }))
                        continue;
                    const PlacementFrame& w = frames.at(f.id);
                    step.frame = {toPart.applyToPoint(w.origin), toPart.applyToDirection(w.normal), toPart.applyToDirection(w.x)};
                    key += parameterKey(f);
                    for (const Vec3* v : {&step.frame.origin, &step.frame.normal, &step.frame.x})
                        for (int i = 0; i < 3; ++i) addNumber(key, (*v)[i]);
                }
                steps.push_back(std::move(step));
            }
            if (steps.empty()) continue;

            std::shared_ptr<const MachinedPart> result;
            if (const auto it = machiningCache_.find(key); it != machiningCache_.end()) {
                result = it->second;
                for (const auto& [id, message] : machiningNotes_[key])
                    if (!message.empty()) note(id, message);
                    else if (status) ++(*status)[id].machined;
            } else {
                const Definition& d = geom(part.definition);
                auto out = std::make_shared<MachinedPart>();
                out->definition = d.id;
                out->shape = d.shape;
                out->history = new BRepTools_History();
                out->originalVolume = volumeOf(d.shape);
                double volume = out->originalVolume;
                std::vector<std::pair<std::string, std::string>> notes;  // (feature, problem or "" for applied)
                auto fail = [&](const AssemblyFeature& f, const std::string& message) { notes.emplace_back(f.id, message); };
                bool changed = false;
                for (const Step& step : steps) {
                    const AssemblyFeature& f = *step.feature;
                    TopoDS_Shape next;
                    opencascade::handle<BRepTools_History> history;
                    if (usesEdges(f.kind)) {
                        std::vector<TopoDS_Shape> edges;
                        for (std::uint32_t i : step.edges) {
                            const TopoDS_Shape edge = elementAt(*d.topology, modeling::ElementKind::Edge, i);
                            const NCollection_List<TopoDS_Shape>& images = out->history->Modified(edge);
                            if (out->history->IsRemoved(edge)) continue;
                            if (images.IsEmpty()) edges.push_back(edge);
                            for (NCollection_List<TopoDS_Shape>::Iterator im(images); im.More(); im.Next()) edges.push_back(im.Value());
                        }
                        if (edges.empty()) {
                            fail(f, "assembly feature: the edge was removed by an earlier feature");
                            continue;
                        }
                        modeling::ChamferParams cp;
                        cp.distance = f.distance;
                        auto r = f.kind == AssemblyFeatureKind::Fillet ? modeling::fillet(out->shape, edges, f.radius)
                                                                       : modeling::chamfer(out->shape, edges, cp);
                        if (!r) {
                            fail(f, r.error().message);
                            continue;
                        }
                        next = r.value().shape;
                        history = r.value().history;
                    } else {
                        TopoDS_Shape current = out->shape;
                        opencascade::handle<BRepTools_History> all = new BRepTools_History();
                        bool ok = true;
                        std::vector<TopoDS_Shape> cutters;
                        if (usesSketch(f)) {
                            const double depth = f.depth > 0.0 ? f.depth : reach(current, step.frame.origin, -step.frame.normal);
                            auto tool = sketchTool(*f.sketch, modeling::sketchDataToJson(*f.sketch), depth);
                            if (!tool) {
                                fail(f, tool.error().message);
                                continue;
                            }
                            const PlacementFrame& at = step.frame;
                            gp_Trsf place;
                            place.SetDisplacement(gp_Ax3(), gp_Ax3(pnt(at.origin), dir(at.normal), dir(at.x)));
                            cutters.push_back(tool.value().Moved(TopLoc_Location(place)));
                        } else {
                            cutters = tools(f, step.frame, current);
                        }
                        for (const TopoDS_Shape& tool : cutters) {
                            BRepAlgoAPI_Cut cut(current, tool);
                            if (!cut.IsDone() || cut.HasErrors()) {
                                ok = false;
                                break;
                            }
                            all->Merge(cut.History());
                            current = cut.Shape();
                        }
                        if (!ok) {
                            fail(f, "assembly feature: the boolean operation failed");
                            continue;
                        }
                        next = current;
                        history = all;
                    }
                    if (next.IsNull() || !TopExp_Explorer(next, TopAbs_SOLID).More()) {
                        fail(f, "assembly feature: the feature removes a whole component");
                        continue;
                    }
                    const double after = volumeOf(next);
                    if (std::abs(after - volume) <= kVolumeChange * std::max(1.0, volume)) continue;  // missed this part
                    volume = after;
                    out->shape = unwrap(next);
                    if (!history.IsNull()) out->history->Merge(history);
                    notes.emplace_back(f.id, std::string());
                    changed = true;
                }
                out->volume = volume;
                if (!changed) out->shape.Nullify();
                if (machiningCache_.size() >= 512) {
                    machiningCache_.clear();
                    machiningNotes_.clear();
                }
                machiningNotes_[key] = notes;
                machiningCache_[key] = out;
                result = out;
                for (const auto& [id, message] : notes)
                    if (!message.empty()) note(id, message);
                    else if (status) ++(*status)[id].machined;
            }
            if (result->shape.IsNull()) continue;
            part.shape = result->shape.Moved(toLocation(part.world));
            part.machined = true;
            if (machined) {
                MachinedPart copy = *result;
                copy.path = part.path;
                machined->push_back(std::move(copy));
            }
        }
    } catch (const Standard_Failure& e) {
        return Status::failure(ErrorCode::OperationFailed, std::string("OCCT exception in an assembly feature: ") + e.what());
    }
    return std::monostate{};
}

Result<std::vector<MachinedPart>> AssemblyDocument::machinedParts() const {
    std::vector<MachinedPart> out;
    if (features_.empty()) return out;
    // placedParts applies the features too; collect the flat list first and machine it once here.
    std::vector<PlacedOccurrence> parts;
    OccurrencePath path;
    collectPlaced(root(), Transform::identity(), path, {}, nullptr, nullptr, Transform::identity(), nullptr,
                  Transform::identity(), 0, PlacedGeometry::Shapes, parts);
    if (auto st = machine(parts, &out, nullptr); !st) return st.error();
    return out;
}

Result<std::vector<AssemblyFeatureStatus>> AssemblyDocument::assemblyFeatureStatus() const {
    std::vector<AssemblyFeatureStatus> out;
    if (features_.empty()) return out;
    std::vector<PlacedOccurrence> parts;
    OccurrencePath path;
    collectPlaced(root(), Transform::identity(), path, {}, nullptr, nullptr, Transform::identity(), nullptr,
                  Transform::identity(), 0, PlacedGeometry::Shapes, parts);
    std::map<std::string, AssemblyFeatureStatus> status;
    if (auto st = machine(parts, nullptr, &status); !st) return st.error();
    for (const AssemblyFeature& f : features_) {
        AssemblyFeatureStatus s = status[f.id];
        s.id = f.id;
        if (!f.suppressed && s.machined == 0 && s.messages.empty())
            s.messages.push_back("assembly feature: the feature does not change any selected component");
        out.push_back(std::move(s));
    }
    return out;
}

Status AssemblyDocument::checkAssemblyFeature(const AssemblyFeature& f) const {
    if (auto st = checkSizes(f); !st) return st;
    if (usesSketch(f))
        if (auto tool = sketchTool(*f.sketch, modeling::sketchDataToJson(*f.sketch), 1.0); !tool) return tool.error();
    if (usesEdges(f.kind)) {
        if (f.edges.empty()) return Status::failure(ErrorCode::InvalidInput, "assembly feature: select at least one edge");
        for (const GeometryRef& e : f.edges) {
            if (e.element.kind != modeling::ElementKind::Edge)
                return Status::failure(ErrorCode::InvalidInput, "assembly feature: fillet and chamfer take edges");
            auto def = terminalDefinition(e.path);
            if (!def) return def.error();
            if (geom(def.value()).kind != DefinitionKind::Part)
                return Status::failure(ErrorCode::InvalidInput, "assembly feature: the edge must belong to a part");
            auto idx = resolveIndex(e);
            if (!idx) return idx.error();
        }
    } else {
        if (f.targets.empty()) return Status::failure(ErrorCode::InvalidInput, "assembly feature: select at least one component");
        for (const OccurrencePath& t : f.targets)
            if (auto def = terminalDefinition(t); !def) return def.error();
        if (f.placement.face) {
            if (f.placement.face->element.kind != modeling::ElementKind::Face)
                return Status::failure(ErrorCode::InvalidInput, "assembly feature: the placement must be a face");
            if (auto idx = resolveIndex(*f.placement.face); !idx) return idx.error();
        }
        if (!std::isfinite(f.placement.u) || !std::isfinite(f.placement.v))
            return Status::failure(ErrorCode::InvalidInput, "assembly feature: the offsets must be finite");
        if (auto frame = resolvePlacement(f.placement); !frame) return frame.error();
    }
    return std::monostate{};
}

void AssemblyDocument::storeByName(GeometryRef& ref) const {
    if (!ref.element.index) return;
    const auto def = terminalDefinition(ref.path);
    const auto index = resolveIndex(ref);
    if (!def || !index) return;
    const Definition& d = geom(def.value());
    if (!d.elementMap) return;
    ref.element.name = d.elementMap->record(ref.element.kind, index.value()).name;
    if (!ref.element.name.empty()) ref.element.index.reset();
}

Result<std::string> AssemblyDocument::addAssemblyFeature(AssemblyFeature feature) {
    if (auto st = checkAssemblyFeature(feature); !st) return st.error();
    if (feature.placement.face) storeByName(*feature.placement.face);
    for (GeometryRef& e : feature.edges) storeByName(e);
    if (!usesSketch(feature)) feature.sketch.reset();
    for (std::uint32_t n = 1;; ++n) {
        const std::string id = assemblyFeatureId(n);
        if (std::none_of(features_.begin(), features_.end(), [&](const AssemblyFeature& f) { return f.id == id; })) {
            feature.id = id;
            break;
        }
    }
    const std::string id = feature.id;
    features_.push_back(std::move(feature));
    auto status = assemblyFeatureStatus();
    if (!status) {
        features_.pop_back();
        return status.error();
    }
    const AssemblyFeatureStatus& mine = status.value().back();
    if (!features_.back().suppressed && !mine.messages.empty()) {
        const std::string message = mine.messages.front();
        features_.pop_back();
        return Error{ErrorCode::InvalidInput, message};
    }
    return id;
}

Status AssemblyDocument::editAssemblyFeature(const std::string& id, AssemblyFeature feature) {
    const auto it = std::find_if(features_.begin(), features_.end(), [&](const AssemblyFeature& f) { return f.id == id; });
    if (it == features_.end()) return Status::failure(ErrorCode::InvalidInput, "no assembly feature " + id);
    if (auto st = checkAssemblyFeature(feature); !st) return st;
    if (feature.placement.face) storeByName(*feature.placement.face);
    for (GeometryRef& e : feature.edges) storeByName(e);
    if (!usesSketch(feature)) feature.sketch.reset();
    feature.id = id;
    const std::size_t k = static_cast<std::size_t>(it - features_.begin());
    const AssemblyFeature old = features_[k];
    features_[k] = std::move(feature);
    // A configuration column of a parameter the edited feature no longer has would break activation.
    for (const AssemblyConfigurationColumn& c : configurations_.columns) {
        if (c.kind != AssemblyColumnKind::FeatureParameter || assemblyFeatureId(c.target) != id) continue;
        if (!assemblyFeatureParameter(features_[k], c.parameter)) {
            features_[k] = old;
            return Status::failure(ErrorCode::InvalidInput,
                                   "assembly feature: a configuration column sets the parameter '" + c.parameter +
                                       "', remove the column first");
        }
    }
    auto status = assemblyFeatureStatus();
    if (!status || (!features_[k].suppressed && !status.value()[k].messages.empty())) {
        const Error e = status ? Error{ErrorCode::InvalidInput, status.value()[k].messages.front()} : status.error();
        features_[k] = old;
        return e;
    }
    return std::monostate{};
}

Status AssemblyDocument::removeAssemblyFeature(const std::string& id) {
    if (std::erase_if(features_, [&](const AssemblyFeature& f) { return f.id == id; }) == 0)
        return Status::failure(ErrorCode::InvalidInput, "no assembly feature " + id);
    // The freed number is reused by the next feature: its columns must not stick to it.
    pruneConfigurationColumns();
    return std::monostate{};
}

Status AssemblyDocument::setAssemblyFeatureSuppressed(const std::string& id, bool suppressed) {
    for (AssemblyFeature& f : features_) {
        if (f.id != id) continue;
        f.suppressed = suppressed;
        return std::monostate{};
    }
    return Status::failure(ErrorCode::InvalidInput, "no assembly feature " + id);
}

}  // namespace bendcore::assembly_v2
