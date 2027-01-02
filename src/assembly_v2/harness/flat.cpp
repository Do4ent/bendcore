// Flat development of a harness (GOST 2.414): the branches in a plane with their true lengths, drawn on a
// sheet with the connection table and written as DXF and SVG (docs/assembly/HARNESS.md).

#include <bendcore/assembly_v2/harness.hpp>

#include <bendcore/drawing_v2/export.hpp>
#include <bendcore/drawing_v2/model.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <numbers>

namespace bendcore::assembly_v2::harness {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;
namespace dr = bendcore::drawing_v2;

FlatLayout flatten(const HarnessPlan& plan) {
    FlatLayout out;
    std::map<std::string, std::size_t> index;
    std::vector<std::vector<std::pair<std::size_t, int>>> next;  // (node, branch)
    auto node = [&](const std::string& name) {
        const auto [it, added] = index.try_emplace(name, out.nodes.size());
        if (added) {
            out.nodes.push_back({name});
            next.emplace_back();
        }
        return it->second;
    };
    for (std::size_t i = 0; i < plan.branches.size(); ++i) {
        const std::size_t a = node(plan.branches[i].from), b = node(plan.branches[i].to);
        next[a].push_back({b, static_cast<int>(i)});
        next[b].push_back({a, static_cast<int>(i)});
    }
    if (out.nodes.empty()) return out;
    for (std::size_t n = 0; n < out.nodes.size(); ++n) out.nodes[n].connector = next[n].size() == 1;
    // Longest distance from a node away from its parent, with the node where it ends.
    std::function<std::pair<double, std::size_t>(std::size_t, std::size_t)> reach = [&](std::size_t n, std::size_t from) {
        std::pair<double, std::size_t> best{0.0, n};
        for (const auto& [other, branch] : next[n]) {
            if (other == from) continue;
            auto r = reach(other, n);
            r.first += plan.branches[branch].trace.length;
            if (r.first > best.first) best = r;
        }
        return best;
    };
    const std::size_t none = out.nodes.size();
    const std::size_t start = reach(0, none).second;
    std::function<void(std::size_t, std::size_t, double)> place = [&](std::size_t n, std::size_t from, double heading) {
        std::vector<std::pair<double, std::pair<std::size_t, int>>> children;
        for (const auto& [other, branch] : next[n])
            if (other != from) children.push_back({reach(other, n).first + plan.branches[branch].trace.length, {other, branch}});
        std::stable_sort(children.begin(), children.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        static constexpr double turns[] = {0.0, 90.0, -90.0, 45.0, -45.0, 135.0, -135.0};
        for (std::size_t i = 0; i < children.size(); ++i) {
            const auto [other, branch] = children[i].second;
            const double direction = heading + turns[i % std::size(turns)];
            const double a = direction * std::numbers::pi / 180, length = plan.branches[branch].trace.length;
            out.nodes[other].x = out.nodes[n].x + length * std::cos(a);
            out.nodes[other].y = out.nodes[n].y + length * std::sin(a);
            out.branches.push_back({branch, n, other, length});
            place(other, n, direction);
        }
    };
    place(start, none, 0.0);
    return out;
}

Result<FlatDrawing> flatDrawing(const HarnessPlan& plan, const std::string& title) {
    const FlatLayout layout = flatten(plan);
    if (layout.nodes.empty()) return Error{ErrorCode::InvalidInput, "the harness has no branches"};
    double minX = 0, maxX = 0, minY = 0, maxY = 0;
    for (const FlatNode& n : layout.nodes) {
        minX = std::min(minX, n.x), maxX = std::max(maxX, n.x);
        minY = std::min(minY, n.y), maxY = std::max(maxY, n.y);
    }
    constexpr double margin = 30.0, row = 7.0;
    const double table = row * (static_cast<double>(plan.wires.size()) + 2);
    // The smallest scale of GOST 2.302 at which a sheet fits, on the smallest sheet for that scale.
    static constexpr double scales[] = {1, 2, 2.5, 4, 5, 10, 15, 20, 25, 40, 50, 75, 100, 200, 400, 500, 800, 1000};
    static constexpr std::pair<dr::GostFormat, const char*> formats[] = {
        {dr::GostFormat::A3, "А3"}, {dr::GostFormat::A2, "А2"}, {dr::GostFormat::A1, "А1"}};
    std::optional<dr::Sheet> sheet;
    FlatDrawing out;
    double k = 0;
    for (const double scale : scales) {
        for (const auto& [format, name] : formats) {
            const auto s = dr::gostSheet(format, 1, dr::Orientation::Landscape);
            if (!s) return s.error();
            if ((maxX - minX) / scale + 2 * margin <= s.value().widthMm &&
                (maxY - minY) / scale + 3 * margin + table <= s.value().heightMm) {
                sheet = s.value();
                out.format = name;
                break;
            }
        }
        if (sheet) {
            k = 1 / scale;
            out.scale = scale;
            break;
        }
    }
    if (!sheet) return Error{ErrorCode::Unsupported, "the harness and its table do not fit an A1 sheet"};
    auto created = dr::Drawing::create(*sheet);
    if (!created) return created.error();
    dr::Drawing d = std::move(created).value();
    std::optional<Error> failed;
    auto add = [&](dr::Geometry g, dr::LineType type) {
        if (const auto s = d.add({std::move(g), "0", type}); !s && !failed) failed = s.error();
    };
    auto text = [&](double x, double y, const std::string& s, double height = 3.5, dr::HAlign align = dr::HAlign::Center,
                    double rotation = 0) {
        dr::Text t;
        t.position = {x, y};
        t.utf8 = s;
        t.height = height;
        t.hAlign = align;
        t.rotationDeg = rotation;
        add(std::move(t), dr::LineType::SolidThin);
    };
    auto at = [&](std::size_t n) {
        return dr::Point2{margin + (layout.nodes[n].x - minX) * k, margin + table + margin + (layout.nodes[n].y - minY) * k};
    };
    char buf[96];
    for (const FlatBranch& b : layout.branches) {
        const dr::Point2 p = at(b.a), q = at(b.b);
        add(dr::LineSeg{p, q}, dr::LineType::SolidThick);
        double angle = std::atan2(q.y - p.y, q.x - p.x) * 180 / std::numbers::pi;
        if (angle > 90 + 1e-9) angle -= 180;
        if (angle <= -90 + 1e-9) angle += 180;
        const double nx = -std::sin(angle * std::numbers::pi / 180) * 2, ny = std::cos(angle * std::numbers::pi / 180) * 2;
        std::snprintf(buf, sizeof buf, "%.0f", b.length);
        text((p.x + q.x) / 2 + nx, (p.y + q.y) / 2 + ny, buf, 3.5, dr::HAlign::Center, angle);
        std::snprintf(buf, sizeof buf, "Ø%.1f", plan.branches[b.branch].diameter);
        text((p.x + q.x) / 2 - 2.5 * nx, (p.y + q.y) / 2 - 2.5 * ny, buf, 2.5, dr::HAlign::Center, angle);
    }
    for (std::size_t n = 0; n < layout.nodes.size(); ++n) {
        const dr::Point2 p = at(n);
        if (layout.nodes[n].connector) {
            add(dr::Polyline{{{p.x - 4, p.y - 4}, {p.x + 4, p.y - 4}, {p.x + 4, p.y + 4}, {p.x - 4, p.y + 4}}, true}, dr::LineType::SolidThick);
        } else {
            add(dr::Circle{p, 1.5}, dr::LineType::SolidThick);
        }
        text(p.x, p.y + 6, layout.nodes[n].name, 5.0);
    }
    // Connection table.
    static constexpr double widths[] = {25, 25, 25, 25, 30};
    const char* head[] = {"Провод", "Откуда", "Куда", "Сечение", "Длина, мм"};
    auto cells = [&](double y, const std::array<std::string, 5>& values) {
        double x = margin;
        for (std::size_t c = 0; c < 5; ++c) {
            text(x + widths[c] / 2, y + 2, values[c], 2.5);
            x += widths[c];
        }
    };
    const double top = margin + row * static_cast<double>(plan.wires.size() + 1);
    cells(top - row, {head[0], head[1], head[2], head[3], head[4]});
    for (std::size_t i = 0; i < plan.wires.size(); ++i) {
        const WirePlan& w = plan.wires[i];
        char section[32], length[32];
        std::snprintf(section, sizeof section, "%g", w.wire.section);
        std::snprintf(length, sizeof length, "%.0f", w.cut);
        cells(top - row * static_cast<double>(i + 2),
              {w.wire.name, w.wire.from.connector + ":" + w.wire.from.contact, w.wire.to.connector + ":" + w.wire.to.contact, section, length});
    }
    for (std::size_t i = 0; i <= plan.wires.size() + 1; ++i)
        add(dr::LineSeg{{margin, margin + row * i}, {margin + 130, margin + row * i}}, dr::LineType::SolidThin);
    double x = margin;
    for (std::size_t c = 0; c <= 5; ++c) {
        add(dr::LineSeg{{x, margin}, {x, top}}, dr::LineType::SolidThin);
        if (c < 5) x += widths[c];
    }
    std::snprintf(buf, sizeof buf, " (М 1:%g)", out.scale);
    text(margin, sheet->heightMm - 15, title + buf, 5.0, dr::HAlign::Left);
    if (failed) return *failed;
    auto dxf = dr::writeDxf(d);
    if (!dxf) return dxf.error();
    auto svg = dr::writeSvg(d);
    if (!svg) return svg.error();
    out.dxf = std::move(dxf).value();
    out.svg = std::move(svg).value();
    return out;
}

}  // namespace bendcore::assembly_v2::harness
