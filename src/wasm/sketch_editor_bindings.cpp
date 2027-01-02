// Sketch editor entry points of bendcore_modeling_wasm (docs/ui/SKETCH_EDITOR.md).
//
// The sketch node of the part document fails as a whole when its profile is open, when the
// constraints conflict or while a curve is being drawn, and then gives no geometry. The editor
// needs the solved geometry and the diagnostics in exactly these states, so it solves the
// sketch data itself, in the context of the document (variables for expressions, placement and
// projected edges of the node):
//
//   docSketchSolve(handle, featureId, sketch, options)
//     builds the PlaneGCS system of the sketch data exactly as the sketch node does
//     (BoundSketch, same operands, same reference-dimension rules), optionally drags a point
//     (options.drag = {point, x, y}), solves and returns: solved points and curves (polylines
//     sampled from OCCT curves), intersections of curves, dof, definition, conflicting /
//     redundant constraints (numbers 1-based in the sketch data), definition of every point and
//     entity, dimension values (reference ones measured), profile issues, regions of the
//     profile (outer-loop entities, area, depth, selected flag, triangulated face) and the sketch
//     data with free points and radii moved to the solution.
//   docSketchEdit(handle, featureId, sketch, tool)
//     applies an editing tool of bendcore::modeling (sketch_tools.hpp) to the solved sketch and
//     converts the result back into sketch data (removed points and entities are dropped and the
//     rest renumbered; existing constraints keep their expressions).
//
// Point index k of the sketch data is sketch2d point k and entity id e is BoundSketch entity e,
// because both are created in data order.

#include "modeling_bindings_internal.hpp"

#include "../modeling/sketch/sketch_internal.hpp"

#include <bendcore/formula.hpp>
#include <bendcore/kernel/shape.hpp>
#include <bendcore/kernel/tessellation.hpp>
#include <bendcore/modeling/reference_geometry.hpp>
#include <bendcore/modeling/sketch_auto.hpp>
#include <bendcore/modeling/sketch_blocks.hpp>
#include <bendcore/modeling/sketch_derived.hpp>
#include <bendcore/modeling/sketch_equation.hpp>
#include <bendcore/modeling/naming.hpp>
#include <bendcore/modeling/sketch_system.hpp>
#include <bendcore/modeling/sketch_tools.hpp>

#include <Geom2dAPI_InterCurveCurve.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <Geom2d_TrimmedCurve.hxx>
#include <gp_Ax3.hxx>
#include <gp_Pln.hxx>

#include <algorithm>
#include <cstdlib>
#include <cmath>
#include <cstdio>
#include <optional>
#include <set>
#include <variant>

#include "wasm_threads.hpp"

