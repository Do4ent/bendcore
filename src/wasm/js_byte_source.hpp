#pragma once

// A kernel::ByteSource over a JS Uint8Array: the bytes stay in the JS buffer, outside the
// module's linear memory, and the STEP readers copy them in pieces (1 MiB, SourceStreamBuf in
// src/kernel/memory_stream.hpp) as they parse. The module therefore never holds a copy of the
// whole file (docs/kernel/XCAF_IO.md, «Чтение без копии файла»; docs/qa/PERFORMANCE.md, раздел 7).
//
// The emscripten::val handle belongs to the thread that created it: read() must run on that
// thread. The STEP readers call it from the stream they parse on the calling thread only.

#include <bendcore/kernel/byte_source.hpp>

#include <emscripten/em_asm.h>
#include <emscripten/val.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <filesystem>
#include <string>
#include <system_error>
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

// A MEMFS file whose contents ARE the bytes of a JS Uint8Array: FS.writeFile with canOwn makes
// the file node keep a view of the caller's buffer instead of a copy (library_memfs.js; a buffer
// in the module's own memory is copied by MEMFS, as growth can detach it). For readers that
// OCCT lets read only from a file by name (IGES, kernel::readIgesAssemblyFile): the file text is
// then in neither the linear memory nor a second JS buffer; stdio reads it through its own small
// buffer. The file is removed by the destructor; the caller must not change the Uint8Array
// while the file exists. Same thread rule as JsByteSource.
class JsMemfsFile {
public:
    // `bytes` must be a Uint8Array; the caller checks the type. path() is empty on failure.
    explicit JsMemfsFile(const emscripten::val& bytes) {
        static std::atomic<unsigned long> counter{0};
        const std::string path = "/tmp/bendcore-js-" + std::to_string(++counter) + ".dat";
        // 0 on success; FS errors (an exception in JS) give 1.
        const int failed = EM_ASM_INT(
            {
                try {
                    FS.mkdirTree('/tmp');
                    FS.writeFile(UTF8ToString($0), Emval.toValue($1), {canOwn: true});
                    return 0;
                } catch (e) {
                    return 1;
                }
            },
            path.c_str(), bytes.as_handle());
        if (!failed) path_ = path;
    }
    ~JsMemfsFile() {
        if (!path_.empty()) {
            std::error_code ec;
            std::filesystem::remove(path_, ec);
        }
    }
    JsMemfsFile(const JsMemfsFile&) = delete;
    JsMemfsFile& operator=(const JsMemfsFile&) = delete;

    const std::string& path() const { return path_; }

private:
    std::string path_;
};

}  // namespace bendcore::wasm
