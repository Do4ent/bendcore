#pragma once

// Checker of the subset of JSON Schema (draft 2020-12) that the schemas of data/standards and
// data/materials use (docs/assembly/STANDARD_DATA.md). The same rules are applied by
// scripts/check_standard_data.py. A keyword outside the subset is a violation, never ignored.

#include <string>
#include <string_view>
#include <vector>

namespace bendcore::kernel {

// Violations of `document` against `schema` ("path: message"); empty when the document conforms.
// Text that is not JSON is one violation.
std::vector<std::string> jsonSchemaViolations(std::string_view document, std::string_view schema);

}  // namespace bendcore::kernel