namespace bendcore::wasm_modeling {

namespace {

namespace s2 = bendcore::sketch2d;

constexpr int kGroupBase = m::kSketchGroupBase;

constexpr double kPi = 3.14159265358979323846;

std::string num(double v) { return decimalText(v); }

// ------------------------------------------------------------------ evaluation in the document

double evaluate(const m::PartDocument& doc, const std::string& text, const std::string& what) {
    formula::EvaluationContext ctx;
    for (const auto& [name, expr] : doc.variables()) {
        auto v = doc.variableValue(name);
        if (!v) continue;
        ctx.variables[name] = v.value();
        ctx.variables["$" + name] = v.value();
    }
    double v = 0.0;
    try {
        auto ast = formula::FormulaParser::parse(text);
        if (!ast) throw InputError(what + ": empty expression");
        v = formula::FormulaEvaluator::evaluate(ast, ctx);
    } catch (const InputError&) {
        throw;
    } catch (const std::exception& e) {
        throw InputError(what + " '" + text + "': " + e.what());
    }
    if (!std::isfinite(v)) throw InputError(what + " '" + text + "' is not finite");
    return v;
}

// Sketch frame of the node: from its last result; before a first successful build, the base
// planes are placed directly (face and datum placements need the built node).
m::SketchPlacement placementOf(const m::FeatureInfo& f) {
    if (f.sketchResult) return f.sketchResult->placement;
    auto opt = f.options.find("plane");
    const std::string choice = opt == f.options.end() ? std::string("XY") : opt->second;
    gp_Pln base;
    if (choice == "XY") {
        base = gp_Pln(gp_Ax3(gp::Origin(), gp::DZ(), gp::DX()));
    } else if (choice == "XZ") {
        base = gp_Pln(gp_Ax3(gp::Origin(), -gp::DY(), gp::DX()));
    } else if (choice == "YZ") {
        base = gp_Pln(gp_Ax3(gp::Origin(), gp::DX(), gp::DY()));
    } else {
        std::string why;
        for (const auto& msg : f.messages) why += " " + msg;
        throw InputError("sketch '" + f.id + "' on a " + choice + " plane has no placement until the node builds:" + why);
    }
    auto off = f.values.find("offset");
    auto moved = m::planeOffset(base, off == f.values.end() ? 0.0 : off->second);
    if (!moved) throw InputError(moved.error().message);
    return m::SketchPlacement::fromPlane(moved.value());
}

m::FeatureInfo sketchFeature(const m::PartDocument& doc, const val& idValue) {
    const std::string id = requireString(idValue, "feature id");
    auto info = doc.feature(id);
    if (!info) throw InputError(info.error().message);
    if (info.value().type != "Sketch") throw InputError("feature '" + id + "' is not a sketch");
    return std::move(info).value();
}

// ------------------------------------------------------------------ solver model of sketch data

// The solver system of the sketch node itself (src/modeling/document/sketch_system.cpp): the same
// curves of every type (splines through points, conics, block instances, derived curves), the same
// operands, positivity checks and reference-dimension rule. Projected curves and derived curves
// keep the positions of the node's last result (the model is not re-evaluated here).
using Built = m::SketchSystem;

// Names of the values of sketchExpressions(data), in the same order (for error messages).
std::vector<std::string> expressionNames(const m::SketchData& data) {
    std::vector<std::string> out;
    for (std::size_t k = 0; k < data.points.size(); ++k) {
        out.push_back("sketch point " + std::to_string(k) + " x");
        out.push_back("sketch point " + std::to_string(k) + " y");
    }
    for (std::size_t g = 0; g < data.geometry.size(); ++g) out.push_back("sketch entity " + std::to_string(g + 1) + " radius");
    for (std::size_t k = 0; k < data.constraints.size(); ++k) out.push_back("sketch constraint " + std::to_string(k + 1) + " value");
    for (std::size_t g = 0; g < data.geometry.size(); ++g) {
        const m::SketchGeometryDef& d = data.geometry[g];
        const std::string where = "sketch entity " + std::to_string(g + 1);
        switch (d.type) {
            case m::SketchGeometryType::Conic: out.push_back(where + " rho"); break;
            case m::SketchGeometryType::InterpolatedSpline:
                for (std::size_t t = 0; t < d.tangents.size(); ++t) {
                    out.push_back(where + " tangent " + std::to_string(t) + " angle");
                    out.push_back(where + " tangent " + std::to_string(t) + " weight");
                }
                break;
            case m::SketchGeometryType::BlockInstance:
                out.push_back(where + " angle");
                out.push_back(where + " scale");
                break;
            case m::SketchGeometryType::Derived: out.push_back(where + " distance"); break;
            case m::SketchGeometryType::Text:
                for (const char* name : {"height", "angle", "slant", "spacing", "offset"}) out.push_back(where + " " + name);
                break;
            default: break;
        }
    }
    for (std::size_t b = 0; b < data.blocks.size(); ++b) {
        const std::string where = "sketch block " + std::to_string(b);
        for (std::size_t k = 0; k < data.blocks[b].points.size(); ++k) {
            out.push_back(where + " point " + std::to_string(k) + " x");
            out.push_back(where + " point " + std::to_string(k) + " y");
        }
        for (std::size_t g = 0; g < data.blocks[b].geometry.size(); ++g) out.push_back(where + " entity " + std::to_string(g + 1) + " radius");
    }
    return out;
}

// Curves of a Derived definition from the node's 'derived' references, computed on the body the
// sketch sees (the same functions as the node uses). A group whose faces do not resolve (the
// references are set but the body changed) has no curves: the editor shows the sketch without them.
std::vector<m::Curve2d> derivedCurves(const m::PartDocument& doc, const m::FeatureInfo& f, const m::SketchGeometryDef& def,
                                      double distance, const std::string& where) {
    const auto refs = f.references.find("derived");
    if (refs == f.references.end()) return {};
    const m::NamedShape shape = targetShape(doc, val("before:" + f.id));
    std::vector<TopoDS_Face> faces;
    for (int i : def.sources) {
        if (i < 0 || static_cast<std::size_t>(i) >= refs->second.size()) {
            throw InputError(where + ": face #" + std::to_string(i) + " is not among the " + std::to_string(refs->second.size()) +
                             " 'derived' references");
        }
        const m::Resolution r = m::resolveReference(refs->second[static_cast<std::size_t>(i)], shape);
        if (r.method == m::ResolveMethod::Broken || r.indices.empty()) return {};
        faces.push_back(TopoDS::Face(shape.element(m::ElementKind::Face, r.indices.front())));
    }
    if (faces.empty()) return {};
    const m::SketchPlacement placement = placementOf(f);
    m::Result<std::vector<m::Curve2d>> curves = m::Error{m::ErrorCode::InvalidInput, "unknown derived mode '" + def.derive + "'"};
    if (def.derive == "silhouette") curves = m::silhouetteCurves(placement, faces);
    else if (def.derive == "section") curves = m::sectionCurves(placement, faces);
    else if (def.derive == "offset") {
        if (faces.size() != 1) throw InputError("the offset of face edges takes one face, got " + std::to_string(faces.size()));
        curves = m::offsetFaceCurves(placement, faces.front(), distance);
    }
    if (!curves) throw InputError(where + ": " + curves.error().message);
    return std::move(curves).value();
}

Built build(const m::PartDocument& doc, const m::FeatureInfo& f, const m::SketchData& data) {
    const std::vector<const std::string*> exprs = m::sketchExpressions(data);
    const std::vector<std::string> names = expressionNames(data);
    std::vector<double> values;
    for (std::size_t i = 0; i < exprs.size(); ++i) values.push_back(evaluate(doc, *exprs[i], names.at(i)));
    auto made = m::sketchSystemInput(data, values);
    if (!made) throw InputError(made.error().message);
    m::SketchSystemInput in = std::move(made).value();
    const std::size_t np = data.points.size(), ng = data.geometry.size();
    const m::SketchResult* last = f.sketchResult.get();
    for (std::size_t g = 0; g < ng; ++g) {
        const m::SketchGeometryDef& def = data.geometry[g];
        const std::string where = "sketch entity " + std::to_string(g + 1);
        if (def.type == m::SketchGeometryType::Derived) {
            in.derived[g] = derivedCurves(doc, f, def, evaluate(doc, def.distance, where + " distance"), where);
        }
        if (def.projection < 0) continue;
        std::vector<int> pts = def.poles;
        for (int p : {def.start, def.end, def.center, def.focus}) {
            if (p >= 0) pts.push_back(p);
        }
        for (int p : pts) {
            if (static_cast<std::size_t>(p) >= np) throw InputError(where + ": point " + std::to_string(p) + " does not exist");
            in.fixed[static_cast<std::size_t>(p)] = true;
            if (last && static_cast<std::size_t>(p) < last->points.size()) in.positions[static_cast<std::size_t>(p)] = last->points[static_cast<std::size_t>(p)];
        }
        const bool circle = def.type == m::SketchGeometryType::Circle;
        const bool ellipse = def.type == m::SketchGeometryType::Ellipse || def.type == m::SketchGeometryType::EllipticalArc;
        if (circle || ellipse) in.projectedRadius[g] = in.radii[g];
        if (last) {
            for (const m::SketchCurve& c : last->curves) {
                if (c.id != g + 1) continue;
                if (circle && std::holds_alternative<m::Circle2d>(c.geometry)) in.radii[g] = std::get<m::Circle2d>(c.geometry).radius;
                const m::Ellipse2d* e = std::get_if<m::Ellipse2d>(&c.geometry);
                if (const auto* a = std::get_if<m::EllipticalArc2d>(&c.geometry)) e = &a->ellipse;
                if (ellipse && e) in.radii[g] = std::min(e->majorRadius, e->minorRadius);
                if (circle || ellipse) in.projectedRadius[g] = in.radii[g];
                if (const auto* sp = std::get_if<m::BSpline2d>(&c.geometry); sp && sp->poles.size() == def.poles.size()) {
                    in.projectedSpline[g] = *sp;
                }
            }
        }
    }
    auto built = m::buildSketchSystem(in);
    if (!built) throw InputError(built.error().message);
    return std::move(built).value();
}

int indexOfTag(const Built& b, int tag) {
    for (std::size_t k = 0; k < b.tags.size(); ++k) {
        if (b.tags[k] == tag) return static_cast<int>(k) + 1;
    }
    return 0;
}

val dataNumbers(const Built& b, const std::vector<s2::Id>& tags) {
    val out = val::array();
    for (int t : tags) {
        if (int k = indexOfTag(b, t)) out.call<void>("push", k);
    }
    return out;
}

// Solve; with a drag the point is pulled to (x, y) by temporary constraints to a temporary
// fixed point at (x, y): both coordinates, else only x, else only y (a point that can move
// along one direction only follows the cursor in that direction). An attempt counts when it
// converges without conflicts; otherwise the positions are restored and the next one is tried.
// Diagnostics always come from a final solve without the temporary geometry (which also fits the
// splines through points again).
s2::Report solve(Built& b, std::optional<std::pair<int, m::Point2>> drag) {
    s2::Sketch& s = b.bs.sketch();
    if (drag) {
        const int p = drag->first;
        const m::Point2 at = drag->second;
        std::vector<s2::Point2> start;
        for (std::size_t k = 0; k < b.pinned.size(); ++k) start.push_back(s.point(static_cast<s2::Id>(k)));
        const s2::Id target = s.add_point(at.x, at.y);
        s.fix_point(target);
        enum class Pull { Both, X, Y };
        for (Pull pull : {Pull::Both, Pull::X, Pull::Y}) {
            std::vector<s2::Id> temp;
            if (pull != Pull::Y) temp.push_back(s.constrain_distance_x(target, p, 0.0));
            if (pull != Pull::X) temp.push_back(s.constrain_distance_y(target, p, 0.0));
            const s2::Report pulled = s.solve();
            for (s2::Id t : temp) s.remove_constraint(t);
            if (pulled.converged && pulled.conflicting.empty()) break;
            for (std::size_t k = 0; k < start.size(); ++k) {
                if (!b.pinned[k]) s.set_point(static_cast<s2::Id>(k), start[k].x, start[k].y);
            }
        }
        s.remove(s2::point_geo(target));
    }
    return m::solveSketchSystem(b);
}

// ------------------------------------------------------------------ curves for display

struct Sampled {
    std::vector<double> xy;
    std::optional<m::Point2> mid;
    occ::handle<Geom2d_Curve> curve;  // trimmed to the curve piece (null when degenerate)
};

Sampled sample(const m::SketchCurve& c, double tolerance) {
    Sampled out;
    auto seg = m::detail::toGeom2d(c.geometry, tolerance);
    if (!seg) return out;
    const auto& g = seg.value();
    int n = 1;
    if (std::holds_alternative<m::BSpline2d>(c.geometry)) {
        n = std::max<int>(16, 24 * static_cast<int>(std::get<m::BSpline2d>(c.geometry).poles.size()));
    } else if (!std::holds_alternative<m::LineSegment2d>(c.geometry)) {
        n = std::max(8, static_cast<int>(std::ceil(std::abs(g.last - g.first) / (2 * kPi / 96))));
    }
    for (int i = 0; i <= n; ++i) {
        const gp_Pnt2d p = g.basis->Value(g.first + (g.last - g.first) * i / n);
        out.xy.push_back(p.X());
        out.xy.push_back(p.Y());
    }
    if (!g.closed) {
        const gp_Pnt2d p = g.basis->Value(0.5 * (g.first + g.last));
        out.mid = m::Point2{p.X(), p.Y()};
    }
    out.curve = g.closed ? g.basis : occ::handle<Geom2d_Curve>(new Geom2d_TrimmedCurve(g.basis, g.first, g.last));
    return out;
}

val xyArray(double x, double y) {
    val a = val::array();
    a.call<void>("push", x);
    a.call<void>("push", y);
    return a;
}

const char* kindName(m::BoundSketch::EntityKind k) {
    using K = m::BoundSketch::EntityKind;
    switch (k) {
        case K::Line: return "line";
        case K::Circle: return "circle";
        case K::Arc: return "arc";
        case K::Ellipse: return "ellipse";
        case K::EllipticalArc: return "elliptical-arc";
        case K::BSpline: return "bspline";
    }
    return "unknown";
}

// ------------------------------------------------------------------ regions

std::optional<std::size_t> regionOfEntity(const m::SketchProfile& profile, m::SketchEntityId e) {
    std::optional<std::size_t> best;
    for (std::size_t r = 0; r < profile.regions().size(); ++r) {
        const m::ProfileRegion& reg = profile.regions()[r];
        const auto& ents = profile.loops()[reg.outerLoop].entities;
        if (std::find(ents.begin(), ents.end(), e) == ents.end()) continue;
        if (!best || reg.area < profile.regions()[*best].area) best = r;
    }
    return best;
}

val issueJs(const m::ProfileIssue& i) {
    val o = val::object();
    o.set("kind", std::string(m::toString(i.kind)));
    val ents = val::array();
    for (auto e : i.entities) ents.call<void>("push", static_cast<double>(e));
    o.set("entities", ents);
    o.set("location", xyArray(i.location.x, i.location.y));
    o.set("detail", i.detail);
    return o;
}

// `paths`: also the diagnostics of a sweep path (options.paths of solveSketch): the issues in the strict mode of
// buildSketchPath (crossings and branchings are errors there, not split points) and the error that function gives.
val profileJs(const m::SketchData& data, const std::vector<m::SketchCurve>& curves, double tol, bool paths = false) {
    val out = val::object();
    val issues = val::array();
    for (const m::ProfileIssue& i : m::checkSketchCurves(curves, m::ProfileOptions{tol})) issues.call<void>("push", issueJs(i));
    out.set("issues", issues);
    if (paths) {
        val strictIssues = val::array();
        m::ProfileOptions strict{tol};
        strict.splitAtIntersections = false;
        for (const m::ProfileIssue& i : m::checkSketchCurves(curves, strict)) strictIssues.call<void>("push", issueJs(i));
        out.set("pathIssues", strictIssues);
        auto path = m::buildSketchPath(m::SketchPlacement::fromPlane(gp_Pln()), curves, m::ProfileOptions{tol});
        out.set("pathError", path ? val::null() : val(path.error().message));
    }
    out.set("regions", val::array());
    out.set("error", val::null());
    const bool hasProfile =
        std::any_of(curves.begin(), curves.end(), [](const m::SketchCurve& c) { return !c.construction; });
    out.set("hasProfile", hasProfile);
    if (!hasProfile || issues["length"].as<int>() > 0) return out;
    // Sketch-local frame: region faces come out in sketch coordinates (z = 0).
    auto profile = m::SketchProfile::build(m::SketchPlacement::fromPlane(gp_Pln()), curves, m::ProfileOptions{tol});
    if (!profile) {
        out.set("error", profile.error().message);
        return out;
    }
    const m::SketchProfile& pr = profile.value();
    std::vector<bool> selected(pr.regions().size(), false);
    if (data.regions.empty()) {
        for (std::size_t r : pr.materialRegions()) selected[r] = true;
    } else {
        for (m::SketchEntityId e : data.regions) {
            auto r = regionOfEntity(pr, e);
            if (!r) {
                out.set("error", "sketch entity " + std::to_string(e) + " is not on the outer contour of any region");
                continue;
            }
            selected[*r] = true;
        }
    }
    k::TessellationParams tp;
    tp.linearDeflection = std::max(1e-3, tol * 1e3);
    tp.angularDeflection = 0.2;
    tp.inParallel = bendcore::wasm::threaded();
    val regions = val::array();
    for (std::size_t r = 0; r < pr.regions().size(); ++r) {
        const m::ProfileRegion& reg = pr.regions()[r];
        val o = val::object();
        o.set("index", static_cast<double>(r));
        val ents = val::array();
        for (auto e : pr.loops()[reg.outerLoop].entities) ents.call<void>("push", static_cast<double>(e));
        o.set("entities", ents);
        val holes = val::array();
        for (std::size_t h : reg.holeLoops) {
            val loop = val::array();
            for (auto e : pr.loops()[h].entities) loop.call<void>("push", static_cast<double>(e));
            holes.call<void>("push", loop);
        }
        o.set("holes", holes);
        o.set("area", reg.area);
        o.set("depth", reg.depth);
        o.set("material", reg.depth % 2 == 0);
        o.set("selected", static_cast<bool>(selected[r]));
        // Entity that selects this region in SketchData::regions (smallest-area rule), if any.
        val selector = val::null();
        for (auto e : pr.loops()[reg.outerLoop].entities) {
            if (regionOfEntity(pr, e) == r) {
                selector = val(static_cast<double>(e));
                break;
            }
        }
        o.set("selector", selector);
        auto mesh = k::tessellate(k::Shape(reg.face), tp);
        if (mesh) {
            o.set("positions", typedArray("Float32Array", mesh.value().positions));
            o.set("indices", typedArray("Uint32Array", mesh.value().indices));
        } else {
            o.set("positions", typedArray("Float32Array", std::vector<float>{}));
            o.set("indices", typedArray("Uint32Array", std::vector<std::uint32_t>{}));
        }
        regions.call<void>("push", o);
    }
    out.set("regions", regions);
    return out;
}

// ------------------------------------------------------------------ write-back

// Sketch data at the solution: free points and initial radii take the solved values; fixed
// points, projected curves and every expression of the constraints are kept.
m::SketchData solvedData(const Built& b, const m::SketchData& data) {
    m::SketchData out = data;
    const s2::Sketch& s = b.bs.sketch();
    for (std::size_t k = 0; k < out.points.size(); ++k) {
        if (b.pinned[k]) continue;
        const auto p = s.point(static_cast<s2::Id>(k));
        out.points[k].x = num(p.x);
        out.points[k].y = num(p.y);
    }
    for (std::size_t g = 0; g < out.geometry.size(); ++g) {
        m::SketchGeometryDef& def = out.geometry[g];
        if (def.projection >= 0 || b.geometryEntity[g] == 0) continue;
        const auto& e = b.bs.entity(b.geometryEntity[g]);
        if (def.type == m::SketchGeometryType::Circle) def.radius = num(s.circle(e.geo.id).radius);
        if (def.type == m::SketchGeometryType::Ellipse) def.radius = num(s.ellipse(e.geo.id).minor_radius);
        if (def.type == m::SketchGeometryType::EllipticalArc) def.radius = num(s.ellipse_arc(e.geo.id).minor_radius);
    }
    return out;
}

std::optional<std::pair<int, m::Point2>> dragFromJs(const val& options, const m::SketchData& data, const Built& b) {
    if (!present(options) || !present(options["drag"])) return std::nullopt;
    const val d = options["drag"];
    const int p = requireInt(d["point"], "options.drag.point");
    if (p < 0 || static_cast<std::size_t>(p) >= data.points.size()) {
        throw InputError("options.drag.point " + std::to_string(p) + " does not exist");
    }
    if (b.pinned[static_cast<std::size_t>(p)]) {
        throw InputError("sketch point " + std::to_string(p) + " is fixed and cannot be dragged");
    }
    if (!d["x"].isNumber() || !d["y"].isNumber()) throw InputError("options.drag.x and .y must be numbers");
    return std::make_pair(p, m::Point2{d["x"].as<double>(), d["y"].as<double>()});
}

val docSketchSolve(std::uint32_t handle, val featureId, val sketch, val options) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        const m::FeatureInfo f = sketchFeature(doc, featureId);
        const m::SketchData data = sketchFromJs(sketch);
        Built b = build(doc, f, data);
        const auto drag = dragFromJs(options, data, b);
        s2::Report report;
        try {
            report = solve(b, drag);
        } catch (const std::exception& e) {
            throw InputError(std::string("sketch cannot be solved: ") + e.what());
        }
        const s2::Sketch& s = b.bs.sketch();
        const double tol = 1e-6 * b.scale;
        val o = val::object();
        o.set("converged", report.converged);
        o.set("status", report.status);
        o.set("dof", report.dof);
        o.set("definition", std::string(s2::to_string(report.definition)));
        o.set("conflicting", dataNumbers(b, report.conflicting));
        o.set("redundant", dataNumbers(b, report.redundant));
        o.set("partiallyRedundant", dataNumbers(b, report.partially_redundant));
        o.set("placement", placementJs(placementOf(f)));

