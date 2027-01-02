#pragma once

// Library of structural profiles for frames (docs/modeling/FRAMES.md, PART_LEVEL2_PLAN.md stage C2a):
// equal and unequal angles (GOST 8509, 8510, EN 10056), channels (GOST 8240, EN 10279), I-beams
// (GOST 8239, 26020, EN 10365), rectangular hollow sections (GOST 30245, EN 10219), pipes (GOST 8732,
// 10704, 3262), flat bars (GOST 103) and round bars (GOST 2590). The tables are typed in by hand and
// every one has verified = false (docs/STANDARDS_VERIFICATION.md): they hold a part of the range of
// sizes, not the whole standard. A size outside a table is an Unsupported error with the table's list.

#include <bendcore/kernel/result.hpp>
#include <bendcore/modeling/hole_standards.hpp>

#include <TopoDS_Face.hxx>

#include <string>
#include <vector>

namespace bendcore::modeling {

enum class ProfileKind { EqualAngle, UnequalAngle, Channel, IBeam, RectHollow, Pipe, FlatBar, RoundBar };

const char* toString(ProfileKind kind) noexcept;

// One size of a standard. Dimensions in mm, section drawn with its bounding box at (0, 0):
//   angles: h = long leg (x), b = short leg (y), t = thickness, R = root radius, r = toe radius;
//   channels, I-beams: h = height (y), b = flange width (x), s = web, t = mean flange thickness
//     (at the middle of the overhang), R = root radius, r = flange tip radius, slope = slope of the
//     inner flange faces in per cent (0: parallel flanges);
//   rectangular hollow: h x b (b along x), t = wall, R = outer corner radius, r = inner corner radius;
//   pipe: h = outer diameter, t = wall; flat bar: b = width (x), t = thickness (y); round bar: h = diameter.
struct ProfileSize {
    std::string designation;  // "50x50x5", "No 10", "IPE 100", "57x3.5"
    double h = 0, b = 0, s = 0, t = 0, R = 0, r = 0, slope = 0;
    double mass = 0;  // theoretical mass of a metre from the table, kg/m (0: the table gives none)
};

struct ProfileStandard {
    std::string id;       // "GOST 8509"
    std::string title;    // what the table holds
    std::string source;   // where the values come from
    ProfileKind kind = ProfileKind::EqualAngle;
    bool verified = false;
    std::vector<ProfileSize> sizes;
    // true: t is the flange thickness at half the flange width from the outer face of the web (UPN); false: the
    // mean thickness at the middle of the sloped part of the flange (GOST 8240, 8239).
    bool thicknessAtHalfWidth = false;
};

// Density of steel for masses of the cut list and the tables, kg/m^3.
constexpr double kFrameSteelDensity = 7850.0;

// All standards of the library (verified = false for each, see STANDARDS_VERIFICATION.md).
const std::vector<ProfileStandard>& frameProfileStandards();
std::vector<StandardTableInfo> frameProfileTables();
Result<const ProfileStandard*> findProfileStandard(const std::string& id);
// Size of a standard by designation; Unsupported with the list of designations when absent.
Result<ProfileSize> findProfileSize(const std::string& standard, const std::string& designation);

// Cross-section face in the XY plane with the lower left corner of the bounding box at (0, 0), root
// and toe radii included.
Result<TopoDS_Face> profileSection(const ProfileStandard& standard, const ProfileSize& size);

// Anchors of a section (the point of the section that sits on the member's axis): "centroid",
// "center" (centre of the bounding box), "corner1".."corner4" (counter-clockwise from the lower left),
// "mid1".."mid4" (middles of the bottom, right, top and left sides of the bounding box).
std::vector<std::string> profileAnchorNames();
Result<std::pair<double, double>> profileAnchor(const TopoDS_Face& section, const std::string& anchor);
// Section area, mm^2.
double profileArea(const TopoDS_Face& section);

}  // namespace bendcore::modeling
