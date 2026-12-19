#pragma once

// Read-only input of a known size that need not be one block of this process's memory.
//
// The STEP readers (step_io.hpp, xcaf_io.hpp) take a ByteSource so that a large file is read
// without a full copy: in WebAssembly the bytes of a file stay in a JS Uint8Array outside the
// module's linear memory and are copied in pieces (src/wasm/js_byte_source.hpp), so the module
// never holds the whole text (docs/kernel/XCAF_IO.md, «Чтение без копии файла»).

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <optional>
#include <string_view>

namespace bendcore::kernel {

class ByteSource {
public:
    virtual ~ByteSource() = default;

    // Total number of bytes.
    virtual std::size_t size() const = 0;

    // Copies up to `count` bytes starting at `offset` into `dst` and returns how many were
    // copied: min(count, size() - offset), 0 at or past the end.
    virtual std::size_t read(std::size_t offset, char* dst, std::size_t count) const = 0;

    // The whole input when it already is one block of memory (then readers use it in place);
    // nullopt for a source that has to be read in pieces.
    virtual std::optional<std::string_view> contiguous() const { return std::nullopt; }
};

// A ByteSource over memory the caller keeps alive while it is read.
class MemoryByteSource final : public ByteSource {
public:
    explicit MemoryByteSource(std::string_view data) : data_(data) {}

    std::size_t size() const override { return data_.size(); }
    std::size_t read(std::size_t offset, char* dst, std::size_t count) const override {
        if (offset >= data_.size()) return 0;
        const std::size_t n = std::min(count, data_.size() - offset);
        std::memcpy(dst, data_.data() + offset, n);
        return n;
    }
    std::optional<std::string_view> contiguous() const override { return data_; }

private:
    std::string_view data_;
};

}  // namespace bendcore::kernel
