// Welded frames in an assembly (stage E4, docs/assembly/FRAMES_IN_ASSEMBLY.md).

#include <bendcore/assembly_v2/frames.hpp>

#include <bendcore/kernel/shape.hpp>
#include <bendcore/modeling/frame.hpp>
#include <bendcore/modeling/frame_profiles.hpp>

#include <BRepAlgoAPI_Common.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <Standard_Failure.hxx>
#include <gp_Trsf.hxx>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>

namespace bendcore::assembly_v2::frames {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;
namespace m = bendcore::modeling;

namespace {

Error invalid(const std::string& text) { return Error{ErrorCode::InvalidInput, text}; }

std::string number(double v) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.1f", v);
    std::string s = buffer;
    if (s.size() > 2 && s.compare(s.size() - 2, 2, ".0") == 0) s.resize(s.size() - 2);
    return s;
}

// The last built frame node: it holds the members after trimming, the welded plates and the seams.
std::shared_ptr<const m::FrameResult> frameOf(const m::PartDocument& part) {
    const std::vector<std::string> ids = part.featureIds();
    for (auto it = ids.rbegin(); it != ids.rend(); ++it) {
        const auto f = part.feature(*it);
        if (f && f.value().frame) return f.value().frame;
    }
    return nullptr;
}

double linearMassOf(const m::FrameMember& member) {
    return member.tableMassPerMeter > 0.0 ? member.tableMassPerMeter : member.massPerMeter;
}

double volumeOf(const TopoDS_Shape& shape, Vec3* centre = nullptr) {
    GProp_GProps props;
    BRepGProp::VolumeProperties(shape, props);
    if (centre) {
        const gp_Pnt c = props.CentreOfMass();
        *centre = Vec3(c.X(), c.Y(), c.Z());
    }
    return std::abs(props.Mass());
}

TopoDS_Shape moved(const TopoDS_Shape& shape, const Transform& t) {
    gp_Trsf trsf;
    const Mat3 r = t.rotation.toRotationMatrix();
    trsf.SetValues(r(0, 0), r(0, 1), r(0, 2), t.position.x(), r(1, 0), r(1, 1), r(1, 2), t.position.y(), r(2, 0), r(2, 1),
                   r(2, 2), t.position.z());
    return BRepBuilderAPI_Transform(shape, trsf, true).Shape();
}

// The 24 rotations that map the coordinate axes onto coordinate axes.
std::vector<Mat3> axisRotations() {
    std::vector<Mat3> out;
    const Vec3 axes[6] = {Vec3::UnitX(), -Vec3::UnitX(), Vec3::UnitY(), -Vec3::UnitY(), Vec3::UnitZ(), -Vec3::UnitZ()};
    for (const Vec3& x : axes)
        for (const Vec3& y : axes) {
            if (std::abs(x.dot(y)) > 0.5) continue;
            Mat3 q;
            q.col(0) = x;
            q.col(1) = y;
            q.col(2) = x.cross(y);
            out.push_back(q);
        }
    return out;
}

// One component of the frame before it is put into the document.
struct Piece {
    std::string role;              // body name: "Pos1.2", "Cap1"
    std::string group;             // pieces of one group share a definition when they are congruent
    PartProperties properties;
    std::vector<StockPiece> stock;
    TopoDS_Shape solid;            // in the frame of the part
    Mat3 axes = Mat3::Identity();  // of the piece in the part: the profile frame of a member
};

struct Model {
    TopoDS_Shape local;  // shape of the definition
    Vec3 centre = Vec3::Zero();
    double volume = 0.0;
    std::size_t definition = 0;  // index in the list of definitions
};

struct Placed {
    std::string role;
    std::size_t definition = 0;
    Transform placement;
};

struct Plan {
    std::vector<std::pair<std::size_t, TopoDS_Shape>> shapes;  // piece that made the definition, its shape
    std::vector<Placed> placed;
};

// Puts every piece onto a definition: the shape of the first piece of the group moved by a rigid transform,
// verified by the volume of the common part; a mirror image gets a definition of its own.
Plan planDefinitions(const std::vector<Piece>& pieces) {
    static const std::vector<Mat3> rotations = axisRotations();
    Plan plan;
    std::map<std::string, std::vector<Model>> models;
    for (std::size_t i = 0; i < pieces.size(); ++i) {
        const Piece& p = pieces[i];
        Vec3 centre;
        const double volume = volumeOf(p.solid, &centre);
        std::optional<Placed> found;
        for (const Model& model : models[p.group]) {
            if (std::abs(volume - model.volume) > 1e-6 * volume) continue;
            for (const Mat3& q : rotations) {
                const Mat3 r = p.axes * q;
                Transform t{centre - r * model.centre, Quat(r).normalized()};
                const TopoDS_Shape candidate = moved(model.local, t);
                BRepAlgoAPI_Common common(candidate, p.solid);
                if (!common.IsDone() || common.HasErrors()) continue;
                if (volumeOf(common.Shape()) < volume * (1.0 - 1e-6)) continue;
                found = Placed{p.role, model.definition, t};
                break;
            }
            if (found) break;
        }
        if (!found) {
            Vec3 origin = centre;
            const Transform frame{origin, Quat(p.axes).normalized()};
            Model model;
            model.local = moved(p.solid, frame.inverse());
            model.volume = volumeOf(model.local, &model.centre);
            model.definition = plan.shapes.size();
            plan.shapes.emplace_back(i, model.local);
            models[p.group].push_back(model);
            found = Placed{p.role, model.definition, frame};
        }
        plan.placed.push_back(*found);
    }
    return plan;
}

Result<std::vector<Piece>> piecesOf(const m::PartDocument& part) {
    const auto frame = frameOf(part);
    if (!frame) return invalid("the part has no built frame node");
    auto data = partDataFromDocument(part);
    if (!data) return data.error();
    const PartProperties base = data.value().properties.value_or(PartProperties{});
    const m::NamedShape shape = part.finalShape();

    std::vector<Piece> out;
    std::set<std::string> used;
    auto body = [&](const std::string& name) -> std::optional<TopoDS_Shape> {
        const auto i = shape.findBody(name);
        if (!i) return std::nullopt;
        used.insert(name);
        return shape.body(*i);
    };
    auto common = [&](Piece& p) {
        p.properties.material = base.material;
        p.properties.density = base.density ? base.density : std::optional<double>(m::kFrameSteelDensity);
    };
    for (const m::FrameMember& member : frame->members) {
        const auto solid = body(member.bodyName);
        if (!solid) continue;  // removed by a later feature
        auto title = profileTitle(member.profile.standard, member.profile.designation);
        if (!title) return title.error();
        Piece p;
        p.role = member.bodyName;
        p.solid = *solid;
        common(p);
        std::string name = title.value() + ", L = " + number(member.length);
        const double a = std::min(member.angle[0], member.angle[1]), b = std::max(member.angle[0], member.angle[1]);
        if (b > 0.01) name += ", срезы " + number(a) + "°/" + number(b) + "°";
        p.properties.name = name;
        p.properties.massOverride = linearMassOf(member) * member.length * 1e-3;
        p.stock = {{title.value(), member.length, 1, linearMassOf(member)}};
        p.group = "member " + name;
        p.axes.col(0) = Vec3(member.xdir.X(), member.xdir.Y(), member.xdir.Z());
        p.axes.col(2) = Vec3(member.direction.X(), member.direction.Y(), member.direction.Z());
        p.axes.col(1) = p.axes.col(2).cross(p.axes.col(0));
        out.push_back(std::move(p));
    }
    for (const m::WeldPart& weld : frame->parts) {
        const auto solid = body(weld.bodyName);
        if (!solid) continue;
        Piece p;
        p.role = weld.bodyName;
        p.solid = *solid;
        common(p);
        p.properties.name = (weld.kind == "EndCap" ? "Заглушка " : weld.kind == "Gusset" ? "Косынка " : "Накладка ") + weld.size;
        p.group = "weld " + p.properties.name;
        out.push_back(std::move(p));
    }
    // Weld beads are part of the welded unit, not components; every other body of the part is one.
    for (const m::WeldSeam& seam : frame->welds) used.insert(seam.bodies.begin(), seam.bodies.end());
    for (std::size_t i = 0; i < shape.bodyCount(); ++i) {
        const std::string name = shape.bodyName(i);
        if (used.count(name)) continue;
        Piece p;
        p.role = name;
        p.solid = shape.body(i);
        common(p);
        p.properties.name = name;
        p.group = "body " + name;
        out.push_back(std::move(p));
    }
    if (out.empty()) return invalid("the frame has no solid bodies");
    return out;
}

// Fills the subassembly `definition` of `assembly` with the components of the frame, keeping the ids of the
// components with the same names, and drops the parts nothing refers to any more.
Result<FrameInsertResult> fill(AssemblyDocument& assembly, DefinitionId definition, const std::vector<Piece>& pieces) {
    const Plan plan = planDefinitions(pieces);
    std::vector<DefinitionId> previous;
    for (const Occurrence& o : assembly.definition(definition).occurrences) previous.push_back(o.definition);

    auto edit = assembly.subassemblyDocument(definition);
    if (!edit) return edit.error();
    AssemblyDocument sub = std::move(edit).value();
    std::set<std::string> wanted;
    for (const Placed& p : plan.placed) wanted.insert(p.role);
    std::map<std::string, OccurrenceId> existing;
    std::vector<OccurrenceId> obsolete;
    for (const Occurrence& o : sub.definition(sub.root()).occurrences) {
        if (wanted.count(o.name) && !existing.count(o.name)) existing[o.name] = o.id;
        else obsolete.push_back(o.id);
    }
    for (const OccurrenceId id : obsolete)
        if (auto s = sub.removeOccurrence(id); !s) return s.error();

    std::vector<DefinitionId> definitions;
    for (const auto& [index, shape] : plan.shapes) {
        PartData data;
        data.shape = shape;
        data.stock = pieces[index].stock;
        PartProperties properties = pieces[index].properties;
        const std::string name = properties.name;
        auto id = sub.addPart(name, std::move(data), std::move(properties));
        if (!id) return id.error();
        definitions.push_back(id.value());
    }
    for (const Placed& p : plan.placed) {
        const DefinitionId def = definitions[p.definition];
        const auto old = existing.find(p.role);
        OccurrenceId occurrence = 0;
        if (old == existing.end()) {
            auto id = sub.addOccurrence(def, p.placement, p.role);
            if (!id) return id.error();
            occurrence = id.value();
        } else {
            occurrence = old->second;
            if (auto r = sub.replaceOccurrenceDefinition(occurrence, def); !r) return r.error();
            if (auto s = sub.setFixed(occurrence, false); !s) return s.error();
            if (auto s = sub.setPlacement(occurrence, p.placement); !s) return s.error();
        }
        if (auto s = sub.setFixed(occurrence, true); !s) return s.error();
    }
    if (auto r = assembly.commitSubassembly(definition, sub); !r) return r.error();
    assembly.removeUnusedDefinitions(std::move(previous));

    FrameInsertResult out;
    out.definition = definition;
    out.members = static_cast<int>(plan.placed.size());
    out.definitions = static_cast<int>(plan.shapes.size());
    return out;
}

}  // namespace

