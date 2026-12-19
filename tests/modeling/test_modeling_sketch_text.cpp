// Sketch text (docs/modeling/TEXT_WRAP.md): outlines of the glyphs against an independent reading of
// the font file (shoelace formula on the contour points of table glyf), regions with holes, alignment,
// text along a curve, diagnostics.

#include <bendcore/modeling/sketch_text.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <fstream>
#include <iterator>

using namespace bendcore::modeling;
namespace dv = bendcore::drawing_v2;

namespace {

struct Bytes {
    std::vector<std::uint8_t> d;
    unsigned u16(std::size_t o) const { return (d[o] << 8) | d[o + 1]; }
    int s16(std::size_t o) const { return static_cast<std::int16_t>(u16(o)); }
    unsigned u32(std::size_t o) const { return (u16(o) << 16) | u16(o + 2); }
};

struct Pt {
    double x, y;
    bool on;
};

// Independent reader: contours of a simple glyph straight from the file (no code of the library).
struct RawGlyph {
    std::vector<std::vector<Pt>> contours;
};

Bytes loadFont(std::string& path) {
    auto p = dv::findSystemFont();
    EXPECT_TRUE(p) << (p ? "" : p.error().message);
    path = p ? p.value() : "";
    std::ifstream in(path, std::ios::binary);
    Bytes b;
    b.d.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return b;
}

std::size_t table(const Bytes& b, const char* tag) {
    const unsigned n = b.u16(4);
    for (unsigned i = 0; i < n; ++i) {
        const std::size_t rec = 12 + 16u * i;
        if (std::string(reinterpret_cast<const char*>(&b.d[rec]), 4) == tag) return b.u32(rec + 8);
    }
    return 0;
}

RawGlyph readGlyph(const Bytes& b, unsigned glyph) {
    const std::size_t head = table(b, "head"), loca = table(b, "loca"), glyf = table(b, "glyf");
    const int fmt = b.s16(head + 50);
    const std::size_t off = fmt ? b.u32(loca + 4 * glyph) : 2u * b.u16(loca + 2 * glyph);
    std::size_t p = glyf + off;
    const int nc = b.s16(p);
    EXPECT_GT(nc, 0);
    p += 10;
    std::vector<int> ends;
    for (int i = 0; i < nc; ++i) ends.push_back(static_cast<int>(b.u16(p + 2 * i)));
    p += 2 * nc;
    p += 2 + b.u16(p);
    const int n = ends.back() + 1;
    std::vector<unsigned> fl;
    while (static_cast<int>(fl.size()) < n) {
        unsigned f = b.d[p++];
        fl.push_back(f);
        if (f & 8) {
            unsigned r = b.d[p++];
            while (r--) fl.push_back(f);
        }
    }
    std::vector<double> xs(n), ys(n);
    for (int axis = 0; axis < 2; ++axis) {
        int v = 0;
        for (int i = 0; i < n; ++i) {
            const unsigned f = fl[i];
            const unsigned sh = axis ? 4 : 2, same = axis ? 32 : 16;
            if (f & sh) {
                const int dlt = b.d[p++];
                v += (f & same) ? dlt : -dlt;
            } else if (!(f & same)) {
                v += b.s16(p);
                p += 2;
            }
            (axis ? ys : xs)[i] = v;
        }
    }
    RawGlyph g;
    int s = 0;
    for (int c = 0; c < nc; ++c) {
        std::vector<Pt> pts;
        for (int i = s; i <= ends[c]; ++i) pts.push_back({xs[i], ys[i], (fl[i] & 1) != 0});
        s = ends[c] + 1;
        g.contours.push_back(pts);
    }
    return g;
}

// Signed area of a contour: shoelace on the polygon of the on-curve points (implied ones inserted)
// plus 2/3 of the triangle of every quadratic arc (Archimedes: parabolic segment).
double gaussArea(const std::vector<Pt>& c) {
    std::vector<Pt> v;
    const std::size_t n = c.size();
    for (std::size_t i = 0; i < n; ++i) {
        v.push_back(c[i]);
        const Pt& nx = c[(i + 1) % n];
        if (!c[i].on && !nx.on) v.push_back({(c[i].x + nx.x) / 2, (c[i].y + nx.y) / 2, true});
    }
    // Polygon of the control polygon with the arc corrections: integrate x dy - y dx over the true boundary.
    double poly = 0, corr = 0;
    std::vector<std::size_t> ons;
    for (std::size_t i = 0; i < v.size(); ++i)
        if (v[i].on) ons.push_back(i);
    for (std::size_t k = 0; k < ons.size(); ++k) {
        const std::size_t a = ons[k], bI = ons[(k + 1) % ons.size()];
        const Pt& A = v[a];
        const Pt& B = v[bI];
        poly += A.x * B.y - B.x * A.y;
        if ((a + 1) % v.size() != bI) {
            const Pt& C = v[(a + 1) % v.size()];
            const double tri = ((C.x - A.x) * (B.y - A.y) - (B.x - A.x) * (C.y - A.y)) / 2;  // signed area of A, B, C... (A->C->B)
            corr += 2.0 / 3.0 * tri;
        }
    }
    return poly / 2 + corr;
}

SketchPlacement xy() {
    return SketchPlacement::fromAxes(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1), gp_Dir(1, 0, 0)).value();
}

