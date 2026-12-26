#pragma once

// Images of helical compression springs: GOST 2.401-68 (springs in sections: wire sections as circles
// joined by tangent lines of the back half-turns; with more than four turns only the end turns are
// drawn, the middle ones are replaced by thin dash-dot lines through the centres of the wire sections;
// view along the axis: two circles of the outer and inner diameter). Paragraph numbers, the turn count
// threshold and the pitch formula must be checked against the edition and GOST 13765/13766
// (docs/STANDARDS_VERIFICATION.md, verified = false). Documentation: docs/drawing/ANNOTATIONS.md.
//
// Geometry follows the model of fasteners::makeCompressionSpring (ground flat ends, free length l0
// between the end faces, `endCoils` support turns in total): turn pitch t = (l0 - (n2 - 1/2) d) / n; the
// wire centre crosses the axial plane every half-turn, the first centre lies d/4 below the first end
// face and the last d/4 above the last one, the ends are cut flat by the end planes.

#include <bendcore/drawing_v2/gears.hpp>
#include <bendcore/drawing_v2/model.hpp>
#include <bendcore/drawing_v2/sections.hpp>
#include <bendcore/drawing_v2/symbol_lines.hpp>
#include <bendcore/drawing_v2/view_sheet.hpp>
#include <bendcore/drawing_v2/views.hpp>
#include <bendcore/modeling/naming.hpp>

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace bendcore::drawing_v2::annotations {

struct SpringInfo {
    std::size_t child = 0;      // child shape of the assembly compound
    views::Vec3 origin;         // centre of the end face "Spring:End1"
    views::Vec3 axis{0, 0, 1};  // unit axis from End1 to End2
    double wire = 0.0;          // wire diameter d
    double meanDiameter = 0.0;  // mean coil diameter D
    double freeLength = 0.0;    // l0 between the ground faces
    double activeCoils = 0.0;   // n
    double endCoils = 2.0;      // n2, support turns in total
    bool rightHand = true;
};

// Compression spring of the assembly library (makeCompressionSpring, faces "Spring:End1/End2" and the attributes
// "standard.family = spring", "standard.d / D / n / n1 / l0" of its element map) in the frame of the definition (axis
// Z, End1 at z = 0). nullopt - the map is not such a spring; `why` (if given) tells what is missing when the map
// has the spring faces but not the parameters.
std::optional<SpringInfo> recognizeSpring(const modeling::NamedShape& map, std::string* why = nullptr);

// Validation: wire > 0, meanDiameter > wire, freeLength > 0, activeCoils >= 1, 1 <= endCoils <= 4 and a
// pitch larger than the wire (the turns do not touch). InvalidInput otherwise.
Status validateSpring(const SpringInfo& spring);

// t = (l0 - (n2 - 1/2) d) / n, mm.
double springPitch(const SpringInfo& spring);

// Crossings of the wire centre line with the axial plane of the view: axial coordinate s from End1
// (mm) and side (+1 / -1: which side of the axis), in order along the wire.
struct SpringCrossing {
    double s = 0.0;
    int side = 1;
};
std::vector<SpringCrossing> springCrossings(const SpringInfo& spring);

enum class SpringView { Axial, EndOn };  // axis in the plane / along the sight line

struct SpringImage {
    std::size_t spring = 0;
    SpringInfo info;
    SpringView view = SpringView::Axial;
    Point2 origin;          // End1 centre on the view, mm of the model
    Point2 axis{1.0, 0.0};  // unit axis (Axial)
};

std::vector<SpringImage> springImages(const std::vector<SpringInfo>& springs, const views::ViewFrame& frame,
                                      double angularTolerance = 1e-6);
// Springs whose axis lies in the cutting plane (Axial images): their sections are not hatched.
std::vector<SpringImage> springImagesInSection(const std::vector<SpringInfo>& springs, const views::ViewFrame& frame,
                                               const views::CuttingPlane& plane, double angularTolerance = 1e-6);

enum class SpringStyle {
    Section,   // wire sections as circles, tangent lines of the back half-turns
    Exterior,  // outer view: tangent bands of the front half-turns, outer arcs of the wire at the sides
};

struct SpringOptions {
    SpringStyle style = SpringStyle::Section;
    // Turns above this count are abbreviated (GOST 2.401: the middle turns are replaced by centre lines).
    double abbreviateAbove = 4.0;
    // Number of crossings kept at each end of an abbreviated spring (two turns).
    int keptCrossingsPerEnd = 4;
};

std::vector<SymbolLine> springLines(const SpringImage& image, const views::SheetView& view,
                                    const views::RenderOptions& options = {}, const SpringOptions& style = {});
Status renderSprings(Drawing& drawing, const views::SheetView& view, const std::vector<SpringImage>& images,
                     const views::RenderOptions& options = {}, const SpringOptions& style = {});

// Section in which the springs are not hatched: regions and edges of the spring children are removed.
views::SectionView withUnsectionedSprings(const views::SectionView& section, const std::vector<SpringImage>& images,
                                          const EdgeChildOf& childOf);

}  // namespace bendcore::drawing_v2::annotations
