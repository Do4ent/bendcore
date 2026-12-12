// Вид «Развёртка» листовой детали: ориентация, линии сгиба, выноски номеров, таблица гибов
// (docs/drawing/SHEET_METAL_VIEWS.md).

#include <bendcore/drawing_v2/sheet_metal_drawing.hpp>

#include <bendcore/drawing_v2/annotation_style.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace bendcore::drawing_v2::annotations {

namespace {

using views::Vec3;

Vec3 toVec(const gp_Dir& d) { return {d.X(), d.Y(), d.Z()}; }
Vec3 toVec(const gp_Pnt& p) { return {p.X(), p.Y(), p.Z()}; }
Point2 add(Point2 a, Point2 b) { return {a.x + b.x, a.y + b.y}; }
Point2 sub(Point2 a, Point2 b) { return {a.x - b.x, a.y - b.y}; }
Point2 mul(double k, Point2 a) { return {k * a.x, k * a.y}; }
double norm(Point2 a) { return std::hypot(a.x, a.y); }

constexpr double kLeaderLength = 8.0;  // наклонная часть выноски, мм листа
constexpr double kDotRadius = 0.7;
constexpr double kLabelHeight = 3.5;

}  // namespace

Result<views::ViewFrame> flatPatternFrame(const modeling::FlatPattern& pattern, const FlatOrientation& o) {
    using R = Result<views::ViewFrame>;
    if (o.rotationDeg % 90 != 0)
        return R::failure(ErrorCode::InvalidInput, "flat pattern: rotation must be a multiple of 90 degrees");
    const Vec3 n = toVec(pattern.frame.Direction());
    const Vec3 x = toVec(pattern.frame.XDirection());
    const Vec3 toward = o.flip ? -1.0 * n : n;
    auto base = views::makeFrame(toward, x);
    if (!base) return base.error();
    // Поворот изображения против часовой стрелки на θ: правое направление кадра — cosθ·right − sinθ·up.
    const int k = ((o.rotationDeg % 360) + 360) % 360 / 90;
    const views::ViewFrame f0 = base.value();
    const Vec3 up = f0.up();
    static const double kCos[4] = {1, 0, -1, 0}, kSin[4] = {0, 1, 0, -1};
    const Vec3 right = kCos[k] * f0.right - kSin[k] * up;
    return views::makeFrame(toward, right);
}

std::vector<FlatBendLine> flatBendLines(const modeling::FlatPattern& pattern, const views::ViewFrame& frame, bool flip) {
    std::vector<FlatBendLine> out;
    for (std::size_t i = 0; i < pattern.bends.size(); ++i) {
        const modeling::BendLine& b = pattern.bends[i];
        FlatBendLine l;
        l.number = int(i) + 1;
        l.id = b.id;
        l.a = frame.project(toVec(b.start));
        l.b = frame.project(toVec(b.end));
        l.up = flip ? !b.up : b.up;
        l.angleDeg = b.angle * 180.0 / std::numbers::pi;
        l.innerRadius = b.innerRadius;
        l.kFactor = b.kFactor;
        l.allowance = b.allowance;
        l.deduction = b.deduction;
        l.length = b.length;
        out.push_back(std::move(l));
    }
    return out;
}

TableSpec bendTableSpec(const std::vector<FlatBendLine>& bends) {
    TableSpec t;
    t.caption = "Таблица гибов";
    t.header = {"№", "Направление", "Угол", "R, мм", "Длина, мм", "K", "Припуск, мм"};
    t.align = {HAlign::Center, HAlign::Center, HAlign::Center, HAlign::Center, HAlign::Center, HAlign::Center, HAlign::Center};
    for (const FlatBendLine& b : bends) {
        t.rows.push_back({std::to_string(b.number), b.up ? "Вверх" : "Вниз", formatAngle(b.angleDeg), formatNumber(b.innerRadius, 2),
                          formatNumber(b.length, 2), formatNumber(b.kFactor, 3), formatNumber(b.allowance, 2)});
    }
    return t;
}

