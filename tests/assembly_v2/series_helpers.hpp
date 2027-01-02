#pragma once

// Plates as part documents (sketch and extrusion), so that hole series can write operations into them.

#include "assembly_document_helpers.hpp"

#include <bendcore/modeling/part_features.hpp>
#include <bendcore/modeling/part_sketch.hpp>

#include <string>

namespace bendcore::assembly_v2::testing {

// Plate w x h centred on Z, z from 0 to t.
inline modeling::PartDocument plateDocument(double w, double h, double t) {
    modeling::PartDocument doc(modeling::partRegistry());
    modeling::FeatureSpec sk;
    sk.type = "Sketch";
    sk.id = "Profile";
    sk.options = {{"plane", "XY"}};
    modeling::SketchBuilder sb;
    const std::string u = std::to_string(w / 2), v = std::to_string(h / 2);
    sb.fixedPolygon({{"-" + u, "-" + v}, {u, "-" + v}, {u, v}, {"-" + u, v}});
    sk.sketch = sb.build();
    EXPECT_TRUE(doc.addFeature(sk).ok());
    modeling::FeatureSpec ex;
    ex.type = "Extrude";
    ex.id = "Body";
    ex.parameters = {{"distance", std::to_string(t)}};
    ex.links = {{"sketch", "Profile"}};
    EXPECT_TRUE(doc.addFeature(ex).ok());
    EXPECT_TRUE(doc.rebuild().failed.empty());
    return doc;
}

inline DefinitionId addPlate(AssemblyDocument& doc, const std::string& name, double w, double h, double t) {
    modeling::PartDocument part = plateDocument(w, h, t);
    auto data = partDataFromDocument(static_cast<const modeling::PartDocument&>(part));
    EXPECT_TRUE(data.ok());
    data.value().document = std::make_shared<const std::string>(part.toJson().value());
    PartProperties properties;
    properties.density = 7850.0;
    auto id = doc.addPart(name, std::move(data).value(), properties);
    EXPECT_TRUE(id.ok());
    return id.value();
}

inline OccurrenceId place(AssemblyDocument& doc, DefinitionId def, double x, double y, double z) {
    auto occ = doc.addOccurrence(def, Transform::fromTranslation(Vec3(x, y, z)));
    EXPECT_TRUE(occ.ok());
    EXPECT_TRUE(doc.setFixed(occ.value(), true).ok());
    return occ.value();
}

inline double volume(const TopoDS_Shape& shape) {
    GProp_GProps g;
    BRepGProp::VolumeProperties(shape, g);
    return std::abs(g.Mass());
}

// Volume of the component after the assembly features (placed).
inline double placedVolume(const AssemblyDocument& doc, OccurrenceId occ) {
    auto parts = doc.placedParts();
    EXPECT_TRUE(parts.ok()) << (parts.ok() ? "" : parts.error().message);
    for (const PlacedOccurrence& p : parts.value())
        if (p.path == OccurrencePath{occ}) return volume(p.shape);
    ADD_FAILURE() << "occurrence " << occ << " is not placed";
    return 0.0;
}

}  // namespace bendcore::assembly_v2::testing
