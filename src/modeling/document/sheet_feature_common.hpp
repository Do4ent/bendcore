#pragma once

// Shared helpers of the sheet metal document features (docs/modeling/SHEET_METAL.md): the sheet
// parameters of the input body, the sheet attributes of a result, specs of the sheet parameters,
// sketch access (open profile, bend line) and the per-edge application of an edge operation.
// Every file with sheet metal features (sheet_metal_features.cpp, sheet_metal_tab.cpp, ...) uses
// these functions instead of keeping its own copies.

#include "part_document_internal.hpp"
#include "part_features_internal.hpp"

#include "../features/feature_common.hpp"

#include <bendcore/modeling/sheet_document.hpp>
#include <bendcore/modeling/sketch_profile.hpp>

#include <BRepTools_History.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Pnt.hxx>

#include <cmath>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace bendcore::modeling::features::sheet {

constexpr double kDeg = M_PI / 180.0;

// FeatureResult of the sheet kernel -> FeatureOutput of the document (roles get no attributes).
FeatureOutput outputOf(FeatureResult r);

// Sheet parameters of the input body; an error when the body is not a sheet metal body.
Result<SheetParams> inputSheet(const FeatureContext& ctx);

// Sheet attributes on every face of the result (the first value of a key in a request wins over
// the inherited one).
void tagSheet(FeatureOutput& out, const SheetParams& params,
              const std::vector<std::pair<std::string, std::string>>& extra = {});

// Warnings: thickness outside the GOST 19903/19904 range, radius below the minimum of the material.
void checkGauge(FeatureOutput& out, const SheetParams& p);

// Sheet parameters from the parameters and options of the feature (base flange, convert).
SheetParams paramsFromContext(const FeatureContext& ctx);
std::vector<ParameterSpec> sheetParameterSpecs();
std::vector<OptionSpec> sheetOptionSpecs();

template <class T>
std::vector<T> concat(std::vector<T> a, const std::vector<T>& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

// Result of the linked sketch; nullptr and the message in error when the link is not a sketch.
const SketchResult* sketchResultOf(const FeatureContext& ctx, const char* slot, std::string& error);
// Polyline of the open sketch profile in world coordinates in the order of traversal.
Result<std::vector<gp_Pnt>> sketchPolyline(const FeatureContext& ctx, const char* slot, SketchPlacement* placement = nullptr);
// First line segment of the sketch (the bend line).
Result<std::pair<gp_Pnt, gp_Pnt>> sketchLine(const FeatureContext& ctx, const char* slot);

// Image of an edge after a step (Modified; several images - the longest one).
Result<TopoDS_Shape> trackEdge(const TopoDS_Shape& edge, const opencascade::handle<BRepTools_History>& h);

// An operation on several edges one after another: the edges not yet processed pass through the
// history of the step.
template <class Op>
Result<FeatureOutput> applyToEdges(const FeatureContext& ctx, const std::vector<TopoDS_Shape>& edges, Op op) {
    namespace fc = ::bendcore::modeling::detail;
    if (edges.empty()) return detail::fail(ErrorCode::InvalidInput, "select at least one edge");
    TopoDS_Shape body = ctx.input().shape();
    fc::History history = fc::newHistory();
    std::vector<TopoDS_Shape> rest = edges;
    FeatureOutput out;
    for (std::size_t i = 0; i < edges.size(); ++i) {
        auto step = op(body, rest[i]);
        if (!step) {
            const std::string where = edges.size() > 1 ? " (edge " + std::to_string(i + 1) + ")" : "";
            return detail::fail(step.error().code, step.error().message + where);
        }
        fc::mergeInto(history, step.value().history);
        body = step.value().shape;
        const std::string prefix = "E" + std::to_string(i + 1) + ".";
        for (auto& [element, role] : step.value().roles) out.roles.push_back({element, prefix + role, {}});
        out.warnings.insert(out.warnings.end(), step.value().warnings.begin(), step.value().warnings.end());
        for (std::size_t j = i + 1; j < rest.size(); ++j) {
            auto t = trackEdge(rest[j], step.value().history);
            if (!t) return detail::fail(t.error().code, t.error().message);
            rest[j] = t.value();
        }
    }
    out.shape = body;
    out.history = history;
    return out;
}

// The first face of the slot, if there is one.
std::optional<TopoDS_Face> optionalFace(const FeatureContext& ctx, const char* slot);
// The fixed face of the operation: the slot face or the default of the body.
Result<TopoDS_Face> fixedFaceOf(const FeatureContext& ctx, const char* slot = "fixedFace");

}  // namespace bendcore::modeling::features::sheet
