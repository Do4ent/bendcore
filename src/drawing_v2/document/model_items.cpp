// Elements of a part document as items of a drawing: the driving dimensions of the sketches, the numeric
// parameters of the operations and the variables; the change of an item from the drawing.
// docs/drawing/ANNOTATIONS.md, "Элементы модели".

#include "model_items.hpp"

#include <bendcore/modeling/part_features.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <set>

namespace bendcore::drawing_v2::document {

namespace {

Error invalid(std::string message) { return Error{ErrorCode::InvalidInput, std::move(message)}; }

ModelItemPoint toPoint(const gp_Pnt& p) { return {p.X(), p.Y(), p.Z()}; }
ModelItemPoint toPoint(const gp_Dir& d) { return {d.X(), d.Y(), d.Z()}; }

std::string trimmed(const std::string& s) {
    std::size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

// A number in the shortest form that reads back exactly ("15", "12.5").
std::string numberText(double v) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.12g", v);
    return buf;
}

bool isIdentifier(const std::string& s) {
    if (s.empty() || !(std::isalpha(static_cast<unsigned char>(s[0])) || s[0] == '_')) return false;
    return std::all_of(s.begin(), s.end(), [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; });
}

struct ItemContext {
    const modeling::PartDocument& doc;
    std::vector<std::string> variableNames;
};

void fillExpression(ModelItem& item, const std::string& expression, const ItemContext& ctx) {
    item.expression = expression;
    item.variables = expressionVariables(expression, ctx.variableNames);
    const std::string t = trimmed(expression);
    if (isIdentifier(t) && std::find(ctx.variableNames.begin(), ctx.variableNames.end(), t) != ctx.variableNames.end()) item.variable = t;
}

std::optional<modeling::Point2> pointOf(const modeling::SketchResult& res, int index) {
    if (index < 0 || std::size_t(index) >= res.points.size()) return std::nullopt;
    return res.points[std::size_t(index)];
}

const modeling::SketchCurve* curveOf(const modeling::SketchResult& res, int entityId) {
    for (const auto& c : res.curves)
        if (int(c.id) == entityId) return &c;
    return nullptr;
}

void sketchItems(const modeling::FeatureInfo& info, const ItemContext& ctx, std::vector<ModelItem>& out) {
    if (!info.sketch || !info.sketchResult) return;
    const modeling::SketchData& sk = *info.sketch;
    const modeling::SketchResult& res = *info.sketchResult;
    const modeling::SketchPlacement& pl = res.placement;
    const auto world = [&](modeling::Point2 p) { return toPoint(pl.toWorld(p)); };
    const std::string title = info.label.empty() ? info.id : info.label;

    for (std::size_t k = 0; k < sk.constraints.size(); ++k) {
        const modeling::SketchConstraintDef& c = sk.constraints[k];
        if (c.driven || k >= res.constraintValues.size()) continue;
        const double value = res.constraintValues[k];
        if (!std::isfinite(value)) continue;
        ModelItem it;
        it.kind = ModelItemKind::SketchDimension;
        it.nodeId = info.id;
        it.key = "c" + std::to_string(k);
        it.id = "sketch:" + info.id + ":" + it.key;
        it.value = value;
        fillExpression(it, c.value, ctx);
        using T = modeling::SketchConstraintType;
        switch (c.type) {
            case T::Distance:
            case T::DistanceX:
            case T::DistanceY: {
                const auto a = pointOf(res, c.a), b = pointOf(res, c.b);
                if (!a || !b) continue;
                it.value = std::fabs(value);
                it.geometry = ModelItemGeometry::Points;
                it.points = {world(*a), world(*b)};
                it.axis = toPoint(pl.normal());
                it.matchInPlane = true;
                it.dimension = c.type == T::Distance ? annotations::DimensionType::Aligned
                               : c.type == T::DistanceX ? annotations::DimensionType::Horizontal
                                                         : annotations::DimensionType::Vertical;
                if (c.type != T::Distance) {
                    it.hasDirection = true;
                    it.direction = toPoint(c.type == T::DistanceX ? pl.xDirection() : pl.yDirection());
                }
                it.label = title + ": " + (c.type == T::Distance ? "distance " : c.type == T::DistanceX ? "distance X " : "distance Y ") +
                           numberText(it.value);
                break;
            }
            case T::Radius:
            case T::Diameter: {
                const modeling::SketchCurve* cv = curveOf(res, c.a);
                if (!cv) continue;
                gp_Pnt centre;
                double r = 0.0;
                bool full = false;
                if (const auto* ci = std::get_if<modeling::Circle2d>(&cv->geometry)) {
                    centre = pl.toWorld(ci->center);
                    r = ci->radius;
                    full = true;
                } else if (const auto* ar = std::get_if<modeling::CircularArc2d>(&cv->geometry)) {
                    centre = pl.toWorld(ar->center);
                    r = std::hypot(ar->start.x - ar->center.x, ar->start.y - ar->center.y);
                } else {
                    continue;
                }
                it.geometry = ModelItemGeometry::Circle;
                it.points = {toPoint(centre)};
                it.axis = toPoint(pl.normal());
                it.matchInPlane = true;
                it.radius = r;
                // A full circle is dimensioned by its diameter (GOST 2.307), whatever the constraint measures.
                const bool asDiameter = c.type == T::Diameter || full;
                it.dimension = asDiameter ? annotations::DimensionType::Diameter : annotations::DimensionType::Radius;
                if (c.type == T::Radius && full) {
                    it.scale = 2.0;
                    it.value = 2.0 * value;
                }
                it.label = title + (asDiameter ? ": diameter " : ": radius ") + numberText(it.value);
                break;
            }
            case T::Angle: {
                const modeling::SketchCurve* a = curveOf(res, c.a);
                const modeling::SketchCurve* b = curveOf(res, c.b);
                const auto* la = a ? std::get_if<modeling::LineSegment2d>(&a->geometry) : nullptr;
                const auto* lb = b ? std::get_if<modeling::LineSegment2d>(&b->geometry) : nullptr;
                if (!la || !lb) continue;
                it.geometry = ModelItemGeometry::Lines;
                it.points = {world(la->start), world(la->end), world(lb->start), world(lb->end)};
                it.dimension = annotations::DimensionType::Angle;
                it.label = title + ": angle " + numberText(value);
                break;
            }
            default: continue;
        }
        out.push_back(std::move(it));
    }

    // Coordinates of the fixed points: the position from the origin of the sketch.
    for (std::size_t i = 0; i < sk.points.size() && i < res.points.size(); ++i) {
        if (!sk.points[i].fixed) continue;
        for (int axis = 0; axis < 2; ++axis) {
            const std::string& expr = axis == 0 ? sk.points[i].x : sk.points[i].y;
            const double coord = axis == 0 ? res.points[i].x : res.points[i].y;
            if (!std::isfinite(coord)) continue;
            ModelItem it;
            it.kind = ModelItemKind::SketchDimension;
            it.nodeId = info.id;
            it.key = "p" + std::to_string(i) + (axis == 0 ? "x" : "y");
            it.id = "sketch:" + info.id + ":" + it.key;
            it.value = std::fabs(coord);
            it.scale = coord < 0.0 ? -1.0 : 1.0;
            fillExpression(it, expr, ctx);
            it.geometry = ModelItemGeometry::Points;
            it.points = {toPoint(pl.origin()), world(res.points[i])};
            it.axis = toPoint(pl.normal());
            it.matchInPlane = true;
            it.dimension = axis == 0 ? annotations::DimensionType::Horizontal : annotations::DimensionType::Vertical;
            it.hasDirection = true;
            it.direction = toPoint(axis == 0 ? pl.xDirection() : pl.yDirection());
            it.label = title + ": point " + std::to_string(i + 1) + (axis == 0 ? " X " : " Y ") + numberText(coord);
            out.push_back(std::move(it));
        }
    }
}

void featureItems(const modeling::FeatureInfo& info, const modeling::PartDocument& doc, const ItemContext& ctx,
                  std::vector<ModelItem>& out) {
    const std::string title = info.label.empty() ? info.id : info.label;
    for (const auto& [name, value] : info.values) {
        if (!std::isfinite(value)) continue;
        auto pit = info.parameters.find(name);
        if (pit == info.parameters.end()) continue;
        // A parameter left at 0 ("0") is not set (an offset, a draft angle): it is not a dimension to show.
        if (value == 0.0 && trimmed(pit->second) == "0") continue;
        ModelItem it;
        it.kind = ModelItemKind::FeatureParameter;
        it.nodeId = info.id;
        it.key = name;
        it.id = "feature:" + info.id + ":" + name;
        it.value = value;
        fillExpression(it, pit->second, ctx);
        it.label = title + ": " + name + " " + numberText(value);
        it.note = "unsupported-parameter";
        if (info.type == "Extrude" && name == "distance" && value > 0.0) {
            auto sk = doc.feature(info.links.count("sketch") ? info.links.at("sketch") : std::string());
            if (sk && sk.value().sketchResult) {
                const modeling::SketchResult& res = *sk.value().sketchResult;
                const modeling::SketchPlacement& pl = res.placement;
                it.geometry = ModelItemGeometry::Points;
                it.dimension = annotations::DimensionType::Aligned;
                it.note.clear();
                // Candidate pairs: a point of the sketch and the point a depth away along the normal, in both directions.
                const gp_Vec n(pl.normal());
                for (std::size_t i = 0; i < res.points.size() && i < 64; ++i) {
                    const gp_Pnt p = pl.toWorld(res.points[i]);
                    it.points.push_back(toPoint(p));
                    it.points.push_back(toPoint(p.Translated(n * value)));
                    it.points.push_back(toPoint(p));
                    it.points.push_back(toPoint(p.Translated(n * -value)));
                }
                it.direction = toPoint(pl.normal());
            }
        } else if (info.type == "Hole" && name == "diameter" && value > 0.0) {
            it.geometry = ModelItemGeometry::Circle;
            it.dimension = annotations::DimensionType::Diameter;
            it.radius = value / 2.0;
            it.feature = info.id;
            it.note.clear();
        } else if (info.type == "Fillet" && name == "radius" && value > 0.0) {
            it.geometry = ModelItemGeometry::Circle;
            it.dimension = annotations::DimensionType::Radius;
            it.radius = value;
            it.feature = info.id;
            it.note.clear();
        }
        out.push_back(std::move(it));
    }
}

}  // namespace

const char* toString(ModelItemKind kind) noexcept {
    switch (kind) {
        case ModelItemKind::SketchDimension: return "sketchDimension";
        case ModelItemKind::FeatureParameter: return "featureParameter";
        case ModelItemKind::Variable: return "variable";
    }
    return "variable";
}

std::vector<std::string> expressionVariables(const std::string& expression, const std::vector<std::string>& known) {
    std::vector<std::string> out;
    for (std::size_t i = 0; i < expression.size();) {
        const char c = expression[i];
        if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
            std::size_t j = i;
            while (j < expression.size() && (std::isalnum(static_cast<unsigned char>(expression[j])) || expression[j] == '_')) ++j;
            const std::string name = expression.substr(i, j - i);
            std::size_t k = j;
            while (k < expression.size() && std::isspace(static_cast<unsigned char>(expression[k]))) ++k;
            const bool called = k < expression.size() && expression[k] == '(';
            if (!called && std::find(known.begin(), known.end(), name) != known.end() &&
                std::find(out.begin(), out.end(), name) == out.end())
                out.push_back(name);
            i = j;
        } else if (std::isdigit(static_cast<unsigned char>(c)) || c == '.') {
            // A number (also 1e-3): skip it whole so that the exponent is not read as a name.
            std::size_t j = i;
            while (j < expression.size() && (std::isdigit(static_cast<unsigned char>(expression[j])) || expression[j] == '.')) ++j;
            if (j < expression.size() && (expression[j] == 'e' || expression[j] == 'E')) {
                std::size_t k = j + 1;
                if (k < expression.size() && (expression[k] == '+' || expression[k] == '-')) ++k;
                if (k < expression.size() && std::isdigit(static_cast<unsigned char>(expression[k]))) {
                    while (k < expression.size() && std::isdigit(static_cast<unsigned char>(expression[k]))) ++k;
                    j = k;
                }
            }
            i = j;
        } else {
            ++i;
        }
    }
    return out;
}

