#pragma once

// Private helper of bendcore_kernel: a read-only, seekable std::streambuf over a memory
// buffer (no copy), and a stream setup that makes OCCT readers stop on bad input.
//
// OCCT readers do not check the stream state everywhere: BRepTools::Read on truncated text
// loops forever in BRepTools_ShapeSet::ReadGeometry once extraction starts failing. With
// failbit and badbit in the exception mask, the first failed extraction throws
// std::ios_base::failure out of the reader instead.

#include <bendcore/kernel/byte_source.hpp>

#include <cstddef>
#include <ios>
#include <istream>
#include <memory>
#include <streambuf>
#include <vector>

namespace bendcore::kernel::detail {

class MemoryStreamBuf : public std::streambuf {
public:
    MemoryStreamBuf(const char* data, std::size_t size) {
        char* begin = const_cast<char*>(data);
        setg(begin, begin, begin + size);
    }

protected:
    pos_type seekoff(off_type off, std::ios_base::seekdir dir, std::ios_base::openmode which) override {
        off_type base = 0;
        if (dir == std::ios_base::cur) {
            base = gptr() - eback();
        } else if (dir == std::ios_base::end) {
            base = egptr() - eback();
        }
        return seekpos(pos_type(base + off), which);
    }

    pos_type seekpos(pos_type pos, std::ios_base::openmode which) override {
        const off_type offset = off_type(pos);
        if (!(which & std::ios_base::in) || offset < 0 || offset > egptr() - eback()) {
            return pos_type(off_type(-1));
        }
        setg(eback(), eback() + offset, egptr());
        return pos;
    }
};

// A read-only, seekable std::streambuf over a ByteSource that is not one block of memory: the
// bytes are copied into a buffer of `chunkBytes` at a time, so the reader never needs a copy
// of the whole input (a JS buffer outside the WebAssembly memory, src/wasm/js_byte_source.hpp).
class SourceStreamBuf : public std::streambuf {
public:
    explicit SourceStreamBuf(const ByteSource& source, std::size_t chunkBytes = std::size_t(1) << 20)
        : source_(source), buffer_(chunkBytes == 0 ? 1 : chunkBytes) {}

protected:
    int_type underflow() override {
        if (gptr() < egptr()) return traits_type::to_int_type(*gptr());
        start_ += static_cast<std::size_t>(egptr() - eback());
        return fill(start_);
    }

    pos_type seekoff(off_type off, std::ios_base::seekdir dir, std::ios_base::openmode which) override {
        off_type base = 0;
        if (dir == std::ios_base::cur) {
            base = off_type(start_) + (gptr() - eback());
        } else if (dir == std::ios_base::end) {
            base = off_type(source_.size());
        }
        return seekpos(pos_type(base + off), which);
    }

    pos_type seekpos(pos_type pos, std::ios_base::openmode which) override {
        const off_type offset = off_type(pos);
        if (!(which & std::ios_base::in) || offset < 0 || offset > off_type(source_.size())) {
            return pos_type(off_type(-1));
        }
        const auto at = static_cast<std::size_t>(offset);
        if (at >= start_ && at < start_ + static_cast<std::size_t>(egptr() - eback())) {
            setg(eback(), eback() + (at - start_), egptr());
        } else {
            start_ = at;
            setg(buffer_.data(), buffer_.data(), buffer_.data());  // empty: the next read refills
        }
        return pos;
    }

private:
    int_type fill(std::size_t at) {
        const std::size_t n = source_.read(at, buffer_.data(), buffer_.size());
        setg(buffer_.data(), buffer_.data(), buffer_.data() + n);
        return n == 0 ? traits_type::eof() : traits_type::to_int_type(*gptr());
    }

    const ByteSource& source_;
    std::vector<char> buffer_;
    std::size_t start_ = 0;  // offset in the source of eback()
};

// The stream buffer of a reader over `source`: in place for memory, in pieces otherwise.
inline std::unique_ptr<std::streambuf> makeStreamBuf(const ByteSource& source) {
    if (auto whole = source.contiguous()) return std::make_unique<MemoryStreamBuf>(whole->data(), whole->size());
    return std::make_unique<SourceStreamBuf>(source);
}

inline void throwOnFailedExtraction(std::istream& in) { in.exceptions(std::ios::failbit | std::ios::badbit); }

}  // namespace bendcore::kernel::detail
