// Library of structural profiles for frames (docs/modeling/FRAMES.md). Sizes are typed in by hand
// (verified = false, docs/STANDARDS_VERIFICATION.md); the sections are built from the dimensions of a
// row, with root and toe radii and the slope of the flanges.

#include <bendcore/modeling/frame_profiles.hpp>

#include <BRepAlgoAPI_Cut.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepFilletAPI_MakeFillet2d.hxx>
#include <BRepGProp.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <Standard_Failure.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Vertex.hxx>
#include <gp_Ax2.hxx>
#include <gp_Circ.hxx>
#include <gp_Pnt.hxx>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace bendcore::modeling {

const char* toString(ProfileKind kind) noexcept {
    switch (kind) {
        case ProfileKind::EqualAngle: return "equalAngle";
        case ProfileKind::UnequalAngle: return "unequalAngle";
        case ProfileKind::Channel: return "channel";
        case ProfileKind::IBeam: return "ibeam";
        case ProfileKind::RectHollow: return "rectHollow";
        case ProfileKind::Pipe: return "pipe";
        case ProfileKind::FlatBar: return "flatBar";
        case ProfileKind::RoundBar: return "roundBar";
    }
    return "";
}

namespace {

using S = ProfileSize;

// {designation, h, b, s, t, R, r, slope, mass}
std::vector<ProfileStandard> makeStandards() {
    std::vector<ProfileStandard> all;
    const char* hand = "typed in by hand from memory of the standard; not compared with the printed edition";

    all.push_back({"GOST 8509", "Equal-leg hot-rolled angles", hand, ProfileKind::EqualAngle, false,
                   {S{"20x20x3", 20, 20, 0, 3, 3.5, 1.2, 0, 0.89},     S{"25x25x4", 25, 25, 0, 4, 3.5, 1.2, 0, 1.46},
                    S{"32x32x4", 32, 32, 0, 4, 4.5, 1.5, 0, 1.91},     S{"40x40x4", 40, 40, 0, 4, 5, 1.7, 0, 2.42},
                    S{"45x45x5", 45, 45, 0, 5, 5, 1.7, 0, 3.37},       S{"50x50x5", 50, 50, 0, 5, 5.5, 1.8, 0, 3.77},
                    S{"63x63x5", 63, 63, 0, 5, 7, 2.3, 0, 4.81},       S{"63x63x6", 63, 63, 0, 6, 7, 2.3, 0, 5.72},
                    S{"70x70x5", 70, 70, 0, 5, 8, 2.7, 0, 5.38},       S{"75x75x6", 75, 75, 0, 6, 9, 3, 0, 6.89},
                    S{"80x80x6", 80, 80, 0, 6, 9, 3, 0, 7.36},         S{"90x90x7", 90, 90, 0, 7, 10, 3.3, 0, 9.64},
                    S{"100x100x8", 100, 100, 0, 8, 12, 4, 0, 12.2},    S{"100x100x10", 100, 100, 0, 10, 12, 4, 0, 15.1},
                    S{"125x125x10", 125, 125, 0, 10, 14, 4.6, 0, 19.1}}});
    all.push_back({"GOST 8510", "Unequal-leg hot-rolled angles (B x b x t)", hand, ProfileKind::UnequalAngle, false,
                   {S{"25x16x3", 25, 16, 0, 3, 3.5, 1.2, 0, 0.91},    S{"40x25x4", 40, 25, 0, 4, 4, 1.3, 0, 1.94},
                    S{"50x32x4", 50, 32, 0, 4, 5.5, 1.8, 0, 2.49},    S{"63x40x5", 63, 40, 0, 5, 6, 2, 0, 3.87},
                    S{"75x50x5", 75, 50, 0, 5, 6, 2, 0, 4.79},        S{"80x50x5", 80, 50, 0, 5, 6, 2, 0, 4.99},
                    S{"90x56x6", 90, 56, 0, 6, 7, 2.3, 0, 6.70},      S{"100x63x6", 100, 63, 0, 6, 7, 2.3, 0, 7.53},
                    S{"125x80x8", 125, 80, 0, 8, 9, 3, 0, 12.5},      S{"160x100x10", 160, 100, 0, 10, 10, 3.3, 0, 19.8}}});
    all.push_back({"EN 10056", "Hot-rolled angles, equal and unequal (EN 10056-1)", hand, ProfileKind::UnequalAngle, false,
                   {S{"L30x30x3", 30, 30, 0, 3, 5, 2.5, 0, 1.36},     S{"L40x40x4", 40, 40, 0, 4, 6, 3, 0, 2.42},
                    S{"L50x50x5", 50, 50, 0, 5, 7, 3.5, 0, 3.77},     S{"L60x60x6", 60, 60, 0, 6, 8, 4, 0, 5.42},
                    S{"L70x70x7", 70, 70, 0, 7, 9, 4.5, 0, 7.38},     S{"L80x80x8", 80, 80, 0, 8, 10, 5, 0, 9.63},
                    S{"L100x100x10", 100, 100, 0, 10, 12, 6, 0, 15.1}, S{"L120x120x12", 120, 120, 0, 12, 13, 6.5, 0, 21.6},
                    S{"L65x50x5", 65, 50, 0, 5, 6, 3, 0, 4.35},       S{"L75x50x6", 75, 50, 0, 6, 7, 3.5, 0, 5.65},
                    S{"L100x75x8", 100, 75, 0, 8, 10, 5, 0, 10.6},    S{"L120x80x10", 120, 80, 0, 10, 11, 5.5, 0, 15.0}}});
    all.push_back({"GOST 8240", "Hot-rolled channels, series U (sloped flanges)", hand, ProfileKind::Channel, false,
                   {S{"No 5", 50, 32, 4.4, 7.0, 6, 2.5, 10, 4.84},    S{"No 6.5", 65, 36, 4.4, 7.2, 6, 2.5, 10, 5.90},
                    S{"No 8", 80, 40, 4.5, 7.4, 6.5, 2.5, 10, 7.05},  S{"No 10", 100, 46, 4.5, 7.6, 7, 3, 10, 8.59},
                    S{"No 12", 120, 52, 4.8, 7.8, 7.5, 3, 10, 10.4},  S{"No 14", 140, 58, 4.9, 8.1, 8, 3, 10, 12.3},
                    S{"No 16", 160, 64, 5.0, 8.4, 8.5, 3.5, 10, 14.2}, S{"No 18", 180, 70, 5.1, 8.7, 9, 3.5, 10, 16.3},
                    S{"No 20", 200, 76, 5.2, 9.0, 9.5, 4, 10, 18.4},  S{"No 22", 220, 82, 5.4, 9.5, 10, 4, 10, 21.0},
                    S{"No 24", 240, 90, 5.6, 10.0, 10.5, 4, 10, 24.0}, S{"No 27", 270, 95, 6.0, 10.5, 11, 4.5, 10, 27.7},
                    S{"No 30", 300, 100, 6.5, 11.0, 12, 5, 10, 31.8}}});
    all.push_back({"EN 10279", "Hot-rolled channels UPN (dimensions of EN 10365)", hand, ProfileKind::Channel, false,
                   {S{"UPN 80", 80, 45, 6, 8, 8, 4, 8, 8.64},        S{"UPN 100", 100, 50, 6, 8.5, 8.5, 4.5, 8, 10.6},
                    S{"UPN 120", 120, 55, 7, 9, 9, 4.5, 8, 13.4},    S{"UPN 140", 140, 60, 7, 10, 10, 5, 8, 16.0},
                    S{"UPN 160", 160, 65, 7.5, 10.5, 10.5, 5.5, 8, 18.8}, S{"UPN 180", 180, 70, 8, 11, 11, 5.5, 8, 22.0},
                    S{"UPN 200", 200, 75, 8.5, 11.5, 11.5, 6, 8, 25.3}, S{"UPN 240", 240, 85, 9.5, 13, 13, 6.5, 8, 33.2},
                    S{"UPN 300", 300, 100, 10, 16, 16, 8, 8, 46.2}}});
    all.back().thicknessAtHalfWidth = true;
    all.push_back({"GOST 8239", "Hot-rolled I-beams, normal series (sloped flanges)", hand, ProfileKind::IBeam, false,
                   {S{"No 10", 100, 55, 4.5, 7.2, 7, 2.5, 12, 9.46}, S{"No 12", 120, 64, 4.8, 7.3, 7.5, 3, 12, 11.5},
                    S{"No 14", 140, 73, 4.9, 7.5, 8, 3, 12, 13.7},   S{"No 16", 160, 81, 5.0, 7.8, 8.5, 3.5, 12, 15.9},
                    S{"No 18", 180, 90, 5.1, 8.1, 9, 3.5, 12, 18.4}, S{"No 20", 200, 100, 5.2, 8.4, 9.5, 4, 12, 21.0},
                    S{"No 22", 220, 110, 5.4, 8.7, 10, 4, 12, 24.0}, S{"No 24", 240, 115, 5.6, 9.5, 10.5, 4, 12, 27.3},
                    S{"No 27", 270, 125, 6.0, 9.8, 11, 4.5, 12, 31.5}, S{"No 30", 300, 135, 6.5, 10.2, 12, 5, 12, 36.5}}});
    all.push_back({"GOST 26020", "Hot-rolled I-beams with parallel flanges (series B1)", hand, ProfileKind::IBeam, false,
                   {S{"10B1", 100, 55, 4.1, 5.7, 7, 0, 0, 8.1},      S{"12B1", 117, 64, 3.8, 5.1, 7, 0, 0, 8.7},
                    S{"14B1", 137, 73, 3.8, 5.6, 7, 0, 0, 10.5},     S{"16B1", 160, 82, 5.0, 7.4, 9, 0, 0, 15.8},
                    S{"20B1", 200, 100, 5.5, 8.0, 7, 0, 0, 21.0},    S{"25B1", 248, 124, 5.0, 8.0, 12, 0, 0, 25.7}}});
    all.push_back({"EN 10365", "Hot-rolled I and H sections IPE, HEA, HEB", hand, ProfileKind::IBeam, false,
                   {S{"IPE 80", 80, 46, 3.8, 5.2, 5, 0, 0, 6.0},     S{"IPE 100", 100, 55, 4.1, 5.7, 7, 0, 0, 8.1},
                    S{"IPE 120", 120, 64, 4.4, 6.3, 7, 0, 0, 10.4},  S{"IPE 140", 140, 73, 4.7, 6.9, 7, 0, 0, 12.9},
                    S{"IPE 160", 160, 82, 5.0, 7.4, 9, 0, 0, 15.8},  S{"IPE 180", 180, 91, 5.3, 8.0, 9, 0, 0, 18.8},
                    S{"IPE 200", 200, 100, 5.6, 8.5, 12, 0, 0, 22.4}, S{"IPE 240", 240, 120, 6.2, 9.8, 15, 0, 0, 30.7},
                    S{"IPE 300", 300, 150, 7.1, 10.7, 15, 0, 0, 42.2}, S{"HEA 100", 96, 100, 5, 8, 12, 0, 0, 16.7},
                    S{"HEA 120", 114, 120, 5, 8, 12, 0, 0, 19.9},    S{"HEA 140", 133, 140, 5.5, 8.5, 12, 0, 0, 24.7},
                    S{"HEA 160", 152, 160, 6, 9, 15, 0, 0, 30.4},    S{"HEA 200", 190, 200, 6.5, 10, 18, 0, 0, 42.3},
                    S{"HEA 240", 230, 240, 7.5, 12, 21, 0, 0, 60.3}, S{"HEA 300", 290, 300, 8.5, 14, 27, 0, 0, 88.3},
                    S{"HEB 100", 100, 100, 6, 10, 12, 0, 0, 20.4},   S{"HEB 120", 120, 120, 6.5, 11, 12, 0, 0, 26.7},
                    S{"HEB 140", 140, 140, 7, 12, 12, 0, 0, 33.7},   S{"HEB 160", 160, 160, 8, 13, 15, 0, 0, 42.6},
                    S{"HEB 200", 200, 200, 9, 15, 18, 0, 0, 61.3},   S{"HEB 240", 240, 240, 10, 17, 21, 0, 0, 83.2},
                    S{"HEB 300", 300, 300, 11, 19, 27, 0, 0, 117.0}}});

    // Hollow sections: outer radius 2t (t <= 6), 2.5t (t <= 10), 3t above; inner radius = outer - t.
    auto hollow = [](const char* name, double b, double h, double t, double mass) {
        const double ro = t <= 6 ? 2 * t : t <= 10 ? 2.5 * t : 3 * t;
        return S{name, h, b, 0, t, ro, ro - t, 0, mass};
    };
    all.push_back({"GOST 30245", "Cold-formed welded square and rectangular hollow sections (b x h x t)",
                   "typed in by hand; radii 2t and t as in the mass formula of the market tables", ProfileKind::RectHollow, false,
                   {hollow("20x20x2", 20, 20, 2, 1.05), hollow("30x30x2", 30, 30, 2, 1.68), hollow("40x40x2", 40, 40, 2, 2.31),
                    hollow("40x40x3", 40, 40, 3, 3.30), hollow("50x50x3", 50, 50, 3, 4.25), hollow("60x60x3", 60, 60, 3, 5.19),
                    hollow("60x60x4", 60, 60, 4, 6.71), hollow("80x80x4", 80, 80, 4, 9.22), hollow("100x100x4", 100, 100, 4, 11.73),
                    hollow("100x100x5", 100, 100, 5, 14.41), hollow("120x120x5", 120, 120, 5, 17.55),
                    hollow("40x20x2", 40, 20, 2, 1.68), hollow("60x40x3", 60, 40, 3, 4.25), hollow("80x40x3", 80, 40, 3, 5.19),
                    hollow("100x50x4", 100, 50, 4, 8.59), hollow("120x80x5", 120, 80, 5, 14.41)}});
    all.push_back({"EN 10219", "Cold-formed welded structural hollow sections (b x h x t); the table gives no masses",
                   "typed in by hand; radii 2t / 2.5t / 3t as in EN 10219-2", ProfileKind::RectHollow, false,
                   {hollow("40x40x3", 40, 40, 3, 0), hollow("50x50x4", 50, 50, 4, 0), hollow("60x60x5", 60, 60, 5, 0),
                    hollow("80x80x5", 80, 80, 5, 0), hollow("100x100x6", 100, 100, 6, 0), hollow("120x120x8", 120, 120, 8, 0),
                    hollow("60x40x4", 60, 40, 4, 0), hollow("80x40x4", 80, 40, 4, 0), hollow("100x60x5", 100, 60, 5, 0),
                    hollow("120x80x6", 120, 80, 6, 0)}});

    auto pipe = [](const char* name, double d, double t, double mass) { return S{name, d, 0, 0, t, 0, 0, 0, mass}; };
    const char* pipeNote = "typed in by hand; table masses are 0.02466 t (D - t) at density 7850 kg/m3";
    all.push_back({"GOST 8732", "Hot-formed seamless steel pipes (D x t)", pipeNote, ProfileKind::Pipe, false,
                   {pipe("32x3", 32, 3, 2.15), pipe("38x3", 38, 3, 2.59), pipe("42x3.5", 42, 3.5, 3.32), pipe("45x3.5", 45, 3.5, 3.58),
                    pipe("48x4", 48, 4, 4.34), pipe("57x3.5", 57, 3.5, 4.62), pipe("57x4", 57, 4, 5.23), pipe("76x4", 76, 4, 7.10),
                    pipe("89x4", 89, 4, 8.38), pipe("89x5", 89, 5, 10.36), pipe("108x4", 108, 4, 10.26), pipe("108x5", 108, 5, 12.70),
                    pipe("133x4", 133, 4, 12.72), pipe("159x4.5", 159, 4.5, 17.14), pipe("159x6", 159, 6, 22.64),
                    pipe("219x6", 219, 6, 31.52), pipe("273x8", 273, 8, 52.28)}});
    all.push_back({"GOST 10704", "Electric-welded straight-seam steel pipes (D x t)", pipeNote, ProfileKind::Pipe, false,
                   {pipe("20x2", 20, 2, 0.89), pipe("25x2", 25, 2, 1.13), pipe("32x2", 32, 2, 1.48), pipe("40x2", 40, 2, 1.87),
                    pipe("50x2", 50, 2, 2.37), pipe("57x3", 57, 3, 3.99), pipe("76x3", 76, 3, 5.40), pipe("89x3", 89, 3, 6.36),
                    pipe("108x3.5", 108, 3.5, 9.02), pipe("133x4", 133, 4, 12.72), pipe("159x4.5", 159, 4.5, 17.14)}});
    all.push_back({"GOST 3262", "Water and gas steel pipes, ordinary series (D x t)", pipeNote, ProfileKind::Pipe, false,
                   {pipe("21.3x2.8", 21.3, 2.8, 1.28), pipe("26.8x2.8", 26.8, 2.8, 1.66), pipe("33.5x3.2", 33.5, 3.2, 2.39),
                    pipe("42.3x3.2", 42.3, 3.2, 3.09), pipe("48x3.5", 48, 3.5, 3.84), pipe("60x3.5", 60, 3.5, 4.88),
                    pipe("75.5x4", 75.5, 4, 7.05), pipe("88.5x4", 88.5, 4, 8.34), pipe("114x4.5", 114, 4.5, 12.15)}});
    auto flat = [](const char* name, double b, double t, double mass) { return S{name, 0, b, 0, t, 0, 0, 0, mass}; };
    all.push_back({"GOST 103", "Hot-rolled flat bars (b x t)", "typed in by hand; masses 0.00785 b t", ProfileKind::FlatBar, false,
                   {flat("20x4", 20, 4, 0.628), flat("25x4", 25, 4, 0.785), flat("30x4", 30, 4, 0.942), flat("40x4", 40, 4, 1.256),
                    flat("40x5", 40, 5, 1.57), flat("50x5", 50, 5, 1.962), flat("50x6", 50, 6, 2.355), flat("60x6", 60, 6, 2.826),
                    flat("80x6", 80, 6, 3.768), flat("100x8", 100, 8, 6.28)}});
    auto round = [](const char* name, double d, double mass) { return S{name, d, 0, 0, 0, 0, 0, 0, mass}; };
    all.push_back({"GOST 2590", "Hot-rolled round bars (diameter)", "typed in by hand; masses 0.00617 d^2", ProfileKind::RoundBar, false,
                   {round("10", 10, 0.62), round("12", 12, 0.89), round("14", 14, 1.21), round("16", 16, 1.58), round("18", 18, 2.0),
                    round("20", 20, 2.47), round("25", 25, 3.86), round("30", 30, 5.55), round("40", 40, 9.87), round("50", 50, 15.43)}});
    return all;
}

using Pt = std::pair<double, double>;

Result<TopoDS_Face> polygonFace(const std::vector<Pt>& pts) {
    BRepBuilderAPI_MakePolygon poly;
    for (const auto& p : pts) poly.Add(gp_Pnt(p.first, p.second, 0));
    poly.Close();
    if (!poly.IsDone()) return Error{ErrorCode::InvalidInput, "profile outline is degenerate"};
    BRepBuilderAPI_MakeFace face(poly.Wire(), true);
    if (!face.IsDone()) return Error{ErrorCode::InvalidInput, "profile outline does not make a face"};
    return face.Face();
}

// Rounds the vertices of a polygon face; radii[i] belongs to pts[i] (0: sharp).
Result<TopoDS_Face> roundedPolygon(const std::vector<Pt>& pts, const std::vector<double>& radii) {
    auto face = polygonFace(pts);
    if (!face) return face.error();
    BRepFilletAPI_MakeFillet2d fillet(face.value());
    for (std::size_t i = 0; i < pts.size(); ++i) {
        if (radii[i] <= 0) continue;
        TopoDS_Vertex found;
        double best = 1e-6;
        for (TopExp_Explorer ex(face.value(), TopAbs_VERTEX); ex.More(); ex.Next()) {
            const gp_Pnt p = BRep_Tool::Pnt(TopoDS::Vertex(ex.Current()));
            const double d = std::hypot(p.X() - pts[i].first, p.Y() - pts[i].second);
            if (d < best) {
                best = d;
                found = TopoDS::Vertex(ex.Current());
            }
        }
        if (found.IsNull()) continue;
        fillet.AddFillet(found, radii[i]);
    }
    fillet.Build();
    if (!fillet.IsDone()) return Error{ErrorCode::InvalidInput, "profile radius does not fit the section"};
    TopExp_Explorer ex(fillet.Shape(), TopAbs_FACE);
    if (!ex.More()) return Error{ErrorCode::InvalidInput, "profile radius does not fit the section"};
    return TopoDS::Face(ex.Current());
}

Result<TopoDS_Face> ring(const TopoDS_Face& outer, const TopoDS_Face& inner) {
    BRepAlgoAPI_Cut cut(outer, inner);
    if (!cut.IsDone()) return Error{ErrorCode::OperationFailed, "hollow profile: the wall is not made"};
    TopExp_Explorer ex(cut.Shape(), TopAbs_FACE);
    if (!ex.More()) return Error{ErrorCode::OperationFailed, "hollow profile: the wall is not made"};
    return TopoDS::Face(ex.Current());
}

TopoDS_Face disc(double cx, double cy, double r) {
    const gp_Circ c(gp_Ax2(gp_Pnt(cx, cy, 0), gp_Dir(0, 0, 1)), r);
    BRepBuilderAPI_MakeWire w(BRepBuilderAPI_MakeEdge(c).Edge());
    return BRepBuilderAPI_MakeFace(w.Wire(), true).Face();
}

}  // namespace