std::vector<ModelItem> partModelItems(const modeling::PartDocument& document) {
    ItemContext ctx{document, {}};
    const auto vars = document.variables();
    for (const auto& [name, expr] : vars) ctx.variableNames.push_back(name);
    std::vector<ModelItem> out;
    for (const std::string& id : document.featureIds()) {
        auto info = document.feature(id);
        if (!info || info.value().suppressed) continue;
        if (info.value().state != modeling::FeatureState::Ok && info.value().state != modeling::FeatureState::Warning) continue;
        if (info.value().type == "Sketch") sketchItems(info.value(), ctx, out);
        else featureItems(info.value(), document, ctx, out);
    }
    for (const auto& [name, expr] : vars) {
        auto v = document.variableValue(name);
        if (!v) continue;
        ModelItem it;
        it.kind = ModelItemKind::Variable;
        it.key = name;
        it.id = "variable:" + name;
        it.value = v.value();
        it.expression = expr;
        it.variables = expressionVariables(expr, ctx.variableNames);
        it.label = "variable " + name + " = " + numberText(v.value());
        it.note = "variable";
        out.push_back(std::move(it));
    }
    return out;
}

std::vector<ModelSnapshot::FeatureEntry> partFeatureEntries(const modeling::PartDocument& document) {
    std::vector<ModelSnapshot::FeatureEntry> out;
    for (const std::string& id : document.featureIds()) {
        auto info = document.feature(id);
        if (!info || info.value().suppressed) continue;
        ModelSnapshot::FeatureEntry e;
        e.id = id;
        e.type = info.value().type;
        e.label = info.value().label.empty() ? id : info.value().label;
        auto l = info.value().links.find("sketch");
        if (l != info.value().links.end()) e.sketch = l->second;
        out.push_back(std::move(e));
    }
    return out;
}