Result<std::string> profileTitle(const std::string& standard, const std::string& designation) {
    auto s = m::findProfileStandard(standard);
    if (!s) return s.error();
    const char* kind = "Профиль";
    switch (s.value()->kind) {
        case m::ProfileKind::EqualAngle:
        case m::ProfileKind::UnequalAngle: kind = "Уголок"; break;
        case m::ProfileKind::Channel: kind = "Швеллер"; break;
        case m::ProfileKind::IBeam: kind = "Двутавр"; break;
        case m::ProfileKind::RectHollow: kind = "Труба профильная"; break;
        case m::ProfileKind::Pipe: kind = "Труба"; break;
        case m::ProfileKind::FlatBar: kind = "Полоса"; break;
        case m::ProfileKind::RoundBar: kind = "Круг"; break;
    }
    std::string id = standard;
    if (id.rfind("GOST ", 0) == 0) id = "ГОСТ " + id.substr(5);
    return std::string(kind) + " " + designation + " " + id;
}

Result<std::vector<StockPiece>> stockOfPart(const m::PartDocument& part) {
    std::vector<StockPiece> out;
    const auto frame = frameOf(part);
    if (!frame) return out;
    const m::NamedShape shape = part.finalShape();
    for (const m::FrameMember& member : frame->members) {
        if (!shape.findBody(member.bodyName) || !(member.length > 0.0)) continue;
        auto title = profileTitle(member.profile.standard, member.profile.designation);
        if (!title) return title.error();
        StockPiece piece{title.value(), member.length, 1, linearMassOf(member)};
        auto it = std::find_if(out.begin(), out.end(), [&](const StockPiece& x) {
            return x.profile == piece.profile && x.linearMass == piece.linearMass && std::abs(x.length - piece.length) < 0.005;
        });
        if (it == out.end()) out.push_back(piece);
        else ++it->quantity;
    }
    return out;
}

