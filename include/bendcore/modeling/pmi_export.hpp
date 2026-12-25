// Saved measurements of a part as STEP PMI dimensions (docs/modeling/EXCHANGE_LEVEL2.md, "PMI";
// docs/assembly/EXCHANGE.md, "PMI in a STEP file set"). The conversion has no JavaScript types, so
// the part modeler bindings and the assembly document share it. Only nominal values are produced:
// tolerances are chosen at the export (modeling bindings) and are not stored in the part.
#pragma once

#include <bendcore/kernel/result.hpp>
#include <bendcore/kernel/shape.hpp>
#include <bendcore/kernel/xcaf_io.hpp>
#include <bendcore/modeling/part_document.hpp>

#include <string>
#include <vector>

namespace bendcore::modeling {

// Element {kind, position} of `shape` (the numbering of the part: NamedShape) as the element of the
// kernel TopologyIndex that the PMI writer takes; the two numberings are built independently, so
// the conversion goes through the sub-shape. `index` must be built from the same shape.
// InvalidInput when the position does not exist or the element is not part of the indexed shape;
// the message starts with `what`.
kernel::Result<kernel::PmiElement> pmiElementOf(const NamedShape& shape, const kernel::TopologyIndex& index,
                                                ElementKind kind, std::size_t position, const std::string& what);

// The dimension of one saved measurement: LinearDistance / Angle / Radius (Diameter when
// `asDiameter`) / Length with its current value (an angle in degrees, the diameter as 2r) and the
// elements it was measured between. Without a tolerance. InvalidInput: a dangling measurement, an
// area (not a dimension), a value that is not positive, an element outside the shape.
kernel::Result<kernel::PmiDimension> pmiDimensionOf(const MeasurementInfo& info, const NamedShape& shape,
                                                    const kernel::TopologyIndex& index, bool asDiameter,
                                                    const std::string& what);

// True for a radius measurement of a whole circle: a cylindrical face turned through 360 degrees or
// a closed circular edge (a bore, a boss, a hole edge). Drawings give such a feature as a diameter.
bool isWholeCircle(const MeasurementInfo& info, const NamedShape& shape);

// Every measurement that is a dimension: dangling ones and areas are skipped (named in `skipped`
// when given, with the reason), any other error is returned. With `wholeCirclesAsDiameter` a radius
// measurement of a whole circle (isWholeCircle) is a Diameter dimension, the rest stay as in
// pmiDimensionOf (a radius). Messages name a measurement as `scope[id]`.
kernel::Result<std::vector<kernel::PmiDimension>> pmiDimensionsOf(const std::vector<MeasurementInfo>& measurements,
                                                                  const NamedShape& shape,
                                                                  const kernel::TopologyIndex& index,
                                                                  std::vector<std::string>* skipped = nullptr,
                                                                  bool wholeCirclesAsDiameter = false,
                                                                  const std::string& scope = "options.pmi.dimensions");

}  // namespace bendcore::modeling
