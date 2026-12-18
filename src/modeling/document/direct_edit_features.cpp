// Direct editing nodes of the part document (B5, docs/modeling/DIRECT_EDIT.md): ImportBody (a body from a
// STEP, IGES or BRep file: the base of a part without history), DeleteFaceHeal, OffsetFaces, MoveFace,
// ChangeFilletRadius, ChangeChamfer, EditHole, EditBoss and FaceDimension.

#include "part_features_internal.hpp"

#include "../features/feature_common.hpp"

#include <bendcore/kernel/brep_io.hpp>
#include <bendcore/kernel/step_io.hpp>
#include <bendcore/kernel/xcaf_io.hpp>
#include <bendcore/modeling/direct_edit.hpp>

#include <BRep_Builder.hxx>
#include <NCollection_IndexedMap.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Iterator.hxx>
#include <gp_Trsf.hxx>

#include <cmath>

namespace bendcore::modeling {

namespace features {

namespace {

using detail::fail;
namespace fc = ::bendcore::modeling::detail;

constexpr double kDeg = M_PI / 180.0;

// Plain base64 (RFC 4648); an error for anything else.
Result<std::string> decodeBase64(const std::string& text) {
    static const std::string table = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    unsigned buffer = 0;
    int bits = 0;
    for (char c : text) {
        if (c == '=' || c == '\n' || c == '\r' || c == ' ') continue;
        const auto pos = table.find(c);
        if (pos == std::string::npos) return Result<std::string>::failure(ErrorCode::InvalidInput, "the file data is not base64");
        buffer = (buffer << 6) | static_cast<unsigned>(pos);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<char>((buffer >> bits) & 0xFF));
        }
    }
    return out;
}

// The names of the faces of a report for a message ("F3, F5"); empty when none is known.
std::string faceNames(const FeatureContext& ctx, const DirectEditReport& report) {
    std::string names;
    for (const auto& f : report.faces) {
        const auto idx = ctx.input().indexOf(ElementKind::Face, f);
        if (!idx) continue;
        if (!names.empty()) names += ", ";
        names += ctx.input().record(ElementKind::Face, *idx).name;
    }
    return names;
}

Result<FeatureOutput> failWith(const FeatureContext& ctx, const Error& e, const DirectEditReport& report) {
    const std::string names = faceNames(ctx, report);
    if (names.empty()) return fail(e.code, e.message);
    // One branch per code the operations report, so that the message is a literal for the template check.
    if (e.code == ErrorCode::Unsupported) return fail(ErrorCode::Unsupported, e.message + "; faces: " + names);
    if (e.code == ErrorCode::InvalidInput) return fail(ErrorCode::InvalidInput, e.message + "; faces: " + names);
    if (e.code == ErrorCode::OperationFailed) return fail(ErrorCode::OperationFailed, e.message + "; faces: " + names);
    return fail(e.code, e.message + "; faces: " + names);
}

FeatureOutput outputOf(FeatureResult r) {
    FeatureOutput out;
    out.shape = std::move(r.shape);
    out.history = std::move(r.history);
    out.warnings = std::move(r.warnings);
    return out;
}

Result<std::vector<TopoDS_Face>> chosenFaces(const FeatureContext& ctx, const char* slot) {
    using R = Result<std::vector<TopoDS_Face>>;
    if (ctx.input().isNull()) return R::failure(ErrorCode::InvalidInput, "direct edit needs an existing body");
    const auto& refs = ctx.references(slot);
    if (refs.empty()) return R::failure(ErrorCode::InvalidInput, std::string("no faces chosen: choose them in '") + slot + "'");
    std::vector<TopoDS_Face> faces;
    for (const auto& r : refs) faces.push_back(TopoDS::Face(r));
    return faces;
}

// ---------------------------------------------------------------- ImportBody

class ImportBodyFeature final : public Feature {
public:
    std::string type() const override { return "ImportBody"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {}; }
    std::vector<OptionSpec> optionSpecs() const override {
        // data: the file, base64 on one line (free text).
        return {{"format", {"step", "iges", "brep"}}, {"data", {""}, true}, {"name", {""}, true}};
    }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        const std::string& data = ctx.option("data");
        if (data.empty()) return fail(ErrorCode::InvalidInput, "import body: the file is empty");
        auto bytes = decodeBase64(data);
        if (!bytes) return fail(bytes.error().code, "import body: " + bytes.error().message);
        const std::string& format = ctx.option("format");
        TopoDS_Shape shape;
        std::vector<std::string> warnings;
        if (format == "step") {
            auto s = kernel::readStep(bytes.value());
            if (!s) return fail(s.error().code, "import body: " + s.error().message);
            shape = s.value().occt();
        } else if (format == "brep") {
            auto s = kernel::readBrepText(bytes.value());
            if (!s) return fail(s.error().code, "import body: " + s.error().message);
            shape = s.value().occt();
        } else {
            auto doc = kernel::readIgesAssembly(bytes.value());
            if (!doc) return fail(doc.error().code, "import body: " + doc.error().message);
            TopoDS_Compound c;
            BRep_Builder b;
            b.MakeCompound(c);
            for (const auto& def : doc.value().definitions)
                if (def.kind == kernel::DefinitionKind::Part && !def.shape.isNull()) b.Add(c, def.shape.occt());
            shape = c;
            warnings = doc.value().warnings;
        }
        if (shape.IsNull() || !TopExp_Explorer(shape, TopAbs_SOLID).More())
            return fail(ErrorCode::InvalidInput, "import body: the file holds no solid");
        FeatureOutput out;
        out.warnings = std::move(warnings);
        // The imported solids join the bodies of the part.
        TopoDS_Compound all;
        BRep_Builder b;
        b.MakeCompound(all);
        if (!ctx.input().isNull()) b.Add(all, ctx.input().shape());
        for (TopExp_Explorer ex(shape, TopAbs_SOLID); ex.More(); ex.Next()) b.Add(all, ex.Current());
        out.shape = (ctx.input().isNull() && countSolids(shape) == 1) ? TopExp_Explorer(shape, TopAbs_SOLID).Current() : TopoDS_Shape(all);
        // Faces get the role F<k> in the order of the file, so that their names are stable.
        if (ctx.input().isNull()) {
            int k = 0;
            ShapeIndex faces;
            TopExp::MapShapes(out.shape, TopAbs_FACE, faces);
            for (int i = 1; i <= faces.Extent(); ++i) out.roles.push_back({faces(i), "F" + std::to_string(++k), {}});
        }
        return out;
    }

private:
    using ShapeIndex = NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher>;
    static int countSolids(const TopoDS_Shape& s) {
        int n = 0;
        for (TopExp_Explorer ex(s, TopAbs_SOLID); ex.More(); ex.Next()) ++n;
        return n;
    }
};

