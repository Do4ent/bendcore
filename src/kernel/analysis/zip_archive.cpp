// ZIP writer and reader of the 3MF export (docs/kernel/ANALYSIS.md, "ZIP и zlib").
//
// CRC-32 is computed here (table-driven, the ZIP polynomial) in every build. Deflate and
// inflate use zlib where the build links it (BENDCORE_ANALYSIS_HAS_ZLIB, native builds);
// without zlib (WebAssembly) entries are stored and a deflated entry cannot be read.

#include <bendcore/kernel/mesh_export.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>

#if BENDCORE_ANALYSIS_HAS_ZLIB
#include <zlib.h>
#endif

static_assert(std::endian::native == std::endian::little, "ZIP headers are copied in little-endian byte order");

namespace bendcore::kernel {

namespace {

// Table of the reflected CRC-32 (polynomial 0x04C11DB7 bit-reversed = 0xEDB88320): entry n
// is the remainder of the byte n shifted through eight division steps.
constexpr std::array<std::uint32_t, 256> makeCrcTable() {
    std::array<std::uint32_t, 256> table{};
    for (std::uint32_t n = 0; n < 256; ++n) {
        std::uint32_t c = n;
        for (int k = 0; k < 8; ++k) c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        table[n] = c;
    }
    return table;
}
constexpr std::array<std::uint32_t, 256> kCrcTable = makeCrcTable();

void appendLe32(std::string& out, std::uint32_t v) {
    char b[4];
    std::memcpy(b, &v, 4);
    out.append(b, 4);
}
void appendLe16(std::string& out, std::uint16_t v) {
    char b[2];
    std::memcpy(b, &v, 2);
    out.append(b, 2);
}
std::uint32_t readLe32(std::string_view s, std::size_t at) {
    std::uint32_t v;
    std::memcpy(&v, s.data() + at, 4);
    return v;
}
std::uint16_t readLe16(std::string_view s, std::size_t at) {
    std::uint16_t v;
    std::memcpy(&v, s.data() + at, 2);
    return v;
}

#if BENDCORE_ANALYSIS_HAS_ZLIB
Result<std::string> deflateRaw(std::string_view data) {
    z_stream zs{};
    if (deflateInit2(&zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK)
        return Result<std::string>::failure(ErrorCode::OperationFailed, "zlib deflateInit2 failed");
    std::string out(deflateBound(&zs, static_cast<uLong>(data.size())), '\0');
    zs.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(data.data()));
    zs.avail_in = static_cast<uInt>(data.size());
    zs.next_out = reinterpret_cast<Bytef*>(out.data());
    zs.avail_out = static_cast<uInt>(out.size());
    const int rc = deflate(&zs, Z_FINISH);
    const auto produced = zs.total_out;
    deflateEnd(&zs);
    if (rc != Z_STREAM_END) return Result<std::string>::failure(ErrorCode::OperationFailed, "zlib deflate failed");
    out.resize(produced);
    return out;
}

Result<std::string> inflateRaw(std::string_view data, std::size_t expectedSize) {
    z_stream zs{};
    if (inflateInit2(&zs, -MAX_WBITS) != Z_OK)
        return Result<std::string>::failure(ErrorCode::OperationFailed, "zlib inflateInit2 failed");
    std::string out(expectedSize, '\0');
    zs.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(data.data()));
    zs.avail_in = static_cast<uInt>(data.size());
    zs.next_out = reinterpret_cast<Bytef*>(out.data());
    zs.avail_out = static_cast<uInt>(out.size());
    const int rc = inflate(&zs, Z_FINISH);
    const auto produced = zs.total_out;
    inflateEnd(&zs);
    if (rc != Z_STREAM_END || produced != expectedSize)
        return Result<std::string>::failure(ErrorCode::ParseError, "zip: corrupt deflate stream");
    return out;
}
#else
Result<std::string> deflateRaw(std::string_view) {
    return Result<std::string>::failure(ErrorCode::Unsupported, "zip: deflate needs zlib, which this build does not link");
}
// Without zlib deflated entries are read by the built-in decoder (inflateRawBuiltin).
Result<std::string> inflateRaw(std::string_view data, std::size_t expectedSize) {
    return inflateRawBuiltin(data, expectedSize);
}
#endif

}  // namespace

