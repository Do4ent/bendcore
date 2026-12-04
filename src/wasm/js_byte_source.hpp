#pragma once

// A kernel::ByteSource over a JS Uint8Array: the bytes stay in the JS buffer, outside the
// module's linear memory, and the STEP readers copy them in pieces (1 MiB, SourceStreamBuf in
// src/kernel/memory_stream.hpp) as they parse. The module therefore never holds a copy of the
// whole file (docs/kernel/XCAF_IO.md, «Чтение без копии файла»; docs/qa/PERFORMANCE.md, раздел 7).
//
// The emscripten::val handle belongs to the thread that created it: read() must run on that
// thread. The STEP readers call it from the stream they parse on the calling thread only.

#include <bendcore/kernel/byte_source.hpp>

#include <emscripten/val.h>

#include <algorithm>
#include <cstddef>
#include <utility>

namespace bendcore::wasm {

class JsByteSource final : public kernel::ByteSource {
public:
    // `bytes` must be a Uint8Array; the caller checks the type.
    explicit JsByteSource(emscripten::val bytes)
        : bytes_(std::move(bytes)), size_(bytes_["length"].as<std::size_t>()) {}

    std::size_t size() const override { return size_; }

    std::size_t read(std::size_t offset, char* dst, std::size_t count) const override {
        if (offset >= size_ || count == 0) return 0;
        const std::size_t n = std::min(count, size_ - offset);
        // A view of the destination in linear memory, made right before the copy: no allocation
        // in between can grow (and detach) the memory.
        const emscripten::val piece =
            bytes_.call<emscripten::val>("subarray", static_cast<double>(offset), static_cast<double>(offset + n));
        emscripten::val(emscripten::typed_memory_view(n, reinterpret_cast<unsigned char*>(dst)))
            .call<void>("set", piece);
        return n;
    }

private:
    emscripten::val bytes_;
    std::size_t size_;
};

}  // namespace bendcore::wasm
