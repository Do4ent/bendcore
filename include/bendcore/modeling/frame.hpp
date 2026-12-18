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
};

struct FrameResult {
    std::vector<FrameMember> members;
    std::vector<CutListRow> rows;
    std::vector<std::string> warnings;
};

// Builds the members of a frame. Segments shorter than 1e-6 or curved edges are errors with the
// number of the segment.
Result<FrameResult> buildFrame(const std::vector<FrameSegment>& segments, const FrameSettings& settings);

// Groups the members into rows (a copy of `members` with position and index set) and names the bodies.
void groupCutList(std::vector<FrameMember>& members, std::vector<CutListRow>& rows);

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
