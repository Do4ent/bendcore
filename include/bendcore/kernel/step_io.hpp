#pragma once

// STEP exchange through memory buffers only (no file system). Shapes inside bendcore are
// always in millimetres; the file unit is converted on read and chosen on write.

#include <bendcore/kernel/byte_source.hpp>
#include <bendcore/kernel/result.hpp>
#include <bendcore/kernel/shape.hpp>

#include <cstddef>
#include <string>
#include <string_view>

namespace bendcore::kernel {

enum class StepLengthUnit { Millimetre, Metre, Inch };

struct StepWriteOptions {
    StepLengthUnit fileUnit = StepLengthUnit::Millimetre;
};

// Default limit of a STEP input: the largest file the 2 GiB WebAssembly module imports and
// tessellates with a margin. Reading needs about 4.5-4.7 times the file size in module memory
// (OCCT's parser holds the record text and its copy at once); measured: 406 MiB -> 1901 MiB,
// 457 MiB -> 2007 MiB of 2048, 508 MiB -> out of memory (docs/qa/PERFORMANCE.md, section 7).
inline constexpr std::size_t kStepDefaultMaxInputBytes = std::size_t(400) << 20;

struct StepReadOptions {
    // Larger input is refused with InvalidInput before it is parsed.
    std::size_t maxInputBytes = kStepDefaultMaxInputBytes;
};

// All transferable roots; several roots are returned as one compound. Before OCCT parses the
// text, a size limit and a lexical check (characters no ISO 10303-21 token has outside strings)
// reject damaged files; OCCT faults while reading become ParseError (docs/kernel/KERNEL_CORE.md).
Result<Shape> readStep(std::string_view data, const StepReadOptions& options = {});
// The same from a ByteSource: text that is not one block of memory is checked and parsed in
// pieces, never copied whole (WebAssembly: straight from the JS buffer, docs/kernel/KERNEL_CORE.md).
Result<Shape> readStep(const ByteSource& data, const StepReadOptions& options = {});

// AP214 IS, STEPControl_AsIs representation.
Result<std::string> writeStep(const Shape& shape, const StepWriteOptions& options = {});

}  // namespace bendcore::kernel