        val points = val::array();
        for (std::size_t k = 0; k < data.points.size(); ++k) {
            const auto p = s.point(static_cast<s2::Id>(k));
            val q = val::object();
            q.set("x", p.x);
            q.set("y", p.y);
            q.set("fixed", static_cast<bool>(b.pinned[k]));
            q.set("defined", report.fully_defined(s2::point_geo(static_cast<s2::Id>(k))));
            points.call<void>("push", q);
        }
        o.set("points", points);

        // Points of block instances and derived curves: number (g + 1)·base + j, solved position.
        val groupPoints = val::array();
        for (const auto& [id, sp] : b.groupPoint) {
            const auto p = s.point(sp);
            val q = val::object();
            q.set("id", id);
            q.set("x", p.x);
            q.set("y", p.y);
            q.set("defined", report.fully_defined(s2::point_geo(sp)));
            groupPoints.call<void>("push", q);
        }
        o.set("groupPoints", groupPoints);

        val values = val::array(), residuals = val::array();
        for (std::size_t k = 0; k < b.tags.size(); ++k) {
            const auto& info = s.constraint(b.tags[k]);
            values.call<void>("push", s2::is_dimension(info.kind) ? s.constraint_value(b.tags[k])
                                                                 : evaluate(doc, data.constraints[k].value, "value"));
            residuals.call<void>("push", info.driving ? s.residual(b.tags[k]) : 0.0);
        }
        o.set("constraintValues", values);
        o.set("residuals", residuals);

        // Curves of every entity; with an unsolved (conflicting) sketch the arcs may be off
        // their circles, so the display curves accept any end-point deviation. Entities carry the
        // numbers of the sketch data (curves of groups: (g + 1)·base + k + 1).
        std::vector<m::SketchCurve> profileCurves;
        bool exact = report.converged && report.conflicting.empty();
        val curves = val::array();
        std::vector<std::pair<m::SketchEntityId, occ::handle<Geom2d_Curve>>> pieces;
        for (const auto& e : b.bs.entities()) {
            auto di = b.dataEntity.find(e.id);
            if (e.removed || di == b.dataEntity.end()) continue;
            const m::SketchEntityId did = di->second;
            const m::SketchGeometryDef* def = did < static_cast<m::SketchEntityId>(m::kSketchGroupBase) ? &data.geometry[did - 1] : nullptr;
            auto c = b.bs.curve(e.id, tol);
            if (!c) {
                exact = false;
                c = b.bs.curve(e.id, 1e300);
            }
            val co = val::object();
            co.set("entity", static_cast<double>(did));
            co.set("type", def ? std::string(m::toString(def->type)) : std::string(kindName(e.kind)));
            co.set("construction", e.construction);
            co.set("projection", def ? def->projection : -1);
            co.set("defined", report.fully_defined(e.geo));
            if (!c) {
                co.set("polyline", typedArray("Float64Array", std::vector<double>{}));
                co.set("midpoint", val::null());
                curves.call<void>("push", co);
                continue;
            }
            m::SketchCurve curve = c.value();
            curve.id = did;
            profileCurves.push_back(curve);
            Sampled smp = sample(curve, tol);
            co.set("polyline", typedArray("Float64Array", smp.xy));
            co.set("midpoint", smp.mid ? xyArray(smp.mid->x, smp.mid->y) : val::null());
            if (std::holds_alternative<m::Circle2d>(curve.geometry)) {
                const auto& ci = std::get<m::Circle2d>(curve.geometry);
                co.set("center", xyArray(ci.center.x, ci.center.y));
                co.set("radius", ci.radius);
            } else if (std::holds_alternative<m::CircularArc2d>(curve.geometry)) {
                const auto& a = std::get<m::CircularArc2d>(curve.geometry);
                co.set("center", xyArray(a.center.x, a.center.y));
                co.set("radius", std::hypot(a.start.x - a.center.x, a.start.y - a.center.y));
            }
            if (!smp.curve.IsNull()) pieces.emplace_back(did, smp.curve);
            curves.call<void>("push", co);
        }
        // Glyph curves of the texts (entity numbers (g + 1)·base + k + 1): laid out at the solved anchors.
        if (!b.texts.empty()) {
            auto glyphs = m::sketchTextCurves(b, tol);
            if (!glyphs) {
                o.set("textError", glyphs.error().message);
            } else {
                for (const m::SketchCurve& curve : glyphs.value()) {
                    val co = val::object();
                    co.set("entity", static_cast<double>(curve.id));
                    co.set("type", std::string("text"));
                    co.set("construction", curve.construction);
                    co.set("projection", -1);
                    co.set("defined", true);
                    Sampled smp = sample(curve, tol);
                    co.set("polyline", typedArray("Float64Array", smp.xy));
                    co.set("midpoint", smp.mid ? xyArray(smp.mid->x, smp.mid->y) : val::null());
                    profileCurves.push_back(curve);
                    curves.call<void>("push", co);
                }
            }
        }
        o.set("curves", curves);

