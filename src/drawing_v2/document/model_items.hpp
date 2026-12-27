// Elements of a part document that the drawing can dimension (ModelSnapshot::items): internal to the document unit.
// docs/drawing/ANNOTATIONS.md, "Элементы модели".
#pragma once

#include <bendcore/drawing_v2/drawing_document.hpp>

namespace bendcore::drawing_v2::document {

// Sketch dimensions, parameters of operations and variables of the document, in the order of the tree.
std::vector<ModelItem> partModelItems(const modeling::PartDocument& document);

// Operations of the document with the sketch each is made of.
std::vector<ModelSnapshot::FeatureEntry> partFeatureEntries(const modeling::PartDocument& document);

// Names of the document variables that the expression uses (identifiers that are not called as functions).
std::vector<std::string> expressionVariables(const std::string& expression, const std::vector<std::string>& known);

}  // namespace bendcore::drawing_v2::document