// ---------------------------------------------------------------- DeleteFaceHeal

class DeleteFaceHealFeature final : public Feature {
public:
    std::string type() const override { return "DeleteFaceHeal"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"faces", ElementKind::Face, true, false}}; }
    std::vector<OptionSpec> optionSpecs() const override { return {}; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto faces = chosenFaces(ctx, "faces");
        if (!faces) return fail(faces.error().code, faces.error().message);
        DirectEditReport report;
        auto res = deleteFacesHeal(ctx.input().shape(), faces.value(), &report);
        if (!res) return failWith(ctx, res.error(), report);
        return outputOf(std::move(res).value());
    }
};

// ---------------------------------------------------------------- OffsetFaces

class OffsetFacesFeature final : public Feature {
public:
    std::string type() const override { return "OffsetFaces"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"distance", "1"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"faces", ElementKind::Face, true, false}}; }
    std::vector<OptionSpec> optionSpecs() const override { return {}; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto faces = chosenFaces(ctx, "faces");
        if (!faces) return fail(faces.error().code, faces.error().message);
        DirectEditReport report;
        auto res = offsetFaces(ctx.input().shape(), faces.value(), ctx.parameter("distance"), &report);
        if (!res) return failWith(ctx, res.error(), report);
        return outputOf(std::move(res).value());
    }
};

// ---------------------------------------------------------------- MoveFace

