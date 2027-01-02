// Geometry analysis of the part document for the WebAssembly module (PART_LEVEL2_PLAN B6,
// docs/modeling/ANALYSIS_LEVEL2.md): saved analyses and the run of an analysis. A result is a set of
// typed arrays over the vertices of its own mesh, which the viewer draws as an overlay; nothing changes
// the model.

#include <bendcore/kernel/brep_io.hpp>
#include <bendcore/kernel/step_io.hpp>
#include <bendcore/modeling/geometry_analysis.hpp>
#include <bendcore/modeling/saved_analysis.hpp>

#include "modeling_bindings_internal.hpp"

#include <emscripten/bind.h>
#include <emscripten/val.h>

#include <cmath>
#include <string>
#include <vector>

namespace bendcore::wasm_modeling {

namespace {

namespace an = bendcore::modeling::analysis;

val vec(const an::Vec3& p) { return point(p); }

val u32Array(const std::vector<std::uint32_t>& v) { return typedArray("Uint32Array", v); }

val meshJs(const an::AnalysisMesh& m) {
    val o = val::object();
    o.set("positions", typedArray("Float32Array", m.mesh.positions));
    o.set("normals", typedArray("Float32Array", m.mesh.normals));
    o.set("indices", typedArray("Uint32Array", m.mesh.indices));
    std::vector<std::uint32_t> spans;
    for (const k::FaceSpan& s : m.mesh.faceSpans) {
        spans.push_back(s.faceIndex);
        spans.push_back(s.firstIndex);
        spans.push_back(s.indexCount);
    }
    o.set("faceSpans", typedArray("Uint32Array", spans));
    o.set("vertexFace", typedArray("Uint32Array", m.vertexFace));
    return o;
}

// NaN in the result is not a JSON-friendly number: null.
val finite(double v) { return std::isfinite(v) ? val(v) : val::null(); }

val resultJs(const m::AnalysisRun& run, const m::SavedAnalysis& a) {
    val o = val::object();
    o.set("kind", std::string(m::toString(a.kind)));
    if (const auto* r = std::get_if<an::DraftResult>(&run)) {
        o.set("mesh", meshJs(r->mesh));
        o.set("angle", typedArray("Float32Array", r->angle));
        o.set("vertexClass", typedArray("Uint8Array", r->vertexClass));
        val faces = val::array();
        for (const an::DraftFace& f : r->faces) {
            val e = val::object();
            e.set("face", f.face);
            e.set("minAngle", f.minAngle);
            e.set("maxAngle", f.maxAngle);
            e.set("area", f.area);
            e.set("class", std::string(an::toString(f.cls)));
            faces.call<void>("push", e);
        }
        o.set("faces", faces);
        val counts = val::object(), areas = val::object();
        for (an::DraftClass c : {an::DraftClass::Positive, an::DraftClass::Insufficient, an::DraftClass::Negative,
                                 an::DraftClass::Vertical, an::DraftClass::Straddle}) {
            counts.set(std::string(an::toString(c)), static_cast<double>(r->faceCount[static_cast<std::size_t>(c)]));
            areas.set(std::string(an::toString(c)), r->area[static_cast<std::size_t>(c)]);
        }
        o.set("faceCount", counts);
        o.set("area", areas);
    } else if (const auto* r = std::get_if<an::ThicknessResult>(&run)) {
        o.set("mesh", meshJs(r->mesh));
        o.set("thickness", typedArray("Float32Array", r->thickness));
        o.set("min", finite(r->minThickness));
        o.set("max", finite(r->maxThickness));
        o.set("mean", finite(r->meanThickness));
        o.set("minPoint", vec(r->minPoint));
        o.set("maxPoint", vec(r->maxPoint));
        o.set("analysed", static_cast<double>(r->analysed));
        o.set("thin", static_cast<double>(r->thin));
        o.set("thick", static_cast<double>(r->thick));
        o.set("thinFaces", u32Array(r->thinFaces));
        o.set("thickFaces", u32Array(r->thickFaces));
    } else if (const auto* r = std::get_if<an::CurvatureResult>(&run)) {
        o.set("mesh", meshJs(r->mesh));
        o.set("gaussian", typedArray("Float32Array", r->gaussian));
        o.set("mean", typedArray("Float32Array", r->mean));
        o.set("minGaussian", finite(r->minGaussian));
        o.set("maxGaussian", finite(r->maxGaussian));
        o.set("minMean", finite(r->minMean));
        o.set("maxMean", finite(r->maxMean));
    } else if (const auto* r = std::get_if<an::CombResult>(&run)) {
        val edges = val::array();
        for (const an::CombEdge& e : r->edges) {
            val j = val::object();
            j.set("edge", e.edge);
            std::vector<float> hairs, curvature;
            for (const an::CombHair& h : e.hairs) {
                for (double c : {h.base[0], h.base[1], h.base[2], h.tip[0], h.tip[1], h.tip[2]}) hairs.push_back(static_cast<float>(c));
                curvature.push_back(static_cast<float>(h.curvature));
            }
            j.set("hairs", typedArray("Float32Array", hairs));
            j.set("curvature", typedArray("Float32Array", curvature));
            j.set("minRadius", std::isfinite(e.minRadius) ? val(e.minRadius) : val::null());
            j.set("maxCurvature", e.maxCurvature);
            edges.call<void>("push", j);
        }
        o.set("edges", edges);
        o.set("maxCurvature", r->maxCurvature);
    } else if (const auto* r = std::get_if<an::CheckResult>(&run)) {
        o.set("valid", r->valid);
        o.set("freeBoundWires", static_cast<double>(r->freeBoundWires));
        val items = val::array();
        for (const an::CheckItem& i : r->items) {
            val e = val::object();
            e.set("category", std::string(an::toString(i.category)));
            e.set("kind", i.kind);
            e.set("faces", u32Array(i.faces));
            e.set("edges", u32Array(i.edges));
            e.set("vertices", u32Array(i.vertices));
            e.set("value", finite(i.value));
            e.set("status", i.status);
            e.set("point", vec(i.point));
            items.call<void>("push", e);
        }
        o.set("items", items);
        val counts = val::object();
        for (an::CheckCategory c : {an::CheckCategory::Invalid, an::CheckCategory::SmallEdge, an::CheckCategory::SmallFace,
                                    an::CheckCategory::FreeEdge, an::CheckCategory::Gap, an::CheckCategory::SelfIntersection})
            counts.set(std::string(an::toString(c)), static_cast<double>(r->count(c)));
        o.set("counts", counts);
    } else if (const auto* r = std::get_if<an::CompareResult>(&run)) {
        o.set("mesh", meshJs(r->mesh));
        o.set("deviation", typedArray("Float32Array", r->deviation));
        o.set("max", r->maxDeviation);
        o.set("mean", r->meanDeviation);
        o.set("rms", r->rmsDeviation);
        o.set("minSigned", r->minSigned);
        o.set("maxSigned", r->maxSigned);
        o.set("maxPoint", vec(r->maxPoint));
        o.set("signed", r->isSigned);
        o.set("reverseMax", finite(r->reverseMax));
        std::vector<std::uint32_t> hist;
        for (std::size_t h : r->histogram) hist.push_back(static_cast<std::uint32_t>(h));
        o.set("histogram", u32Array(hist));
    } else if (const auto* r = std::get_if<an::UndercutResult>(&run)) {
        o.set("mesh", meshJs(r->mesh));
        o.set("blocked", typedArray("Float32Array", r->blocked));
        val faces = val::array();
        for (const an::UndercutFace& f : r->faces) {
            val e = val::object();
            e.set("face", f.face);
            e.set("blockedRatio", f.blockedRatio);
            e.set("blockDistance", f.blockDistance);
            e.set("boxMin", vec(f.boxMin));
            e.set("boxMax", vec(f.boxMax));
            faces.call<void>("push", e);
        }
        o.set("faces", faces);
        o.set("blockedArea", r->blockedArea);
        o.set("boxMin", vec(r->boxMin));
        o.set("boxMax", vec(r->boxMax));
    }
    return o;
}

// {kind, name?, numbers?: {}, texts?: {}, elements?: [{kind, index}]} against the shape of its target.
m::SavedAnalysis analysisFromJs(const m::PartDocument& doc, const val& spec, const m::SavedAnalysis& base) {
    if (!isObject(spec)) throw InputError("analysis spec must be an object");
    m::SavedAnalysis a = base;
    if (present(spec["kind"])) {
        const auto kind = m::analysisKindFromString(requireString(spec["kind"], "spec.kind"));
        if (!kind) throw InputError("spec.kind must be draft, thickness, curvature, comb, zebra, check, compare or undercut");
        a.kind = *kind;
    }
    if (present(spec["name"])) a.name = requireString(spec["name"], "spec.name");
    if (present(spec["numbers"])) {
        if (!isObject(spec["numbers"])) throw InputError("spec.numbers must be an object");
        a.numbers.clear();
        const val keys = val::global("Object").call<val>("keys", spec["numbers"]);
        for (const val& key : arrayItems(keys, "spec.numbers")) {
            const std::string name = key.as<std::string>();
            const val v = spec["numbers"][name];
            if (!v.isNumber()) throw InputError("spec.numbers." + name + " must be a number");
            a.numbers[name] = v.as<double>();
        }
    }
    if (present(spec["texts"])) {
        if (!isObject(spec["texts"])) throw InputError("spec.texts must be an object");
        a.texts.clear();
        const val keys = val::global("Object").call<val>("keys", spec["texts"]);
        for (const val& key : arrayItems(keys, "spec.texts")) {
            const std::string name = key.as<std::string>();
            a.texts[name] = requireString(spec["texts"][name], "spec.texts." + name);
        }
    }
    if (present(spec["elements"])) {
        a.elements.clear();
        const std::string target = a.texts.count("target") ? a.texts.at("target") : std::string("final");
        const m::NamedShape shape = targetShape(doc, val(target));
        if (shape.isNull()) throw InputError("the part has no body to take elements from");
        for (const val& ref : arrayItems(spec["elements"], "spec.elements")) {
            if (!isObject(ref)) throw InputError("spec.elements items must be {kind, index}");
            const auto kind = m::elementKindFromString(requireString(ref["kind"], "element.kind"));
            if (!kind || *kind == m::ElementKind::Vertex) throw InputError("element.kind must be 'face' or 'edge'");
            const int index = requireInt(ref["index"], "element.index");
            if (index < 0 || static_cast<std::size_t>(index) >= shape.count(*kind))
                throw InputError("element " + std::to_string(index) + " does not exist");
            auto r = m::makeReference(shape, shape.element(*kind, static_cast<std::size_t>(index)));
            if (!r) throw InputError(r.error().message);
            a.elements.push_back(r.value());
        }
    }
    return a;
}

val infoJs(const m::AnalysisInfo& i) {
    val o = val::object();
    o.set("id", i.saved.id);
    o.set("name", i.saved.name);
    o.set("kind", std::string(m::toString(i.saved.kind)));
    val numbers = val::object(), texts = val::object();
    for (const auto& [key, value] : i.saved.numbers) numbers.set(key, value);
    for (const auto& [key, value] : i.saved.texts) texts.set(key, value);
    o.set("numbers", numbers);
    o.set("texts", texts);
    val elements = val::array();
    for (std::size_t k = 0; k < i.saved.elements.size(); ++k) {
        val e = val::object();
        e.set("kind", std::string(m::toString(i.saved.elements[k].kind)));
        e.set("name", i.saved.elements[k].name);
        e.set("index", k < i.elementIndices.size() ? val(static_cast<double>(i.elementIndices[k])) : val::null());
        elements.call<void>("push", e);
    }
    o.set("elements", elements);
    o.set("dangling", i.dangling);
    o.set("reason", i.reason);
    return o;
}

val statusJs(const m::Status& s) {
    if (!s) return failure(s.error());
    return success(val::undefined());
}

// Saved analyses with their elements found again: [{id, name, kind, numbers, texts, elements, dangling, reason}].
val docAnalyses(std::uint32_t handle) {
    return withDocument(handle, [](m::PartDocument& doc) {
        val out = val::array();
        for (const m::AnalysisInfo& i : doc.analyses()) out.call<void>("push", infoJs(i));
        return success(out);
    });
}

// spec {kind, name?, numbers?, texts?, elements?: [{kind, index}]} -> id; one undo step.
val docAddAnalysis(std::uint32_t handle, val spec) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        auto id = doc.addAnalysis(analysisFromJs(doc, spec, m::SavedAnalysis{}));
        if (!id) return failure(id.error());
        return success(val(id.value()));
    });
}