// Decoder of the deflate format (RFC 1951): stored, fixed-Huffman and dynamic-Huffman blocks,
// canonical codes decoded bit by bit as in the reference "puff" decoder. Slower than zlib and
// meant for the WebAssembly build, where zlib is not linked (xlsx files of other programs are
// deflated).
namespace {

struct BitReader {
    std::string_view in;
    std::size_t pos = 0;
    std::uint32_t bitBuf = 0;
    int bitCnt = 0;
    bool overrun = false;

    int bits(int need) {
        std::uint32_t val = bitBuf;
        while (bitCnt < need) {
            if (pos >= in.size()) {
                overrun = true;
                return 0;
            }
            val |= std::uint32_t(static_cast<unsigned char>(in[pos++])) << bitCnt;
            bitCnt += 8;
        }
        bitBuf = val >> need;
        bitCnt -= need;
        return static_cast<int>(val & ((1u << need) - 1));
    }
};

constexpr int kMaxBits = 15;
constexpr int kMaxLCodes = 286;
constexpr int kMaxDCodes = 30;
constexpr int kFixLCodes = 288;

struct Huffman {
    short count[kMaxBits + 1] = {};
    short symbol[kFixLCodes] = {};
};

// Builds the canonical code of `n` lengths; returns 0 for a complete code, > 0 for an
// incomplete one, < 0 for an over-subscribed one.
int construct(Huffman& h, const short* length, int n) {
    for (int len = 0; len <= kMaxBits; ++len) h.count[len] = 0;
    for (int s = 0; s < n; ++s) ++h.count[length[s]];
    if (h.count[0] == n) return 0;
    int left = 1;
    for (int len = 1; len <= kMaxBits; ++len) {
        left <<= 1;
        left -= h.count[len];
        if (left < 0) return left;
    }
    short offs[kMaxBits + 1];
    offs[1] = 0;
    for (int len = 1; len < kMaxBits; ++len) offs[len + 1] = static_cast<short>(offs[len] + h.count[len]);
    for (int s = 0; s < n; ++s) {
        if (length[s] != 0) h.symbol[offs[length[s]]++] = static_cast<short>(s);
    }
    return left;
}

int decodeSymbol(BitReader& br, const Huffman& h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= kMaxBits; ++len) {
        code |= br.bits(1);
        if (br.overrun) return -1;
        const int count = h.count[len];
        if (code - count < first) return h.symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return -1;
}

constexpr short kLenBase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
constexpr short kLenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
constexpr short kDistBase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
constexpr short kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

// Decodes the symbols of one block with the codes `lc` and `dc`; false on corrupt data.
bool inflateCodes(BitReader& br, std::string& out, std::size_t limit, const Huffman& lc, const Huffman& dc) {
    for (;;) {
        int sym = decodeSymbol(br, lc);
        if (sym < 0) return false;
        if (sym < 256) {
            if (out.size() >= limit) return false;
            out.push_back(static_cast<char>(sym));
        } else if (sym == 256) {
            return true;
        } else {
            sym -= 257;
            if (sym >= 29) return false;
            const int len = kLenBase[sym] + br.bits(kLenExtra[sym]);
            const int ds = decodeSymbol(br, dc);
            if (ds < 0 || ds >= 30) return false;
            const std::size_t dist = std::size_t(kDistBase[ds]) + std::size_t(br.bits(kDistExtra[ds]));
            if (br.overrun || dist > out.size() || out.size() + std::size_t(len) > limit) return false;
            for (int k = 0; k < len; ++k) out.push_back(out[out.size() - dist]);
        }
    }
}

}  // namespace