class MoveFaceFeature final : public Feature {
public:
    std::string type() const override { return "MoveFace"; }
    std::vector<ParameterSpec> parameterSpecs() const override {
        return {{"distance", "1"}, {"dx", "0"}, {"dy", "0"}, {"dz", "0"}, {"angle", "10"}};
    }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"faces", ElementKind::Face, true, false}, {"axisEdge", ElementKind::Edge, false, true}};
    }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"kind", {"translate", "rotate"}}, {"direction", {"normal", "X", "Y", "Z", "vector"}}, {"axis", {"edge", "X", "Y", "Z", "datum"}}};
    }
    std::vector<LinkSlot> linkSlots() const override { return {{"axis", {"DatumAxis"}, true}}; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto faces = chosenFaces(ctx, "faces");
        if (!faces) return fail(faces.error().code, faces.error().message);
        gp_Trsf motion;
        if (ctx.option("kind") == "rotate") {
            auto ax = axisFromOption(ctx, ctx.option("axis"), "", "axisEdge", "axis");
            if (!ax) return fail(ax.error().code, "move face: " + ax.error().message);
            const double angle = ctx.parameter("angle") * kDeg;
            if (!std::isfinite(angle) || std::abs(angle) < 1e-12) return fail(ErrorCode::InvalidInput, "move face: the angle must not be zero");
            motion.SetRotation(ax.value(), angle);
        } else {
            gp_Vec v;
            const std::string& d = ctx.option("direction");
            const double dist = ctx.parameter("distance");
            if (d == "X") v = gp_Vec(dist, 0, 0);
            else if (d == "Y") v = gp_Vec(0, dist, 0);
            else if (d == "Z") v = gp_Vec(0, 0, dist);
            else if (d == "vector") v = gp_Vec(ctx.parameter("dx"), ctx.parameter("dy"), ctx.parameter("dz"));
            else {
                // The outward normal of the first face (a planar face; for another face the normal at its centre).
                auto p = fc::pointInsideFace(faces.value()[0]);
                auto n = p ? fc::outwardNormal(faces.value()[0], *p) : std::nullopt;
                if (!n) return fail(ErrorCode::InvalidInput, "move face: the first face has no defined normal");
                v = gp_Vec(*n) * dist;
            }
            if (!(v.Magnitude() > 1e-12) || !std::isfinite(v.Magnitude())) return fail(ErrorCode::InvalidInput, "move face: the distance must not be zero");
            motion.SetTranslation(v);
        }
        DirectEditReport report;
        auto res = moveFaces(ctx.input().shape(), faces.value(), motion, &report);
        if (!res) return failWith(ctx, res.error(), report);
        return outputOf(std::move(res).value());
    }
};

// ---------------------------------------------------------------- recognised elements

class ChangeFilletRadiusFeature final : public Feature {
public:
    std::string type() const override { return "ChangeFilletRadius"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"radius", "2"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"faces", ElementKind::Face, true, false}}; }
    std::vector<OptionSpec> optionSpecs() const override { return {}; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto faces = chosenFaces(ctx, "faces");
        if (!faces) return fail(faces.error().code, faces.error().message);
        DirectEditReport report;
        auto res = changeFilletRadius(ctx.input().shape(), faces.value(), ctx.parameter("radius"), &report);
        if (!res) return failWith(ctx, res.error(), report);
        return outputOf(std::move(res).value());
    }
};

class ChangeChamferFeature final : public Feature {
public:
    std::string type() const override { return "ChangeChamfer"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"distance", "2"}, {"distance2", "0"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"faces", ElementKind::Face, true, false}}; }
    std::vector<OptionSpec> optionSpecs() const override { return {}; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto faces = chosenFaces(ctx, "faces");
        if (!faces) return fail(faces.error().code, faces.error().message);
        DirectEditReport report;
        auto res = changeChamfer(ctx.input().shape(), faces.value(), ctx.parameter("distance"), ctx.parameter("distance2"), &report);
        if (!res) return failWith(ctx, res.error(), report);
        return outputOf(std::move(res).value());
    }
};

