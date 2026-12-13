// Saved geometry analyses of the part document (docs/modeling/ANALYSIS_LEVEL2.md, B6). They live outside
// the feature tree (no rebuild), are recorded for undo, and are run on demand against the final shape or
// a step of the tree; the elements they name are found again through topological naming.

#include "part_document_internal.hpp"

#include <bendcore/modeling/geometry_analysis.hpp>

#include <TopoDS.hxx>

#include <algorithm>
#include <cmath>
#include <set>

namespace bendcore::modeling {

namespace {

Status fail(ErrorCode code, std::string message) { return Status::failure(code, std::move(message)); }

struct Allowed {
    std::set<std::string> numbers;
    std::set<std::string> texts;
    std::size_t maxElements = 0;
    ElementKind elementKind = ElementKind::Face;
};

const Allowed& allowedFor(AnalysisKind kind) {
    static const std::set<std::string> commonNumbers = {"linearDeflection", "angularDeflection"};
    static const std::map<AnalysisKind, Allowed> table = [] {
        std::map<AnalysisKind, Allowed> t;
        auto add = [&](AnalysisKind k, std::set<std::string> numbers, std::set<std::string> texts, std::size_t maxElements, ElementKind ek) {
            numbers.insert(commonNumbers.begin(), commonNumbers.end());
            texts.insert("target");
            t[k] = Allowed{std::move(numbers), std::move(texts), maxElements, ek};
        };
        add(AnalysisKind::Draft, {"vx", "vy", "vz", "thresholdDeg", "verticalToleranceDeg"}, {"direction", "axis", "datum"}, 1, ElementKind::Face);
        add(AnalysisKind::Thickness, {"thinBelow", "thickAbove", "maxDistance"}, {}, 100000, ElementKind::Face);
        add(AnalysisKind::Curvature, {"scaleMin", "scaleMax"}, {"quantity"}, 0, ElementKind::Face);
        add(AnalysisKind::Comb, {"scale", "density"}, {}, 100000, ElementKind::Edge);
        add(AnalysisKind::Zebra, {"count", "width", "angleDeg"}, {"mode"}, 0, ElementKind::Face);
        add(AnalysisKind::Check, {"smallEdge", "smallFaceArea", "gapTolerance", "selfIntersection"}, {}, 0, ElementKind::Face);
        add(AnalysisKind::Compare, {"bins", "signed", "twoSided"}, {"against"}, 0, ElementKind::Face);
        add(AnalysisKind::Undercut, {"vx", "vy", "vz", "bothSides", "verticalToleranceDeg"}, {"direction", "axis", "datum"}, 1, ElementKind::Face);
        return t;
    }();
    return table.at(kind);
}

std::vector<std::string> analysisIds(const std::vector<SavedAnalysis>& v) {
    std::vector<std::string> out;
    for (const auto& a : v) out.push_back(a.id);
    return out;
}

// Shape addressed by "final", "before:<id>" or "after:<id>".
Result<NamedShape> targetOf(const PartDocument& doc, const std::string& text) {
    using R = Result<NamedShape>;
    if (text.empty() || text == "final") return doc.finalShape();
    const auto colon = text.find(':');
    const std::string kind = colon == std::string::npos ? text : text.substr(0, colon);
    const std::string id = colon == std::string::npos ? std::string() : text.substr(colon + 1);
    if (kind == "before") return doc.inputOf(id);
    if (kind == "after") {
        auto f = doc.feature(id);
        if (!f) return R::failure(f.error().code, f.error().message);
        if (!f.value().output) return R::failure(ErrorCode::InvalidInput, "feature '" + id + "' has no body result");
        return *f.value().output;
    }
    return R::failure(ErrorCode::InvalidInput, "unknown target '" + text + "' (final, before:<id>, after:<id>)");
}

template <class T>
Result<AnalysisRun> wrap(kernel::Result<T> r) {
    using R = Result<AnalysisRun>;
    if (!r) return R::failure(r.error().code, r.error().message);
    return AnalysisRun(std::move(r.value()));
}

double number(const SavedAnalysis& a, const char* key, double fallback) {
    const auto it = a.numbers.find(key);
    return it == a.numbers.end() ? fallback : it->second;
}

std::string text(const SavedAnalysis& a, const char* key, const std::string& fallback = {}) {
    const auto it = a.texts.find(key);
    return it == a.texts.end() ? fallback : it->second;
}

analysis::MeshParams meshParams(const SavedAnalysis& a) {
    analysis::MeshParams m;
    m.linearDeflection = number(a, "linearDeflection", m.linearDeflection);
    m.angularDeflection = number(a, "angularDeflection", m.angularDeflection);
    return m;
}

}  // namespace

const char* toString(AnalysisKind kind) noexcept {
    switch (kind) {
        case AnalysisKind::Draft: return "draft";
        case AnalysisKind::Thickness: return "thickness";
        case AnalysisKind::Curvature: return "curvature";
        case AnalysisKind::Comb: return "comb";
        case AnalysisKind::Zebra: return "zebra";
        case AnalysisKind::Check: return "check";
        case AnalysisKind::Compare: return "compare";
        case AnalysisKind::Undercut: return "undercut";
    }
    return "draft";
}

std::optional<AnalysisKind> analysisKindFromString(std::string_view t) noexcept {
    for (AnalysisKind k : {AnalysisKind::Draft, AnalysisKind::Thickness, AnalysisKind::Curvature, AnalysisKind::Comb,
                           AnalysisKind::Zebra, AnalysisKind::Check, AnalysisKind::Compare, AnalysisKind::Undercut}) {
        if (t == toString(k)) return k;
    }
    return std::nullopt;
}

kernel::Result<std::monostate> validateAnalysis(const SavedAnalysis& a) {
    using R = kernel::Result<std::monostate>;
    const Allowed& allowed = allowedFor(a.kind);
    for (const auto& [key, value] : a.numbers) {
        if (!allowed.numbers.count(key))
            return R::failure(ErrorCode::InvalidInput, std::string("the ") + toString(a.kind) + " analysis has no parameter '" + key + "'");
        if (!std::isfinite(value)) return R::failure(ErrorCode::InvalidInput, "parameter '" + key + "' is not finite");
    }
    for (const auto& [key, value] : a.texts) {
        if (!allowed.texts.count(key))
            return R::failure(ErrorCode::InvalidInput, std::string("the ") + toString(a.kind) + " analysis has no text parameter '" + key + "'");
        (void)value;
    }
    if (a.elements.size() > allowed.maxElements)
        return R::failure(ErrorCode::InvalidInput, std::string("the ") + toString(a.kind) + " analysis takes " +
                                                       (allowed.maxElements == 0 ? "no elements" : "at most " + std::to_string(allowed.maxElements) + " elements"));
    for (const TopoReference& r : a.elements)
        if (r.kind != allowed.elementKind)
            return R::failure(ErrorCode::InvalidInput, std::string("the elements of the ") + toString(a.kind) + " analysis are " +
                                                           (allowed.elementKind == ElementKind::Face ? "faces" : "edges"));
    const std::string direction = a.texts.count("direction") ? a.texts.at("direction") : std::string();
    if (!direction.empty() && direction != "axis" && direction != "vector" && direction != "face" && direction != "edge" && direction != "datum")
        return R::failure(ErrorCode::InvalidInput, "direction must be axis, vector, face, edge or datum");
    if (a.kind == AnalysisKind::Compare && !a.texts.count("against"))
        return R::failure(ErrorCode::InvalidInput, "a comparison needs the step to compare against (\"against\": before:<id> or after:<id>)");
    if (a.kind == AnalysisKind::Curvature) {
        const std::string q = a.texts.count("quantity") ? a.texts.at("quantity") : std::string();
        if (!q.empty() && q != "gaussian" && q != "mean") return R::failure(ErrorCode::InvalidInput, "quantity must be gaussian or mean");
    }
    if (a.kind == AnalysisKind::Zebra) {
        const std::string m = a.texts.count("mode") ? a.texts.at("mode") : std::string();
        if (!m.empty() && m != "zebra" && m != "isophote") return R::failure(ErrorCode::InvalidInput, "mode must be zebra or isophote");
    }
    return std::monostate{};
}

Result<std::string> PartDocument::addAnalysis(SavedAnalysis a) {
    using R = Result<std::string>;
    auto valid = validateAnalysis(a);
    if (!valid) return R::failure(valid.error().code, valid.error().message);
    if (a.texts.count("direction") && a.texts.at("direction") == "datum") {
        auto f = feature(a.texts.count("datum") ? a.texts.at("datum") : std::string());
        if (!f || !f.value().datum || !(f.value().datum->plane || f.value().datum->axis))
            return R::failure(ErrorCode::InvalidInput, "the direction datum is not a datum plane or axis");
    }
    if (a.id.empty()) {
        a.id = nextSavedId("Analysis", analysisIds(analyses_));
    } else if (std::any_of(analyses_.begin(), analyses_.end(), [&](const SavedAnalysis& s) { return s.id == a.id; })) {
        return R::failure(ErrorCode::InvalidInput, "analysis '" + a.id + "' already exists");
    }
    if (a.name.empty()) a.name = a.id;
    State before = captureState();
    const std::string id = a.id;
    analyses_.push_back(std::move(a));
    recordEdit("add analysis " + id, std::move(before));
    return id;
}

Status PartDocument::editAnalysis(const std::string& id, SavedAnalysis a) {
    auto it = std::find_if(analyses_.begin(), analyses_.end(), [&](const SavedAnalysis& s) { return s.id == id; });
    if (it == analyses_.end()) return fail(ErrorCode::InvalidInput, "no analysis '" + id + "'");
    auto valid = validateAnalysis(a);
    if (!valid) return fail(valid.error().code, valid.error().message);
    a.id = id;
    if (a.name.empty()) a.name = id;
    State before = captureState();
    *std::find_if(analyses_.begin(), analyses_.end(), [&](const SavedAnalysis& s) { return s.id == id; }) = std::move(a);
    recordEdit("edit analysis " + id, std::move(before));
    return std::monostate{};
}

Status PartDocument::removeAnalysis(const std::string& id) {
    auto it = std::find_if(analyses_.begin(), analyses_.end(), [&](const SavedAnalysis& s) { return s.id == id; });
    if (it == analyses_.end()) return fail(ErrorCode::InvalidInput, "no analysis '" + id + "'");
    State before = captureState();
    analyses_.erase(it);
    recordEdit("remove analysis " + id, std::move(before));
    return std::monostate{};
}

std::vector<AnalysisInfo> PartDocument::analyses() const {
    std::vector<AnalysisInfo> out;
    for (const SavedAnalysis& a : analyses_) {
        AnalysisInfo info;
        info.saved = a;
        auto target = targetOf(*this, a.texts.count("target") ? a.texts.at("target") : std::string());
        if (!target) {
            info.dangling = true;
            info.reason = target.error().message;
        } else {
            for (const TopoReference& r : a.elements) {
                const Resolution res = resolveReference(r, target.value());
                if (res.method == ResolveMethod::Broken || res.indices.size() != 1) {
                    info.dangling = true;
                    info.reason = "element '" + r.name + "' " + (res.indices.empty() ? "is gone: " + res.detail : "now matches several elements");
                    break;
                }
                info.elementIndices.push_back(res.indices[0]);
            }
        }
        out.push_back(std::move(info));
    }
    return out;
}

Result<AnalysisRun> PartDocument::runAnalysis(const SavedAnalysis& a, const TopoDS_Shape* external) const {
    using R = Result<AnalysisRun>;
    auto valid = validateAnalysis(a);
    if (!valid) return R::failure(valid.error().code, valid.error().message);
    if (a.kind == AnalysisKind::Zebra) return AnalysisRun{};  // drawn by the viewer from the normals
    auto target = targetOf(*this, text(a, "target"));
    if (!target) return R::failure(target.error().code, target.error().message);
    const NamedShape& shape = target.value();
    if (shape.isNull()) return R::failure(ErrorCode::InvalidInput, "there is no shape to analyse: the part has no body at this step");

    std::vector<std::uint32_t> indices;
    for (const TopoReference& r : a.elements) {
        const Resolution res = resolveReference(r, shape);
        if (res.method == ResolveMethod::Broken || res.indices.size() != 1)
            return R::failure(ErrorCode::InvalidInput, "element '" + r.name + "' " +
                                                           (res.indices.empty() ? "is gone: " + res.detail : "now matches several elements"));
        indices.push_back(static_cast<std::uint32_t>(res.indices[0]));
    }

    // Direction of the draft and undercut analyses.
    analysis::Vec3 pull{0.0, 0.0, 1.0};
    if (a.kind == AnalysisKind::Draft || a.kind == AnalysisKind::Undercut) {
        const std::string mode = text(a, "direction", "axis");
        kernel::Result<analysis::Vec3> d = analysis::Vec3{0.0, 0.0, 1.0};
        if (mode == "axis") {
            d = analysis::axisDirection(text(a, "axis", "+Z"));
        } else if (mode == "vector") {
            d = analysis::normalized({number(a, "vx", 0.0), number(a, "vy", 0.0), number(a, "vz", 0.0)});
        } else if (mode == "face" || mode == "edge") {
            if (indices.size() != 1)
                return R::failure(ErrorCode::InvalidInput, std::string("the direction from a ") + mode + " needs that " + mode + " selected");
            const ElementKind kind = mode == "face" ? ElementKind::Face : ElementKind::Edge;
            if (a.elements[0].kind != kind) return R::failure(ErrorCode::InvalidInput, std::string("the selected element is not a ") + mode);
            const TopoDS_Shape& e = shape.element(kind, indices[0]);
            d = kind == ElementKind::Face ? analysis::directionOfFace(TopoDS::Face(e)) : analysis::directionOfEdge(TopoDS::Edge(e));
        } else if (mode == "datum") {
            auto f = feature(text(a, "datum"));
            if (!f || !f.value().datum) return R::failure(ErrorCode::InvalidInput, "datum '" + text(a, "datum") + "' no longer exists");
            if (f.value().datum->plane) {
                const gp_Dir n = f.value().datum->plane->Axis().Direction();
                d = analysis::Vec3{n.X(), n.Y(), n.Z()};
            } else if (f.value().datum->axis) {
                const gp_Dir n = f.value().datum->axis->Direction();
                d = analysis::Vec3{n.X(), n.Y(), n.Z()};
            } else {
                return R::failure(ErrorCode::InvalidInput, "datum '" + text(a, "datum") + "' is neither a plane nor an axis");
            }
        } else {
            return R::failure(ErrorCode::InvalidInput, "direction must be axis, vector, face, edge or datum");
        }
        if (!d) return R::failure(d.error().code, d.error().message);
        pull = d.value();
    }

    switch (a.kind) {
        case AnalysisKind::Draft: {
            analysis::DraftParams p;
            p.pull = pull;
            p.thresholdDeg = number(a, "thresholdDeg", p.thresholdDeg);
            p.verticalToleranceDeg = number(a, "verticalToleranceDeg", p.verticalToleranceDeg);
            p.mesh = meshParams(a);
            return wrap(analysis::analyzeDraft(shape.shape(), p));
        }
        case AnalysisKind::Thickness: {
            analysis::ThicknessParams p;
            p.thinBelow = number(a, "thinBelow", 0.0);
            p.thickAbove = number(a, "thickAbove", 0.0);
            p.maxDistance = number(a, "maxDistance", 0.0);
            p.faces = indices;
            p.mesh = meshParams(a);
            return wrap(analysis::analyzeThickness(shape.shape(), p));
        }
        case AnalysisKind::Curvature: {
            analysis::CurvatureParams p;
            p.mesh = meshParams(a);
            return wrap(analysis::analyzeCurvature(shape.shape(), p));
        }
        case AnalysisKind::Comb: {
            analysis::CombParams p;
            p.scale = number(a, "scale", p.scale);
            p.density = static_cast<int>(number(a, "density", p.density));
            return wrap(analysis::curvatureComb(shape.shape(), indices, p));
        }
        case AnalysisKind::Check: {
            analysis::CheckParams p;
            p.smallEdge = number(a, "smallEdge", p.smallEdge);
            p.smallFaceArea = number(a, "smallFaceArea", p.smallFaceArea);
            p.gapTolerance = number(a, "gapTolerance", p.gapTolerance);
            p.selfIntersection = number(a, "selfIntersection", 1.0) != 0.0;
            return wrap(analysis::checkGeometry(shape.shape(), p));
        }
        case AnalysisKind::Compare: {
            analysis::CompareParams p;
            p.bins = static_cast<int>(number(a, "bins", p.bins));
            p.signedDistance = number(a, "signed", 1.0) != 0.0;
            p.twoSided = number(a, "twoSided", 0.0) != 0.0;
            p.mesh = meshParams(a);
            if (external) return wrap(analysis::compareShapes(shape.shape(), *external, p));
            auto ref = targetOf(*this, text(a, "against"));
            if (!ref) return R::failure(ref.error().code, "comparison reference: " + ref.error().message);
            if (ref.value().isNull()) return R::failure(ErrorCode::InvalidInput, "the step to compare against has no body");
            return wrap(analysis::compareShapes(shape.shape(), ref.value().shape(), p));
        }
        case AnalysisKind::Undercut: {
            analysis::UndercutParams p;
            p.pull = pull;
            p.bothSides = number(a, "bothSides", 1.0) != 0.0;
            p.verticalToleranceDeg = number(a, "verticalToleranceDeg", p.verticalToleranceDeg);
            p.mesh = meshParams(a);
            return wrap(analysis::analyzeUndercut(shape.shape(), p));
        }
        case AnalysisKind::Zebra: break;
    }
    return AnalysisRun{};
}

}  // namespace bendcore::modeling
