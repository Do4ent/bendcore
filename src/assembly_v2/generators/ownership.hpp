#pragma once

// What a generator owns in its subassembly (format v35, docs/assembly/GENERATORS.md, "Manual edits"):
// the components by role, the mates and patterns, the features of every part document and the
// properties it wrote. A rebuild touches only these; everything the user added or changed stays.

#include <bendcore/assembly_v2/assembly_document.hpp>

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace bendcore::assembly_v2::generators::detail {

struct OwnedPart {
    OccurrenceId occurrence = 0;
    std::vector<std::string> features;  // ids of the generator features in the part document
    PartProperties properties;          // as written by the generator
    bool fixed = false;                 // as written by the generator
};

struct Owned {
    std::map<std::string, OwnedPart> parts;  // by role
    std::map<std::string, MateId> mates;     // by plan key "type|roleA|roleB|n"
    std::map<std::string, PatternId> patterns;  // by seed role

    std::string dump() const;
    // Malformed text gives an empty set (the record then counts as old).
    static Owned parse(const std::string& text);
};

// Each field of `fresh`, unless the user changed it (`current` differs from `written`).
PartProperties mergeProperties(const PartProperties& current, const PartProperties& written, const PartProperties& fresh);

struct MergedDocument {
    PartData data;                      // geometry of the merged part document
    std::vector<std::string> features;  // ids of the generator features in it
    // Features of the user that built before the merge and do not build after it (their references
    // pointed into the replaced generator features): (id, messages). They stay in the tree.
    std::vector<std::pair<std::string, std::string>> broken;
};

// Carries the user's features of `oldDocument` (those outside `owned`) over to the generator's new
// features: the generator features are updated in place, so that the user's references keep their
// topological names. `freshDocument` is the newly built generator part. Nothing is returned when
// the old document has nothing of the user, the fresh build is then used as it is. Throws Failed
// through the Result: a generator feature that does not build is an error, a user feature that
// does not build stays in the tree with its message.
kernel::Result<std::optional<MergedDocument>> mergeDocument(const std::string& oldDocument, const std::string& freshDocument,
                                                            const std::vector<std::string>& owned);

// Feature ids of a part document text.
kernel::Result<std::vector<std::string>> featureIdsOf(const std::string& document);

}  // namespace bendcore::assembly_v2::generators::detail