class EditHoleFeature final : public Feature {
public:
    std::string type() const override { return "EditHole"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"diameter", "6"}, {"depth", "10"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"faces", ElementKind::Face, true, false}}; }
    std::vector<OptionSpec> optionSpecs() const override { return {{"end", {"blind", "through"}}}; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto faces = chosenFaces(ctx, "faces");
        if (!faces) return fail(faces.error().code, faces.error().message);
        DirectEditReport report;
        auto res = editHole(ctx.input().shape(), faces.value(), ctx.parameter("diameter"), ctx.parameter("depth"),
                            ctx.option("end") == "through", &report);
        if (!res) return failWith(ctx, res.error(), report);
        return outputOf(std::move(res).value());
    }
};

class EditBossFeature final : public Feature {
public:
    std::string type() const override { return "EditBoss"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"diameter", "10"}, {"height", "5"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"faces", ElementKind::Face, true, false}}; }
    std::vector<OptionSpec> optionSpecs() const override { return {}; }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        auto faces = chosenFaces(ctx, "faces");
        if (!faces) return fail(faces.error().code, faces.error().message);
        DirectEditReport report;
        auto res = editBoss(ctx.input().shape(), faces.value(), ctx.parameter("diameter"), ctx.parameter("height"), &report);
        if (!res) return failWith(ctx, res.error(), report);
        return outputOf(std::move(res).value());
    }
};

// ---------------------------------------------------------------- FaceDimension

class FaceDimensionFeature final : public Feature {
public:
    std::string type() const override { return "FaceDimension"; }
    std::vector<ParameterSpec> parameterSpecs() const override { return {{"value", "10"}}; }
    std::vector<ReferenceSlot> referenceSlots() const override {
        return {{"fixed", ElementKind::Face, false, false}, {"moved", ElementKind::Face, false, false}};
    }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"kind", {"distance", "angle"}}, {"coaxial", {"true", "false"}}, {"parallel", {"true", "false"}}, {"tangent", {"false", "true"}}};
    }
    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        if (ctx.input().isNull()) return fail(ErrorCode::InvalidInput, "face dimension needs an existing body");
        const auto& fixed = ctx.references("fixed");
        const auto& moved = ctx.references("moved");
        if (fixed.size() != 1 || moved.size() != 1) return fail(ErrorCode::InvalidInput, "face dimension: choose the fixed and the moved face");
        FaceDimensionParams p;
        p.kind = ctx.option("kind") == "angle" ? DimensionKind::Angle : DimensionKind::Distance;
        p.value = ctx.parameter("value") * (p.kind == DimensionKind::Angle ? kDeg : 1.0);
        p.keepCoaxial = ctx.option("coaxial") == "true";
        p.keepParallel = ctx.option("parallel") == "true";
        p.keepTangent = ctx.option("tangent") == "true";
        DirectEditReport report;
        auto res = setFaceDimension(ctx.input().shape(), TopoDS::Face(fixed[0]), TopoDS::Face(moved[0]), p, &report);
        if (!res) return failWith(ctx, res.error(), report);
        return outputOf(std::move(res).value());
    }
};

}  // namespace

void addDirectEditFeatures(std::vector<std::pair<std::string, FeatureRegistry::Factory>>& all) {
    all.emplace_back("ImportBody", [] { return std::make_unique<ImportBodyFeature>(); });
    all.emplace_back("DeleteFaceHeal", [] { return std::make_unique<DeleteFaceHealFeature>(); });
    all.emplace_back("OffsetFaces", [] { return std::make_unique<OffsetFacesFeature>(); });
    all.emplace_back("MoveFace", [] { return std::make_unique<MoveFaceFeature>(); });
    all.emplace_back("ChangeFilletRadius", [] { return std::make_unique<ChangeFilletRadiusFeature>(); });
    all.emplace_back("ChangeChamfer", [] { return std::make_unique<ChangeChamferFeature>(); });
    all.emplace_back("EditHole", [] { return std::make_unique<EditHoleFeature>(); });
    all.emplace_back("EditBoss", [] { return std::make_unique<EditBossFeature>(); });
    all.emplace_back("FaceDimension", [] { return std::make_unique<FaceDimensionFeature>(); });
}

}  // namespace features

}  // namespace bendcore::modeling
