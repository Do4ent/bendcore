#pragma once

// Weldments, stage C2b (docs/modeling/FRAMES.md, sections 8 and 9): end caps, gussets and plates for the
// members of a frame, cosmetic and volume fillet welds. The functions work on shapes; the nodes EndCap,
// Gusset, Plate and Weld (src/modeling/document/weldment_features.cpp) call them.

#include <bendcore/modeling/frame.hpp>

#include <string>
#include <vector>

namespace bendcore::modeling {

// Cap on the open end of a member. `contour` "outer": the cap covers the outer contour of the end face (smaller by
// `inset`) and stands on the end; "inner": a plug in the inner contour of a hollow profile (smaller by `inset`),
// it goes `thickness` deep into the member. `chamfer` cuts the edge of the free face.
struct EndCapSpec {
    std::string end = "end";      // "start" or "end"
    std::string contour = "outer";
    double thickness = 5.0;       // mm
    double inset = 0.0;           // mm, from the contour towards the inside of the cap
    double chamfer = 0.0;         // mm, must be smaller than the thickness
};
Result<WeldPart> makeEndCap(const FrameMember& member, const TopoDS_Shape& memberSolid, const EndCapSpec& spec);

// Triangular gusset between two members that meet at a joint: a triangle in the plane of the two axes with the legs
// `legA`, `legB` along the members from the joint, cut at the joint corner by `chamfer` along both legs. Extruded
// across that plane: position "center" (symmetric), "edge" (from the plane to the side of axisA x axisB) or
// "edge-back" (to the other side); `offset` moves the plane along its normal.
struct GussetSpec {
    double legA = 50.0, legB = 50.0;  // mm
    double thickness = 6.0;           // mm
    double chamfer = 0.0;             // mm
    std::string position = "center";
    double offset = 0.0;              // mm
};
Result<WeldPart> makeGusset(const FrameMember& a, const FrameMember& b, const GussetSpec& spec);

// Rectangular plate on a planar side face of a member. `face`: "+x", "-x", "+y", "-y" of the section frame of the
// member (x = FrameMember::xdir, y = direction x xdir). The plate starts `offsetStart` from the start of the segment
// along the axis and is centred across the face, shifted by `offsetSide`.
struct PlateSpec {
    std::string face = "+y";
    double length = 100.0, width = 50.0, thickness = 5.0;  // mm; length along the axis
    double offsetStart = 0.0, offsetSide = 0.0;            // mm
};
Result<WeldPart> makePlate(const FrameMember& member, const TopoDS_Shape& memberSolid, const PlateSpec& spec);

struct WeldSpec {
    std::string kind = "fillet";          // "cosmetic" or "fillet"
    std::string standard = "GOST 5264";   // "GOST 5264" or "GOST 14771"
    std::string designation = "T1";       // joint of the standard, e.g. T1, У4, Н1 (Latin look-alikes are accepted)
    double leg = 4.0;                     // k, mm
    double dash = 0.0;                    // length of a dash of an intermittent seam, 0 = continuous
    double pitch = 0.0;                   // step of the dashes
    std::string pattern = "chain";        // "chain" or "staggered"
    bool contour = false, field = false, visible = true;
    bool inner = false;                   // also weld the inner contours of the contact
};

struct WeldBuild {
    WeldSeam seam;
    std::vector<TopoDS_Shape> solids;     // fillet seam: one prism per edge piece
};
// A seam along the boundary of the contact of two bodies: faces of `host` and `attached` that lie in one plane with
// opposite outward normals; the seam goes along the outer boundary of the common area (and the inner one when
// spec.inner). The legs of a fillet seam lie in the plane of the contact and along the wall of the attached body
// (or of the host, where the edge lies on the boundary of the host face only). Straight edges are cut into dashes
// and give a prism of k^2/2 x length; curved edges give a continuous swept seam. Errors: no contact, bad standard
// or designation, leg <= 0, a pitch smaller than the dash.
Result<WeldBuild> makeWeld(const TopoDS_Shape& host, const TopoDS_Shape& attached, const WeldSpec& spec);

// Canonical joint designation (Cyrillic letter + number) or an error: the letters С, У, Т, Н; a fillet seam needs У, Т or Н.
Result<std::string> weldJointDesignation(const std::string& text, bool fillet);
// "GOST 5264" -> "ГОСТ 5264-80", "GOST 14771" -> "ГОСТ 14771-76" (the years are to be verified by a person).
Result<std::string> weldStandardTitle(const std::string& standard);

// What the drawing writes for a seam (GOST 2.312): the standard with the joint designation ("ГОСТ 5264-80-Т1"), the
// leg with the intermittence ("4" or "4-50Z100", "50/100" for a staggered seam; decimal comma), and the flags.
struct WeldMark {
    std::string standardText;
    std::string sizeText;
    bool fillet = true;  // the fillet sign precedes the size
    bool contour = false, field = false, visible = true;
};
WeldMark weldMark(const WeldSeam& seam);

}  // namespace bendcore::modeling