Result<std::string> inflateRawBuiltin(std::string_view data, std::size_t expectedSize) {
    auto corrupt = [] { return Result<std::string>::failure(ErrorCode::ParseError, "zip: corrupt deflate stream"); };
    BitReader br{data};
    std::string out;
    out.reserve(expectedSize);
    int last = 0;
    do {
        last = br.bits(1);
        const int type = br.bits(2);
        if (br.overrun) return corrupt();
        if (type == 0) {
            br.bitBuf = 0;
            br.bitCnt = 0;
            if (br.pos + 4 > data.size()) return corrupt();
            const unsigned len = static_cast<unsigned char>(data[br.pos]) | (static_cast<unsigned char>(data[br.pos + 1]) << 8);
            const unsigned nlen = static_cast<unsigned char>(data[br.pos + 2]) | (static_cast<unsigned char>(data[br.pos + 3]) << 8);
            br.pos += 4;
            if (len != (~nlen & 0xFFFFu) || br.pos + len > data.size() || out.size() + len > expectedSize) return corrupt();
            out.append(data.substr(br.pos, len));
            br.pos += len;
        } else if (type == 1) {
            static const Huffman fixedL = [] {
                short lengths[kFixLCodes];
                int s = 0;
                for (; s < 144; ++s) lengths[s] = 8;
                for (; s < 256; ++s) lengths[s] = 9;
                for (; s < 280; ++s) lengths[s] = 7;
                for (; s < kFixLCodes; ++s) lengths[s] = 8;
                Huffman h;
                construct(h, lengths, kFixLCodes);
                return h;
            }();
            static const Huffman fixedD = [] {
                short lengths[kMaxDCodes];
                for (int s = 0; s < kMaxDCodes; ++s) lengths[s] = 5;
                Huffman h;
                construct(h, lengths, kMaxDCodes);
                return h;
            }();
            if (!inflateCodes(br, out, expectedSize, fixedL, fixedD)) return corrupt();
        } else if (type == 2) {
            const int nlen = br.bits(5) + 257;
            const int ndist = br.bits(5) + 1;
            const int ncode = br.bits(4) + 4;
            if (br.overrun || nlen > kMaxLCodes || ndist > kMaxDCodes) return corrupt();
            static const short order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
            short lengths[kMaxLCodes + kMaxDCodes] = {};
            for (int k = 0; k < ncode; ++k) lengths[order[k]] = static_cast<short>(br.bits(3));
            for (int k = ncode; k < 19; ++k) lengths[order[k]] = 0;
            Huffman lencode;
            if (construct(lencode, lengths, 19) != 0) return corrupt();
            int idx = 0;
            while (idx < nlen + ndist) {
                int sym = decodeSymbol(br, lencode);
                if (sym < 0) return corrupt();
                if (sym < 16) {
                    lengths[idx++] = static_cast<short>(sym);
                } else {
                    int len = 0, rep = 0;
                    if (sym == 16) {
                        if (idx == 0) return corrupt();
                        len = lengths[idx - 1];
                        rep = 3 + br.bits(2);
                    } else if (sym == 17) {
                        rep = 3 + br.bits(3);
                    } else {
                        rep = 11 + br.bits(7);
                    }
                    if (idx + rep > nlen + ndist) return corrupt();
                    while (rep--) lengths[idx++] = static_cast<short>(len);
                }
            }
            if (br.overrun || lengths[256] == 0) return corrupt();
            Huffman lc, dc;
            int err = construct(lc, lengths, nlen);
            if (err < 0 || (err > 0 && nlen - lc.count[0] != 1)) return corrupt();
            err = construct(dc, lengths + nlen, ndist);
            if (err < 0 || (err > 0 && ndist - dc.count[0] != 1)) return corrupt();
            if (!inflateCodes(br, out, expectedSize, lc, dc)) return corrupt();
        } else {
            return corrupt();
        }
    } while (!last);
    if (out.size() != expectedSize) return corrupt();
    return out;
}

bool zipDeflateAvailable() noexcept { return BENDCORE_ANALYSIS_HAS_ZLIB != 0; }

ZipMethod zipDefaultMethod() noexcept { return zipDeflateAvailable() ? ZipMethod::Deflate : ZipMethod::Stored; }

