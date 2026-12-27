#pragma once

// Fixture of the model items tests (W2-5): a plate 100 x 60 x 10 with four holes of diameter 8 at (15, 15), (L - 15, 15),
// (15, W - 15), (L - 15, W - 15) as a part document (the sketch of the outline, the extrusion, the sketch of the holes on
// the top face, the Hole operation), and the sheet with a front and a top view.

#include "test_drawing_document_support.hpp"

#include "../modeling/reference_parts.hpp"

namespace modelitems {

using namespace ddtest;
namespace m = bendcore::modeling;
namespace tu = bendcore::modeling::testutil;

inline std::unique_ptr<m::PartDocument> plate() {
    auto doc = std::make_unique<m::PartDocument>(m::partRegistry());
    setVariable(*doc, "L", 100);
    setVariable(*doc, "W", 60);
    setVariable(*doc, "H", 10);
    setVariable(*doc, "dh", 8);
    m::SketchBuilder b;
    b.rectangle("0", "0", "L", "W");
    tu::add(*doc, m::refparts::sketchSpec("Outline", "XY", b.build()));
    tu::add(*doc, m::refparts::extrudeSpec("Body", "Outline", {}, {{"distance", "H"}}));
    const m::NamedShape s = m::refparts::built(*doc);
    const m::TopoReference top = tu::refTo(s, tu::planarFace(s.shape(), gp::DZ(), 10));
    m::SketchBuilder hb;
    hb.point("15", "15", true);
    hb.point("L - 15", "15", true);
    hb.point("15", "W - 15", true);
    hb.point("L - 15", "W - 15", true);
    tu::add(*doc, m::refparts::faceSketch("HoleSketch", top, "0", "0", "H", hb.build()));
    m::FeatureSpec hole{"Hole", "Holes", "", {{"diameter", "dh"}}, {{"face", {top}}}, {{"end", "through"}}, false};
    hole.links = {{"sketch", "HoleSketch"}};
    tu::add(*doc, hole);
    m::refparts::built(*doc);
    return doc;
}

// A3 sheet: the front view F (x right, z up) and the top view T below it.
inline DrawingDocument frontAndTop() {
    DrawingDocument d;
    SheetDef s;
    s.id = "S1";
    s.format = {GostFormat::A3, 1, Orientation::Landscape};
    ViewDef f;
    f.id = "F";
    s.views.push_back(f);
    ViewDef t;
    t.id = "T";
    t.kind = ViewKind::Projected;
    t.parent = "F";
    t.side = views::SheetSide::Below;
    s.views.push_back(t);
    d.sheets().push_back(std::move(s));
    return d;
}

inline const ModelItem* itemById(const ModelSnapshot& s, const std::string& id) {
    for (const ModelItem& i : s.items)
        if (i.id == id) return &i;
    return nullptr;
}

}  // namespace modelitems