std::vector<SketchCurve> asCurves(const TextShape& t) {
    std::vector<SketchCurve> out;
    for (std::size_t i = 0; i < t.curves.size(); ++i) out.push_back({static_cast<SketchEntityId>(i + 1), t.curves[i], false});
    return out;
}

double materialArea(const SketchProfile& p) {
    double a = 0;
    for (std::size_t r : p.materialRegions()) {
        a += p.regions()[r].area;  // outer loop minus its holes
    }
    return a;
}

}  // namespace

class SketchTextTest : public ::testing::Test {
protected:
    void SetUp() override {
        std::string path;
        bytes = loadFont(path);
        auto f = dv::TrueTypeFont::loadFile(path);
        ASSERT_TRUE(f) << f.error().message;
        font = std::make_unique<dv::TrueTypeFont>(std::move(f).value());
    }
    // Area of a glyph by the file contours, mm^2 for a cap height `h`.
    double fileArea(char32_t ch, double h) {
        const RawGlyph g = readGlyph(bytes, font->glyphIndex(ch));
        // outer contours (clockwise, negative) add, counter-clockwise holes subtract
        double signedSum = 0;
        for (const auto& c : g.contours) signedSum += gaussArea(c);
        const double s = h / font->capHeight();
        return std::abs(signedSum) * s * s;
    }
    Bytes bytes;
    std::unique_ptr<dv::TrueTypeFont> font;
};

TEST_F(SketchTextTest, RectangleGlyphAreaMatchesTheFontFile) {
    TextSpec spec;
    spec.text = "I";
    spec.height = 10.0;
    auto t = buildText(*font, spec);
    ASSERT_TRUE(t) << t.error().message;
    auto profile = SketchProfile::build(xy(), asCurves(t.value()));
    ASSERT_TRUE(profile) << profile.error().message;
    EXPECT_NEAR(materialArea(profile.value()), fileArea(U'I', 10.0), 1e-6);
}

TEST_F(SketchTextTest, GlyphsWithCurvesAndHolesMatchTheFontFile) {
    for (char32_t ch : {U'O', U'B', U'8', U'@', U'Ж', U'a'}) {
        TextSpec spec;
        spec.text = std::string(1, 'x');
        spec.text = ch < 128 ? std::string(1, static_cast<char>(ch)) : bendcore::drawing_v2::encodeUtf8(std::u32string(1, ch));
        spec.height = 7.0;
        auto t = buildText(*font, spec);
        ASSERT_TRUE(t) << t.error().message;
        auto profile = SketchProfile::build(xy(), asCurves(t.value()));
        ASSERT_TRUE(profile) << profile.error().message;
        EXPECT_NEAR(materialArea(profile.value()), fileArea(ch, 7.0), 1e-5 * fileArea(ch, 7.0)) << "char " << static_cast<unsigned>(ch);
    }
}

TEST_F(SketchTextTest, OHasOneRegionWithAHole) {
    TextSpec spec;
    spec.text = "O";
    auto t = buildText(*font, spec);
    ASSERT_TRUE(t);
    EXPECT_EQ(t.value().contours, 2u);
    auto profile = SketchProfile::build(xy(), asCurves(t.value()));
    ASSERT_TRUE(profile);
    const auto mat = profile.value().materialRegions();
    ASSERT_EQ(mat.size(), 1u);
    EXPECT_EQ(profile.value().regions()[mat[0]].holeLoops.size(), 1u);
    auto faces = profile.value().makeFaces(mat);
    EXPECT_TRUE(faces);
}

TEST_F(SketchTextTest, StringAreaIsTheSumOfItsLetters) {
    TextSpec spec;
    spec.text = "BEND 12";
    spec.height = 5.0;
    auto t = buildText(*font, spec);
    ASSERT_TRUE(t) << t.error().message;
    auto profile = SketchProfile::build(xy(), asCurves(t.value()));
    ASSERT_TRUE(profile) << profile.error().message;
    double sum = 0;
    for (char c : std::string("BEND12")) sum += fileArea(static_cast<char32_t>(c), 5.0);
    EXPECT_NEAR(materialArea(profile.value()), sum, 1e-5 * sum);
    EXPECT_EQ(t.value().glyphs, 6u);
}

