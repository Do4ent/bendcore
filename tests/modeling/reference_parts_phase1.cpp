// Reference parts of phase 1 (docs/modeling/REFERENCE_PARTS.md, parts 1-13): bracket, shaft,
// flange, cover, housing, counterbored plate, pulley, bushing, support, grid plate, drafted
// boss, plate with swept grip, ribbed bracket. Each part is built through the part document;
// the volume is an analytic formula written out from the dimensions (never measured by OCCT).
// One copy of the builders serves test_modeling_document_reference_parts.cpp (volumes,
// scenarios, references, STEP) and the drawing kits (tests/drawing_v2/); phase 2 parts are in
// reference_parts_phase2.cpp.

#include "reference_parts.hpp"

#include <cmath>

namespace bendcore::modeling::refparts {

namespace {

ReferencePart bracket() {
    ReferencePart p;
    p.name = "bracket";
    p.base = {{"A", 60}, {"B", 50}, {"T", 8}, {"Wd", 30}, {"r", 4}, {"hx", 40}, {"d", 8}};
    p.volume = [](const Values& v) {
        const double A = v.at("A"), B = v.at("B"), T = v.at("T"), Wd = v.at("Wd"), r = v.at("r"), d = v.at("d");
        return (A * T + (B - T) * T) * Wd + filletLoss(r, Wd) - kPi * d * d / 4 * T;
    };
    p.build = [](PartDocument& doc) {
        SketchBuilder b;
        b.fixedPolygon({{"0", "0"}, {"A", "0"}, {"A", "T"}, {"T", "T"}, {"T", "B"}, {"0", "B"}});
        add(doc, sketchSpec("Profile", "XZ", b.build()));
        add(doc, extrudeSpec("Body", "Profile", {{"extent", "symmetric"}}, {{"distance", "Wd"}}));
        NamedShape s = built(doc);
        add(doc, {"Fillet", "InnerRound", "", {{"radius", "r"}}, {{"edges", {refTo(s, singleLine(s.shape(), 1, 8, 8))}}}, {}, false});
        s = built(doc);
        const TopoReference top = refTo(s, planarFace(s.shape(), gp::DZ(), 8));
        SketchBuilder hb;
        hb.point("hx", "0", true);
        add(doc, faceSketch("HoleSketch", top, "0", "0", "T", hb.build()));
        FeatureSpec hole{"Hole", "MountHole", "", {{"diameter", "d"}}, {{"face", {top}}}, {{"end", "through"}}, false};
        hole.links = {{"sketch", "HoleSketch"}};
        add(doc, hole);
    };
    p.scenarios = {{"longer leg", {{"A", 80}}},       {"shorter upright", {{"B", 40}}}, {"thicker", {{"T", 10}}},
                   {"wider", {{"Wd", 40}}},           {"bigger fillet", {{"r", 6}}},     {"hole moved", {{"hx", 30}}},
                   {"bigger hole", {{"d", 10}}},      {"all legs", {{"A", 70}, {"B", 60}, {"T", 6}}}};
    return p;
}

ReferencePart shaft() {
    ReferencePart p;
    p.name = "shaft with keyway";
    p.base = {{"L", 100}, {"L1", 60}, {"R1", 15}, {"R2", 10}, {"lk", 30}, {"b", 6}, {"t", 4}, {"kx", 25}, {"c", 1.5}};
    p.volume = [](const Values& v) {
        const double R = v.at("R1"), b = v.at("b"), t = v.at("t");
        const double section = (b / 2) * std::sqrt(R * R - b * b / 4) + R * R * std::asin(b / (2 * R)) - b * (R - t);
        return kPi * R * R * v.at("L1") + kPi * v.at("R2") * v.at("R2") * (v.at("L") - v.at("L1")) - v.at("lk") * section -
               ringChamfer(v.at("c"), R, 1) - ringChamfer(v.at("c"), v.at("R2"), 1);
    };
    p.build = [](PartDocument& doc) {
        SketchBuilder b;
        b.fixedPolygon({{"0", "0"}, {"L", "0"}, {"L", "R2"}, {"L1", "R2"}, {"L1", "R1"}, {"0", "R1"}});
        add(doc, sketchSpec("Profile", "XZ", b.build()));
        add(doc, {"Revolve", "Body", "", {}, {}, {{"axis", "X"}}, false, {{"sketch", "Profile"}}});
        add(doc, {"DatumPlane", "KeyPlane", "", {{"offset", "R1"}}, {}, {{"base", "XY"}}, false});
        SketchBuilder k;
        k.fixedPolygon({{"kx - lk/2", "-b/2"}, {"kx + lk/2", "-b/2"}, {"kx + lk/2", "b/2"}, {"kx - lk/2", "b/2"}});
        FeatureSpec ks = sketchSpec("KeySketch", "datum", k.build());
        ks.links = {{"plane", "KeyPlane"}};
        add(doc, ks);
        add(doc, extrudeSpec("Keyway", "KeySketch", {{"mode", "cut"}, {"reversed", "true"}}, {{"distance", "t"}}));
        NamedShape s = built(doc);
        add(doc, {"Chamfer", "EndChamfers", "", {{"distance", "c"}},
                  {{"edges", {refTo(s, circleEdge(s.shape(), gp_Pnt(0, 0, 0), 15, 0)),
                              refTo(s, circleEdge(s.shape(), gp_Pnt(100, 0, 0), 10, 0))}}},
                  {}, false});
    };
    p.scenarios = {{"thicker journal", {{"R1", 18}}}, {"thicker end", {{"R2", 12}}}, {"longer", {{"L", 120}}},
                   {"longer journal", {{"L1", 70}}}, {"shorter key", {{"lk", 20}}},   {"wider key", {{"b", 8}}},
                   {"deeper key", {{"t", 5}}},       {"bigger chamfers", {{"c", 2}}}, {"key moved", {{"kx", 30}}}};
    return p;
}

ReferencePart flange() {
    ReferencePart p;
    p.name = "flange with bolt circle";
    p.base = {{"D", 120}, {"d0", 40}, {"T", 12}, {"Dh", 70}, {"h2", 15}, {"BC", 95}, {"dh", 10}, {"N", 6}, {"c", 1.5}};
    p.volume = [](const Values& v) {
        const double D = v.at("D"), d0 = v.at("d0"), T = v.at("T"), Dh = v.at("Dh"), dh = v.at("dh");
        return kPi * (D * D - d0 * d0) / 4 * T + kPi * (Dh * Dh - d0 * d0) / 4 * v.at("h2") -
               v.at("N") * kPi * dh * dh / 4 * T - ringChamfer(v.at("c"), D / 2, 1);
    };
    p.build = [](PartDocument& doc) {
        SketchBuilder b;
        b.fixedCircle("0", "0", "D/2");
        b.fixedCircle("0", "0", "d0/2");
        add(doc, sketchSpec("Disc", "XY", b.build()));
        add(doc, extrudeSpec("Plate", "Disc", {}, {{"distance", "T"}}));
        NamedShape s = built(doc);
        SketchBuilder h;
        h.fixedCircle("0", "0", "Dh/2");
        h.fixedCircle("0", "0", "d0/2");
        add(doc, faceSketch("HubSketch", refTo(s, planarFace(s.shape(), gp::DZ(), 12)), "0", "0", "T", h.build()));
        add(doc, extrudeSpec("Hub", "HubSketch", {}, {{"distance", "h2"}}));
        s = built(doc);
        const TopoReference top = refTo(s, planarFace(s.shape(), gp::DZ(), 12));
        SketchBuilder hb;
        hb.point("BC/2", "0", true);
        add(doc, faceSketch("BoltSketch", top, "0", "0", "T", hb.build()));
        FeatureSpec hole{"Hole", "Bolt", "", {{"diameter", "dh"}}, {{"face", {top}}}, {{"end", "through"}}, false};
        hole.links = {{"sketch", "BoltSketch"}};
        add(doc, hole);
        add(doc, {"CircularPattern", "BoltCircle", "", {{"count", "N"}}, {}, {{"axis", "Z"}}, false, {{"feature", "Bolt"}}});
        s = built(doc);
        add(doc, {"Chamfer", "RimChamfer", "", {{"distance", "c"}},
                  {{"edges", {refTo(s, circleEdge(s.shape(), gp_Pnt(0, 0, 0), 60, 2))}}}, {}, false});
    };
    p.scenarios = {{"bigger disc", {{"D", 140}}}, {"thicker", {{"T", 15}}},   {"wider bolt circle", {{"BC", 100}}},
                   {"8 bolts", {{"N", 8}}},       {"bigger bolts", {{"dh", 12}}}, {"slimmer hub", {{"Dh", 60}}},
                   {"taller hub", {{"h2", 20}}},  {"bigger chamfer", {{"c", 2}}}, {"smaller bore", {{"d0", 30}}}};
    return p;
}

ReferencePart cover() {
    ReferencePart p;
    p.name = "cover with rounded corners";
    p.base = {{"L", 100}, {"W", 60}, {"H", 12}, {"r", 8}, {"e", 10}, {"dh", 6}};
    p.volume = [](const Values& v) {
        const double H = v.at("H"), r = v.at("r"), dh = v.at("dh");
        return v.at("L") * v.at("W") * H - 4 * filletLoss(r, H) - 4 * kPi * dh * dh / 4 * H;
    };
    p.build = [](PartDocument& doc) {
        SketchBuilder b;
        b.rectangle("0", "0", "L", "W");
        add(doc, sketchSpec("Outline", "XY", b.build()));
        add(doc, extrudeSpec("Body", "Outline", {}, {{"distance", "H"}}));
        NamedShape s = built(doc);
        std::vector<TopoReference> corners;
        for (auto [x, y] : {std::pair{0.0, 0.0}, {100.0, 0.0}, {100.0, 60.0}, {0.0, 60.0}}) {
            corners.push_back(refTo(s, singleLine(s.shape(), 2, x, y)));
        }
        add(doc, {"Fillet", "Corners", "", {{"radius", "r"}}, {{"edges", corners}}, {}, false});
        s = built(doc);
        const TopoReference top = refTo(s, planarFace(s.shape(), gp::DZ(), 12));
        SketchBuilder hb;
        hb.point("e", "e", true);
        add(doc, faceSketch("HoleSketch", top, "0", "0", "H", hb.build()));
        FeatureSpec hole{"Hole", "Screw", "", {{"diameter", "dh"}}, {{"face", {top}}}, {{"end", "through"}}, false};
        hole.links = {{"sketch", "HoleSketch"}};
        add(doc, hole);
        add(doc, {"LinearPattern", "ScrewGrid", "",
                  {{"count1", "2"}, {"spacing1", "L - 2*e"}, {"count2", "2"}, {"spacing2", "W - 2*e"}}, {},
                  {{"direction1", "X"}, {"direction2", "Y"}}, false, {{"feature", "Screw"}}});
    };
    p.scenarios = {{"longer", {{"L", 120}}},  {"wider", {{"W", 70}}},       {"thicker", {{"H", 16}}},
                   {"smaller radius", {{"r", 6}}}, {"holes inward", {{"e", 12}}}, {"smaller holes", {{"dh", 5}}},
                   {"smaller cover", {{"L", 90}, {"W", 50}}}};
    return p;
}

ReferencePart housing() {
    ReferencePart p;
    p.name = "housing with shell";
    p.base = {{"L", 80}, {"W", 50}, {"H", 40}, {"t", 3}, {"d", 10}};
    p.volume = [](const Values& v) {
        const double L = v.at("L"), W = v.at("W"), H = v.at("H"), t = v.at("t"), d = v.at("d");
        return L * W * H - (L - 2 * t) * (W - 2 * t) * (H - t) - kPi * d * d / 4 * t;
    };
    p.build = [](PartDocument& doc) {
        SketchBuilder b;
        b.rectangle("0", "0", "L", "W");
        add(doc, sketchSpec("Outline", "XY", b.build()));
        add(doc, extrudeSpec("Block", "Outline", {}, {{"distance", "H"}}));
        NamedShape s = built(doc);
        add(doc, {"Shell", "Hollow", "", {{"thickness", "t"}}, {{"faces", {refTo(s, planarFace(s.shape(), gp::DZ(), 40))}}}, {}, false});
        s = built(doc);
        const TopoReference front = refTo(s, planarFace(s.shape(), gp::DY().Reversed(), 0));
        SketchBuilder hb;
        hb.point("0", "0", true);
        add(doc, faceSketch("PortSketch", front, "L/2", "0", "H/2", hb.build()));
        FeatureSpec hole{"Hole", "Port", "", {{"diameter", "d"}, {"depth", "t + 2"}}, {{"face", {front}}},
                         {{"drillPoint", "false"}}, false};
        hole.links = {{"sketch", "PortSketch"}};
        add(doc, hole);
    };
    p.scenarios = {{"longer", {{"L", 100}}}, {"wider", {{"W", 60}}},  {"taller", {{"H", 50}}},
                   {"thicker wall", {{"t", 4}}}, {"bigger port", {{"d", 12}}}, {"lower", {{"H", 30}}}};
    return p;
}

ReferencePart counterboredPlate() {
    ReferencePart p;
    p.name = "plate with counterbores";
    p.base = {{"L", 120}, {"W", 80}, {"T", 20}, {"d", 9}, {"D", 15}, {"k", 9}, {"p1", 30}, {"p2", 90}, {"c", 2}};
    p.volume = [](const Values& v) {
        const double T = v.at("T"), d = v.at("d"), D = v.at("D"), k = v.at("k");
        return v.at("L") * v.at("W") * T - 2 * (kPi * D * D / 4 * k + kPi * d * d / 4 * (T - k)) -
               chamferLoss(v.at("c"), v.at("L"));
    };
    p.build = [](PartDocument& doc) {
        SketchBuilder b;
        b.rectangle("0", "0", "L", "W");
        add(doc, sketchSpec("Outline", "XY", b.build()));
        add(doc, extrudeSpec("Plate", "Outline", {}, {{"distance", "T"}}));
        NamedShape s = built(doc);
        const TopoReference top = refTo(s, planarFace(s.shape(), gp::DZ(), 20));
        SketchBuilder hb;
        hb.point("p1", "W/2", true);
        hb.point("p2", "W/2", true);
        add(doc, faceSketch("HoleSketch", top, "0", "0", "T", hb.build()));
        FeatureSpec hole{"Hole", "Counterbores", "", {{"diameter", "d"}, {"cbDiameter", "D"}, {"cbDepth", "k"}},
                         {{"face", {top}}}, {{"type", "counterbore"}, {"end", "through"}}, false};
        hole.links = {{"sketch", "HoleSketch"}};
        add(doc, hole);
        s = built(doc);
        add(doc, {"Chamfer", "EdgeBreak", "", {{"distance", "c"}}, {{"edges", {refTo(s, singleLine(s.shape(), 0, 0, 20))}}}, {}, false});
    };
    p.scenarios = {{"longer", {{"L", 140}}}, {"wider", {{"W", 90}}},     {"thicker", {{"T", 25}}},
                   {"bigger hole", {{"d", 11}}}, {"bigger counterbore", {{"D", 18}}}, {"deeper counterbore", {{"k", 11}}},
                   {"hole moved", {{"p1", 25}}}, {"bigger chamfer", {{"c", 3}}}};
    return p;
}

ReferencePart pulley() {
    ReferencePart p;
    p.name = "pulley with groove";
    p.base = {{"R", 50}, {"ri", 15}, {"w", 30}, {"g", 8}, {"gw", 10}, {"rf", 1.5}};
    p.volume = [](const Values& v) {
        const double R = v.at("R"), g = v.at("g");
        return kPi * (R * R - v.at("ri") * v.at("ri")) * v.at("w") - kPi * (R * R - (R - g) * (R - g)) * v.at("gw") +
               2 * ringFillet(v.at("rf"), R - g);
    };
    p.build = [](PartDocument& doc) {
        SketchBuilder b;
        b.fixedPolygon({{"ri", "0"}, {"R", "0"}, {"R", "w"}, {"ri", "w"}});
        add(doc, sketchSpec("Section", "XZ", b.build()));
        add(doc, {"Revolve", "Wheel", "", {}, {}, {{"axis", "Z"}}, false, {{"sketch", "Section"}}});
        SketchBuilder g;
        g.fixedPolygon({{"R - g", "w/2 - gw/2"}, {"R + 2", "w/2 - gw/2"}, {"R + 2", "w/2 + gw/2"}, {"R - g", "w/2 + gw/2"}});
        add(doc, sketchSpec("GrooveSection", "XZ", g.build()));
        add(doc, {"Revolve", "Groove", "", {}, {}, {{"axis", "Z"}, {"mode", "cut"}}, false, {{"sketch", "GrooveSection"}}});
        NamedShape s = built(doc);
        add(doc, {"Fillet", "GrooveRounds", "", {{"radius", "rf"}},
                  {{"edges", {refTo(s, circleEdge(s.shape(), gp_Pnt(0, 0, 10), 42, 2)),
                              refTo(s, circleEdge(s.shape(), gp_Pnt(0, 0, 20), 42, 2))}}},
                  {}, false});
    };
    p.scenarios = {{"bigger", {{"R", 60}}},    {"bigger bore", {{"ri", 20}}}, {"wider", {{"w", 36}}},
                   {"deeper groove", {{"g", 10}}}, {"wider groove", {{"gw", 12}}}, {"bigger rounds", {{"rf", 2}}}};
    return p;
}

ReferencePart bushing() {
    ReferencePart p;
    p.name = "bushing with chamfers";
    p.base = {{"R", 25}, {"r", 15}, {"h", 40}, {"c1", 2}, {"c2", 1.5}};
    p.volume = [](const Values& v) {
        const double R = v.at("R"), r = v.at("r");
        return kPi * (R * R - r * r) * v.at("h") - ringChamfer(v.at("c1"), R, 1) - ringChamfer(v.at("c2"), r, -1);
    };
    p.build = [](PartDocument& doc) {
        SketchBuilder b;
        b.fixedCircle("0", "0", "R");
        b.fixedCircle("0", "0", "r");
        add(doc, sketchSpec("Rings", "XY", b.build()));
        add(doc, extrudeSpec("Tube", "Rings", {}, {{"distance", "h"}}));
        NamedShape s = built(doc);
        add(doc, {"Chamfer", "OuterChamfer", "", {{"distance", "c1"}},
                  {{"edges", {refTo(s, circleEdge(s.shape(), gp_Pnt(0, 0, 40), 25, 2))}}}, {}, false});
        add(doc, {"Chamfer", "InnerChamfer", "", {{"distance", "c2"}},
                  {{"edges", {refTo(s, circleEdge(s.shape(), gp_Pnt(0, 0, 40), 15, 2))}}}, {}, false});
    };
    p.scenarios = {{"bigger", {{"R", 30}}},          {"smaller bore", {{"r", 12}}}, {"longer", {{"h", 50}}},
                   {"bigger outer chamfer", {{"c1", 3}}}, {"bigger inner chamfer", {{"c2", 2}}}};
    return p;
}

ReferencePart support() {
    ReferencePart p;
    p.name = "support with mirrored boss";
    p.base = {{"L", 120}, {"W", 40}, {"T", 10}, {"bx", 35}, {"rb", 8}, {"hb", 25}, {"rf", 2}};
    p.volume = [](const Values& v) {
        const double rb = v.at("rb");
        return v.at("L") * v.at("W") * v.at("T") + 2 * kPi * rb * rb * v.at("hb") + ringFillet(v.at("rf"), rb);
    };
    p.build = [](PartDocument& doc) {
        SketchBuilder b;
        b.fixedPolygon({{"-L/2", "0"}, {"L/2", "0"}, {"L/2", "W"}, {"-L/2", "W"}});
        add(doc, sketchSpec("Base", "XY", b.build()));
        add(doc, extrudeSpec("Plate", "Base", {}, {{"distance", "T"}}));
        NamedShape s = built(doc);
        SketchBuilder c;
        c.fixedCircle("bx", "W/2", "rb");
        add(doc, faceSketch("BossSketch", refTo(s, planarFace(s.shape(), gp::DZ(), 10)), "0", "0", "T", c.build()));
        add(doc, extrudeSpec("Boss", "BossSketch", {}, {{"distance", "hb"}}));
        add(doc, {"Mirror", "BossMirror", "", {}, {}, {{"what", "feature"}, {"plane", "YZ"}}, false, {{"feature", "Boss"}}});
        s = built(doc);
        add(doc, {"Fillet", "MirroredRoot", "", {{"radius", "rf"}},
                  {{"edges", {refTo(s, circleEdge(s.shape(), gp_Pnt(-35, 20, 10), 8, 2))}}}, {}, false});
    };
    p.scenarios = {{"longer", {{"L", 140}}},  {"wider", {{"W", 50}}},     {"bosses apart", {{"bx", 45}}},
                   {"thicker bosses", {{"rb", 10}}}, {"taller bosses", {{"hb", 30}}}, {"bigger root", {{"rf", 3}}},
                   {"thicker plate", {{"T", 12}}}};
    return p;
}

ReferencePart gridPlate() {
    ReferencePart p;
    p.name = "grid plate with slot pattern";
    p.base = {{"L", 150}, {"W", 100}, {"T", 8}, {"a", 20}, {"b", 10}, {"x0", 20}, {"y0", 20},
              {"s1", 30}, {"s2", 25}, {"n1", 4}, {"n2", 3}, {"c", 1}};
    p.volume = [](const Values& v) {
        const double T = v.at("T");
        return v.at("L") * v.at("W") * T - v.at("n1") * v.at("n2") * v.at("a") * v.at("b") * T - chamferLoss(v.at("c"), v.at("L"));
    };
    p.build = [](PartDocument& doc) {
        SketchBuilder b;
        b.rectangle("0", "0", "L", "W");
        add(doc, sketchSpec("Outline", "XY", b.build()));
        add(doc, extrudeSpec("Plate", "Outline", {}, {{"distance", "T"}}));
        NamedShape s = built(doc);
        SketchBuilder sl;
        sl.fixedPolygon({{"x0", "y0"}, {"x0 + a", "y0"}, {"x0 + a", "y0 + b"}, {"x0", "y0 + b"}});
        add(doc, faceSketch("SlotSketch", refTo(s, planarFace(s.shape(), gp::DZ(), 8)), "0", "0", "T", sl.build()));
        add(doc, extrudeSpec("Slot", "SlotSketch", {{"mode", "cut"}, {"reversed", "true"}, {"extent", "throughAll"}}, {}));
        add(doc, {"LinearPattern", "Slots", "", {{"count1", "n1"}, {"spacing1", "s1"}, {"count2", "n2"}, {"spacing2", "s2"}},
                  {}, {{"direction1", "X"}, {"direction2", "Y"}}, false, {{"feature", "Slot"}}});
        s = built(doc);
        add(doc, {"Chamfer", "EdgeBreak", "", {{"distance", "c"}}, {{"edges", {refTo(s, singleLine(s.shape(), 0, 0, 0))}}}, {}, false});
    };
    p.scenarios = {{"longer", {{"L", 170}}},      {"five columns", {{"L", 180}, {"n1", 5}}}, {"rows apart", {{"s2", 30}}},
                   {"narrower slots", {{"a", 15}}}, {"thicker", {{"T", 10}}},               {"bigger chamfer", {{"c", 2}}},
                   {"wider", {{"W", 110}}}};
    return p;
}

ReferencePart draftedBoss() {
    ReferencePart p;
    p.name = "cast boss with draft";
    p.base = {{"a", 40}, {"h", 20}, {"al", 5}};
    p.volume = [](const Values& v) {
        const double a = v.at("a"), h = v.at("h"), a2 = a - 2 * h * std::tan(v.at("al") * kPi / 180);
        return h / 3 * (a * a + a2 * a2 + a * a2);
    };
    p.build = [](PartDocument& doc) {
        SketchBuilder b;
        b.rectangle("0", "0", "a", "a");
        add(doc, sketchSpec("Outline", "XY", b.build()));
        add(doc, extrudeSpec("Block", "Outline", {}, {{"distance", "h"}}));
        NamedShape s = built(doc);
        std::vector<TopoReference> sides{refTo(s, planarFace(s.shape(), gp::DX().Reversed(), 0)),
                                         refTo(s, planarFace(s.shape(), gp::DX(), 40)),
                                         refTo(s, planarFace(s.shape(), gp::DY().Reversed(), 0)),
                                         refTo(s, planarFace(s.shape(), gp::DY(), 40))};
        add(doc, {"Draft", "Taper", "", {{"angle", "al"}},
                  {{"faces", sides}, {"neutralFace", {refTo(s, planarFace(s.shape(), gp::DZ().Reversed(), 0))}}},
                  {{"neutral", "face"}}, false});
    };
    p.scenarios = {{"bigger", {{"a", 50}}}, {"taller", {{"h", 25}}}, {"less draft", {{"al", 3}}}, {"more draft", {{"al", 8}}}};
    return p;
}

// Phase 2. Plate L × W × T with a swept grip: circle r on the top face at (gx, W/2), path in
// the plane y = W/2 — up by Hg, then a quarter arc Rb that ends horizontally; tapped hole M8
// through the plate at (hx, W/2).
ReferencePart sweptGrip() {
    ReferencePart p;
    p.name = "plate with swept grip";
    p.base = {{"L", 80}, {"W", 40}, {"T", 10}, {"r", 4}, {"gx", 20}, {"Hg", 25}, {"Rb", 20}, {"hx", 60}};
    p.volume = [](const Values& v) {
        const double drill = 6.75;  // M8: D − P
        return v.at("L") * v.at("W") * v.at("T") + kPi * v.at("r") * v.at("r") * (v.at("Hg") + kPi / 2 * v.at("Rb")) -
               kPi * drill * drill / 4 * v.at("T");
    };
    p.build = [](PartDocument& doc) {
        add(doc, {"Box", "Plate", "", {{"length", "L"}, {"width", "W"}, {"height", "T"}}, {}, {}, false});
        SketchBuilder c;
        c.fixedCircle("gx", "W/2", "r");
        FeatureSpec prof = sketchSpec("GripProfile", "XY", c.build());
        prof.parameters = {{"offset", "T"}};
        add(doc, prof);
        SketchBuilder path;  // XZ: (u, v) -> (u, -offset, v); offset -W/2 puts it at y = W/2
        const int a = path.point("gx", "T", true), b = path.point("gx", "T + Hg", true),
                  c0 = path.point("gx + Rb", "T + Hg", true), e = path.point("gx + Rb", "T + Hg + Rb", true);
        path.line(a, b);
        path.arc(c0, b, e, false);
        FeatureSpec ps = sketchSpec("GripPath", "XZ", path.build());
        ps.options["contour"] = "open";
        ps.parameters = {{"offset", "-W/2"}};
        add(doc, ps);
        add(doc, {"Sweep", "Grip", "", {}, {}, {}, false, {{"sketch", "GripProfile"}, {"pathSketch", "GripPath"}}});
        NamedShape s = built(doc);
        add(doc, {"ThreadedHole", "Tap", "", {{"nominal", "8"}, {"x", "hx"}, {"y", "W/2"}, {"z", "T"}},
                  {{"face", {refTo(s, planarFace(s.shape(), gp::DZ(), 10))}}}, {{"end", "through"}}, false});
    };
    p.scenarios = {{"thicker profile", {{"r", 5}}},     {"taller grip", {{"Hg", 35}}}, {"wider bend", {{"Rb", 28}}},
                   {"grip moved", {{"gx", 15}}},        {"hole moved", {{"hx", 55}}}, {"thicker plate", {{"T", 14}}},
                   {"longer plate", {{"L", 100}}},      {"wider plate", {{"W", 50}}}};
    return p;
}

// Phase 2. Angle bracket (base 40 × 20 × T, wall T × 20 × 40) with a rib in the middle plane
// from the wall (z = Hr) to the base (x = Lr), a lofted boss a × a → b × b of height hb on the
// base at x = bx, and a tapped hole M6 (length 8, drill depth 10) in the top of the boss.
ReferencePart ribbedBracket() {
    ReferencePart p;
    p.name = "ribbed bracket with lofted boss";
    p.base = {{"T", 5}, {"Lr", 22}, {"Hr", 25}, {"t", 2}, {"a", 10}, {"b", 7}, {"hb", 8}, {"bx", 32}};
    p.volume = [](const Values& v) {
        const double T = v.at("T"), a = v.at("a"), b = v.at("b"), hb = v.at("hb");
        return 40 * 20 * T + T * 20 * (40 - T) + (v.at("Lr") - T) * (v.at("Hr") - T) / 2 * v.at("t") +
               hb / 3 * (a * a + b * b + a * b) - kPi * 2.5 * 2.5 * 10;
    };
    p.build = [](PartDocument& doc) {
        add(doc, {"Box", "Base", "", {{"length", "40"}, {"width", "20"}, {"height", "T"}}, {}, {}, false});
        add(doc, {"Box", "Wall", "", {{"length", "T"}, {"width", "20"}, {"height", "40"}}, {}, {}, false});
        SketchBuilder line;
        line.line(line.point("T", "Hr", true), line.point("Lr", "T", true));
        FeatureSpec rs = sketchSpec("RibLine", "XZ", line.build());
        rs.options["contour"] = "open";
        rs.parameters = {{"offset", "-10"}};
        add(doc, rs);
        add(doc, {"Rib", "Rib", "", {{"thickness", "t"}}, {}, {}, false, {{"sketch", "RibLine"}}});
        SketchBuilder s1, s2;
        s1.fixedPolygon({{"bx - a/2", "10 - a/2"}, {"bx + a/2", "10 - a/2"}, {"bx + a/2", "10 + a/2"}, {"bx - a/2", "10 + a/2"}});
        s2.fixedPolygon({{"bx - b/2", "10 - b/2"}, {"bx + b/2", "10 - b/2"}, {"bx + b/2", "10 + b/2"}, {"bx - b/2", "10 + b/2"}});
        FeatureSpec f1 = sketchSpec("FootBottom", "XY", s1.build());
        f1.parameters = {{"offset", "T"}};
        FeatureSpec f2 = sketchSpec("FootTop", "XY", s2.build());
        f2.parameters = {{"offset", "T + hb"}};
        add(doc, f1);
        add(doc, f2);
        add(doc, {"Loft", "Boss", "", {}, {}, {{"surface", "ruled"}}, false, {{"section1", "FootBottom"}, {"section2", "FootTop"}}});
        NamedShape s = built(doc);
        add(doc, {"ThreadedHole", "Tap", "", {{"nominal", "6"}, {"threadLength", "8"}, {"drillDepth", "10"},
                                              {"x", "bx"}, {"y", "10"}, {"z", "T + hb"}},
                  {{"face", {refTo(s, planarFace(s.shape(), gp::DZ(), 13))}}}, {{"drillPoint", "false"}}, false});
    };
    p.scenarios = {{"longer rib", {{"Lr", 26}}},  {"taller rib", {{"Hr", 30}}},  {"thicker rib", {{"t", 3}}},
                   {"wider boss", {{"a", 12}}},   {"taller boss", {{"hb", 12}}}, {"boss moved", {{"bx", 30}}},
                   {"thicker walls", {{"T", 6}}}, {"all rib", {{"Lr", 20}, {"Hr", 22}, {"t", 2.5}}}};
    return p;
}
}  // namespace

std::vector<ReferencePart> phase1Parts() {
    return {bracket(), shaft(), flange(), cover(), housing(), counterboredPlate(),
            pulley(), bushing(), support(), gridPlate(), draftedBoss(), sweptGrip(), ribbedBracket()};
}

}  // namespace bendcore::modeling::refparts
