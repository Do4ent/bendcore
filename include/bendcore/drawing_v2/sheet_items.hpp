// Operations over all kinds of sheet elements of a drawing document (dimensions, roughness signs,
// tolerances, datums, positions, thread dimensions, tables, underlays) without naming each kind:
// the kinds are listed in the internal registry (src/drawing_v2/document/items/registry.cpp).
#pragma once

#include <bendcore/drawing_v2/drawing_document.hpp>

#include <set>
#include <string>
#include <vector>

namespace bendcore::drawing_v2::document {

// Ids of the elements of the sheet that share the id space of the editor (views and sheets excluded).
std::vector<std::string> sheetItemIds(const SheetDef& sheet);

// Removes the elements that belong to the views `views` (the elements of every kind that depends on
// a view). Returns the number of elements removed.
std::size_t eraseSheetItemsOfViews(SheetDef& sheet, const std::set<std::string>& views);

// Removes the element with the given id from the kind that has it. Returns the number removed.
std::size_t eraseSheetItem(SheetDef& sheet, const std::string& id);

}  // namespace bendcore::drawing_v2::document