TEST_F(SketchTextTest, AlignmentAndHeight) {
    TextSpec spec;
    spec.text = "H";
    spec.height = 12.0;
    spec.anchor = {100, 50};
    auto bboxOf = [&](const TextSpec& s) {
        auto t = buildText(*font, s);
        EXPECT_TRUE(t);
        double x0 = 1e30, x1 = -1e30, y0 = 1e30, y1 = -1e30;
        for (const Curve2d& c : t.value().curves) {
            const auto& l = std::get<LineSegment2d>(c);
            for (const Point2& p : {l.start, l.end}) {
                x0 = std::min(x0, p.x); x1 = std::max(x1, p.x); y0 = std::min(y0, p.y); y1 = std::max(y1, p.y);
            }
        }
        return std::array<double, 4>{x0, x1, y0, y1};
    };
    const auto b = bboxOf(spec);
    EXPECT_NEAR(b[2], 50.0, 1e-9);
    EXPECT_NEAR(b[3], 62.0, 1e-9);  // cap height
    const double adv = font->advanceWidth(font->glyphIndex(U'H')) * 12.0 / font->capHeight();
    spec.alignH = TextAlignH::Center;
    spec.alignV = TextAlignV::Middle;
    const auto c = bboxOf(spec);
    EXPECT_NEAR((c[0] + c[1]) / 2, 100.0, 1e-9);  // H is symmetric about its advance centre
    EXPECT_NEAR((c[2] + c[3]) / 2, 50.0, 1e-9);
    EXPECT_NEAR(c[1] - c[0], b[1] - b[0], 1e-9);
    (void)adv;
    spec.alignH = TextAlignH::Right;
    spec.alignV = TextAlignV::Top;
    const auto d = bboxOf(spec);
    EXPECT_NEAR(d[3], 50.0, 1e-9);
    EXPECT_NEAR(d[1] + (adv - (b[1] - b[0])) / 2, 100.0, 1e-9);
}

TEST_F(SketchTextTest, SlantShearsAboutTheBaseline) {
    TextSpec spec;
    spec.text = "I";
    spec.height = 10.0;
    auto flat = buildText(*font, spec);
    spec.slantDegrees = 20.0;
    auto slanted = buildText(*font, spec);
    ASSERT_TRUE(flat && slanted);
    const auto& a = std::get<LineSegment2d>(flat.value().curves[0]);
    const auto& b = std::get<LineSegment2d>(slanted.value().curves[0]);
    const double shear = std::tan(20.0 * M_PI / 180.0);
    EXPECT_NEAR(b.start.x - a.start.x, a.start.y * shear, 1e-9);
    EXPECT_NEAR(b.start.y, a.start.y, 1e-12);
}

TEST_F(SketchTextTest, SpacingScalesTheAdvance) {
    TextSpec spec;
    spec.text = "II";
    spec.height = 10.0;
    auto one = buildText(*font, spec);
    spec.spacing = 2.0;
    auto two = buildText(*font, spec);
    ASSERT_TRUE(one && two);
    EXPECT_NEAR(two.value().width, 2.0 * one.value().width, 1e-9);
}

TEST_F(SketchTextTest, TextAlongALine) {
    TextSpec spec;
    spec.text = "HHH";
    spec.height = 5.0;
    spec.curve = Curve2d{LineSegment2d{{0, 0}, {0, 100}}};  // upward line: the text runs along +y, glyph tops point to -x
    auto t = buildText(*font, spec);
    ASSERT_TRUE(t) << t.error().message;
    double x0 = 1e30, x1 = -1e30, y1 = -1e30;
    for (const Curve2d& c : t.value().curves) {
        const auto& l = std::get<LineSegment2d>(c);
        for (const Point2& p : {l.start, l.end}) { x0 = std::min(x0, p.x); x1 = std::max(x1, p.x); y1 = std::max(y1, p.y); }
    }
    EXPECT_NEAR(x1, 0.0, 1e-9);        // baseline on the curve
    EXPECT_NEAR(x0, -5.0, 1e-9);       // cap height to the left of the direction of travel
    EXPECT_LT(y1, t.value().width + 1.0);
    spec.height = 100.0;
    auto big = buildText(*font, spec);
    ASSERT_FALSE(big);
    EXPECT_NE(big.error().message.find("does not fit"), std::string::npos);
}

TEST_F(SketchTextTest, Diagnostics) {
    TextSpec spec;
    spec.text = "A\xF4\x8F\xBF\xBD";  // U+10FFFD: not in the font
    auto t = buildText(*font, spec);
    ASSERT_FALSE(t);
    EXPECT_NE(t.error().message.find("U+10FFFD"), std::string::npos);
    spec.text = "";
    EXPECT_FALSE(buildText(*font, spec));
    spec.text = "A";
    spec.height = 0;
    EXPECT_FALSE(buildText(*font, spec));
    clearTextFonts();
    auto f = findTextFont("NoSuchFont");
    ASSERT_FALSE(f);
    spec.height = 3;
}
