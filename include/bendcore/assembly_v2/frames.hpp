#pragma once

// Welded frames in an assembly (plan stage E4, docs/assembly/FRAMES_IN_ASSEMBLY.md). The frame is built in a
// part document by the nodes Frame and TrimExtendMember (docs/modeling/FRAMES.md); here its part is placed as
// one component, or as a subassembly whose components are the members and the welded plates, fixed at their
// positions in the frame. Either way the parts carry their lengthwise stock (StockPiece): the BOM and the
// specification list the members and sum the profiles in metres.

#include <bendcore/assembly_v2/assembly_document.hpp>

#include <string>
#include <vector>

namespace bendcore::assembly_v2::frames {

// Name of a profile in the specification: "Уголок 50x50x5 ГОСТ 8509". InvalidInput: unknown standard.
kernel::Result<std::string> profileTitle(const std::string& standard, const std::string& designation);

// Stock of the whole frame part, one entry per row of the cut list; empty for a part without a frame. The mass of
// a metre is the table value of the standard, or the section area times 7850 kg/m^3 where the table has none.
kernel::Result<std::vector<StockPiece>> stockOfPart(const modeling::PartDocument& part);

struct FrameOptions {
    std::string name;            // of the component; empty: "Рама <n>" or the designation / name of the part
    bool components = true;      // members as components of a subassembly; false: the part as one component
    Transform placement = Transform::identity();
    std::string source;          // path of the part document (kept with the frame)
};

struct FrameInsertResult {
    OccurrenceId occurrence = 0;
    DefinitionId definition = 0;
    int members = 0;             // components of the subassembly (1 for a single part)
    int definitions = 0;         // different parts among them
};

// Places a frame in the assembly, fixed at the placement. `document` is the text of the frame part document (the
// caller has `part` rebuilt from it). InvalidInput: the part has no built frame or no solid.
kernel::Result<FrameInsertResult> insertFrame(AssemblyDocument& assembly, const modeling::PartDocument& part,
                                              const std::string& document, const FrameOptions& options = {});

// Rebuilds the components of a frame subassembly from a changed part document. Components keep their ids by
// the member name; parts nothing refers to any more are dropped. InvalidInput: the component is not a frame.
kernel::Result<FrameInsertResult> updateFrame(AssemblyDocument& assembly, OccurrenceId occurrence,
                                              const modeling::PartDocument& part, const std::string& document);

}  // namespace bendcore::assembly_v2::frames
