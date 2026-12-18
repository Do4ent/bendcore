// Text in the sketch: glyph outlines of a TrueType font as exact sketch curves
// (docs/modeling/TEXT_WRAP.md).

#include "sketch_internal.hpp"

#include <bendcore/modeling/sketch_text.hpp>

#include <Geom2dAdaptor_Curve.hxx>
#include <GCPnts_AbscissaPoint.hxx>
#include <gp_Pnt2d.hxx>
#include <gp_Vec2d.hxx>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <functional>
#include <mutex>
#include <numbers>

namespace bendcore::modeling {

namespace dv = ::bendcore::drawing_v2;

const char* toString(TextAlignH a) noexcept {
    switch (a) {
        case TextAlignH::Left: return "left";
        case TextAlignH::Center: return "center";
        case TextAlignH::Right: return "right";
    }
    return "left";
}

const char* toString(TextAlignV a) noexcept {
    switch (a) {
        case TextAlignV::Bottom: return "bottom";
        case TextAlignV::Middle: return "middle";
        case TextAlignV::Top: return "top";
    }
    return "bottom";
}

std::optional<TextAlignH> textAlignHFromString(std::string_view t) noexcept {
    if (t == "left") return TextAlignH::Left;
    if (t == "center") return TextAlignH::Center;
    if (t == "right") return TextAlignH::Right;
    return std::nullopt;
}

std::optional<TextAlignV> textAlignVFromString(std::string_view t) noexcept {
    if (t == "bottom") return TextAlignV::Bottom;
    if (t == "middle") return TextAlignV::Middle;
    if (t == "top") return TextAlignV::Top;
    return std::nullopt;
}

namespace {

using Pt = std::pair<double, double>;

// One curve of a glyph contour in font units: a straight segment (2 poles) or a run of quadratic
// arcs (2m + 1 poles, a B-spline of degree 2 with C0 joints).
struct RawCurve {
    bool line = false;
    std::vector<Pt> poles;
};

struct RawContour {
    std::vector<RawCurve> curves;
};

Pt mid(const Pt& a, const Pt& b) { return {(a.first + b.first) / 2, (a.second + b.second) / 2}; }

RawCurve splineOf(const std::vector<Pt>& poles) {
    RawCurve c;
    c.line = false;
    c.poles = poles;
    return c;
}

// The chain of curves of one glyph contour (closed). Consecutive quadratic arcs form one spline;
// a contour that is one spline only is split in two, so that every closed chain has two curves
// at least.
RawContour contourCurves(const dv::GlyphContour& contour) {
    RawContour out;
    const auto& P = contour.points;
    if (P.size() < 3) return out;
    struct GP {
        Pt p;
        bool on;
    };
    std::vector<GP> L;
    int first = -1;
    for (std::size_t i = 0; i < P.size(); ++i) {
        if (P[i].onCurve) {
            first = static_cast<int>(i);
            break;
        }
    }
    auto at = [&](std::size_t i) { return GP{{double(P[i].x), double(P[i].y)}, P[i].onCurve}; };
    if (first < 0) {
        L.push_back({mid(at(P.size() - 1).p, at(0).p), true});
        for (std::size_t i = 0; i < P.size(); ++i) L.push_back(at(i));
    } else {
        for (std::size_t i = 0; i < P.size(); ++i) L.push_back(at((static_cast<std::size_t>(first) + i) % P.size()));
    }
    std::vector<GP> N;
    for (std::size_t i = 0; i < L.size(); ++i) {
        N.push_back(L[i]);
        const GP& nx = L[(i + 1) % L.size()];
        if (!L[i].on && !nx.on) N.push_back({mid(L[i].p, nx.p), true});
    }
    // Segments: line (a, d) or quad (a, c, d).
    struct Seg {
        bool line;
        Pt a, c, d;
    };
    std::vector<Seg> segs;
    const std::size_t M = N.size();
    std::size_t idx = 0;
    while (idx < M) {
        const GP& a = N[idx];
        const GP& nx = N[(idx + 1) % M];
        if (nx.on) {
            if (a.p != nx.p) segs.push_back({true, a.p, a.p, nx.p});
            idx += 1;
        } else {
            const GP& d = N[(idx + 2) % M];
            if (!(a.p == nx.p && nx.p == d.p)) segs.push_back({false, a.p, nx.p, d.p});
            idx += 2;
        }
    }
    if (segs.size() < 2) return out;
    // Runs of quads; the chain is cyclic: start the walk after a line when there is one.
    std::size_t startAt = 0;
    bool anyLine = false;
    for (std::size_t i = 0; i < segs.size(); ++i) {
        if (segs[i].line) {
            anyLine = true;
            startAt = (i + 1) % segs.size();
            break;
        }
    }
    if (!anyLine) {
        // A closed run: split it at the middle (a single arc is cut by de Casteljau).
        std::vector<Seg> s = segs;
        if (s.size() == 1) return out;
        const std::size_t h = s.size() / 2;
        std::vector<Pt> a{s[0].a}, b{s[h].a};
        for (std::size_t i = 0; i < h; ++i) {
            a.push_back(s[i].c);
            a.push_back(s[i].d);
        }
        for (std::size_t i = h; i < s.size(); ++i) {
            b.push_back(s[i].c);
            b.push_back(s[i].d);
        }
        out.curves.push_back(splineOf(a));
        out.curves.push_back(splineOf(b));
        return out;
    }
    std::vector<Pt> run;
    auto flush = [&]() {
        if (!run.empty()) out.curves.push_back(splineOf(run));
        run.clear();
    };
    for (std::size_t k = 0; k < segs.size(); ++k) {
        const Seg& s = segs[(startAt + k) % segs.size()];
        if (s.line) {
            flush();
            RawCurve c;
            c.line = true;
            c.poles = {s.a, s.d};
            out.curves.push_back(std::move(c));
        } else {
            if (run.empty()) run.push_back(s.a);
            run.push_back(s.c);
            run.push_back(s.d);
        }
    }
    flush();
    // A contour of one arc run only never reaches here (it has a line); one closed spline with
    // one line is fine. A single quad that closes on itself needs a second curve: cannot happen.
    return out;
}

Curve2d toCurve(const RawCurve& c, const std::function<Point2(const Pt&)>& tr) {
    if (c.line) return LineSegment2d{tr(c.poles[0]), tr(c.poles[1])};
    BSpline2d s;
    s.degree = 2;
    for (const Pt& p : c.poles) s.poles.push_back(tr(p));
    const std::size_t m = (c.poles.size() - 1) / 2;
    for (std::size_t i = 0; i <= m; ++i) {
        s.knots.push_back(static_cast<double>(i));
        s.multiplicities.push_back(i == 0 || i == m ? 3 : 2);
    }
    return s;
}

std::string codePointText(char32_t cp) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "U+%04X", static_cast<unsigned>(cp));
    return buf;
}

