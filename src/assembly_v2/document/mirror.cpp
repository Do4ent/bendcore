// Mirror component: a rotated copy of a symmetric part or a new mirrored part (GOST 2.113, derived
// part link), docs/assembly/ASSEMBLY_DOCUMENT.md, section 5.5.

#include <bendcore/assembly_v2/assembly_document.hpp>
#include <bendcore/modeling/part_document.hpp>
#include <bendcore/modeling/part_features.hpp>

#include <BRepAlgoAPI_Common.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <Standard_Failure.hxx>
#include <gp.hxx>
#include <gp_Ax1.hxx>
#include <gp_Ax2.hxx>
#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>
#include <gp_Trsf.hxx>

#include <cmath>

namespace bendcore::assembly_v2 {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

const char* toString(MirrorMode mode) noexcept {
    switch (mode) {
        case MirrorMode::Auto: return "Auto";
        case MirrorMode::RotatedCopy: return "RotatedCopy";
        case MirrorMode::NewPart: return "NewPart";
    }
    return "Unknown";
}

namespace {

// Local symmetry of a part: reflection about the plane through `point` with the normal `normal`,
// or the inversion through `point` (normal is zero).
struct Symmetry {
    Vec3 point = Vec3::Zero();
    Vec3 normal = Vec3::Zero();
    std::string name;
    Mat3 linear() const {
        return normal.norm() == 0.0 ? Mat3(-Mat3::Identity()) : Mat3(Mat3::Identity() - 2.0 * normal * normal.transpose());
    }
    Vec3 offset() const { return point - linear() * point; }
};

TopoDS_Shape reflected(const TopoDS_Shape& shape, const Symmetry& s) {
    gp_Trsf t;
    if (s.normal.norm() == 0.0) t.SetMirror(gp_Pnt(s.point.x(), s.point.y(), s.point.z()));
    else t.SetMirror(gp_Ax2(gp_Pnt(s.point.x(), s.point.y(), s.point.z()), gp_Dir(s.normal.x(), s.normal.y(), s.normal.z())));
    BRepBuilderAPI_Transform tr(shape, t, true);
    return tr.Shape();
}

double volumeOf(const TopoDS_Shape& shape) {
    auto v = kernel::Shape(shape).volumeProperties();
    return v ? std::abs(v.value().volume) : 0.0;
}

// The part is symmetric under `s` when the common volume of the part and its reflection equals the
// volume of the part.
bool isSymmetric(const TopoDS_Shape& shape, const Symmetry& s, double volume, double tolerance) {
    try {
        const TopoDS_Shape image = reflected(shape, s);
        BRepAlgoAPI_Common common(shape, image);
        if (!common.IsDone()) return false;
        return std::abs(volumeOf(common.Shape()) - volume) <= tolerance * std::max(volume, 1e-12);
    } catch (const Standard_Failure&) {
        return false;
    }
}

std::optional<Symmetry> findSymmetry(const TopoDS_Shape& shape, double tolerance) {
    auto props = kernel::Shape(shape).volumeProperties();
    if (!props || !(std::abs(props.value().volume) > 0.0)) return std::nullopt;
    const double volume = std::abs(props.value().volume);
    const auto& c = props.value().centerOfMass;
    const Vec3 com(c[0], c[1], c[2]);
    const struct {
        Vec3 normal;
        const char* name;
    } candidates[] = {{Vec3::UnitX(), "plane-X"}, {Vec3::UnitY(), "plane-Y"}, {Vec3::UnitZ(), "plane-Z"}, {Vec3::Zero(), "inversion"}};
    for (const auto& cand : candidates) {
        Symmetry s{com, cand.normal, cand.name};
        if (isSymmetric(shape, s, volume, tolerance)) return s;
    }
    return std::nullopt;
}

bool isFastener(const Definition& d) {
    if (!d.elementMap) return false;
    for (const modeling::ElementRecord& r : d.elementMap->records(modeling::ElementKind::Face))
        if (r.name.rfind("Fastener:", 0) == 0) return true;
    return false;
}

Mat3 localReflection(const std::string& plane) {
    Mat3 m = Mat3::Identity();
    if (plane == "YZ") m(0, 0) = -1.0;
    else if (plane == "XZ") m(1, 1) = -1.0;
    else m(2, 2) = -1.0;
    return m;
}

}  // namespace

Result<MirrorReport> AssemblyDocument::mirrorComponent(const MirrorComponentSpec& spec) {
    const auto fail = [](ErrorCode code, std::string m) { return Result<MirrorReport>(Error{code, std::move(m)}); };
    const Occurrence* occ = findOccurrence(spec.occurrence);
    if (!occ) return fail(ErrorCode::InvalidInput, "unknown occurrence " + std::to_string(spec.occurrence));
    const auto parent = parentOf(spec.occurrence);
    if (!parent || *parent != root()) return fail(ErrorCode::InvalidInput, "'" + occ->name + "' is not a top-level component");
    if (occ->pattern) return fail(ErrorCode::InvalidInput, "'" + occ->name + "' is a pattern instance: mirror the seed or split the pattern");
    if (occ->suppressed) return fail(ErrorCode::InvalidInput, "component '" + occ->name + "' is suppressed");
    if (!spec.planePoint.allFinite() || !spec.planeNormal.allFinite() || spec.planeNormal.norm() == 0.0)
        return fail(ErrorCode::InvalidInput, "the mirror plane needs a finite point and a non-zero normal");
    if (spec.localPlane != "YZ" && spec.localPlane != "XZ" && spec.localPlane != "XY")
        return fail(ErrorCode::InvalidInput, "the local mirror plane must be YZ, XZ or XY");
    const Definition src = definitions_[occ->definition];  // copy: the definition list can grow below
    if (src.kind != DefinitionKind::Part)
        return fail(ErrorCode::Unsupported, "'" + src.name + "' is a subassembly: mirror its parts separately");
    if (src.shape.IsNull()) return fail(ErrorCode::InvalidInput, "part '" + src.name + "' has no geometry: " + src.loadError);

    const Vec3 n = spec.planeNormal.normalized();
    const Mat3 Mlin = Mat3::Identity() - 2.0 * n * n.transpose();
    const Vec3 Moff = 2.0 * n.dot(spec.planePoint) * n;
    const Transform pose = occ->placement;
    const Mat3 R = pose.rotationMatrix();

    MirrorReport report;
    const bool fastener = isFastener(src);
    report.fastener = fastener;
    MirrorMode mode = spec.mode;
    std::optional<Symmetry> symmetry;
    if (mode == MirrorMode::Auto) {
        report.autoSelected = true;
        if (fastener) {
            mode = MirrorMode::RotatedCopy;
        } else {
            symmetry = findSymmetry(src.shape, spec.symmetryTolerance);
            mode = symmetry ? MirrorMode::RotatedCopy : MirrorMode::NewPart;
        }
    }
    if (mode == MirrorMode::NewPart && fastener)
        return fail(ErrorCode::Unsupported, "'" + src.name + "' is a standard fastener: it is mirrored as a rotated copy (the thread stays right-handed)");
    report.mode = mode;

    Mat3 localLinear;
    Vec3 localOffset = Vec3::Zero();
    DefinitionId definition = occ->definition;
    if (mode == MirrorMode::RotatedCopy) {
        if (fastener) {
            // A fastener model is symmetric about its axis (Z): the reflection about the plane through
            // the axis with normal X.
            symmetry = Symmetry{Vec3::Zero(), Vec3::UnitX(), "axis"};
        } else if (!symmetry) {
            symmetry = findSymmetry(src.shape, spec.symmetryTolerance);
        }
        if (!symmetry)
            return fail(ErrorCode::InvalidInput, "part '" + src.name + "' is not symmetric: mirror it as a new part (NewPart)");
        report.symmetry = symmetry->name;
        localLinear = symmetry->linear();
        localOffset = symmetry->offset();
    } else {
        // New mirrored part: the shape reflected about the local plane through the origin.
        localLinear = localReflection(spec.localPlane);
        const auto existing = std::find_if(definitions_.begin(), definitions_.end(), [&](const Definition& d) {
            return d.mirror && d.mirror->source == src.id && d.mirror->plane == spec.localPlane;
        });
        if (existing != definitions_.end()) {
            definition = existing->id;
            report.orientation = -1;
            report.derived = !existing->mirror->document.empty();
        } else {
            PartData data;
            MirrorLink link{src.id, spec.localPlane, {}};
            if (src.partDocument && spec.registry) {
                // Derived part with the mirror option: the link to the source part (docs/modeling/BODIES_LEVEL2.md).
                auto source = modeling::PartDocument::fromJson(*src.partDocument, spec.registry);
                if (!source) return fail(source.error().code, "part '" + src.name + "': " + source.error().message);
                auto derived = source.value().saveBodiesAsPart({}, src.name + " (mirror)");
                if (!derived) return fail(derived.error().code, derived.error().message);
                modeling::PartDocument& d = derived.value();
                if (auto st = d.setOption("DerivedPart001", "mirror", spec.localPlane); !st)
                    return fail(st.error().code, st.error().message);
                d.rebuild();
                auto f = d.feature("DerivedPart001");
                if (!f || (f.value().state != modeling::FeatureState::Ok && f.value().state != modeling::FeatureState::Warning))
                    return fail(ErrorCode::OperationFailed, "the mirrored derived part did not build" +
                                                                (f && !f.value().messages.empty() ? ": " + f.value().messages.back() : std::string()));
                auto pd = partDataFromDocument(d);
                if (!pd) return fail(pd.error().code, pd.error().message);
                data = std::move(pd).value();
                auto json = d.toJson();
                if (!json) return fail(json.error().code, json.error().message);
                link.document = json.value();
                report.orientation = d.orientationSign();
            } else {
                // No part document: the shape is mirrored geometrically (no element names).
                try {
                    gp_Trsf t;
                    gp_Dir dir = spec.localPlane == "YZ" ? gp::DX() : spec.localPlane == "XZ" ? gp::DY() : gp::DZ();
                    t.SetMirror(gp_Ax2(gp::Origin(), dir));
                    BRepBuilderAPI_Transform tr(src.shape, t, true);
                    if (!tr.IsDone()) return fail(ErrorCode::OperationFailed, "mirroring the part shape failed");
                    data.shape = tr.Shape();
                } catch (const Standard_Failure& e) {
                    return fail(ErrorCode::OperationFailed, std::string("OCCT: ") + e.what());
                }
                report.orientation = -1;
            }
            PartProperties props = src.properties;
            if (!props.designation.empty()) props.designation += "-01";  // GOST 2.113: the opposite-hand execution
            auto added = addPart(src.name + " (mirror)", std::move(data), std::move(props));
            if (!added) return fail(added.error().code, added.error().message);
            definition = added.value();
            definitions_[definition].mirror = link;
            definitions_[definition].color = src.color;
            definitions_[definition].faceColors = src.faceColors;
            report.newDefinition = true;
            report.derived = !link.document.empty();
        }
    }
    // Pose of the mirrored component: M ∘ P ∘ S has a proper rotation (det = (-1)(+1)(-1) = +1).
    const Mat3 Rnew = Mlin * R * localLinear;
    const Vec3 tnew = Mlin * (R * localOffset + pose.position) + Moff;
    if (std::abs(Rnew.determinant() - 1.0) > 1e-9)
        return fail(ErrorCode::OperationFailed, "the mirrored pose is not a proper rotation");
    Transform placement;
    placement.rotation = Quat(Rnew);
    placement.rotation.normalize();
    placement.position = tnew;
    auto added = addOccurrence(definition, placement, spec.name.empty() ? occ->name + "_M" : spec.name);
    if (!added) return fail(added.error().code, added.error().message);
    Occurrence* o = findOccurrenceMutable(added.value());
    o->color = findOccurrence(spec.occurrence)->color;
    o->fixed = findOccurrence(spec.occurrence)->fixed;
    report.occurrence = added.value();
    report.definition = definition;
    return report;
}

}  // namespace bendcore::assembly_v2
