// Recognition of the elements of the body of the part and their conversion into editable nodes (B5,
// docs/modeling/DIRECT_EDIT.md).

#include "part_document_internal.hpp"

#include <bendcore/modeling/direct_edit.hpp>

#include <TopoDS.hxx>

#include <cstdio>

namespace bendcore::modeling {

namespace {

std::string number(double v) {
    char buf[40];
    std::snprintf(buf, sizeof(buf), "%.9g", v);
    return buf;
}

}  // namespace

Result<std::vector<RecognizedInfo>> PartDocument::recognizedElements(const std::string& beforeId) const {
    using R = Result<std::vector<RecognizedInfo>>;
    NamedShape shape;
    if (beforeId.empty()) {
        shape = finalShape();
    } else {
        auto in = inputOf(beforeId);
        if (!in) return R::failure(ErrorCode::InvalidInput, in.error().message);
        shape = std::move(in).value();
    }
    if (shape.isNull()) return R::failure(ErrorCode::InvalidInput, "the part has no body");
    std::vector<RecognizedInfo> out;
    for (const RecognizedElement& e : recognizeElements(shape.shape())) {
        RecognizedInfo info;
        info.kind = toString(e.kind);
        for (const TopoDS_Face& f : e.faces) {
            const auto idx = shape.indexOf(ElementKind::Face, f);
            if (idx) info.faces.push_back(shape.record(ElementKind::Face, *idx).name);
        }
        if (info.faces.empty()) continue;
        info.id = info.kind + ":" + info.faces.front();
        info.diameter = e.diameter;
        info.depth = e.depth;
        info.through = e.through;
        info.bottom = e.bottom == HoleBottom::Cone ? "cone" : e.bottom == HoleBottom::Flat ? "flat" : "none";
        info.radius = e.radius;
        info.length = e.length;
        info.distance1 = e.distance1;
        info.distance2 = e.distance2;
        info.convex = e.convex;
        info.editType = e.kind == RecognizedKind::Hole ? "EditHole" : e.kind == RecognizedKind::Fillet ? "ChangeFilletRadius"
                        : e.kind == RecognizedKind::Chamfer ? "ChangeChamfer" : "EditBoss";
        out.push_back(std::move(info));
    }
    return out;
}

Result<std::string> PartDocument::convertRecognized(const std::string& elementId) {
    using R = Result<std::string>;
    auto list = recognizedElements();
    if (!list) return R::failure(list.error().code, list.error().message);
    const NamedShape shape = finalShape();
    for (const RecognizedInfo& info : list.value()) {
        if (info.id != elementId) continue;
        FeatureSpec spec;
        spec.type = info.editType;
        std::vector<TopoReference> refs;
        for (const std::string& name : info.faces) {
            const auto idx = shape.find(ElementKind::Face, name);
            if (!idx) return R::failure(ErrorCode::InvalidInput, "face '" + name + "' of the element is not in the part");
            auto ref = makeReference(shape, shape.element(ElementKind::Face, *idx));
            if (!ref) return R::failure(ref.error().code, ref.error().message);
            refs.push_back(std::move(ref).value());
        }
        spec.references["faces"] = std::move(refs);
        if (info.kind == "hole") {
            spec.parameters = {{"diameter", number(info.diameter)}, {"depth", number(info.through ? info.length > 0 ? info.length : info.depth : info.depth)}};
            spec.options["end"] = info.through ? "through" : "blind";
        } else if (info.kind == "boss") {
            spec.parameters = {{"diameter", number(info.diameter)}, {"height", number(info.depth)}};
        } else if (info.kind == "fillet") {
            spec.parameters = {{"radius", number(info.radius)}};
        } else {
            const bool equal = std::abs(info.distance1 - info.distance2) < 1e-9;
            spec.parameters = {{"distance", number(info.distance1)}, {"distance2", equal ? "0" : number(info.distance2)}};
        }
        return addFeature(std::move(spec));
    }
    return R::failure(ErrorCode::InvalidInput, "no recognised element '" + elementId + "'");
}

}  // namespace bendcore::modeling
