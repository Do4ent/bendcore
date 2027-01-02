#pragma once

// Frames: profiles along straight segments, corner treatment, trimming and the cut list
// (docs/modeling/FRAMES.md, PART_LEVEL2_PLAN.md stage C2a). The functions work on shapes and know
// nothing of the document; the nodes Frame and TrimExtendMember (src/modeling/document/frame_features.cpp)
// call them.

#include <bendcore/kernel/result.hpp>
#include <bendcore/modeling/frame_profiles.hpp>

#include <TopoDS_Shape.hxx>
#include <gp_Dir.hxx>
#include <gp_Pln.hxx>
#include <gp_Pnt.hxx>

#include <string>
#include <vector>

namespace bendcore::modeling {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

struct FrameSegment {
    gp_Pnt p0, p1;
};

// Profile of a member: a size of a standard, its place on the axis and the turn about the axis.
struct FrameProfileChoice {
    std::string standard;     // "GOST 8509"
    std::string designation;  // "50x50x5"
    double rotation = 0.0;    // rad, about the member axis, counter-clockwise seen against the axis direction
    std::string anchor = "centroid";  // profileAnchorNames()
    bool mirror = false;      // the section is reflected about the vertical axis of its local frame
};

// Segments with common settings; a segment that is in no group takes the default profile.
struct FrameGroup {
    std::string name;
    std::vector<int> segments;  // 1-based
    FrameProfileChoice profile;
};

// Joint of two segments that meet at a vertex. type: "miter", "butt" (the segment `continues` runs
// through, the other one is cut to its surface) or "overlap" (as butt, but the members overlap).
struct FrameJoint {
    int a = 0, b = 0;  // 1-based segment numbers
    std::string type;
    int continues = 0;  // 0: the lower number
};

struct FrameSettings {
    FrameProfileChoice profile;       // default for segments outside the groups
    std::vector<FrameGroup> groups;
    std::string joint = "miter";      // default type of a joint
    std::vector<FrameJoint> joints;
    double gap = 0.0;                 // clearance between members at a joint, mm
};

// A member of a frame: one segment with its profile. The numbers are measured on the solid.
struct FrameMember {
    int segment = 0;                  // 1-based
    int position = 0;                 // row of the cut list
    int index = 1;                    // number among the members of the position
    std::string bodyName;             // "Pos<position>.<index>"
    FrameProfileChoice profile;
    gp_Pnt origin;                    // start of the segment
    gp_Dir direction;                 // along the segment
    gp_Dir xdir;                      // x of the section frame; y = direction x xdir
    double axisLength = 0.0;          // length of the segment between its vertices
    double length = 0.0;              // length of the member: its extent along the axis ("outer" length)
    double angle[2] = {0.0, 0.0};     // cut angles at the start and at the end, deg (0: square cut)
    std::string endKind[2] = {"square", "square"};  // square, miter, butt, overlap, trim
    double area = 0.0;                // section area, mm^2
    double massPerMeter = 0.0;        // kg/m at 7850 kg/m^3
    double tableMassPerMeter = 0.0;   // theoretical mass from the standard's table (0: none)
    double mass = 0.0;                // kg, from the volume of the solid
    TopoDS_Shape solid;               // not stored in the document, the body holds it
};

// A row of the cut list: members of the same profile, length and cut angles.
struct CutListRow {
    int position = 0;
    std::string standard, designation;
    double length = 0.0;              // mm
    double angle[2] = {0.0, 0.0};     // deg
    std::string endKind[2];
    int quantity = 0;
    double massEach = 0.0;            // kg
    double massTotal = 0.0;           // kg
    std::vector<int> segments;        // 1-based
    std::vector<std::string> bodies;  // names of the bodies
    // "member" for profile members; "EndCap", "Gusset", "Plate" for the parts of stage C2b (weldments.hpp): the
    // same row layout, `standard` holds the kind, `designation` the size, `length` is 0.
    std::string kind = "member";
};

// A plate part welded to the members: end cap, gusset or plate (docs/modeling/FRAMES.md, section 8).
struct WeldPart {
    std::string kind;        // "EndCap", "Gusset", "Plate"
    std::string bodyName;    // "Cap1", "Gus1", "Plt1"
    std::string host;        // body name of the member (the first member for a gusset)
    std::string host2;       // second member of a gusset
    std::string size;        // "t=5" with the other size keys, for the cut list
    double thickness = 0.0;  // mm
    double area = 0.0;       // mm^2, area of the contour (the base of the prism)
    double volume = 0.0;     // mm^3
    double mass = 0.0;       // kg, at kFrameSteelDensity
    TopoDS_Shape solid;      // not stored in the document
};

// A weld seam: cosmetic (a mark for the drawing) or a volume fillet weld (docs/modeling/FRAMES.md, section 9).
struct WeldSeam {
    std::string name;          // "W1"
    std::string kind;          // "cosmetic" or "fillet"
    std::string standard;      // "GOST 5264" or "GOST 14771"
    std::string designation;   // joint designation of the standard: "T1" (Latin or Cyrillic letters as typed)
    std::string bodyA, bodyB;  // the host and the attached body
    double leg = 0.0;          // k, mm
    double length = 0.0;       // mm, total length of the seam (dashes only for an intermittent seam)
    double dashLength = 0.0;   // intermittent seam: length of a dash, 0 = continuous
    double pitch = 0.0;        // intermittent seam: step of the dashes
    std::string pattern = "chain";  // "chain" (50Z100) or "staggered" (50/100)
    bool contour = false;      // closed contour sign (all round)
    bool field = false;        // assembly (field) seam flag
    bool visible = true;       // the symbol stands above the shelf (visible side) or below it
    double volume = 0.0;       // mm^3, fillet seam; 0 for a cosmetic one
    double mass = 0.0;         // kg
    int edgeCount = 0;
    gp_Pnt anchor;             // a point of the seam for the leader of the drawing
    std::vector<std::pair<gp_Pnt, gp_Pnt>> segments;  // the seam as short straight pieces, for the drawing
    std::vector<std::string> bodies;  // names of the weld solids of a fillet seam
};

struct FrameResult {
    std::vector<FrameMember> members;
    std::vector<CutListRow> rows;
    std::vector<std::string> warnings;
    std::vector<WeldPart> parts;      // caps, gussets and plates (stage C2b), in the order of the nodes
    std::vector<WeldSeam> welds;      // weld seams (stage C2b)
};

// Builds the members of a frame. Segments shorter than 1e-6 or curved edges are errors with the
// number of the segment.
Result<FrameResult> buildFrame(const std::vector<FrameSegment>& segments, const FrameSettings& settings);

// Groups the members into rows (a copy of `members` with position and index set) and names the bodies.
void groupCutList(std::vector<FrameMember>& members, std::vector<CutListRow>& rows);

// Appends the rows of the parts (end caps, gussets, plates) after the member rows of `frame.rows`: identical parts
// (kind and size) are one row. Any earlier part row is dropped first.
void appendPartRows(FrameResult& frame);

// CSV of a cut list: header "Position,Standard,Designation,Length mm,Angle 1 deg,Angle 2 deg,Quantity,
// Mass each kg,Mass total kg,Bodies", decimal point, RFC 4180 quoting.
std::string cutListCsv(const std::vector<CutListRow>& rows);

// Trim or extend of one member (node TrimExtendMember). The tool is a plane or a body.
struct TrimExtendSpec {
    std::string end = "nearest";      // "start", "end" or "nearest" to the tool
    bool usePlane = true;
    gp_Pln plane;
    TopoDS_Shape tool;                // body tool, when !usePlane
    double gap = 0.0;                 // stop this far from the plane
};

struct TrimExtendResult {
    TopoDS_Shape solid;
    int end = 0;                      // 0 start, 1 end: the end that changed
    double angle = 0.0;               // deg, of the new cut
    bool extended = false;            // true: the member grew, false: it was cut back
};

Result<TrimExtendResult> trimExtendMember(const FrameMember& member, const TopoDS_Shape& solid, const TrimExtendSpec& spec);

// Refreshes length, mass and the end at `end` of a member after its solid changed.
void measureMember(FrameMember& member);

}  // namespace bendcore::modeling