const std::vector<ProfileStandard>& frameProfileStandards() {
    static const std::vector<ProfileStandard> all = makeStandards();
    return all;
}

std::vector<StandardTableInfo> frameProfileTables() {
    std::vector<StandardTableInfo> out;
    for (const auto& s : frameProfileStandards()) out.push_back({s.id, s.title, s.source, s.verified});
    return out;
}

Result<const ProfileStandard*> findProfileStandard(const std::string& id) {
    for (const auto& s : frameProfileStandards())
        if (s.id == id) return &s;
    std::string list;
    for (const auto& s : frameProfileStandards()) list += (list.empty() ? "" : ", ") + s.id;
    return Error{ErrorCode::Unsupported, "unknown profile standard '" + id + "'; the library has: " + list};
}

Result<ProfileSize> findProfileSize(const std::string& standard, const std::string& designation) {
    auto st = findProfileStandard(standard);
    if (!st) return st.error();
    for (const auto& s : st.value()->sizes)
        if (s.designation == designation) return s;
    std::string list;
    for (const auto& s : st.value()->sizes) list += (list.empty() ? "" : ", ") + s.designation;
    return Error{ErrorCode::Unsupported, standard + " has no size '" + designation + "'; the table has: " + list};
}

Result<TopoDS_Face> profileSection(const ProfileStandard& standard, const ProfileSize& z) {
    try {
        switch (standard.kind) {
            case ProfileKind::EqualAngle:
            case ProfileKind::UnequalAngle: {
                const double B = z.h, H = z.b, t = z.t;
                if (!(t > 0 && B > t && H > t)) return Error{ErrorCode::InvalidInput, "angle: legs must exceed the thickness"};
                return roundedPolygon({{0, 0}, {B, 0}, {B, t}, {t, t}, {t, H}, {0, H}}, {0, 0, z.r, z.R, z.r, 0});
            }
            case ProfileKind::Channel: {
                const double h = z.h, b = z.b, s = z.s, t = z.t, k = z.slope / 100.0;
                const double xt = standard.thicknessAtHalfWidth ? b / 2.0 : (b + s) / 2.0;  // where t is measured
                const double tTip = t - k * (b - xt), tRoot = t + k * (xt - s);
                if (!(tTip > 0 && 2 * tRoot < h && s < b)) return Error{ErrorCode::InvalidInput, "channel: inconsistent dimensions"};
                return roundedPolygon({{0, 0}, {b, 0}, {b, tTip}, {s, tRoot}, {s, h - tRoot}, {b, h - tTip}, {b, h}, {0, h}},
                                      {0, 0, z.r, z.R, z.R, z.r, 0, 0});
            }
            case ProfileKind::IBeam: {
                const double h = z.h, b = z.b, s = z.s, t = z.t, k = z.slope / 100.0;
                const double tTip = t - k * (b - s) / 4.0, tRoot = t + k * (b - s) / 4.0;
                const double x0 = (b - s) / 2.0, x1 = (b + s) / 2.0;
                if (!(tTip > 0 && 2 * tRoot < h && s < b)) return Error{ErrorCode::InvalidInput, "I-beam: inconsistent dimensions"};
                return roundedPolygon({{0, 0}, {b, 0}, {b, tTip}, {x1, tRoot}, {x1, h - tRoot}, {b, h - tTip}, {b, h}, {0, h},
                                       {0, h - tTip}, {x0, h - tRoot}, {x0, tRoot}, {0, tTip}},
                                      {0, 0, z.r, z.R, z.R, z.r, 0, 0, z.r, z.R, z.R, z.r});
            }
            case ProfileKind::RectHollow: {
                const double b = z.b, h = z.h, t = z.t;
                if (!(t > 0 && 2 * t < std::min(b, h))) return Error{ErrorCode::InvalidInput, "hollow section: the wall is too thick"};
                auto outer = roundedPolygon({{0, 0}, {b, 0}, {b, h}, {0, h}}, {z.R, z.R, z.R, z.R});
                if (!outer) return outer.error();
                auto inner = roundedPolygon({{t, t}, {b - t, t}, {b - t, h - t}, {t, h - t}}, {z.r, z.r, z.r, z.r});
                if (!inner) return inner.error();
                return ring(outer.value(), inner.value());
            }
            case ProfileKind::Pipe: {
                const double d = z.h, t = z.t;
                if (!(t > 0 && 2 * t < d)) return Error{ErrorCode::InvalidInput, "pipe: the wall is too thick"};
                return ring(disc(d / 2, d / 2, d / 2), disc(d / 2, d / 2, d / 2 - t));
            }
            case ProfileKind::FlatBar: {
                auto f = polygonFace({{0, 0}, {z.b, 0}, {z.b, z.t}, {0, z.t}});
                return f;
            }
            case ProfileKind::RoundBar: return disc(z.h / 2, z.h / 2, z.h / 2);
        }
    } catch (const Standard_Failure& f) {
        return Error{ErrorCode::OperationFailed, std::string("profile section: ") + f.GetMessageString()};
    }
    return Error{ErrorCode::Unsupported, "unknown profile kind"};
}