        // Pairwise intersections of the curves (snap targets of the editor).
        // options.lite (previews while drawing or dragging): no intersections, no profile.
        const bool lite = present(options) && optionalBool(options, "lite", false, "options");
        val inters = val::array();
        for (std::size_t i = 0; !lite && i < pieces.size(); ++i) {
            for (std::size_t j = i + 1; j < pieces.size(); ++j) {
                Geom2dAPI_InterCurveCurve ic(pieces[i].second, pieces[j].second, tol);
                for (int n = 1; n <= ic.NbPoints(); ++n) {
                    const gp_Pnt2d p = ic.Point(n);
                    val q = val::object();
                    q.set("x", p.X());
                    q.set("y", p.Y());
                    q.set("a", static_cast<double>(pieces[i].first));
                    q.set("b", static_cast<double>(pieces[j].first));
                    inters.call<void>("push", q);
                }
            }
        }
        o.set("intersections", inters);

        if (exact) {
            o.set("profile", lite ? val::null() : profileJs(data, profileCurves, tol, present(options) && optionalBool(options, "paths", false, "options")));
            o.set("sketch", toJs(solvedData(b, data)));
        } else {
            o.set("profile", val::null());
            o.set("sketch", toJs(data));
        }
        return success(o);
    });
}

// ------------------------------------------------------------------ editing tools

m::SketchConstraintType typeOf(s2::ConstraintKind k) {
    using CK = s2::ConstraintKind;
    using SC = m::SketchConstraintType;
    switch (k) {
        case CK::Coincident: return SC::Coincident;
        case CK::Horizontal: return SC::Horizontal;
        case CK::Vertical: return SC::Vertical;
        case CK::Distance: return SC::Distance;
        case CK::DistanceX: return SC::DistanceX;
        case CK::DistanceY: return SC::DistanceY;
        case CK::PointCurveDistance: return SC::PointCurveDistance;
        case CK::Radius: return SC::Radius;
        case CK::Diameter: return SC::Diameter;
        case CK::Angle: return SC::Angle;
        case CK::ArcLength: return SC::ArcLength;
        case CK::MajorRadius: return SC::MajorRadius;
        case CK::MinorRadius: return SC::MinorRadius;
        case CK::Parallel: return SC::Parallel;
        case CK::Perpendicular: return SC::Perpendicular;
        case CK::Tangent: return SC::Tangent;
        case CK::Equal: return SC::Equal;
        case CK::Symmetric: return SC::Symmetric;
        case CK::SymmetricPoint: return SC::SymmetricPoint;
        case CK::Midpoint: return SC::Midpoint;
        case CK::PointOn: return SC::PointOn;
        case CK::Concentric: return SC::Concentric;
        case CK::Fix: return SC::Fix;
        case CK::Rotation: return SC::Rotation;
        case CK::OffsetDistance: return SC::OffsetDistance;
        case CK::EqualMinorRadius: return SC::EqualMinorRadius;
        case CK::Collinear: return SC::Collinear;
        case CK::CurveLength: return SC::CurveLength;
        case CK::AxisAngle: return SC::AxisAngle;
        case CK::QuadrantDistance: return SC::QuadrantDistance;
        case CK::EqualCurvature: return SC::EqualCurvature;
        case CK::CurvatureContinuous: return SC::CurvatureContinuous;
        case CK::SplineThrough:
        case CK::SplineDerivative: break;
    }
    throw std::logic_error("the constraint belongs to a spline through points and cannot be stored");
}

// The sketch2d kind a data constraint type is stored as (legacy types share kinds).
s2::ConstraintKind storedKind(m::SketchConstraintType t) {
    using SC = m::SketchConstraintType;
    switch (t) {
        case SC::EqualLength:
        case SC::EqualRadius: return s2::ConstraintKind::Equal;
        case SC::PointOnLine:
        case SC::PointOnCircle: return s2::ConstraintKind::PointOn;
        default: break;
    }
    for (int i = 0; i <= static_cast<int>(s2::ConstraintKind::SplineDerivative); ++i) {
        const auto k = static_cast<s2::ConstraintKind>(i);
        if (k == s2::ConstraintKind::SplineThrough || k == s2::ConstraintKind::SplineDerivative) continue;
        if (typeOf(k) == t) return k;
    }
    throw std::logic_error("unknown constraint type");
}

struct Converted {
    m::SketchData data;
    std::vector<int> pointMap;                   // sketch2d point id -> data point index (-1: not a data point)
    std::map<m::SketchEntityId, int> entityMap;  // BoundSketch id -> data entity id (plain entities and group curves)
    std::vector<int> geometryMap;                // old data entity id (index) -> new (0 removed)
    std::map<int, int> constraintMap;            // tag -> data constraint number (1-based)
};

// Sketch data of an edited solver system built from `original`. Entities that the tools do not
// understand as geometry (splines through points, conics, parabolas, block instances, derived
// curves) keep their definitions with renumbered points; hidden poles and points of groups never
// become data points. A tool that ties such an entity internally (offset of a spline through
// points) throws std::logic_error, reported as a diagnosed error.
// What a move, rotate or scale changed in place: pinned points that took a new position (their
// coordinates are written as numbers) and dimensions whose value changed (their expressions follow).
struct TransformInfo {
    std::set<s2::Id> movedPoints;
    std::map<int, m::SketchEditResult::ValueChange> valueChanges;  // by constraint tag
};

bool isNumberText(const std::string& text) {
    const char* begin = text.c_str();
    char* end = nullptr;
    std::strtod(begin, &end);
    if (end == begin) return false;
    while (*end == ' ') ++end;
    return *end == '\0';
}

// The expression of a dimension after `v * factor + offset`: a plain number gets the new number, any
// other expression is wrapped so that it still follows its parameters.
std::string transformedExpression(const std::string& expr, double newValue, const m::SketchEditResult::ValueChange& vc) {
    if (isNumberText(expr)) return num(newValue);
    std::string out = "(" + expr + ")";
    if (vc.factor != 1.0) out += "*" + num(vc.factor);
    if (vc.offset != 0.0) out += (vc.offset < 0 ? "-" : "+") + num(std::abs(vc.offset));
    return out;
}