Result<TextShape> fail(const std::string& message) {
    return Result<TextShape>::failure(ErrorCode::InvalidInput, message);
}

struct Placement {
    Point2 origin;  // image of the local origin
    Point2 ex, ey;  // images of the local unit vectors (mm)
};

}  // namespace

Result<TextShape> buildText(const dv::TrueTypeFont& font, const TextSpec& spec) {
    if (!(spec.height > 0.0) || !std::isfinite(spec.height)) return fail("text: the height must be a positive number, is " + std::to_string(spec.height));
    if (!(spec.spacing > 0.0) || !std::isfinite(spec.spacing)) return fail("text: the character spacing factor must be positive, is " + std::to_string(spec.spacing));
    if (!(std::abs(spec.slantDegrees) < 60.0)) return fail("text: the slant must be within (-60, 60) degrees, is " + std::to_string(spec.slantDegrees));
    if (!std::isfinite(spec.angleDegrees) || !std::isfinite(spec.anchor.x) || !std::isfinite(spec.anchor.y))
        return fail("text: the angle and the anchor must be finite numbers");
    auto decoded = dv::decodeUtf8(spec.text);
    if (!decoded) return fail("text: the string is not valid UTF-8 (" + decoded.error().message + ")");
    // Lines.
    std::vector<std::u32string> lines(1);
    for (char32_t cp : decoded.value()) {
        if (cp == U'\n') lines.emplace_back();
        else if (cp == U'\r') continue;
        else if (cp == U'\t') lines.back().append(U"    ");
        else lines.back().push_back(cp);
    }
    bool any = false;
    for (const auto& l : lines) any = any || !l.empty();
    if (!any) return fail("text: the string is empty");
    if (spec.curve && lines.size() > 1) return fail("text along a curve is one line: remove the line breaks");

    const double scale = spec.height / static_cast<double>(font.capHeight());
    const double lineStep = (font.ascender() - font.descender()) * scale;
    const double tanSlant = std::tan(spec.slantDegrees * std::numbers::pi / 180.0);

    TextShape out;
    out.fontScale = scale;
    // Glyphs of the lines: index, pen position (mm, before the alignment), line index.
    struct Glyph {
        std::uint16_t index;
        double pen;
        double advance;
        std::size_t line;
    };
    std::vector<Glyph> glyphs;
    std::vector<double> lineWidth(lines.size(), 0.0);
    for (std::size_t li = 0; li < lines.size(); ++li) {
        double pen = 0.0;
        for (char32_t cp : lines[li]) {
            const std::uint16_t g = font.glyphIndex(cp);
            if (g == 0 || cp < 0x20) {
                return fail("text: the character " + codePointText(cp) + " is not in the font '" + font.postScriptName() +
                            "' (choose another character or load another font)");
            }
            const double adv = font.advanceWidth(g) * scale * spec.spacing;
            glyphs.push_back({g, pen, adv, li});
            pen += adv;
        }
        lineWidth[li] = pen;
        out.width = std::max(out.width, pen);
    }
    const double capMm = spec.height;
    out.blockHeight = capMm + static_cast<double>(lines.size() - 1) * lineStep;
    double yShift = 0.0;  // translation of the whole block along y (baseline of the last line = 0 for Bottom)
    switch (spec.alignV) {
        case TextAlignV::Bottom: yShift = static_cast<double>(lines.size() - 1) * lineStep; break;
        case TextAlignV::Middle: yShift = static_cast<double>(lines.size() - 1) * lineStep - out.blockHeight / 2.0; break;
        case TextAlignV::Top: yShift = -capMm; break;
    }

    // Arc length parametrisation of the curve of a text along a curve.
    std::optional<Geom2dAdaptor_Curve> adaptor;
    double curveLength = 0.0;
    if (spec.curve) {
        auto seg = detail::toGeom2d(*spec.curve, 1e-9);
        if (!seg) return fail("text along a curve: " + seg.error().message);
        adaptor.emplace(seg.value().basis, seg.value().first, seg.value().last);
        curveLength = GCPnts_AbscissaPoint::Length(*adaptor);
        const double w = lineWidth[0];
        double ref = 0.0;
        switch (spec.alignH) {
            case TextAlignH::Left: ref = spec.curveOffset; break;
            case TextAlignH::Center: ref = curveLength / 2.0 + spec.curveOffset - w / 2.0; break;
            case TextAlignH::Right: ref = curveLength + spec.curveOffset - w; break;
        }
        const double eps = 1e-9 * std::max(1.0, curveLength);
        if (ref < -eps || ref + w > curveLength + eps) {
            char buf[200];
            std::snprintf(buf, sizeof buf,
                          "text along a curve: the text of %.4g mm does not fit the curve of %.4g mm from %.4g mm; shorten it, "
                          "reduce the height or the spacing, or change the offset",
                          w, curveLength, ref);
            return fail(buf);
        }
        for (Glyph& g : glyphs) g.pen += ref;
    }

    const double rot = spec.angleDegrees * std::numbers::pi / 180.0;
    const double cr = std::cos(rot), sr = std::sin(rot);
    std::size_t contourBase = 0;
    for (const Glyph& g : glyphs) {
        auto outline = font.glyphOutline(g.index);
        if (!outline) return fail("text: " + outline.error().message);
        if (outline.value().contours.empty()) continue;  // space
        // Local frame of the glyph.
        Placement pl;
        if (spec.curve) {
            const double s = g.pen + g.advance / 2.0;
            GCPnts_AbscissaPoint ap(*adaptor, s, adaptor->FirstParameter());
            if (!ap.IsDone()) return fail("text along a curve: cannot place the character at " + std::to_string(s) + " mm of the curve");
            gp_Pnt2d p;
            gp_Vec2d v;
            adaptor->D1(ap.Parameter(), p, v);
            const double len = v.Magnitude();
            if (!(len > 1e-12)) return fail("text along a curve: the curve has no tangent at " + std::to_string(s) + " mm");
            const Point2 T{v.X() / len, v.Y() / len};
            const Point2 N{-T.y, T.x};
            // The glyph centre (advance / 2 along its x) sits on the curve; the curve fixes the direction.
            pl.ex = {T.x, T.y};
            pl.ey = {N.x, N.y};
            pl.origin = {p.X() - T.x * g.advance / 2.0, p.Y() - T.y * g.advance / 2.0};
        } else {
            double shiftX = 0.0;
            switch (spec.alignH) {
                case TextAlignH::Left: shiftX = 0.0; break;
                case TextAlignH::Center: shiftX = -lineWidth[g.line] / 2.0; break;
                case TextAlignH::Right: shiftX = -lineWidth[g.line]; break;
            }
            const double lx = g.pen + shiftX;
            const double ly = -static_cast<double>(g.line) * lineStep + yShift;
            pl.ex = {cr, sr};
            pl.ey = {-sr, cr};
            pl.origin = {spec.anchor.x + lx * cr - ly * sr, spec.anchor.y + lx * sr + ly * cr};
        }
        const double yOffset = spec.curve ? yShift : 0.0;
        auto tr = [&](const Pt& q) -> Point2 {
            const double gx = q.first * scale, gy = q.second * scale;
            const double x = gx + gy * tanSlant;  // italic shear about the baseline
            const double y = gy + yOffset;
            return Point2{pl.origin.x + pl.ex.x * x + pl.ey.x * y, pl.origin.y + pl.ex.y * x + pl.ey.y * y};
        };
        std::size_t localContours = 0;
        for (const dv::GlyphContour& c : outline.value().contours) {
            RawContour rc = contourCurves(c);
            if (rc.curves.empty()) continue;
            for (const RawCurve& curve : rc.curves) {
                out.curves.push_back(toCurve(curve, tr));
                out.contour.push_back(contourBase + localContours);
            }
            ++localContours;
        }
        contourBase += localContours;
        ++out.glyphs;
    }
    out.contours = contourBase;
    if (out.curves.empty()) return fail("text: the string has no characters with an outline");
    return out;
}