double profileArea(const TopoDS_Face& section) {
    GProp_GProps p;
    BRepGProp::SurfaceProperties(section, p);
    return p.Mass();
}

std::vector<std::string> profileAnchorNames() {
    return {"centroid", "center", "corner1", "corner2", "corner3", "corner4", "mid1", "mid2", "mid3", "mid4"};
}

Result<std::pair<double, double>> profileAnchor(const TopoDS_Face& section, const std::string& anchor) {
    Bnd_Box box;
    BRepBndLib::AddOptimal(section, box, false, false);
    if (box.IsVoid()) return Error{ErrorCode::InvalidInput, "empty profile section"};
    double x0, y0, z0, x1, y1, z1;
    box.Get(x0, y0, z0, x1, y1, z1);
    const double cx = (x0 + x1) / 2, cy = (y0 + y1) / 2;
    if (anchor == "centroid") {
        GProp_GProps p;
        BRepGProp::SurfaceProperties(section, p);
        return std::pair<double, double>{p.CentreOfMass().X(), p.CentreOfMass().Y()};
    }
    if (anchor == "center") return std::pair<double, double>{cx, cy};
    if (anchor == "corner1") return std::pair<double, double>{x0, y0};
    if (anchor == "corner2") return std::pair<double, double>{x1, y0};
    if (anchor == "corner3") return std::pair<double, double>{x1, y1};
    if (anchor == "corner4") return std::pair<double, double>{x0, y1};
    if (anchor == "mid1") return std::pair<double, double>{cx, y0};
    if (anchor == "mid2") return std::pair<double, double>{x1, cy};
    if (anchor == "mid3") return std::pair<double, double>{cx, y1};
    if (anchor == "mid4") return std::pair<double, double>{x0, cy};
    std::string list;
    for (const auto& n : profileAnchorNames()) list += (list.empty() ? "" : ", ") + n;
    return Error{ErrorCode::InvalidInput, "unknown profile anchor '" + anchor + "'; use one of: " + list};
}

}  // namespace bendcore::modeling