Converted toData(const Built& b, const m::SketchData& original, const TransformInfo* transform = nullptr) {
    Converted out;
    const s2::Sketch& s = b.bs.sketch();
    const std::size_t np = original.points.size(), ng = original.geometry.size();
    const int base = m::kSketchGroupBase;
    out.pointMap.assign(s.point_count(), -1);
    for (std::size_t id = 0; id < s.point_count(); ++id) {
        const s2::Id sid = static_cast<s2::Id>(id);
        if (s.is_removed(s2::point_geo(sid))) continue;
        if (id >= np) {
            if (b.hiddenPoints.count(sid)) continue;
            auto pd = b.pointData.find(sid);
            if (pd != b.pointData.end() && pd->second >= base) continue;
        }
        out.pointMap[id] = static_cast<int>(out.data.points.size());
        const auto p = s.point(sid);
        m::SketchPointDef def;
        if (id < np) def = original.points[id];
        if (id >= np || !b.pinned[id] || (transform && transform->movedPoints.count(sid))) {
            def.x = num(p.x);
            def.y = num(p.y);
        }
        if (id >= np) def.fixed = s.is_point_fixed(sid);
        out.data.points.push_back(def);
    }
    auto dataPt = [&](int id) {
        if (id < 0) return id;
        if (static_cast<std::size_t>(id) >= out.pointMap.size() || out.pointMap[static_cast<std::size_t>(id)] < 0) {
            throw std::logic_error("a curve uses a point that is not a sketch point (a hidden pole of a spline through points or a point of a block)");
        }
        return out.pointMap[static_cast<std::size_t>(id)];
    };
    using K = m::BoundSketch::EntityKind;
    auto fromEntity = [&](const m::BoundSketch::Entity& e, m::SketchGeometryDef& def) {
        def.construction = s.is_construction(e.geo);
        switch (e.kind) {
            case K::Line:
                def.type = m::SketchGeometryType::Line;
                def.start = dataPt(e.start);
                def.end = dataPt(e.end);
                break;
            case K::Circle:
                def.type = m::SketchGeometryType::Circle;
                def.center = dataPt(e.center);
                if (def.projection < 0) def.radius = num(s.circle(e.geo.id).radius);
                break;
            case K::Arc:
                def.type = m::SketchGeometryType::Arc;
                def.center = dataPt(e.center);
                def.start = dataPt(e.start);
                def.end = dataPt(e.end);
                def.counterClockwise = e.counterClockwise;
                break;
            case K::Ellipse:
                def.type = m::SketchGeometryType::Ellipse;
                def.center = dataPt(e.center);
                def.focus = dataPt(e.focus);
                def.radius = num(s.ellipse(e.geo.id).minor_radius);
                break;
            case K::EllipticalArc:
                def.type = m::SketchGeometryType::EllipticalArc;
                def.center = dataPt(e.center);
                def.focus = dataPt(e.focus);
                def.start = dataPt(e.start);
                def.end = dataPt(e.end);
                def.counterClockwise = e.counterClockwise;
                def.radius = num(s.ellipse_arc(e.geo.id).minor_radius);
                break;
            case K::BSpline: {
                const s2::BSplineData& sd = s.bspline(e.geo.id);
                def.type = m::SketchGeometryType::BSpline;
                def.poles.clear();
                for (s2::Id q : sd.poles) def.poles.push_back(dataPt(q));
                def.degree = sd.degree;
                def.knots = sd.knots;
                def.multiplicities = sd.multiplicities;
                def.weights = sd.weights;
                def.periodic = sd.periodic;
                break;
            }
        }
    };
    out.geometryMap.assign(ng + 1, 0);
    for (std::size_t g = 0; g < ng; ++g) {
        m::SketchGeometryDef def = original.geometry[g];
        const bool group = def.type == m::SketchGeometryType::BlockInstance || def.type == m::SketchGeometryType::Derived ||
                           def.type == m::SketchGeometryType::Text;
        const bool kept = group || def.type == m::SketchGeometryType::InterpolatedSpline ||
                          def.type == m::SketchGeometryType::Conic || def.type == m::SketchGeometryType::Parabola;
        if (!group && b.bs.entity(b.geometryEntity[g]).removed) continue;
        if (kept) {
            for (int* f : {&def.start, &def.end, &def.center, &def.focus, &def.control}) *f = dataPt(*f);
            for (int& p : def.poles) p = dataPt(p);
            if (def.type == m::SketchGeometryType::Text && def.base > 0) {
                // The base curve is an earlier plain entity: its new number.
                const int nb = out.geometryMap[static_cast<std::size_t>(def.base)];
                if (nb == 0) throw std::logic_error("the base curve of a text was removed");
                def.base = nb;
            }
        } else {
            fromEntity(b.bs.entity(b.geometryEntity[g]), def);
        }
        out.data.geometry.push_back(def);
        out.geometryMap[g + 1] = static_cast<int>(out.data.geometry.size());
        if (!group) out.entityMap[b.geometryEntity[g]] = out.geometryMap[g + 1];
    }
    for (const auto& [bsId, oldId] : b.dataEntity) {
        if (oldId < base) continue;
        const int g = oldId / base - 1;
        if (out.geometryMap[static_cast<std::size_t>(g) + 1] == 0) continue;
        out.entityMap[bsId] = out.geometryMap[static_cast<std::size_t>(g) + 1] * base + oldId % base;
    }
    for (const auto& e : b.bs.entities()) {
        if (e.removed || b.dataEntity.count(e.id)) continue;  // created by a tool
        m::SketchGeometryDef def;
        fromEntity(e, def);
        out.data.geometry.push_back(def);
        out.entityMap[e.id] = static_cast<int>(out.data.geometry.size());
    }
    out.data.blocks = original.blocks;

    auto ent = [&](const s2::Geo& g) {
        auto id = b.bs.entityOf(g);
        if (!id) throw std::logic_error("constraint operand is not a live entity");
        auto it = out.entityMap.find(*id);
        if (it == out.entityMap.end()) throw std::logic_error("constraint operand is not a live entity");
        return it->second;
    };
    // Point operand: a data point, or a point of a group (number of the group moves with it).
    auto pt = [&](s2::Id id) {
        auto pd = b.pointData.find(id);
        if (pd != b.pointData.end() && pd->second >= base) {
            const int g = pd->second / base - 1;
            const int ng2 = out.geometryMap[static_cast<std::size_t>(g) + 1];
            if (ng2 == 0) throw std::logic_error("constraint operand is a point of a removed group");
            return ng2 * base + pd->second % base;
        }
        if (static_cast<std::size_t>(id) >= out.pointMap.size() || out.pointMap[static_cast<std::size_t>(id)] < 0) {
            throw std::logic_error("constraint operand is not a live point");
        }
        return out.pointMap[static_cast<std::size_t>(id)];
    };
    using CK = s2::ConstraintKind;
    for (int tag = 1; tag <= static_cast<int>(s.constraint_count()); ++tag) {
        const s2::ConstraintInfo& info = s.constraint(tag);
        if (info.removed || b.internal.count(tag)) continue;
        m::SketchConstraintDef def;
        const int k = indexOfTag(b, tag);
        if (k > 0 && storedKind(original.constraints[k - 1].type) == info.kind) {
            def = original.constraints[k - 1];
        } else {
            def.type = typeOf(info.kind);
            def.value = num(info.value);
        }
        if (transform && k > 0) {
            auto vc = transform->valueChanges.find(tag);
            if (vc != transform->valueChanges.end()) def.value = transformedExpression(def.value, info.value, vc->second);
        }
        def.driven = !info.driving;
        def.a = def.b = def.c = -1;
        switch (info.kind) {
            case CK::Coincident:
            case CK::Horizontal:
            case CK::Vertical:
            case CK::Distance:
            case CK::DistanceX:
            case CK::DistanceY:
                def.a = pt(info.a.id);
                def.b = pt(info.b.id);
                break;
            case CK::PointCurveDistance:
            case CK::Midpoint:
            case CK::PointOn:
                def.a = pt(info.a.id);
                def.b = ent(info.b);
                break;
            case CK::Radius:
            case CK::Diameter:
            case CK::ArcLength:
            case CK::MajorRadius:
            case CK::MinorRadius:
            case CK::CurveLength: def.a = ent(info.a); break;
            case CK::Angle:
            case CK::Parallel:
            case CK::Perpendicular:
            case CK::Tangent:
            case CK::Equal:
            case CK::Concentric:
            case CK::Collinear:
            case CK::EqualCurvature:
            case CK::CurvatureContinuous:
                def.a = ent(info.a);
                def.b = ent(info.b);
                break;
            case CK::AxisAngle:
                def.a = ent(info.a);
                def.b = static_cast<int>(info.value2);
                break;
            case CK::QuadrantDistance:
                def.a = pt(info.a.id);
                def.b = ent(info.b);
                def.c = static_cast<int>(info.value2);
                break;
            case CK::Symmetric:
                def.a = pt(info.a.id);
                def.b = pt(info.b.id);
                def.c = ent(info.c);
                break;
            case CK::SymmetricPoint:
            case CK::Rotation:
                def.a = pt(info.a.id);
                def.b = pt(info.b.id);
                def.c = pt(info.c.id);
                break;
            case CK::Fix: def.a = pt(info.a.id); break;
            case CK::EqualMinorRadius:
                def.a = ent(info.a);
                def.b = ent(info.b);
                break;
            case CK::OffsetDistance: {
                def.a = ent(info.a);
                def.b = ent(info.b);
                if (info.master != 0) {
                    auto it = out.constraintMap.find(info.master);
                    if (it == out.constraintMap.end()) throw std::logic_error("offset dimension of a removed constraint");
                    def.c = it->second;
                    def.value = "0";
                }
                break;
            }
            case CK::SplineThrough:
            case CK::SplineDerivative: throw std::logic_error("internal constraint of a spline through points");
        }
        out.data.constraints.push_back(def);
        out.constraintMap[tag] = static_cast<int>(out.data.constraints.size());
    }
    for (m::SketchEntityId r : original.regions) {
        if (r < out.geometryMap.size() && out.geometryMap[r] > 0) out.data.regions.push_back(static_cast<m::SketchEntityId>(out.geometryMap[r]));
    }
    return out;
}

double numberArg(const val& tool, const char* field) {
    const val v = tool[field];
    if (!v.isNumber() || !std::isfinite(v.as<double>())) throw InputError(std::string("tool.") + field + " must be a finite number");
    return v.as<double>();
}

// An entity number of the sketch data (curves of groups included) as the solver entity.
m::SketchEntityId entityArg(const Built& b, const val& v, std::size_t count, const std::string& what) {
    const int id = requireInt(v, what);
    if (id < kGroupBase && (id < 1 || static_cast<std::size_t>(id) > count)) {
        throw InputError(what + ": no sketch entity " + std::to_string(id) + " (1.." + std::to_string(count) + ")");
    }
    try {
        return b.entity(id).id;
    } catch (const std::exception& e) {
        throw InputError(what + ": " + e.what());
    }
}

std::vector<m::SketchEntityId> entityList(const Built& b, const val& v, std::size_t count, const std::string& what) {
    std::vector<m::SketchEntityId> out;
    for (const val& e : arrayItems(v, what)) out.push_back(entityArg(b, e, count, what + "[]"));
    if (out.empty()) throw InputError(what + " must not be empty");
    return out;
}

m::Point2 xyArg(const val& v, const std::string& what) {
    const std::vector<val> xy = arrayItems(v, what);
    if (xy.size() != 2 || !xy[0].isNumber() || !xy[1].isNumber()) throw InputError(what + " must be [x, y]");
    return {xy[0].as<double>(), xy[1].as<double>()};
}

// Entity numbers of the data (not of groups) for the tools that work on the data itself.
std::vector<m::SketchEntityId> dataEntityList(const val& v, std::size_t count, const std::string& what) {
    std::vector<m::SketchEntityId> out;
    for (const val& e : arrayItems(v, what)) {
        const int id = requireInt(e, what + "[]");
        if (id < 1 || static_cast<std::size_t>(id) > count) throw InputError(what + "[]: no sketch entity " + std::to_string(id));
        out.push_back(static_cast<m::SketchEntityId>(id));
    }
    return out;
}

val kindsJs(const m::AutoConstrainResult& r) {
    val kinds = val::array();
    for (const auto& [name, n] : r.kinds) {
        val o = val::object();
        o.set("kind", name);
        o.set("count", n);
        kinds.call<void>("push", o);
    }
    return kinds;
}

// Geometry the split and stretch tools cannot carry: texts, blocks, derived curves, projected model edges,
// curves of groups, conics and parabolas (defined by construction points) and splines through points (their
// hidden poles follow the interpolation). `e` is the solver entity; `what` names the argument.
void requireShapeEditable(const Built& b, const m::SketchData& data, m::SketchEntityId e, const std::string& tool,
                          const std::string& what) {
    for (const auto& [gid, ge] : b.groupEntity) {
        if (ge == e) {
            throw InputError(what + ": a curve of a block, text or derived curve cannot be edited by '" + tool + "' on its own");
        }
    }
    for (std::size_t g = 0; g < data.geometry.size(); ++g) {
        if (b.geometryEntity[g] != e) continue;
        const m::SketchGeometryDef& def = data.geometry[g];
        using GT = m::SketchGeometryType;
        if (def.projection >= 0) throw InputError(what + ": a projected model edge follows the model and cannot be edited by '" + tool + "'");
        if (def.type == GT::Text || def.type == GT::BlockInstance || def.type == GT::Derived) {
            throw InputError(what + ": texts, block instances and derived curves cannot be edited by '" + tool + "'");
        }
        if (def.type == GT::Conic || def.type == GT::Parabola) {
            throw InputError(what + ": a conic or a parabola is defined by its construction points and cannot be edited by '" + tool + "' yet");
        }
        if (def.type == GT::InterpolatedSpline) {
            throw InputError(what + ": a spline through points cannot be edited by '" + tool + "' (its hidden poles follow the interpolation); trim it or edit its points");
        }
    }
}