Status setModelItemValue(modeling::PartDocument& document, const ModelItem& item, const std::string& text) {
    const std::string t = trimmed(text);
    char* end = nullptr;
    const double shown = std::strtod(t.c_str(), &end);
    if (t.empty() || end == t.c_str() || *end != '\0' || !std::isfinite(shown))
        return invalid("model item '" + item.id + "': the value '" + text + "' is not a number");
    if (item.kind != ModelItemKind::Variable && !(std::fabs(item.scale) > 0.0))
        return invalid("model item '" + item.id + "': the scale of the item is zero");
    const double raw = item.kind == ModelItemKind::Variable ? shown : shown / item.scale;
    const std::string newText = numberText(raw);

    // Where the value lives: a variable (the item is one, or its expression is exactly one), or the expression itself.
    std::string variable = item.kind == ModelItemKind::Variable ? item.key : item.variable;
    if (!variable.empty()) {
        std::string previous;
        for (const auto& [n, e] : document.variables())
            if (n == variable) previous = e;
        if (previous.empty()) return invalid("model item '" + item.id + "': unknown variable '" + variable + "'");
        if (auto st = document.setVariable(variable, newText); !st) return st;
        const modeling::RebuildReport rep = document.rebuild();
        if (!rep.failed.empty()) {
            document.setVariable(variable, previous);
            document.rebuild();
            return Error{ErrorCode::OperationFailed, "variable " + variable + " = " + newText + ": the part does not rebuild (feature '" +
                                                         rep.failed.front() + "')"};
        }
        return okStatus();
    }
    if (!item.variables.empty()) {
        std::string names;
        for (const std::string& v : item.variables) names += (names.empty() ? "" : ", ") + v;
        return invalid("model item '" + item.id + "': the expression '" + item.expression + "' uses the variables " + names +
                       ": change a variable");
    }
    // A number in the expression: write it into the sketch or the parameter.
    std::string previous;
    modeling::SketchData sketchBefore;
    Status st = okStatus();
    if (item.kind == ModelItemKind::FeatureParameter) {
        auto info = document.feature(item.nodeId);
        if (!info) return info.error();
        previous = info.value().parameters.count(item.key) ? info.value().parameters.at(item.key) : std::string();
        st = document.setParameter(item.nodeId, item.key, newText);
    } else {
        auto info = document.feature(item.nodeId);
        if (!info) return info.error();
        if (!info.value().sketch) return invalid("model item '" + item.id + "': the node has no sketch");
        sketchBefore = *info.value().sketch;
        modeling::SketchData sk = sketchBefore;
        if (item.key.size() > 1 && item.key[0] == 'c') {
            const std::size_t k = std::size_t(std::strtoul(item.key.c_str() + 1, nullptr, 10));
            if (k >= sk.constraints.size()) return invalid("model item '" + item.id + "': no such constraint");
            sk.constraints[k].value = newText;
        } else if (item.key.size() > 2 && item.key[0] == 'p') {
            const std::size_t i = std::size_t(std::strtoul(item.key.c_str() + 1, nullptr, 10));
            if (i >= sk.points.size()) return invalid("model item '" + item.id + "': no such point");
            (item.key.back() == 'x' ? sk.points[i].x : sk.points[i].y) = newText;
        } else {
            return invalid("model item '" + item.id + "': unknown sketch key '" + item.key + "'");
        }
        st = document.setSketch(item.nodeId, std::move(sk));
    }
    if (!st) return st;
    const modeling::RebuildReport rep = document.rebuild();
    if (!rep.failed.empty()) {
        if (item.kind == ModelItemKind::FeatureParameter) document.setParameter(item.nodeId, item.key, previous);
        else document.setSketch(item.nodeId, sketchBefore);
        document.rebuild();
        return Error{ErrorCode::OperationFailed, "model item '" + item.id + "' = " + newText + ": the part does not rebuild (feature '" +
                                                     rep.failed.front() + "')"};
    }
    return okStatus();
}

}  // namespace bendcore::drawing_v2::document
