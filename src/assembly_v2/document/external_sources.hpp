#pragma once

// Helpers shared by serialization.cpp and subassembly_edit.cpp: source paths of external
// subassemblies and the loader of their documents (docs/assembly/ASSEMBLY_DOCUMENT.md, sections 10.3, 17).

#include <bendcore/assembly_v2/assembly_document.hpp>

#include <string>

namespace bendcore::assembly_v2::detail {

std::string joinSource(const std::string& dir, const std::string& source);
std::string directoryOf(const std::string& source);
LoadOptions nestedOptions(const LoadOptions& outer, const std::string& dir);
// Document of an external subassembly by "<path>[#<configuration>]"; sourceHash is set.
kernel::Result<LoadedAssembly> loadExternal(const std::string& sourceWithConfiguration, const LoadOptions& options);

}  // namespace bendcore::assembly_v2::detail