val docSketchEdit(std::uint32_t handle, val featureId, val sketch, val tool) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        const m::FeatureInfo f = sketchFeature(doc, featureId);
        const m::SketchData data = sketchFromJs(sketch);
        if (!isObject(tool)) throw InputError("tool must be an object {name, ...}");
        const std::string name = requireString(tool["name"], "tool.name");
        Built b = build(doc, f, data);
        const s2::Report report = solve(b, std::nullopt);
        if (!report.converged || !report.conflicting.empty()) {
            return failure("InvalidInput", "the sketch must be solved without conflicts before '" + name + "' (status " +
                                               report.status + ")");
        }
        const std::size_t ng = data.geometry.size();
        const bool constrain = !present(tool["constrain"]) || optionalBool(tool, "constrain", true, "tool");

        // Tools that edit the sketch data itself (blocks): no round trip through the solver system.
        if (name == "make-block" || name == "insert-block" || name == "explode-block") {
            k::Result<m::BlockEditResult> br = k::Result<m::BlockEditResult>::failure(k::ErrorCode::InvalidInput, "");
            if (name == "make-block") {
                std::optional<m::Point2> origin;
                if (present(tool["origin"])) origin = xyArg(tool["origin"], "tool.origin");
                br = m::makeSketchBlock(data, b, dataEntityList(tool["entities"], ng, "tool.entities"),
                                        requireString(tool["blockName"], "tool.blockName"), origin);
            } else if (name == "insert-block") {
                br = m::insertSketchBlock(data, requireInt(tool["block"], "tool.block"), xyArg(tool["at"], "tool.at"),
                                          present(tool["angle"]) ? numberArg(tool, "angle") : 0.0,
                                          present(tool["scale"]) ? numberArg(tool, "scale") : 1.0);
            } else {
                const int e = requireInt(tool["entity"], "tool.entity");
                if (e < 1 || static_cast<std::size_t>(e) > ng) throw InputError("tool.entity: no sketch entity " + std::to_string(e));
                br = m::explodeSketchBlock(data, b, static_cast<m::SketchEntityId>(e));
            }
            if (!br) return failure(br.error());
            const m::BlockEditResult& res = br.value();
            val o = val::object();
            o.set("sketch", toJs(res.data));
            val created = val::array(), points = val::array();
            if (name == "explode-block") {
                for (auto e : res.created) created.call<void>("push", static_cast<double>(e));
                for (int p : res.points) points.call<void>("push", p);
            } else {
                created.call<void>("push", static_cast<double>(res.entity));
                points.call<void>("push", res.originPoint);
            }
            o.set("created", created);
            o.set("modified", val::array());
            o.set("removed", val::array());
            o.set("points", points);
            o.set("constraints", val::array());
            o.set("block", res.block);
            o.set("droppedConstraints", res.droppedConstraints);
            return success(o);
        }

        // Curve by an equation: samples the curve into fixed points and one spline through them (data-level tool).
        if (name == "equation-curve") {
            m::EquationCurveInput in;
            const std::string mode = requireString(tool["mode"], "tool.mode");
            if (mode == "cartesian") {
                in.mode = m::EquationMode::Cartesian;
                in.y = requireString(tool["y"], "tool.y");
            } else if (mode == "parametric") {
                in.mode = m::EquationMode::Parametric;
                in.x = requireString(tool["x"], "tool.x");
                in.y = requireString(tool["y"], "tool.y");
            } else if (mode == "polar") {
                in.mode = m::EquationMode::Polar;
                in.r = requireString(tool["r"], "tool.r");
            } else {
                throw InputError("tool.mode must be 'cartesian', 'parametric' or 'polar'");
            }
            // The limits are numbers or expressions of the document variables (evaluated once).
            auto limit = [&](const char* field) {
                const val v = tool[field];
                if (v.isString()) return evaluate(doc, v.as<std::string>(), std::string("tool.") + field);
                return numberArg(tool, field);
            };
            in.t0 = limit("t0");
            in.t1 = limit("t1");
            if (present(tool["tolerance"])) in.tolerance = numberArg(tool, "tolerance");
            if (present(tool["segments"])) in.segments = requireInt(tool["segments"], "tool.segments");
            in.closed = optionalBool(tool, "closed", false, "tool");
            in.linkVariables = optionalBool(tool, "link", true, "tool");
            for (const auto& [vname, expr] : doc.variables()) {
                auto v = doc.variableValue(vname);
                if (v) in.variables[vname] = v.value();
            }
            auto er = m::addEquationCurve(data, in);
            if (!er) return failure(er.error());
            const m::SketchEquationResult& res = er.value();
            val o = val::object();
            o.set("sketch", toJs(res.data));
            val created = val::array(), points = val::array();
            created.call<void>("push", static_cast<double>(res.curve));
            if (res.closingLine != 0) created.call<void>("push", static_cast<double>(res.closingLine));
            for (int p : res.points) points.call<void>("push", p);
            o.set("created", created);
            o.set("modified", val::array());
            o.set("removed", val::array());
            o.set("points", points);
            o.set("constraints", val::array());
            val eq = val::object();
            eq.set("mode", std::string(m::toString(in.mode)));
            eq.set("segments", res.sample.segments);
            eq.set("deviation", res.sample.deviation);
            eq.set("length", res.sample.length);
            eq.set("closed", res.sample.closedByCurve ? std::string("curve") : res.closingLine != 0 ? std::string("line") : std::string("none"));
            eq.set("linked", res.sample.linked);
            val used = val::array();
            for (const std::string& v : res.sample.variablesUsed) used.call<void>("push", v);
            eq.set("variables", used);
            o.set("equation", eq);
            return success(o);
        }

        m::BoundSketch& bs = b.bs;
        // Points and entities the automatic tools leave alone: poles of splines through points,
        // points and curves of blocks and derived curves.
        std::set<s2::Id> excludePoints(b.hiddenPoints.begin(), b.hiddenPoints.end());
        for (const auto& [id, p] : b.groupPoint) excludePoints.insert(p);
        std::set<m::SketchEntityId> excludeEntities;
        for (const auto& [id, e] : b.groupEntity) excludeEntities.insert(e);
        for (const auto& ip : b.interpolations) excludeEntities.insert(ip.entity);

        k::Result<m::SketchEditResult> r = k::Result<m::SketchEditResult>::failure(k::ErrorCode::InvalidInput, "");
        std::optional<m::AutoConstrainResult> autoResult;
        std::optional<m::SketchRepairResult> repairResult;
        TransformInfo transform;
        if (name == "trim" || name == "extend") {
            const auto e = entityArg(b, tool["entity"], ng, "tool.entity");
            const m::Point2 pick = xyArg(tool["pick"], "tool.pick");
            r = name == "trim" ? m::trimEntity(bs, e, pick) : m::extendEntity(bs, e, pick);
        } else if (name == "offset") {
            m::OffsetOptions o;
            o.distance = numberArg(tool, "distance");
            o.constrain = constrain;
            o.bothSides = optionalBool(tool, "bothSides", false, "tool");
            if (present(tool["corners"])) {
                const std::string corners = requireString(tool["corners"], "tool.corners");
                if (corners == "round") o.corners = m::OffsetCorners::Round;
                else if (corners != "extend") throw InputError("tool.corners must be 'extend' or 'round'");
            }
            r = m::offsetChain(bs, entityList(b, tool["chain"], ng, "tool.chain"), o);
        } else if (name == "mirror") {
            r = m::mirrorEntities(bs, entityList(b, tool["entities"], ng, "tool.entities"),
                                  entityArg(b, tool["axis"], ng, "tool.axis"), constrain);
        } else if (name == "linear-pattern") {
            r = m::linearPattern(bs, entityList(b, tool["entities"], ng, "tool.entities"), xyArg(tool["step"], "tool.step"),
                                 requireInt(tool["count"], "tool.count"), constrain);
        } else if (name == "circular-pattern") {
            const int c = requireInt(tool["center"], "tool.center");
            if (c < 0 || static_cast<std::size_t>(c) >= data.points.size()) throw InputError("tool.center: no sketch point " + std::to_string(c));
            r = m::circularPattern(bs, entityList(b, tool["entities"], ng, "tool.entities"), c,
                                   requireInt(tool["count"], "tool.count"), numberArg(tool, "angle"), constrain);
        } else if (name == "fillet") {
            r = m::filletCorner(bs, entityArg(b, tool["a"], ng, "tool.a"), entityArg(b, tool["b"], ng, "tool.b"),
                                numberArg(tool, "radius"));
        } else if (name == "chamfer") {
            r = m::chamferCorner(bs, entityArg(b, tool["a"], ng, "tool.a"), entityArg(b, tool["b"], ng, "tool.b"),
                                 numberArg(tool, "d1"), numberArg(tool, "d2"));
        } else if (name == "polygon") {
            m::PolygonOptions po;
            po.sides = requireInt(tool["sides"], "tool.sides");
            po.center = xyArg(tool["center"], "tool.center");
            po.radius = numberArg(tool, "radius");
            if (present(tool["rotation"])) po.rotationDegrees = numberArg(tool, "rotation");
            if (present(tool["kind"])) {
                const std::string kind = requireString(tool["kind"], "tool.kind");
                if (kind == "circumscribed") po.kind = m::PolygonKind::Circumscribed;
                else if (kind != "inscribed") throw InputError("tool.kind must be 'inscribed' or 'circumscribed'");
            }
            po.constrain = constrain;
            r = m::addPolygon(bs, po);
        } else if (name == "move" || name == "copy" || name == "rotate" || name == "scale") {
            m::TransformOptions to;
            const bool isCopy = name == "copy" || optionalBool(tool, "copy", false, "tool");
            to.copy = isCopy;
            if (name == "move" || name == "copy") {
                to.mode = m::TransformMode::Translate;
                to.vector = xyArg(tool["vector"], "tool.vector");
            } else if (name == "rotate") {
                to.mode = m::TransformMode::Rotate;
                to.center = xyArg(tool["center"], "tool.center");
                to.angleDegrees = numberArg(tool, "angle");
            } else {
                to.mode = m::TransformMode::Scale;
                to.center = xyArg(tool["center"], "tool.center");
                to.factor = numberArg(tool, "factor");
            }
            if (present(tool["count"])) to.copies = requireInt(tool["count"], "tool.count");
            to.keepRelations = optionalBool(tool, "keepRelations", !isCopy, "tool");
            const auto list = entityList(b, tool["entities"], ng, "tool.entities");
            // Entities whose geometry the transformation cannot carry: texts, blocks, derived curves,
            // projected edges, curves of groups, and everything built by formulas on hidden poles.
            std::set<m::SketchEntityId> groupCurves;
            for (const auto& [gid, ge] : b.groupEntity) groupCurves.insert(ge);
            for (m::SketchEntityId e : list) {
                if (groupCurves.count(e)) {
                    throw InputError("tool.entities: a curve of a block, text or derived curve cannot be transformed on its own; transform the whole group");
                }
                for (std::size_t g = 0; g < ng; ++g) {
                    if (b.geometryEntity[g] != e) continue;
                    const m::SketchGeometryDef& def = data.geometry[g];
                    using GT = m::SketchGeometryType;
                    if (def.projection >= 0) throw InputError("tool.entities: a projected model edge follows the model and cannot be transformed");
                    if (def.type == GT::Text || def.type == GT::BlockInstance || def.type == GT::Derived) {
                        throw InputError("tool.entities: texts, block instances and derived curves cannot be transformed");
                    }
                    if (def.type == GT::Conic || def.type == GT::Parabola) {
                        throw InputError("tool.entities: a conic or a parabola is defined by its construction points and cannot be transformed yet");
                    }
                    if (def.type == GT::InterpolatedSpline && (to.mode != m::TransformMode::Translate || to.copy)) {
                        throw InputError("tool.entities: a spline through points can only be moved (its tangent directions and hidden poles are not transformed)");
                    }
                }
            }
            // Points drawn on their own move with the entities (the whole-sketch modification); not in a copy.
            if (present(tool["points"])) {
                if (to.copy) throw InputError("tool.points: points move with the entities only in place, not in a copy");
                for (const val& item : arrayItems(tool["points"], "tool.points")) {
                    const int p = requireInt(item, "tool.points[]");
                    if (p < 0 || static_cast<std::size_t>(p) >= data.points.size()) throw InputError("tool.points[]: no sketch point " + std::to_string(p));
                    if (excludePoints.count(p)) throw InputError("tool.points[]: a point of a block, derived curve or spline through points cannot be transformed on its own");
                    to.extraPoints.push_back(p);
                }
            }
            for (const auto& ip : b.interpolations) {
                if (std::find(list.begin(), list.end(), ip.entity) != list.end()) {
                    to.extraPoints.insert(to.extraPoints.end(), ip.through.begin(), ip.through.end());
                }
            }
            r = m::transformEntities(bs, list, to);
            if (r && !to.copy) {
                for (s2::Id p : r.value().moved) transform.movedPoints.insert(p);
                for (const auto& vc : r.value().valueChanges) transform.valueChanges[vc.constraint] = vc;
                // The relations that stay tie the moved entities to the rest of the sketch: solve again.
                const s2::Report after = solve(b, std::nullopt);
                if (!after.converged || !after.conflicting.empty()) {
                    return failure("InvalidInput", "after '" + name + "' the remaining constraints conflict (status " + after.status + "): transform without relations");
                }
            }
        } else if (name == "split") {
            const auto e = entityArg(b, tool["entity"], ng, "tool.entity");
            requireShapeEditable(b, data, e, name, "tool.entity");
            std::vector<m::Point2> picks;
            for (const val& pick : arrayItems(tool["picks"], "tool.picks")) picks.push_back(xyArg(pick, "tool.picks[]"));
            r = m::splitEntity(bs, e, picks, optionalBool(tool, "dimension", false, "tool"));
        } else if (name == "stretch") {
            std::vector<s2::Id> pts;
            std::set<s2::Id> selected;
            for (const val& v : arrayItems(tool["points"], "tool.points")) {
                const int p = requireInt(v, "tool.points[]");
                if (p < 0 || static_cast<std::size_t>(p) >= data.points.size()) throw InputError("tool.points[]: no sketch point " + std::to_string(p));
                if (selected.insert(p).second) pts.push_back(p);
            }
            if (pts.empty()) throw InputError("tool.points must not be empty");
            for (const auto& ip : b.interpolations) {
                for (s2::Id p : ip.through) {
                    if (selected.count(p)) throw InputError("tool.points: a point of a spline through points cannot be stretched; move the spline or edit the point itself");
                }
            }
            std::set<m::SketchEntityId> used;
            for (s2::Id p : pts) {
                for (const s2::Geo& g : bs.sketch().curves_using(p)) {
                    if (auto e = bs.entityOf(g)) used.insert(*e);
                }
            }
            for (m::SketchEntityId e : used) requireShapeEditable(b, data, e, name, "tool.points");
            const m::Point2 vector = xyArg(tool["vector"], "tool.vector");
            const bool keepRelations = optionalBool(tool, "keepRelations", true, "tool");
            r = m::stretchPoints(bs, pts, vector, keepRelations);
            if (r) {
                for (s2::Id p : r.value().moved) transform.movedPoints.insert(p);
                for (const auto& vc : r.value().valueChanges) transform.valueChanges[vc.constraint] = vc;
                // The relations that stay tie the stretched part to the rest of the sketch: solve again.
                const s2::Report after = solve(b, std::nullopt);
                if (!after.converged || !after.conflicting.empty()) {
                    return failure("InvalidInput", "after '" + name + "' the remaining constraints conflict (status " + after.status + "): stretch without relations");
                }
            }
        } else if (name == "merge-points") {
            // Two sketch points become one: a coincident constraint, the second point first moves onto the first.
            const auto items = arrayItems(tool["points"], "tool.points");
            if (items.size() != 2) throw InputError("tool.points must hold exactly two point indices");
            s2::Id ids[2];
            for (int i = 0; i < 2; ++i) {
                const int p = requireInt(items[i], "tool.points[]");
                if (p < 0 || static_cast<std::size_t>(p) >= data.points.size()) throw InputError("tool.points[]: no sketch point " + std::to_string(p));
                if (excludePoints.count(p)) throw InputError("tool.points[]: a point of a block, derived curve or spline through points cannot be merged");
                ids[i] = p;
            }
            for (s2::Id p : ids) {
                for (const s2::Geo& g : bs.sketch().curves_using(p)) {
                    if (auto e = bs.entityOf(g)) requireShapeEditable(b, data, *e, name, "tool.points");
                }
            }
            r = m::mergePoints(bs, ids[0], ids[1]);
            if (r) {
                for (s2::Id p : r.value().moved) transform.movedPoints.insert(p);
                // The moved point drags its curves: the remaining constraints must still agree.
                const s2::Report after = solve(b, std::nullopt);
                if (!after.converged || !after.conflicting.empty()) {
                    return failure("InvalidInput", "after '" + name + "' the remaining constraints conflict (status " + after.status + "): remove the constraint that holds the points apart first");
                }
            }
        } else if (name == "repair-sketch") {
            // Degenerate curves, exact duplicates and small gaps; the curves the tool cannot carry stay untouched.
            m::RepairOptions ro;
            if (present(tool["tolerance"])) ro.tolerance = numberArg(tool, "tolerance");
            ro.dropDegenerate = optionalBool(tool, "dropDegenerate", true, "tool");
            ro.mergeDuplicates = optionalBool(tool, "mergeDuplicates", true, "tool");
            ro.closeGaps = optionalBool(tool, "closeGaps", true, "tool");
            ro.protectedEntities = excludeEntities;
            ro.protectedPoints = excludePoints;
            for (std::size_t g = 0; g < ng; ++g) {
                const m::SketchGeometryDef& def = data.geometry[g];
                using GT = m::SketchGeometryType;
                const bool carried = def.projection >= 0 || def.type == GT::Conic || def.type == GT::Parabola || def.type == GT::InterpolatedSpline;
                if (carried && b.geometryEntity[g] != 0) ro.protectedEntities.insert(b.geometryEntity[g]);
            }
            auto rr = m::repairSketch(bs, ro);
            if (!rr) return failure(rr.error());
            repairResult = rr.value();
            r = static_cast<m::SketchEditResult>(rr.value());
            for (s2::Id p : r.value().moved) transform.movedPoints.insert(p);
            const s2::Report after = solve(b, std::nullopt);
            if (!after.converged || !after.conflicting.empty()) {
                return failure("InvalidInput", "after '" + name + "' the remaining constraints conflict (status " + after.status +
                                                       "): turn the closing of gaps off or remove the constraint that holds the ends apart");
            }
        } else if (name == "auto-constrain" || name == "auto-dimension") {
            k::Result<m::AutoConstrainResult> ar = k::Result<m::AutoConstrainResult>::failure(k::ErrorCode::InvalidInput, "");
            if (name == "auto-constrain") {
                m::AutoConstrainOptions ao;
                ao.exclude = excludePoints;
                ao.excludeEntities = excludeEntities;
                if (present(tool["tolerance"])) ao.distanceTolerance = numberArg(tool, "tolerance");
                if (present(tool["angle"])) ao.angleToleranceDegrees = numberArg(tool, "angle");
                ar = m::autoConstrain(bs, ao);
            } else {
                m::AutoDimensionOptions ao;
                ao.exclude = excludePoints;
                ao.excludeEntities = excludeEntities;
                if (present(tool["max"])) ao.maxDimensions = requireInt(tool["max"], "tool.max");
                ar = m::autoDimension(bs, ao);
            }
            if (!ar) return failure(ar.error());
            autoResult = ar.value();
            r = static_cast<m::SketchEditResult>(ar.value());
        } else {
            throw InputError("unknown tool '" + name +
                             "' (trim, extend, split, offset, mirror, linear-pattern, circular-pattern, fillet, chamfer, polygon, "
                             "move, copy, rotate, scale, stretch, merge-points, repair-sketch, equation-curve, auto-constrain, auto-dimension, make-block, insert-block, explode-block)");
        }
        if (!r) return failure(r.error());
        Converted c;
        try {
            c = toData(b, data, &transform);
        } catch (const std::logic_error& e) {
            return failure("InvalidInput", std::string("the result of '") + name + "' cannot be stored in the sketch: " + e.what());
        }
        const m::SketchEditResult& res = r.value();
        auto ids = [&](const std::vector<m::SketchEntityId>& list) {
            val a = val::array();
            for (auto e : list) {
                auto it = c.entityMap.find(e);
                if (it != c.entityMap.end()) a.call<void>("push", it->second);
            }
            return a;
        };
        val o = val::object();
        o.set("sketch", toJs(c.data));
        o.set("created", ids(res.created));
        o.set("modified", ids(res.modified));
        // Removed entities are reported by their number in the input data.
        val removed = val::array();
        for (auto e : res.removed) {
            auto it = b.dataEntity.find(e);
            removed.call<void>("push", static_cast<double>(it != b.dataEntity.end() ? it->second : e));
        }
        o.set("removed", removed);
        val pts = val::array();
        for (auto p : res.points) {
            if (static_cast<std::size_t>(p) < c.pointMap.size() && c.pointMap[p] >= 0) pts.call<void>("push", c.pointMap[p]);
        }
        o.set("points", pts);
        val cons = val::array();
        for (auto t : res.constraints) {
            auto it = c.constraintMap.find(t);
            if (it != c.constraintMap.end()) cons.call<void>("push", it->second);
        }
        o.set("constraints", cons);
        if (res.dimension != 0) {
            auto it = c.constraintMap.find(res.dimension);
            if (it != c.constraintMap.end()) o.set("dimension", it->second);
        }
        if (name == "move" || name == "copy" || name == "rotate" || name == "scale" || name == "stretch" || name == "repair-sketch") {
            o.set("droppedConstraints", static_cast<int>(res.dropped.size()));
        }
        if (repairResult) {
            val rep = val::object();
            rep.set("degenerate", repairResult->degenerate);
            rep.set("merged", repairResult->merged);
            rep.set("closed", repairResult->closed);
            rep.set("tolerance", repairResult->tolerance);
            val remaining = val::array();
            for (const m::ProfileIssue& issue : repairResult->remaining) {
                val item = val::object();
                item.set("kind", std::string(m::toString(issue.kind)));
                item.set("entities", ids(issue.entities));
                item.set("x", issue.location.x);
                item.set("y", issue.location.y);
                remaining.call<void>("push", item);
            }
            rep.set("remaining", remaining);
            val notes = val::array();
            for (const std::string& note : repairResult->notes) notes.call<void>("push", note);
            rep.set("notes", notes);
            o.set("repair", rep);
        }
        if (autoResult) {
            o.set("dof", autoResult->dof);
            o.set("definition", autoResult->definition);
            o.set("kinds", kindsJs(*autoResult));
        }
        return success(o);
    });
}