Result<FrameInsertResult> insertFrame(AssemblyDocument& assembly, const m::PartDocument& part, const std::string& document,
                                      const FrameOptions& options) {
    AssemblyDocument backup = assembly;
    auto run = [&]() -> Result<FrameInsertResult> {
        auto data = partDataFromDocument(part);
        if (!data) return data.error();
        const PartProperties properties = data.value().properties.value_or(PartProperties{});
        std::string name = options.name;
        if (name.empty()) name = !properties.name.empty() ? properties.name : properties.designation;
        if (name.empty()) {
            std::size_t n = 1;
            for (const Definition& d : assembly.definitions())
                if (d.frame) ++n;
            name = "Рама " + std::to_string(n);
        }
        if (!options.components) {
            if (data.value().stock.empty()) return invalid("the part has no built frame node");
            data.value().document = std::make_shared<const std::string>(document);
            auto def = assembly.addPart(name, std::move(data).value(), properties);
            if (!def) return def.error();
            auto id = assembly.addOccurrence(def.value(), options.placement, name);
            if (!id) return id.error();
            if (auto s = assembly.setFixed(id.value(), true); !s) return s.error();
            return FrameInsertResult{id.value(), def.value(), 1, 1};
        }
        auto pieces = piecesOf(part);
        if (!pieces) return pieces.error();
        PartProperties unit;
        unit.designation = properties.designation;
        unit.name = properties.name;
        auto def = assembly.addSubassembly(name, unit);
        if (!def) return def.error();
        if (auto s = assembly.setFrameOrigin(def.value(), {options.source, document}); !s) return s.error();
        auto id = assembly.addOccurrence(def.value(), options.placement, name);
        if (!id) return id.error();
        if (auto s = assembly.setFixed(id.value(), true); !s) return s.error();
        auto built = fill(assembly, def.value(), pieces.value());
        if (!built) return built;
        built.value().occurrence = id.value();
        return built;
    };
    try {
        auto r = run();
        if (!r) assembly = std::move(backup);
        return r;
    } catch (const Standard_Failure& e) {
        assembly = std::move(backup);
        return Error{ErrorCode::OperationFailed, std::string("frame: ") + e.GetMessageString()};
    }
}

Result<FrameInsertResult> updateFrame(AssemblyDocument& assembly, OccurrenceId occurrence, const m::PartDocument& part,
                                      const std::string& document) {
    const Occurrence* o = assembly.findOccurrence(occurrence);
    if (!o || !assembly.definition(o->definition).frame) return invalid("the component is not a frame subassembly");
    const DefinitionId definition = o->definition;
    const std::string source = assembly.definition(definition).frame->source;
    AssemblyDocument backup = assembly;
    try {
        auto pieces = piecesOf(part);
        if (!pieces) return pieces.error();
        auto built = fill(assembly, definition, pieces.value());
        if (!built) {
            assembly = std::move(backup);
            return built;
        }
        if (auto s = assembly.setFrameOrigin(definition, {source, document}); !s) {
            assembly = std::move(backup);
            return s.error();
        }
        built.value().occurrence = occurrence;
        return built;
    } catch (const Standard_Failure& e) {
        assembly = std::move(backup);
        return Error{ErrorCode::OperationFailed, std::string("frame: ") + e.GetMessageString()};
    }
}

}  // namespace bendcore::assembly_v2::frames