std::uint32_t crc32(std::string_view data, std::uint32_t crc) noexcept {
    std::uint32_t c = crc ^ 0xFFFFFFFFu;
    for (const char ch : data) c = kCrcTable[(c ^ static_cast<unsigned char>(ch)) & 0xFFu] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

Result<std::string> writeZip(const std::vector<ZipEntry>& entries, ZipMethod method) {
    constexpr std::uint16_t kDosTime = 0;
    constexpr std::uint16_t kDosDate = (0 << 9) | (1 << 5) | 1;
    // Version needed to extract: 1.0 for stored entries, 2.0 for deflate (APPNOTE 4.4.3).
    const std::uint16_t version = method == ZipMethod::Deflate ? 20 : 10;
    const auto methodCode = static_cast<std::uint16_t>(method);
    std::string out;
    std::string central;
    for (const ZipEntry& e : entries) {
        if (e.name.size() > 0xFFFF) return Result<std::string>::failure(ErrorCode::InvalidInput, "zip: entry name too long");
        std::string packedStorage;
        std::string_view packed = e.data;
        if (method == ZipMethod::Deflate) {
            auto deflated = deflateRaw(e.data);
            if (!deflated) return deflated.error();
            packedStorage = std::move(deflated).value();
            packed = packedStorage;
        }
        if (e.data.size() > 0xFFFFFFFEull || packed.size() > 0xFFFFFFFEull)
            return Result<std::string>::failure(ErrorCode::Unsupported, "zip: entry " + e.name + " needs ZIP64");
        const std::uint32_t crc = crc32(e.data);
        // General purpose bit 11: the name is UTF-8 (APPNOTE 4.4.4); set only for names that
        // need it, so that archives with ASCII names stay as before.
        const bool ascii = std::all_of(e.name.begin(), e.name.end(), [](char c) { return static_cast<unsigned char>(c) < 0x80; });
        const std::uint16_t flags = ascii ? 0 : 0x0800;
        const auto offset = static_cast<std::uint32_t>(out.size());
        appendLe32(out, 0x04034b50);
        appendLe16(out, version);
        appendLe16(out, flags);
        appendLe16(out, methodCode);
        appendLe16(out, kDosTime);
        appendLe16(out, kDosDate);
        appendLe32(out, crc);
        appendLe32(out, static_cast<std::uint32_t>(packed.size()));
        appendLe32(out, static_cast<std::uint32_t>(e.data.size()));
        appendLe16(out, static_cast<std::uint16_t>(e.name.size()));
        appendLe16(out, 0);
        out += e.name;
        out += packed;

        appendLe32(central, 0x02014b50);
        appendLe16(central, 20);  // made by: MS-DOS / FAT, 2.0
        appendLe16(central, version);
        appendLe16(central, flags);
        appendLe16(central, methodCode);
        appendLe16(central, kDosTime);
        appendLe16(central, kDosDate);
        appendLe32(central, crc);
        appendLe32(central, static_cast<std::uint32_t>(packed.size()));
        appendLe32(central, static_cast<std::uint32_t>(e.data.size()));
        appendLe16(central, static_cast<std::uint16_t>(e.name.size()));
        appendLe16(central, 0);  // extra
        appendLe16(central, 0);  // comment
        appendLe16(central, 0);  // disk
        appendLe16(central, 0);  // internal attributes
        appendLe32(central, 0);  // external attributes
        appendLe32(central, offset);
        central += e.name;
        if (out.size() > 0xFFFFFFFEull)
            return Result<std::string>::failure(ErrorCode::Unsupported, "zip: archive needs ZIP64");
    }
    if (out.size() + central.size() > 0xFFFFFFFFull || entries.size() > 0xFFFF)
        return Result<std::string>::failure(ErrorCode::Unsupported, "zip: archive needs ZIP64");
    const auto centralOffset = static_cast<std::uint32_t>(out.size());
    out += central;
    appendLe32(out, 0x06054b50);
    appendLe16(out, 0);
    appendLe16(out, 0);
    appendLe16(out, static_cast<std::uint16_t>(entries.size()));
    appendLe16(out, static_cast<std::uint16_t>(entries.size()));
    appendLe32(out, static_cast<std::uint32_t>(central.size()));
    appendLe32(out, centralOffset);
    appendLe16(out, 0);
    return out;
}

Result<std::vector<ZipEntry>> readZip(std::string_view z) {
    using R = Result<std::vector<ZipEntry>>;
    if (z.size() < 22) return R::failure(ErrorCode::ParseError, "zip: too short");
    std::size_t eocd = std::string_view::npos;
    const std::size_t lowest = z.size() >= 22 + 0xFFFF ? z.size() - 22 - 0xFFFF : 0;
    for (std::size_t at = z.size() - 22 + 1; at-- > lowest;) {
        if (readLe32(z, at) == 0x06054b50) {
            eocd = at;
            break;
        }
    }
    if (eocd == std::string_view::npos) return R::failure(ErrorCode::ParseError, "zip: end of central directory not found");
    const std::uint16_t count = readLe16(z, eocd + 10);
    const std::uint32_t cdSize = readLe32(z, eocd + 12);
    std::size_t cd = readLe32(z, eocd + 16);
    if (cd + cdSize > eocd) return R::failure(ErrorCode::ParseError, "zip: central directory out of range");
    std::vector<ZipEntry> entries;
    for (std::uint16_t i = 0; i < count; ++i) {
        if (cd + 46 > eocd || readLe32(z, cd) != 0x02014b50)
            return R::failure(ErrorCode::ParseError, "zip: bad central directory header");
        const std::uint16_t flags = readLe16(z, cd + 8);
        const std::uint16_t method = readLe16(z, cd + 10);
        const std::uint32_t crc = readLe32(z, cd + 16);
        const std::uint32_t csize = readLe32(z, cd + 20);
        const std::uint32_t usize = readLe32(z, cd + 24);
        const std::uint16_t nameLen = readLe16(z, cd + 28);
        const std::uint16_t extraLen = readLe16(z, cd + 30);
        const std::uint16_t commentLen = readLe16(z, cd + 32);
        const std::uint32_t local = readLe32(z, cd + 42);
        if (cd + 46 + nameLen > eocd) return R::failure(ErrorCode::ParseError, "zip: name out of range");
        ZipEntry e;
        e.name = std::string(z.substr(cd + 46, nameLen));
        if (flags & 0x1) return R::failure(ErrorCode::Unsupported, "zip: encrypted entry " + e.name);
        if (csize == 0xFFFFFFFFu || usize == 0xFFFFFFFFu || local == 0xFFFFFFFFu)
            return R::failure(ErrorCode::Unsupported, "zip: ZIP64 entry " + e.name);
        if (std::size_t(local) + 30 > z.size() || readLe32(z, local) != 0x04034b50)
            return R::failure(ErrorCode::ParseError, "zip: bad local header of " + e.name);
        const std::size_t dataAt = std::size_t(local) + 30 + readLe16(z, local + 26) + readLe16(z, local + 28);
        if (dataAt + csize > z.size()) return R::failure(ErrorCode::ParseError, "zip: data of " + e.name + " out of range");
        const std::string_view packed = z.substr(dataAt, csize);
        if (method == 0) {
            if (csize != usize) return R::failure(ErrorCode::ParseError, "zip: stored size mismatch in " + e.name);
            e.data = std::string(packed);
        } else if (method == 8) {
            auto data = inflateRaw(packed, usize);
            if (!data) return Error{data.error().code, data.error().message + " (" + e.name + ")"};
            e.data = std::move(data).value();
        } else {
            return R::failure(ErrorCode::Unsupported, "zip: compression method " + std::to_string(method) + " in " + e.name);
        }
        if (crc32(e.data) != crc) return R::failure(ErrorCode::ParseError, "zip: CRC-32 mismatch in " + e.name);
        entries.push_back(std::move(e));
        cd += 46 + nameLen + extraLen + commentLen;
    }
    return entries;
}

}  // namespace bendcore::kernel