// ------------------------------------------------------------------ projection of model edges

// Projects edges of the body the sketch is drawn on (target before:<feature>) onto the sketch
// plane: every edge, and every edge of every face, of `elements` [{kind: 'edge' | 'face', index}]
// becomes a reference of the node's "projected" slot (an edge already there is reused) and a
// sketch curve pinned at its projection (projectedDefinition), so it follows the model at every
// rebuild. Edges that project to a point are skipped (`skipped`). The node's references change
// at once (inside the caller's transaction); the sketch data is returned, not stored.
val docSketchProject(std::uint32_t handle, val featureId, val sketch, val elements, val options) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        const m::FeatureInfo f = sketchFeature(doc, featureId);
        m::SketchData data = sketchFromJs(sketch);
        const bool construction = present(options) && optionalBool(options, "construction", false, "options");
        const m::NamedShape shape = targetShape(doc, val("before:" + f.id));
        const m::SketchPlacement placement = placementOf(f);
        std::vector<std::size_t> edges;
        auto addEdge = [&](std::size_t i) {
            if (std::find(edges.begin(), edges.end(), i) == edges.end()) edges.push_back(i);
        };
        for (const val& e : arrayItems(elements, "elements")) {
            if (!isObject(e)) throw InputError("elements[] must be {kind, index}");
            const std::string kind = requireString(e["kind"], "elements[].kind");
            const int index = requireInt(e["index"], "elements[].index");
            const m::ElementKind k = kind == "edge" ? m::ElementKind::Edge : kind == "face" ? m::ElementKind::Face : m::ElementKind::Vertex;
            if (k == m::ElementKind::Vertex) throw InputError("elements[].kind must be 'edge' or 'face'");
            if (index < 0 || static_cast<std::size_t>(index) >= shape.count(k)) {
                throw InputError(kind + " index " + std::to_string(index) + " is out of range (body has " +
                                 std::to_string(shape.count(k)) + ")");
            }
            if (k == m::ElementKind::Edge) {
                addEdge(static_cast<std::size_t>(index));
            } else {
                for (TopExp_Explorer ex(shape.element(k, static_cast<std::size_t>(index)), TopAbs_EDGE); ex.More(); ex.Next()) {
                    if (auto i = shape.indexOf(m::ElementKind::Edge, ex.Current())) addEdge(*i);
                }
            }
        }
        if (edges.empty()) throw InputError("elements must name at least one edge or face");
        std::vector<m::TopoReference> refs;
        if (auto it = f.references.find("projected"); it != f.references.end()) refs = it->second;
        val created = val::array();
        val skipped = val::array();
        const std::size_t refsBefore = refs.size();
        for (std::size_t i : edges) {
            const TopoDS_Shape& edge = shape.element(m::ElementKind::Edge, i);
            auto pe = m::projectEdge(placement, TopoDS::Edge(edge));
            if (!pe) return failure(pe.error());
            if (!pe.value().curve) {
                skipped.call<void>("push", static_cast<double>(i));
                continue;
            }
            auto ref = m::makeReference(shape, edge);
            if (!ref) return failure(ref.error());
            int index = -1;
            for (std::size_t r = 0; r < refs.size(); ++r) {
                if (refs[r].name == ref.value().name && refs[r].kind == ref.value().kind) index = static_cast<int>(r);
            }
            if (index < 0) {
                index = static_cast<int>(refs.size());
                refs.push_back(ref.value());
            }
            data.geometry.push_back(m::projectedDefinition(data, *pe.value().curve, index, construction));
            created.call<void>("push", static_cast<double>(data.geometry.size()));
        }
        if (refs.size() != refsBefore) {
            if (auto st = doc.setReferences(f.id, "projected", refs); !st) return failure(st.error());
        }
        val o = val::object();
        o.set("sketch", toJs(data));
        o.set("created", created);
        o.set("skipped", skipped);
        o.set("references", static_cast<double>(refs.size()));
        return success(o);
    });
}