// ---------------------------------------------------------------------------------------------
// Fonts
// ---------------------------------------------------------------------------------------------

namespace {

struct FontEntry {
    std::string name;
    std::string source;
    std::shared_ptr<const dv::TrueTypeFont> font;
};

struct Registry {
    std::mutex mutex;
    std::vector<FontEntry> fonts;
    bool systemTried = false;
};

Registry& registry() {
    static Registry r;
    return r;
}

}  // namespace

Result<std::string> registerTextFont(std::vector<std::uint8_t> bytes, const std::string& source) {
    auto font = dv::TrueTypeFont::fromBytes(std::move(bytes), source);
    if (!font) return Result<std::string>::failure(ErrorCode::InvalidInput, "font '" + source + "': " + font.error().message);
    auto shared = std::make_shared<const dv::TrueTypeFont>(std::move(font).value());
    const std::string name = shared->postScriptName();
    Registry& r = registry();
    std::lock_guard<std::mutex> lock(r.mutex);
    for (FontEntry& e : r.fonts) {
        if (e.name == name) {
            e.font = shared;
            e.source = source;
            return name;
        }
    }
    r.fonts.push_back({name, source, shared});
    return name;
}

Result<std::shared_ptr<const dv::TrueTypeFont>> findTextFont(const std::string& name) {
    using R = Result<std::shared_ptr<const dv::TrueTypeFont>>;
    Registry& r = registry();
    std::lock_guard<std::mutex> lock(r.mutex);
    if (r.fonts.empty() && !r.systemTried) {
        r.systemTried = true;
        if (auto path = dv::findSystemFont()) {
            auto font = dv::TrueTypeFont::loadFile(path.value());
            if (font) {
                auto shared = std::make_shared<const dv::TrueTypeFont>(std::move(font).value());
                r.fonts.push_back({shared->postScriptName(), path.value(), shared});
            }
        }
    }
    if (r.fonts.empty()) {
        return R::failure(ErrorCode::InvalidInput,
                          "text: no font is loaded; install DejaVu Sans or set BENDCORE_DRAWING_FONT to a .ttf file "
                          "(in the browser the page passes the font file to the module with registerTextFont)");
    }
    if (name.empty()) return r.fonts.front().font;
    for (const FontEntry& e : r.fonts) {
        if (e.name == name) return e.font;
    }
    std::string known;
    for (const FontEntry& e : r.fonts) known += (known.empty() ? "" : ", ") + e.name;
    return R::failure(ErrorCode::InvalidInput, "text: the font '" + name + "' is not loaded (loaded: " + known + ")");
}

std::vector<TextFontInfo> textFonts() {
    Registry& r = registry();
    std::lock_guard<std::mutex> lock(r.mutex);
    std::vector<TextFontInfo> out;
    for (std::size_t i = 0; i < r.fonts.size(); ++i) out.push_back({r.fonts[i].name, r.fonts[i].source, i == 0});
    return out;
}

void clearTextFonts() {
    Registry& r = registry();
    std::lock_guard<std::mutex> lock(r.mutex);
    r.fonts.clear();
    r.systemTried = false;
}

}  // namespace bendcore::modeling
