#pragma once

// Helpers for tests of symbol images (fasteners, springs, bearing symbols): comparison of line sets and
// an independent check of the exported DXF / SVG / PDF against the lines of the symbol.

#include "test_support.hpp"

#include <bendcore/drawing_v2/drawing_fasteners.hpp>
#include <bendcore/drawing_v2/export.hpp>
#include <bendcore/drawing_v2/views.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <map>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

namespace symtest {

using namespace bendcore::drawing_v2;
using namespace bendcore::drawing_v2::views;
using bendcore::drawing_v2::annotations::SymbolLine;

inline std::vector<LineSeg> segments(const std::vector<SymbolLine>& lines, LineType type) {
    std::vector<LineSeg> out;
    for (const SymbolLine& l : lines)
        if (l.lineType == type)
            if (const auto* s = std::get_if<LineSeg>(&l.curve)) out.push_back(*s);
    return out;
}

inline bool samePoint(Point2 a, Point2 b, double tol = 1e-9) { return std::hypot(a.x - b.x, a.y - b.y) <= tol; }

inline bool hasSegment(const std::vector<LineSeg>& v, Point2 a, Point2 b, double tol = 1e-9) {
    for (const LineSeg& s : v)
        if ((samePoint(s.a, a, tol) && samePoint(s.b, b, tol)) || (samePoint(s.a, b, tol) && samePoint(s.b, a, tol))) return true;
    return false;
}

inline std::size_t count(const std::vector<SymbolLine>& lines, LineType type) {
    std::size_t n = 0;
    for (const SymbolLine& l : lines) n += l.lineType == type;
    return n;
}

// Writes the symbol into a sheet and checks the three exported formats: the DXF entities (LINE / CIRCLE /
// ARC with coordinates), the SVG elements and the PDF path operators, all parsed independently.
inline void expectExports(const std::vector<SymbolLine>& lines) {
    auto sheet = gostSheet(GostFormat::A3, 1, Orientation::Landscape);
    ASSERT_TRUE(sheet.ok());
    Drawing d = Drawing::create(sheet.value()).value();
    ASSERT_TRUE(bendcore::drawing_v2::annotations::renderSymbolLines(d, lines).ok());
    std::size_t nSeg = 0, nCircle = 0, nArc = 0;
    for (const SymbolLine& l : lines) {
        nSeg += std::holds_alternative<LineSeg>(l.curve);
        nCircle += std::holds_alternative<Circle>(l.curve);
        nArc += std::holds_alternative<Arc>(l.curve);
    }
    ASSERT_GT(lines.size(), 0u);

    // DXF
    auto dxfText = writeDxf(d);
    ASSERT_TRUE(dxfText.ok());
    const dv2test::DxfFile dxf = dv2test::parseDxf(dxfText.value());
    std::vector<const dv2test::DxfObject*> dl, dc, da;
    for (const auto& o : *dxf.section("ENTITIES")) {
        if (o.type == "LINE") dl.push_back(&o);
        if (o.type == "CIRCLE") dc.push_back(&o);
        if (o.type == "ARC") da.push_back(&o);
    }
    ASSERT_EQ(dl.size(), nSeg);
    ASSERT_EQ(dc.size(), nCircle);
    ASSERT_EQ(da.size(), nArc);
    std::size_t i = 0, j = 0, k = 0;
    for (const SymbolLine& l : lines) {
        if (const auto* s = std::get_if<LineSeg>(&l.curve)) {
            const auto* o = dl[i++];
            EXPECT_NEAR(o->real(10), s->a.x, 1e-6);
            EXPECT_NEAR(o->real(20), s->a.y, 1e-6);
            EXPECT_NEAR(o->real(11), s->b.x, 1e-6);
            EXPECT_NEAR(o->real(21), s->b.y, 1e-6);
            EXPECT_EQ(o->first(8).value(), l.layer);
        } else if (const auto* c = std::get_if<Circle>(&l.curve)) {
            const auto* o = dc[j++];
            EXPECT_NEAR(o->real(10), c->center.x, 1e-6);
            EXPECT_NEAR(o->real(20), c->center.y, 1e-6);
            EXPECT_NEAR(o->real(40), c->radius, 1e-6);
        } else if (const auto* a = std::get_if<Arc>(&l.curve)) {
            const auto* o = da[k++];
            EXPECT_NEAR(o->real(10), a->center.x, 1e-6);
            EXPECT_NEAR(o->real(20), a->center.y, 1e-6);
            EXPECT_NEAR(o->real(40), a->radius, 1e-6);
            EXPECT_NEAR(std::fmod(o->real(50) + 720.0, 360.0), std::fmod(a->startDeg + 720.0, 360.0), 1e-6);
            EXPECT_NEAR(std::fmod(o->real(51) + 720.0, 360.0), std::fmod(a->endDeg + 720.0, 360.0), 1e-6);
        }
    }

    // SVG: line elements with y mirrored about the sheet height.
    auto svg = writeSvg(d);
    ASSERT_TRUE(svg.ok());
    const double H = d.sheet().heightMm;
    std::size_t svgLines = 0, svgCircles = 0;
    const std::regex svgLine("<line x1=\"([-0-9.e]+)\" y1=\"([-0-9.e]+)\" x2=\"([-0-9.e]+)\" y2=\"([-0-9.e]+)\"");
    const std::regex svgCircle("<circle ");
    for (std::sregex_iterator it(svg.value().begin(), svg.value().end(), svgLine); it != std::sregex_iterator(); ++it) {
        const auto& m = *it;
        bool found = false;
        for (const SymbolLine& l : lines)
            if (const auto* s = std::get_if<LineSeg>(&l.curve))
                found = found || (std::abs(std::stod(m[1]) - s->a.x) < 1e-3 && std::abs(std::stod(m[2]) - (H - s->a.y)) < 1e-3 &&
                                  std::abs(std::stod(m[3]) - s->b.x) < 1e-3 && std::abs(std::stod(m[4]) - (H - s->b.y)) < 1e-3);
        EXPECT_TRUE(found);
        ++svgLines;
    }
    for (std::sregex_iterator it(svg.value().begin(), svg.value().end(), svgCircle); it != std::sregex_iterator(); ++it)
        ++svgCircles;
    EXPECT_EQ(svgLines, nSeg);
    EXPECT_EQ(svgCircles, nCircle);

    // PDF: every segment is "x y m x y l S" in points.
    auto pdf = writePdf(d);
    ASSERT_TRUE(pdf.ok());
    const dv2test::PdfFile pf = dv2test::parsePdf(pdf.value());
    std::string content;
    for (const auto& o : pf.objects) content += o.stream;
    const double pt = 72.0 / 25.4;
    std::size_t pdfLines = 0;
    const std::regex pdfLine("([-0-9.]+) ([-0-9.]+) m ([-0-9.]+) ([-0-9.]+) l S");
    for (std::sregex_iterator it(content.begin(), content.end(), pdfLine); it != std::sregex_iterator(); ++it) {
        const auto& m = *it;
        bool found = false;
        for (const SymbolLine& l : lines)
            if (const auto* s = std::get_if<LineSeg>(&l.curve))
                found = found || (std::abs(std::stod(m[1]) - s->a.x * pt) < 1e-2 && std::abs(std::stod(m[2]) - s->a.y * pt) < 1e-2 &&
                                  std::abs(std::stod(m[3]) - s->b.x * pt) < 1e-2 && std::abs(std::stod(m[4]) - s->b.y * pt) < 1e-2);
        if (found) ++pdfLines;
    }
    EXPECT_EQ(pdfLines, nSeg);
}

}  // namespace symtest