// ------------------------------------------------------------------ curves derived from the model

// Adds a Derived curve group (docs/modeling/SKETCH.md, "Эскиз уровня 2"): the silhouette of faces
// seen along the sketch normal, their section by the sketch plane, or the offset of a face's
// outer boundary. spec = {mode: 'silhouette' | 'section' | 'offset', faces: [index, ...] (faces of
// the body the sketch is drawn on, target before:<feature>), distance (offset: expression),
// construction}. The faces become references of the node's 'derived' slot (changed at once); the
// curves appear at the next rebuild of the node. Returns {sketch, created, references}.
val docSketchDerive(std::uint32_t handle, val featureId, val sketch, val spec) {
    return withDocument(handle, [&](m::PartDocument& doc) {
        const m::FeatureInfo f = sketchFeature(doc, featureId);
        m::SketchData data = sketchFromJs(sketch);
        if (!isObject(spec)) throw InputError("spec must be {mode, faces, ...}");
        const std::string mode = requireString(spec["mode"], "spec.mode");
        if (mode != "silhouette" && mode != "section" && mode != "offset") {
            throw InputError("spec.mode must be 'silhouette', 'section' or 'offset', is '" + mode + "'");
        }
        const m::NamedShape shape = targetShape(doc, val("before:" + f.id));
        std::vector<int> faces;
        for (const val& q : arrayItems(spec["faces"], "spec.faces")) {
            const int index = requireInt(q, "spec.faces[]");
            if (index < 0 || static_cast<std::size_t>(index) >= shape.count(m::ElementKind::Face)) {
                throw InputError("face index " + std::to_string(index) + " is out of range (body has " +
                                 std::to_string(shape.count(m::ElementKind::Face)) + ")");
            }
            if (std::find(faces.begin(), faces.end(), index) == faces.end()) faces.push_back(index);
        }
        if (faces.empty()) throw InputError("spec.faces must name at least one face");
        if (mode == "offset" && faces.size() != 1) throw InputError("the offset of face edges takes one face, got " + std::to_string(faces.size()));
        std::vector<m::TopoReference> refs;
        if (auto it = f.references.find("derived"); it != f.references.end()) refs = it->second;
        const std::size_t before = refs.size();
        m::SketchGeometryDef def;
        def.type = m::SketchGeometryType::Derived;
        def.derive = mode;
        def.construction = !present(spec["construction"]) || optionalBool(spec, "construction", true, "spec");
        if (present(spec["distance"])) def.distance = expression(spec["distance"], "spec.distance");
        if (mode == "offset" && def.distance == "0") throw InputError("spec.distance: the offset distance must not be zero");
        for (int index : faces) {
            auto ref = m::makeReference(shape, shape.element(m::ElementKind::Face, static_cast<std::size_t>(index)));
            if (!ref) return failure(ref.error());
            int slot = -1;
            for (std::size_t r = 0; r < refs.size(); ++r) {
                if (refs[r].name == ref.value().name && refs[r].kind == ref.value().kind) slot = static_cast<int>(r);
            }
            if (slot < 0) {
                slot = static_cast<int>(refs.size());
                refs.push_back(ref.value());
            }
            def.sources.push_back(slot);
        }
        if (refs.size() != before) {
            if (auto st = doc.setReferences(f.id, "derived", refs); !st) return failure(st.error());
        }
        data.geometry.push_back(std::move(def));
        val created = val::array();
        created.call<void>("push", static_cast<double>(data.geometry.size()));
        val o = val::object();
        o.set("sketch", toJs(data));
        o.set("created", created);
        o.set("references", static_cast<double>(refs.size()));
        return success(o);
    });
}

}  // namespace

}  // namespace bendcore::wasm_modeling

EMSCRIPTEN_BINDINGS(bendcore_sketch_editor) {
    emscripten::function("docSketchSolve", &bendcore::wasm_modeling::docSketchSolve);
    emscripten::function("docSketchEdit", &bendcore::wasm_modeling::docSketchEdit);
    emscripten::function("docSketchProject", &bendcore::wasm_modeling::docSketchProject);
    emscripten::function("docSketchDerive", &bendcore::wasm_modeling::docSketchDerive);
}
