// Project files of an assembly (D3): references, renaming, packaging.

#include <bendcore/assembly_v2/project.hpp>

#include <bendcore/kernel/mesh_export.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <deque>
#include <filesystem>
#include <functional>
#include <optional>
#include <set>

namespace bendcore::assembly_v2::project {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;
using json = nlohmann::json;

namespace {

constexpr const char* kHistoryField = "undoHistory";

bool endsWith(const std::string& s, const std::string& tail) {
    return s.size() >= tail.size() && s.compare(s.size() - tail.size(), tail.size(), tail) == 0;
}

std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

std::string baseName(const std::string& path) {
    const auto at = path.find_last_of('/');
    return at == std::string::npos ? path : path.substr(at + 1);
}

std::string folderOf(const std::string& path) {
    const auto at = path.find_last_of('/');
    return at == std::string::npos ? std::string() : path.substr(0, at);
}

// `reference` seen from the folder `folder`, normalized; a leading ".." stays.
std::string join(const std::string& folder, std::string reference) {
    std::replace(reference.begin(), reference.end(), '\\', '/');
    const std::filesystem::path p(reference);
    if (folder.empty() || p.is_absolute()) return p.lexically_normal().generic_string();
    return (std::filesystem::path(folder) / p).lexically_normal().generic_string();
}

std::string relativeTo(const std::string& target, const std::string& folder) {
    if (folder.empty()) return target;
    return std::filesystem::path(target).lexically_relative(folder).generic_string();
}

bool safePath(const std::string& path) {
    if (path.empty() || path.front() == '/' || path.back() == '/' || path.find('\\') != std::string::npos ||
        path.find('\0') != std::string::npos || path.find('#') != std::string::npos)
        return false;
    if (path.size() > 1 && path[1] == ':') return false;
    std::size_t start = 0;
    while (start <= path.size()) {
        const auto end = std::min(path.find('/', start), path.size());
        const std::string part = path.substr(start, end - start);
        if (part.empty() || part == "." || part == "..") return false;
        start = end + 1;
    }
    return true;
}

Result<std::set<std::string>> pathsOf(const std::vector<ProjectFile>& files) {
    std::set<std::string> paths;
    for (const ProjectFile& f : files) {
        if (!safePath(f.path)) return Error{ErrorCode::InvalidInput, "bad file path '" + f.path + "'"};
        if (!paths.insert(f.path).second) return Error{ErrorCode::InvalidInput, "file '" + f.path + "' is given twice"};
    }
    return paths;
}

std::string resolve(const std::set<std::string>& paths, const std::string& folder, const std::string& reference) {
    const std::string direct = join(folder, reference);
    if (paths.count(direct)) return direct;
    const std::string name = baseName(join({}, reference));
    std::string found;
    for (const std::string& p : paths) {
        if (baseName(p) != name) continue;
        if (!found.empty()) return {};  // two files of that name: ambiguous
        found = p;
    }
    return found;
}

std::optional<json> parseDocument(const std::string& text) {
    const auto first = text.find_first_not_of(" \t\r\n\xEF\xBB\xBF");
    if (first == std::string::npos || text[first] != '{') return std::nullopt;
    json doc = json::parse(text, nullptr, /*allow_exceptions=*/false);
    if (!doc.is_object()) return std::nullopt;
    return doc;
}

std::string formatOf(const json& doc) {
    const auto it = doc.find("format");
    return it != doc.end() && it->is_string() ? it->get<std::string>() : std::string();
}

std::string dumpLike(const json& doc, const std::string& original) {
    return doc.dump(original.find('\n') == std::string::npos ? -1 : 1);
}

struct Visit {
    const char* kind;
    std::string reference;  // without "#configuration"
    std::string name;
    std::uint32_t definition;
};
// Returns the new text of a reference, or nullopt to keep it.
using Visitor = std::function<std::optional<std::string>(const Visit&)>;

bool walk(json& doc, const Visitor& visit);

// A document kept as a JSON string inside another one.
bool walkText(json& holder, const char* key, const Visitor& visit) {
    const auto it = holder.find(key);
    if (it == holder.end() || !it->is_string()) return false;
    const std::string text = it->get<std::string>();
    auto inner = parseDocument(text);
    if (!inner || !walk(*inner, visit)) return false;
    *it = dumpLike(*inner, text);
    return true;
}

bool replaceString(json& holder, const char* key, const char* kind, const std::string& name, std::uint32_t definition,
                   const Visitor& visit) {
    const auto it = holder.find(key);
    if (it == holder.end() || !it->is_string()) return false;
    const std::string whole = it->get<std::string>();
    const auto hash = whole.find('#');
    const std::string path = whole.substr(0, hash);
    if (path.empty()) return false;
    const auto next = visit({kind, path, name, definition});
    if (!next || *next == path) return false;
    *it = *next + (hash == std::string::npos ? std::string() : whole.substr(hash));
    return true;
}

// Visits every file reference of a document; true when one of them was replaced.
bool walk(json& doc, const Visitor& visit) {
    const std::string format = formatOf(doc);
    bool changed = false;
    auto stringOf = [](const json& j, const char* key) {
        const auto it = j.find(key);
        return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
    };
    if (format == "bendcore-assembly" && doc.contains("definitions") && doc["definitions"].is_array()) {
        for (json& d : doc["definitions"]) {
            if (!d.is_object()) continue;
            const std::uint32_t id = d.contains("id") && d["id"].is_number_unsigned() ? d["id"].get<std::uint32_t>() : 0;
            const char* kind = stringOf(d, "kind") == "assembly" ? "subassembly" : "part";
            changed |= replaceString(d, "source", kind, stringOf(d, "name"), id, visit);
            changed |= walkText(d, "partDocument", visit);
            changed |= walkText(d, "pendingPartDocument", visit);
        }
    } else if (format == "bendcore-part") {
        if (doc.contains("projectVariables") && doc["projectVariables"].is_object())
            changed |= replaceString(doc["projectVariables"], "source", "variables", {}, 0, visit);
        if (doc.contains("externalReferences") && doc["externalReferences"].is_array())
            for (const json& e : doc["externalReferences"])
                if (e.is_object()) visit({"external-geometry", {}, stringOf(e, "sourceName"), 0});
    } else if (format == "bendcore-drawing-file") {
        changed |= replaceString(doc, "modelName", "drawing-model", {}, 0, visit);
        changed |= walkText(doc, "model", visit);
    }
    return changed;
}

// The stem of a file name ends before the document extension.
std::size_t extensionStart(const std::string& name) {
    const std::string low = lower(name);
    for (const char* ext : {".bcasm.json", ".bcpart.json", ".bcdrw.json", ".bclib.json", ".part.json", ".assembly.json", ".drawing.json"})
        if (endsWith(low, ext) && low.size() > std::string(ext).size()) return name.size() - std::string(ext).size();
    const auto dot = name.find_last_of('.');
    return dot == std::string::npos || dot == 0 ? name.size() : dot;
}

// Rewrites every document after the files moved (`moved`: old -> new path) and the targets of
// references changed (`retargeted`: old target or missing reference -> new target).
Result<Change> rewrite(const std::vector<ProjectFile>& files, const std::set<std::string>& paths,
                       const std::map<std::string, std::string>& moved,
                       const std::map<std::string, std::string>& retargeted) {
    auto place = [&](const std::string& p) {
        const auto it = moved.find(p);
        return it == moved.end() ? p : it->second;
    };
    Change out;
    for (const ProjectFile& f : files) {
        ProjectFile next{place(f.path), f.data};
        bool changed = next.path != f.path;
        if (auto doc = parseDocument(f.data)) {
            const std::string oldFolder = folderOf(f.path);
            const std::string newFolder = folderOf(next.path);
            const bool rewritten = walk(*doc, [&](const Visit& v) -> std::optional<std::string> {
                if (v.reference.empty()) return std::nullopt;
                std::string target = resolve(paths, oldFolder, v.reference);
                auto again = retargeted.find(target.empty() ? join(oldFolder, v.reference) : target);
                if (again != retargeted.end()) target = again->second;
                if (target.empty()) return std::nullopt;
                const std::string now = place(target);
                // A drawing names its model by the file name only.
                if (std::string(v.kind) == "drawing-model" && v.reference.find('/') == std::string::npos)
                    return baseName(now);
                if (join(newFolder, v.reference) == now) return std::nullopt;
                return relativeTo(now, newFolder);
            });
            if (rewritten) {
                doc->erase(kHistoryField);
                next.data = dumpLike(*doc, f.data);
                changed = true;
            }
        }
        if (changed) out.changed.push_back(next.path);
        out.files.push_back(std::move(next));
    }
    std::set<std::string> result;
    for (const ProjectFile& f : out.files)
        if (!result.insert(f.path).second)
            return Error{ErrorCode::InvalidInput, "two files would have the path '" + f.path + "'"};
    return out;
}

}  // namespace

const char* toString(FileKind kind) noexcept {
    switch (kind) {
        case FileKind::Assembly: return "assembly";
        case FileKind::Part: return "part";
        case FileKind::Drawing: return "drawing";
        case FileKind::Variables: return "variables";
        case FileKind::Geometry: return "geometry";
        case FileKind::Data: return "data";
        case FileKind::Other: return "other";
    }
    return "other";
}

FileKind fileKind(const ProjectFile& file) {
    if (auto doc = parseDocument(file.data)) {
        const std::string format = formatOf(*doc);
        if (format == "bendcore-assembly") return FileKind::Assembly;
        if (format == "bendcore-part") return FileKind::Part;
        if (format == "bendcore-drawing-file" || format == "bendcore-drawing") return FileKind::Drawing;
        if (format == "bendcore-variables") return FileKind::Variables;
        // Materials and standard tables of the project (docs/assembly/STANDARD_DATA.md) and the user library
        // of the project (docs/assembly/FASTENERS.md, 18.3): nothing refers to them, the packaging takes them.
        if (format == "bendcore-materials" || format == "bendcore-material-set" || format == "bendcore-standard-table" ||
            format == "bendcore-library")
            return FileKind::Data;
    }
    const std::string low = lower(file.path);
    for (const char* ext : {".step", ".stp", ".iges", ".igs", ".brep", ".stl"})
        if (endsWith(low, ext)) return FileKind::Geometry;
    return FileKind::Other;
}

Result<std::vector<Reference>> references(const std::vector<ProjectFile>& files) {
    auto paths = pathsOf(files);
    if (!paths) return paths.error();
    std::vector<Reference> out;
    for (const ProjectFile& f : files) {
        auto doc = parseDocument(f.data);
        if (!doc) {
            if (endsWith(lower(f.path), ".json"))
                return Error{ErrorCode::ParseError, "file '" + f.path + "' is not a JSON document"};
            continue;
        }
        std::set<std::string> seen;
        walk(*doc, [&](const Visit& v) -> std::optional<std::string> {
            Reference r;
            r.from = f.path;
            r.kind = v.kind;
            r.reference = v.reference;
            r.name = v.name;
            r.definition = v.definition;
            if (!v.reference.empty()) {
                r.target = resolve(paths.value(), folderOf(f.path), v.reference);
                r.missing = r.target.empty();
            }
            if (seen.insert(r.kind + '\x1f' + r.reference + '\x1f' + r.name + '\x1f' + std::to_string(r.definition)).second)
                out.push_back(std::move(r));
            return std::nullopt;
        });
    }
    return out;
}

Result<Change> renameFiles(const std::vector<ProjectFile>& files, const std::map<std::string, std::string>& renames) {
    auto paths = pathsOf(files);
    if (!paths) return paths.error();
    for (const auto& [from, to] : renames) {
        if (!paths.value().count(from)) return Error{ErrorCode::InvalidInput, "no file '" + from + "' in the set"};
        if (!safePath(to)) return Error{ErrorCode::InvalidInput, "bad file path '" + to + "'"};
    }
    return rewrite(files, paths.value(), renames, {});
}

Result<Change> retarget(const std::vector<ProjectFile>& files, const std::string& oldTarget, const std::string& newTarget) {
    auto paths = pathsOf(files);
    if (!paths) return paths.error();
    if (!paths.value().count(newTarget)) return Error{ErrorCode::InvalidInput, "no file '" + newTarget + "' in the set"};
    auto refs = references(files);
    if (!refs) return refs.error();
    std::map<std::string, std::string> moves;
    for (const Reference& r : refs.value()) {
        if (r.reference.empty()) continue;
        if (r.target == oldTarget) moves[oldTarget] = newTarget;
        else if (r.missing && (r.reference == oldTarget || join(folderOf(r.from), r.reference) == oldTarget))
            moves[join(folderOf(r.from), r.reference)] = newTarget;
    }
    if (moves.empty()) return Error{ErrorCode::InvalidInput, "nothing refers to '" + oldTarget + "'"};
    return rewrite(files, paths.value(), {}, moves);
}

Result<Change> bindSources(const std::vector<ProjectFile>& files, const std::vector<Binding>& bindings) {
    auto paths = pathsOf(files);
    if (!paths) return paths.error();
    Change out;
    out.files = files;
    std::set<std::string> changed;
    for (const Binding& b : bindings) {
        if (!paths.value().count(b.file)) return Error{ErrorCode::InvalidInput, "no file '" + b.file + "' in the set"};
        const auto at = std::find_if(out.files.begin(), out.files.end(), [&](const ProjectFile& f) { return f.path == b.assembly; });
        if (at == out.files.end()) return Error{ErrorCode::InvalidInput, "no file '" + b.assembly + "' in the set"};
        auto doc = parseDocument(at->data);
        if (!doc || formatOf(*doc) != "bendcore-assembly" || !doc->contains("definitions"))
            return Error{ErrorCode::InvalidInput, "'" + b.assembly + "' is not an assembly document"};
        bool found = false;
        for (json& d : (*doc)["definitions"]) {
            if (!d.is_object() || d.value("id", 0u) != b.definition) continue;
            std::string configuration;
            if (const auto it = d.find("source"); it != d.end() && it->is_string()) {
                const std::string old = it->get<std::string>();
                if (const auto hash = old.find('#'); hash != std::string::npos) configuration = old.substr(hash);
            }
            d["source"] = relativeTo(b.file, folderOf(b.assembly)) + configuration;
            found = true;
        }
        if (!found)
            return Error{ErrorCode::InvalidInput,
                         "'" + b.assembly + "' has no definition " + std::to_string(b.definition)};
        doc->erase(kHistoryField);
        at->data = dumpLike(*doc, at->data);
        changed.insert(at->path);
    }
    out.changed.assign(changed.begin(), changed.end());
    return out;
}

Result<std::string> pack(const std::vector<ProjectFile>& files, const std::string& root, const PackOptions& options) {
    auto paths = pathsOf(files);
    if (!paths) return paths.error();
    for (const std::string* part : {&options.prefix, &options.suffix})
        if (part->find_first_of("/\\#:*?\"<>|") != std::string::npos)
            return Error{ErrorCode::InvalidInput, "the prefix and suffix cannot contain / \\ # : * ? \" < > |"};
    std::map<std::string, const ProjectFile*> byPath;
    for (const ProjectFile& f : files) byPath[f.path] = &f;
    if (!byPath.count(root)) return Error{ErrorCode::InvalidInput, "no file '" + root + "' in the set"};
    if (fileKind(*byPath.at(root)) != FileKind::Assembly)
        return Error{ErrorCode::InvalidInput, "'" + root + "' is not an assembly document"};
    auto refs = references(files);
    if (!refs) return refs.error();

    std::set<std::string> taken{root};
    std::set<std::string> missing;
    std::deque<std::string> queue{root};
    auto follow = [&] {
        while (!queue.empty()) {
            const std::string at = queue.front();
            queue.pop_front();
            for (const Reference& r : refs.value()) {
                if (r.from != at || r.reference.empty()) continue;
                if (r.missing) missing.insert(r.reference);
                else if (taken.insert(r.target).second) queue.push_back(r.target);
            }
        }
    };
    // The data files of the project go with it: nothing refers to them.
    for (const ProjectFile& f : files)
        if (fileKind(f) == FileKind::Data && taken.insert(f.path).second) queue.push_back(f.path);
    follow();
    if (options.drawings) {
        for (const Reference& r : refs.value()) {
            if (r.kind == "drawing-model" && !r.missing && taken.count(r.target) && taken.insert(r.from).second)
                queue.push_back(r.from);
        }
        follow();
    }
    if (!missing.empty() && !options.allowMissing) {
        std::string list;
        for (const std::string& m : missing) list += (list.empty() ? "'" : ", '") + m + "'";
        return Error{ErrorCode::InvalidInput, "files referred to are not in the set: " + list};
    }

    std::vector<ProjectFile> closure;
    for (const ProjectFile& f : files)
        if (taken.count(f.path)) closure.push_back(f);
    const std::string folder = folderOf(root);
    std::map<std::string, std::string> moved;
    std::set<std::string> used{kManifestName};
    for (const ProjectFile& f : closure) {
        const bool inside = folder.empty() || f.path.rfind(folder + "/", 0) == 0;
        const std::string local = inside ? (folder.empty() ? f.path : f.path.substr(folder.size() + 1))
                                         : "external/" + baseName(f.path);
        const std::string name = baseName(local);
        const std::size_t ext = extensionStart(name);
        const std::string renamed = options.prefix + name.substr(0, ext) + options.suffix + name.substr(ext);
        const std::string path = folderOf(local).empty() ? renamed : folderOf(local) + "/" + renamed;
        if (!safePath(path) || !used.insert(path).second)
            return Error{ErrorCode::InvalidInput, "two files would be packed as '" + path + "'"};
        moved[f.path] = path;
    }
    std::set<std::string> closurePaths;
    for (const ProjectFile& f : closure) closurePaths.insert(f.path);
    auto change = rewrite(closure, closurePaths, moved, {});
    if (!change) return change.error();

    std::vector<kernel::ZipEntry> entries;
    json list = json::array();
    for (const ProjectFile& f : change.value().files) list.push_back(f.path);
    const json manifest{{"format", "bendcore-project"}, {"version", 1}, {"root", moved.at(root)}, {"files", list}};
    entries.push_back({kManifestName, manifest.dump(1)});
    for (ProjectFile& f : change.value().files) entries.push_back({f.path, std::move(f.data)});
    return kernel::writeZip(entries, kernel::zipDefaultMethod());
}

Result<Package> unpack(const std::string& archive) {
    auto entries = kernel::readZip(archive);
    if (!entries) return entries.error();
    Package out;
    std::optional<json> manifest;
    for (kernel::ZipEntry& e : entries.value()) {
        if (!e.name.empty() && e.name.back() == '/') continue;  // a folder entry
        if (!safePath(e.name)) return Error{ErrorCode::InvalidInput, "the archive has a bad path '" + e.name + "'"};
        if (e.name == kManifestName) manifest = parseDocument(e.data);
        else out.files.push_back({e.name, std::move(e.data)});
    }
    if (!manifest || formatOf(*manifest) != "bendcore-project" || !manifest->contains("root") ||
        !(*manifest)["root"].is_string())
        return Error{ErrorCode::ParseError, "the archive is not a bendcore project (no manifest)"};
    out.root = (*manifest)["root"].get<std::string>();
    if (std::none_of(out.files.begin(), out.files.end(), [&](const ProjectFile& f) { return f.path == out.root; }))
        return Error{ErrorCode::ParseError, "the archive has no file '" + out.root + "' named by its manifest"};
    return out;
}

}  // namespace bendcore::assembly_v2::project
