#pragma once

// Outline and conventional images of threaded fasteners, washers and pins on assembly drawings:
// GOST 2.315-68 (simplified images of fasteners; the item is shown by its outline, chamfers and
// threads are simplified), thread lines by GOST 2.311-68, unsectioned items in sections by
// GOST 2.305-2008 (fasteners cut along the axis are not hatched). The paragraph and table numbers
// and the head/nut width convention (across corners e = 2s/sqrt(3)) must be checked against the
// editions: docs/STANDARDS_VERIFICATION.md (verified = false). Documentation: docs/drawing/ANNOTATIONS.md.
//
// The data (FastenerInfo) are plain dimensions: the assembly side fills them from the standard
// product tables (assembly_v2/fasteners.hpp); this module does not depend on the tables.

#include <bendcore/drawing_v2/gears.hpp>
#include <bendcore/drawing_v2/model.hpp>
#include <bendcore/drawing_v2/sections.hpp>
#include <bendcore/drawing_v2/symbol_lines.hpp>
#include <bendcore/drawing_v2/view_sheet.hpp>
#include <bendcore/drawing_v2/views.hpp>
#include <bendcore/modeling/naming.hpp>

#include <cstddef>
#include <functional>
#include <optional>
#include <vector>

namespace bendcore::drawing_v2::annotations {

enum class FastenerShape {
    HexBolt,          // hex head bolt
    SocketHeadScrew,  // cap screw with a hexagon socket
    HexNut,
    PlainWasher,
    SpringWasher,     // split lock washer: shown as a plain ring of width b and thickness s
    ParallelPin,
};

// A fastener of an assembly (world coordinates, mm). origin is the centre of the outer face of the
// head / nut / washer / pin end; axis (unit) points from that face to the free end of the shank.
struct FastenerInfo {
    std::size_t child = 0;  // child shape of the assembly compound (ModelSnapshot::childOwner)
    FastenerShape shape = FastenerShape::HexBolt;
    views::Vec3 origin;
    views::Vec3 axis{0, 0, 1};
    double d = 0.0;         // nominal thread diameter / pin diameter
    double length = 0.0;    // bolt, screw: shank length l below the head; pin: length; others: 0
    double headHeight = 0.0;      // k of the head, m of the nut, h of the washer
    double acrossFlats = 0.0;     // s of a hex head or nut; socket size of a cap screw
    double headDiameter = 0.0;    // dk of a cap screw head
    double outerDiameter = 0.0;   // washers: outer diameter
    double innerDiameter = 0.0;   // washers: inner diameter
    double minorDiameter = 0.0;   // bolt/screw: d3 of the external thread; nut: D1 of the internal thread
    double threadLength = 0.0;    // length of the thread from the free end (0: no thread line)
    double chamfer = 0.0;         // pin: chamfer at the ends
};

// Standard fastener of the assembly library (assembly_v2/fasteners.hpp: faces named "Fastener:<role>", axis Z in
// the frame of the definition) read from its element map: the kind by the face roles, d / s / k / l / washer
// diameters from the named faces (planes, cylinders, hexagon flats), the thread from the "thread.*" attributes.
// Coordinates are those of the definition; the caller moves origin and axis to the placement. nullopt - the map
// has no fastener faces or lacks a face the kind needs.
std::optional<FastenerInfo> recognizeFastener(const modeling::NamedShape& map);

// Values derived from the dimensions (formulas independent of the drawing code).
double fastenerAcrossCorners(const FastenerInfo& f);  // e = s * 2 / sqrt(3)
double fastenerTotalLength(const FastenerInfo& f);    // along the axis

enum class FastenerView { Side, EndHead, EndFree };  // axis in the plane / seen from the head side / from the free end

struct FastenerImage {
    std::size_t fastener = 0;  // index in the list passed to fastenerImages
    FastenerInfo info;
    FastenerView view = FastenerView::Side;
    Point2 origin;             // outer face centre on the view, mm of the model
    Point2 axis{1.0, 0.0};     // unit axis direction on the view (Side only)
};

// Fasteners whose axis is parallel to the view plane (|axis . toward| <= angularTolerance: Side) or
// perpendicular to it (|axis . toward| >= 1 - angularTolerance: EndHead when the axis points away from the
// viewer, EndFree otherwise). Oblique fasteners are skipped.
std::vector<FastenerImage> fastenerImages(const std::vector<FastenerInfo>& fasteners, const views::ViewFrame& frame,
                                          double angularTolerance = 1e-6);

// Fasteners whose axis lies in the cutting plane (distance <= 1e-6 mm, axis perpendicular to the sight
// direction): their section regions are not hatched (GOST 2.305). Always Side images.
std::vector<FastenerImage> fastenerImagesInSection(const std::vector<FastenerInfo>& fasteners,
                                                   const views::ViewFrame& frame, const views::CuttingPlane& plane,
                                                   double angularTolerance = 1e-6);

enum class FastenerStyle {
    Simplified,    // outline of the item (GOST 2.315 simplified image)
    Conventional,  // axis line, a short thick line at the head and a cross in the end view (small scale)
    Auto,          // Conventional when d on the sheet <= conventionalMaxDiameter, otherwise Simplified
};

struct FastenerOptions {
    FastenerStyle style = FastenerStyle::Auto;
    double conventionalMaxDiameter = 2.0;  // mm on the sheet
};

std::vector<SymbolLine> fastenerLines(const FastenerImage& image, const views::SheetView& view,
                                      const views::RenderOptions& options = {}, const FastenerOptions& style = {});
Status renderFasteners(Drawing& drawing, const views::SheetView& view, const std::vector<FastenerImage>& images,
                       const views::RenderOptions& options = {}, const FastenerOptions& style = {});

// Section with unsectioned fasteners: regions of the fastener children and their edges are removed
// (the fastener is drawn by fastenerLines instead of being hatched). childOf maps an edge to a child.
views::SectionView withUnsectionedFasteners(const views::SectionView& section, const std::vector<FastenerImage>& images,
                                            const EdgeChildOf& childOf);

}  // namespace bendcore::drawing_v2::annotations
