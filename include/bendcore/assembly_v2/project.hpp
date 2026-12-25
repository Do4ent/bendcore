#pragma once

// Project files of an assembly (D3, docs/assembly/EXCHANGE.md): the references between the
// documents of a set of files, their renaming and retargeting, and the packaging of an
// assembly with its documents into one ZIP archive. The functions work on file contents in
// memory, so the same code serves folders on disk and files chosen in the browser.

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include <bendcore/kernel/result.hpp>

namespace bendcore::assembly_v2::project {

// A file of the set. `path` is relative to the project folder, with '/' separators.
struct ProjectFile {
    std::string path;
    std::string data;
};

// Data: materials ('bendcore-materials'), standard tables of the project and the user library ('bendcore-library'); always packed.
enum class FileKind { Assembly, Part, Drawing, Variables, Geometry, Data, Other };
const char* toString(FileKind kind) noexcept;
// By the content of a JSON document ("format"), else by the extension.
FileKind fileKind(const ProjectFile& file);

struct Reference {
    std::string from;       // file that holds the reference
    std::string kind;       // "part" | "subassembly" | "drawing-model" | "variables" | "external-geometry"
    std::string reference;  // as written (without "#configuration")
    std::string target;     // path of the file of the set it resolves to; empty: none
    std::string name;       // definition, or source component of external geometry
    std::uint32_t definition = 0;  // definition of an assembly that holds the reference (0: none)
    bool missing = false;          // names a file that the set does not have
};

// Every reference of every document. A reference is resolved relative to the folder of its
// file; if no file is there, the only file of the set with the same name is taken (files picked
// in a browser lose their folders). "external-geometry" (B1a) names a component of the same
// assembly, not a file. Errors: InvalidInput (bad or repeated path), ParseError (a JSON
// document that does not parse).
kernel::Result<std::vector<Reference>> references(const std::vector<ProjectFile>& files);

struct Change {
    std::vector<ProjectFile> files;    // the whole set, in the order given
    std::vector<std::string> changed;  // new paths of the files whose content or path changed
};

// Renames files of the set (old path -> new path) and updates the references in every document.
// The undo history stored in a rewritten file is dropped (it names the old files).
kernel::Result<Change> renameFiles(const std::vector<ProjectFile>& files, const std::map<std::string, std::string>& renames);

// Points every reference that resolves to `oldTarget` (or is missing and written as it) at the
// file `newTarget` of the set.
kernel::Result<Change> retarget(const std::vector<ProjectFile>& files, const std::string& oldTarget,
                                const std::string& newTarget);

// Makes a definition of an assembly file refer to a part or subassembly file of the set
// (a part inserted with its geometry gets its document back; "#configuration" is kept).
struct Binding {
    std::string assembly;
    std::uint32_t definition = 0;
    std::string file;
};
kernel::Result<Change> bindSources(const std::vector<ProjectFile>& files, const std::vector<Binding>& bindings);

struct PackOptions {
    std::string prefix;  // added to the name of every packed file
    std::string suffix;  // added before the extension
    bool drawings = true;       // drawings whose model is packed
    bool allowMissing = false;  // pack although a referenced file is not in the set
};

inline constexpr const char* kManifestName = "bendcore-project.json";

// ZIP archive of the assembly `root` with every file it refers to (directly or through other
// files) and the manifest. Files outside the folder of the root go to "external/". Errors:
// InvalidInput (unknown root, missing files — named in the message, names that collide, bad
// prefix or suffix).
kernel::Result<std::string> pack(const std::vector<ProjectFile>& files, const std::string& root,
                                 const PackOptions& options = {});

struct Package {
    std::string root;  // path of the assembly of the manifest
    std::vector<ProjectFile> files;
};

// Errors: ParseError (not a ZIP, no manifest), InvalidInput (an entry path that leaves the
// folder: absolute or with "..").
kernel::Result<Package> unpack(const std::string& archive);

}  // namespace bendcore::assembly_v2::project
