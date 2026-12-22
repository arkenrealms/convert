#include "arken_fmt_gzip_v1/gzip.hpp"
#include "arken_fmt_tar_v1/archive_rules.hpp"
#include <algorithm>
#include <limits>
#include <memory>
#include <zlib.h>

namespace arken::fmt::gzip {
namespace {
using Bytes = std::span<const std::byte>;
constexpr std::size_t inputStep = 1u << 30; // zlib counts in 32-bit units
constexpr std::size_t outputStep = 1u << 16;

unsigned Byte(Bytes b, std::size_t p) { return std::to_integer<unsigned>(b[p]); }
std::uint32_t Le32(Bytes b, std::size_t p) {
    return Byte(b, p) | (Byte(b, p + 1) << 8) | (Byte(b, p + 2) << 16) | (std::uint32_t(Byte(b, p + 3)) << 24);
}
const Bytef* Pointer(Bytes b) { return reinterpret_cast<const Bytef*>(b.data()); }
std::uint32_t Crc(std::uint32_t crc, Bytes bytes) { return static_cast<std::uint32_t>(crc32_z(crc, Pointer(bytes), bytes.size())); }

struct Inflater {
    z_stream stream{};
    bool ready = false;
    Inflater() { ready = inflateInit2(&stream, -MAX_WBITS) == Z_OK; }
    Inflater(const Inflater&) = delete;
    Inflater& operator=(const Inflater&) = delete;
    ~Inflater() { if (ready) inflateEnd(&stream); }
};
struct Deflater {
    z_stream stream{};
    bool ready = false;
    explicit Deflater(int level) { ready = deflateInit2(&stream, level, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) == Z_OK; }
    Deflater(const Deflater&) = delete;
    Deflater& operator=(const Deflater&) = delete;
    ~Deflater() { if (ready) deflateEnd(&stream); }
};

struct Header {
    std::string name;
    std::uint32_t modified = 0;
    bool named = false, comment = false, extra = false;
};
// NUL-terminated header string starting at `at`; false when the source ends first.
bool Text(Bytes source, std::size_t& at, std::string* out) {
    const auto rest = source.subspan(at);
    const auto end = std::find(rest.begin(), rest.end(), std::byte{0});
    if (end == rest.end()) return false;
    const auto size = static_cast<std::size_t>(end - rest.begin());
    if (out) out->assign(reinterpret_cast<const char*>(rest.data()), size);
    at += size + 1;
    return true;
}
Error ReadHeader(Bytes source, std::size_t& at, Header& header) {
    const auto start = at;
    if (source.size() - at < 10) return Error::truncated;
    if (Byte(source, at + 2) != 8) return Error::unsupported_method;
    const unsigned flags = Byte(source, at + 3);
    if (flags & 0xe0) return Error::reserved_flags;
    header.modified = Le32(source, at + 4);
    at += 10;
    if (flags & 4) {
        if (source.size() - at < 2) return Error::truncated;
        const std::size_t size = Byte(source, at) | (Byte(source, at + 1) << 8);
        at += 2;
        if (source.size() - at < size) return Error::truncated;
        at += size;
        header.extra = true;
    }
    if (flags & 8) {
        if (!Text(source, at, &header.name)) return Error::truncated;
        header.named = true;
    }
    if (flags & 16) {
        if (!Text(source, at, nullptr)) return Error::truncated;
        header.comment = true;
    }
    if (flags & 2) {
        if (source.size() - at < 2) return Error::truncated;
        const unsigned stored = Byte(source, at) | (Byte(source, at + 1) << 8);
        if ((Crc(0, source.subspan(start, at - start)) & 0xffff) != stored) return Error::header_crc_mismatch;
        at += 2;
    }
    return Error::none;
}
std::string FromLatin1(std::string_view text) {
    std::string out;
    out.reserve(text.size() * 2);
    for (const char c : text) {
        const auto value = static_cast<unsigned char>(c);
        if (value < 0x80) out.push_back(c);
        else {
            out.push_back(static_cast<char>(0xc0 | (value >> 6)));
            out.push_back(static_cast<char>(0x80 | (value & 0x3f)));
        }
    }
    return out;
}
Error Run(Bytes source, const Limits& limits, DecompressResult& result) {
    if (source.size() > limits.maximumSourceBytes) return Error::source_limit;
    if (source.size() < 2 || Byte(source, 0) != 0x1f || Byte(source, 1) != 0x8b) return Error::not_gzip;
    Inflater inflater;
    if (!inflater.ready) return Error::allocation_failed;
    auto& stream = inflater.stream;
    const auto buffer = std::make_unique<std::byte[]>(outputStep);
    std::size_t at = 0;
    while (at < source.size()) {
        if (result.members) {
            // Between members only another member or zero padding to the end is admitted.
            const auto rest = source.subspan(at);
            if (Byte(rest, 0) == 0) {
                if (!std::all_of(rest.begin(), rest.end(), [](std::byte b) { return b == std::byte{0}; })) return Error::trailing_data;
                result.zeroPaddingBytes = rest.size();
                break;
            }
            if (Byte(rest, 0) != 0x1f) return Error::trailing_data;
            if (rest.size() < 2) return Error::truncated;
            if (Byte(rest, 1) != 0x8b) return Error::trailing_data;
            if (inflateReset(&stream) != Z_OK) return Error::allocation_failed;
        }
        if (result.members == limits.maximumMembers) return Error::member_limit;
        Header header;
        const auto headerError = ReadHeader(source, at, header);
        if (headerError != Error::none) return headerError;
        if (!result.members) {
            result.name = archive_rules::IsUtf8(header.name) ? std::move(header.name) : FromLatin1(header.name);
            if (header.modified) result.modified = header.modified;
        } else if (header.named) ++result.laterNamesDropped;
        result.commentsDropped += header.comment;
        result.extraFieldsDropped += header.extra;

        std::uint32_t crc = 0;
        std::uint64_t size = 0;
        for (int state = Z_OK; state != Z_STREAM_END;) {
            const auto offered = static_cast<uInt>(std::min(source.size() - at, inputStep));
            stream.next_in = const_cast<Bytef*>(Pointer(source) + at); // zlib never writes through next_in
            stream.avail_in = offered;
            stream.next_out = reinterpret_cast<Bytef*>(buffer.get());
            stream.avail_out = static_cast<uInt>(outputStep);
            state = inflate(&stream, Z_NO_FLUSH);
            const std::size_t produced = outputStep - stream.avail_out;
            at += offered - stream.avail_in;
            if (state == Z_MEM_ERROR) return Error::allocation_failed;
            if (state == Z_BUF_ERROR) return at == source.size() ? Error::truncated : Error::invalid_deflate_data;
            if (state != Z_OK && state != Z_STREAM_END) return Error::invalid_deflate_data;
            if (produced > limits.maximumExpandedBytes - result.bytes.size()) return Error::expansion_limit;
            const Bytes chunk(buffer.get(), produced);
            crc = Crc(crc, chunk);
            size += produced;
            result.bytes.insert(result.bytes.end(), chunk.begin(), chunk.end());
        }
        if (source.size() - at < 8) return Error::truncated;
        if (Le32(source, at) != crc) return Error::crc_mismatch;
        if (Le32(source, at + 4) != static_cast<std::uint32_t>(size)) return Error::size_mismatch;
        at += 8;
        ++result.members;
    }
    return Error::none;
}
}

DecompressResult Decompress(Bytes source, const Limits& limits) noexcept {
    DecompressResult result;
    Error error = Error::allocation_failed;
    try {
        error = Run(source, limits, result);
        if (error == Error::none) return result;
    } catch (...) { error = Error::allocation_failed; }
    result = DecompressResult{};
    result.error = error;
    return result;
}

CompressResult Compress(Bytes source, const CompressOptions& options, const Limits& limits) noexcept {
    CompressResult result;
    const auto fail = [](Error error) {
        CompressResult failed;
        failed.error = error;
        return failed;
    };
    try {
        if (options.level < 0 || options.level > 9 || options.name.find('\0') != std::string::npos) return fail(Error::invalid_option);
        auto& out = result.bytes;
        const auto put = [&](std::initializer_list<unsigned> values) {
            for (const auto value : values) out.push_back(static_cast<std::byte>(value & 0xff));
        };
        put({0x1f, 0x8b, 8, options.name.empty() ? 0u : 8u, 0, 0, 0, 0, options.level == 9 ? 2u : options.level == 1 ? 4u : 0u, 255});
        if (!options.name.empty()) {
            for (const char c : options.name) out.push_back(static_cast<std::byte>(c));
            put({0});
        }
        if (out.size() + 8 > limits.maximumOutputBytes) return fail(Error::output_limit);
        Deflater deflater(options.level);
        if (!deflater.ready) return fail(Error::allocation_failed);
        auto& stream = deflater.stream;
        const auto buffer = std::make_unique<std::byte[]>(outputStep);
        std::size_t at = 0;
        for (int state = Z_OK; state != Z_STREAM_END;) {
            const auto offered = static_cast<uInt>(std::min(source.size() - at, inputStep));
            stream.next_in = const_cast<Bytef*>(Pointer(source) + at);
            stream.avail_in = offered;
            stream.next_out = reinterpret_cast<Bytef*>(buffer.get());
            stream.avail_out = static_cast<uInt>(outputStep);
            state = deflate(&stream, at + offered == source.size() ? Z_FINISH : Z_NO_FLUSH);
            if (state != Z_OK && state != Z_STREAM_END) return fail(Error::allocation_failed);
            at += offered - stream.avail_in;
            const std::size_t produced = outputStep - stream.avail_out;
            if (out.size() + produced + 8 > limits.maximumOutputBytes) return fail(Error::output_limit);
            out.insert(out.end(), buffer.get(), buffer.get() + produced);
        }
        for (const auto value : {Crc(0, source), static_cast<std::uint32_t>(source.size())})
            put({value, value >> 8, value >> 16, value >> 24});
        return result;
    } catch (...) { return fail(Error::allocation_failed); }
}

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::source_limit: return "source_limit";
        case Error::output_limit: return "output_limit";
        case Error::expansion_limit: return "model_limit"; // the same budget and code as every archive capsule
        case Error::member_limit: return "entry_limit";
        case Error::allocation_failed: return "allocation_failed";
        case Error::not_gzip: return "not_gzip";
        case Error::truncated: return "truncated";
        case Error::unsupported_method: return "unsupported_method";
        case Error::reserved_flags: return "reserved_flags";
        case Error::header_crc_mismatch: return "header_crc_mismatch";
        case Error::invalid_deflate_data: return "invalid_deflate_data";
        case Error::crc_mismatch: return "crc_mismatch";
        case Error::size_mismatch: return "size_mismatch";
        case Error::trailing_data: return "trailing_data";
        case Error::invalid_option: return "invalid_options";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "The gzip stream was converted.";
        case Error::source_limit: return "The gzip file is larger than this conversion admits.";
        case Error::output_limit: return "The gzip output is larger than this conversion admits.";
        case Error::expansion_limit: return "The gzip file expands to more data than this conversion admits.";
        case Error::member_limit: return "The gzip file holds more members than this conversion admits.";
        case Error::allocation_failed: return "The conversion ran out of memory.";
        case Error::not_gzip: return "The file is not gzip data.";
        case Error::truncated: return "The gzip file is truncated.";
        case Error::unsupported_method: return "The gzip member uses a compression method other than DEFLATE.";
        case Error::reserved_flags: return "The gzip header sets reserved flags (encrypted or unknown extensions).";
        case Error::header_crc_mismatch: return "The gzip header checksum does not match.";
        case Error::invalid_deflate_data: return "The compressed data is corrupt.";
        case Error::crc_mismatch: return "The gzip data checksum does not match.";
        case Error::size_mismatch: return "The gzip data length does not match its trailer.";
        case Error::trailing_data: return "The file has data after the last gzip member.";
        case Error::invalid_option: return "The compression level must be 0 to 9 and the stored name must not contain NUL.";
    }
    return "The gzip conversion failed.";
}
} // namespace arken::fmt::gzip