std::string flatViewLabel(const std::string& scaleLabel, bool scaleDiffers) {
    return scaleDiffers ? "Развёртка (" + scaleLabel + ")" : "Развёртка";
}

Result<std::vector<BendLeaderGeometry>> renderBendLines(Drawing& drawing, const views::SheetView& view,
                                                        const std::vector<FlatBendLine>& bends, const views::RenderOptions& o,
                                                        const TextMetrics* font) {
    using R = Result<std::vector<BendLeaderGeometry>>;
    if (auto st = views::ensureViewLayers(drawing, o); !st) return st.error();
    if (auto st = ensureLayer(drawing, "BEND", 6); !st) return st.error();
    if (!(view.scale > 0) || !std::isfinite(view.scale)) return R::failure(ErrorCode::InvalidInput, "bend lines: scale must be positive");
    std::vector<BendLeaderGeometry> out;
    for (const FlatBendLine& b : bends) {
        const Point2 a = view.toSheet(b.a), e = view.toSheet(b.b);
        const double len = norm(sub(e, a));
        if (!(len > 1e-6)) return R::failure(ErrorCode::InvalidInput, "bend " + b.id + ": the bend line has no length");
        if (auto st = drawing.add(Entity{LineSeg{a, e}, "BEND", LineType::DashDotDot}); !st) return st.error();
        // Выноска: нечётные гибы — у начала линии, чётные — у конца; точка в 3 мм от края внутрь,
        // наклонная часть — под 45° к линии сгиба наружу (против часовой стрелки от направления
        // наружу), полка горизонтальна в сторону наклона, номер — над полкой.
        const bool atStart = b.number % 2 == 1;
        const Point2 end = atStart ? a : e, other = atStart ? e : a;
        const Point2 u = mul(1.0 / len, sub(end, other));
        const Point2 dot = sub(end, mul(std::min(3.0, 0.25 * len), u));
        const double c45 = std::cos(std::numbers::pi / 4), s45 = std::sin(std::numbers::pi / 4);
        const Point2 dir{c45 * u.x - s45 * u.y, s45 * u.x + c45 * u.y};
        BendLeaderGeometry g;
        g.dot = dot;
        g.elbow = add(dot, mul(kLeaderLength, dir));
        const std::string text = std::to_string(b.number);
        const double w = estimateTextWidth(text, kLabelHeight, font) + 2.0;
        const double sx = dir.x >= 0.0 ? 1.0 : -1.0;
        g.shelfEnd = {g.elbow.x + sx * w, g.elbow.y};
        g.label = {g.elbow.x + sx * w / 2.0, g.elbow.y + 1.0};
        if (auto st = drawing.add(Entity{LineSeg{g.dot, g.elbow}, o.thinLayer, LineType::SolidThin}); !st) return st.error();
        if (auto st = drawing.add(Entity{LineSeg{g.elbow, g.shelfEnd}, o.thinLayer, LineType::SolidThin}); !st) return st.error();
        SolidFill dotFill;
        for (int i = 0; i < 12; ++i) {
            const double t = 2.0 * std::numbers::pi * i / 12.0;
            dotFill.points.push_back({dot.x + kDotRadius * std::cos(t), dot.y + kDotRadius * std::sin(t)});
        }
        if (auto st = drawing.add(Entity{dotFill, o.thinLayer, LineType::SolidThin}); !st) return st.error();
        Text t;
        t.utf8 = text;
        t.height = kLabelHeight;
        t.hAlign = HAlign::Center;
        t.vAlign = VAlign::Baseline;
        t.position = g.label;
        if (auto st = drawing.add(Entity{t, o.symbolLayer, LineType::SolidThin}); !st) return st.error();
        out.push_back(g);
    }
    return out;
}

}  // namespace bendcore::drawing_v2::annotations