val docEditAnalysis(std::uint32_t handle, val idValue, val edits) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        const std::string id = requireString(idValue, "id");
        for (const m::AnalysisInfo& i : doc.analyses())
            if (i.saved.id == id) return statusJs(doc.editAnalysis(id, analysisFromJs(doc, edits, i.saved)));
        return failure("InvalidInput", "no analysis '" + id + "'");
    });
}

val docRemoveAnalysis(std::uint32_t handle, val id) {
    return withDocument(handle, [&](m::PartDocument& doc) { return statusJs(doc.removeAnalysis(requireString(id, "id"))); });
}

// Runs an analysis: spec as above, or the id of a saved one (a string). options.referenceBrep (text BRep) or options.referenceStep (STEP text): an imported body that replaces the reference of a comparison.
val docRunAnalysis(std::uint32_t handle, val spec, val options) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        m::SavedAnalysis a;
        if (spec.isString()) {
            const std::string id = spec.as<std::string>();
            bool found = false;
            for (const m::AnalysisInfo& i : doc.analyses())
                if (i.saved.id == id) {
                    a = i.saved;
                    found = true;
                }
            if (!found) return failure("InvalidInput", "no analysis '" + id + "'");
        } else {
            a = analysisFromJs(doc, spec, m::SavedAnalysis{});
        }
        TopoDS_Shape external;
        if (present(options) && present(options["referenceBrep"])) {
            auto s = k::readBrepText(requireString(options["referenceBrep"], "options.referenceBrep"));
            if (!s) return failure(s.error());
            external = s.value().occt();
        }
        if (present(options) && present(options["referenceStep"])) {
            auto s = k::readStep(requireString(options["referenceStep"], "options.referenceStep"));
            if (!s) return failure(s.error());
            external = s.value().occt();
        }
        auto run = doc.runAnalysis(a, external.IsNull() ? nullptr : &external);
        if (!run) return failure(run.error());
        return success(resultJs(run.value(), a));
    });
}

}  // namespace

}  // namespace bendcore::wasm_modeling

using namespace bendcore::wasm_modeling;

EMSCRIPTEN_BINDINGS(bendcore_modeling_analysis) {
    emscripten::function("docAnalyses", &docAnalyses);
    emscripten::function("docAddAnalysis", &docAddAnalysis);
    emscripten::function("docEditAnalysis", &docEditAnalysis);
    emscripten::function("docRemoveAnalysis", &docRemoveAnalysis);
    emscripten::function("docRunAnalysis", &docRunAnalysis);
}
