#pragma once
#include "internal.hpp"
#include <algorithm>
#include <cstring>
#include <openjpeg.h>

// RAII and bounded memory streams for the pinned OpenJPEG library.
namespace arken::fmt::jp2::detail {
struct CodecDeleter { void operator()(opj_codec_t* p) const noexcept { opj_destroy_codec(p); } };
struct StreamDeleter { void operator()(opj_stream_t* p) const noexcept { opj_stream_destroy(p); } };
struct ImageDeleter { void operator()(opj_image_t* p) const noexcept { opj_image_destroy(p); } };
using Codec = std::unique_ptr<opj_codec_t, CodecDeleter>;
using Stream = std::unique_ptr<opj_stream_t, StreamDeleter>;
using CodecImage = std::unique_ptr<opj_image_t, ImageDeleter>;

struct Diagnostics { std::uint32_t warnings = 0; bool tilePartCountCorrected = false; };
// The library's own remark on the writer defect that Codestream::offByOneTilePartCount names.
inline constexpr std::string_view tilePartRemark = "Non conformant codestream TPsot==TNsot.";
// Warnings, and errors that the library reports but recovers from (its result decides).
inline void Count(const char* message, void* data) {
    auto& diagnostics = *static_cast<Diagnostics*>(data);
    if (std::string_view(message).starts_with(tilePartRemark)) diagnostics.tilePartCountCorrected = true;
    else if (diagnostics.warnings != 0xffffffffu) ++diagnostics.warnings;
}
inline void Quiet(const char*, void*) {}
inline void Observe(opj_codec_t* codec, Diagnostics& diagnostics) {
    opj_set_info_handler(codec, Quiet, nullptr);
    opj_set_warning_handler(codec, Count, &diagnostics);
    opj_set_error_handler(codec, Count, &diagnostics);
}

struct Source { Bytes bytes; std::size_t at = 0; };
inline OPJ_SIZE_T ReadSource(void* buffer, OPJ_SIZE_T size, void* data) {
    auto& source = *static_cast<Source*>(data);
    const std::size_t count = std::min<std::size_t>(size, source.bytes.size() - source.at);
    if (count == 0) return static_cast<OPJ_SIZE_T>(-1);
    std::memcpy(buffer, source.bytes.data() + source.at, count);
    source.at += count;
    return count;
}
inline OPJ_OFF_T SkipSource(OPJ_OFF_T size, void* data) {
    auto& source = *static_cast<Source*>(data);
    if (size < 0 || static_cast<std::uint64_t>(size) > source.bytes.size() - source.at) return -1;
    source.at += static_cast<std::size_t>(size);
    return size;
}
inline OPJ_BOOL SeekSource(OPJ_OFF_T position, void* data) {
    auto& source = *static_cast<Source*>(data);
    if (position < 0 || static_cast<std::uint64_t>(position) > source.bytes.size()) return OPJ_FALSE;
    source.at = static_cast<std::size_t>(position);
    return OPJ_TRUE;
}
struct Sink {
    std::vector<std::byte> bytes;
    std::size_t at = 0;
    std::uint64_t limit = 0;
    bool exceeded = false, allocationFailed = false;
};
inline bool Grow(Sink& sink, std::uint64_t end) noexcept {
    if (end <= sink.bytes.size()) return true;
    if (end > sink.limit) {
        sink.exceeded = true;
        return false;
    }
    try { sink.bytes.resize(static_cast<std::size_t>(end)); } // geometric growth, zero filled
    catch (...) {
        sink.allocationFailed = true;
        return false;
    }
    return true;
}
inline OPJ_SIZE_T WriteSink(void* buffer, OPJ_SIZE_T size, void* data) {
    auto& sink = *static_cast<Sink*>(data);
    if (size > sink.limit || !Grow(sink, std::uint64_t(sink.at) + size)) {
        sink.exceeded = sink.exceeded || !sink.allocationFailed;
        return static_cast<OPJ_SIZE_T>(-1);
    }
    std::memcpy(sink.bytes.data() + sink.at, buffer, size);
    sink.at += size;
    return size;
}
inline OPJ_OFF_T SkipSink(OPJ_OFF_T size, void* data) {
    auto& sink = *static_cast<Sink*>(data);
    if (size < 0 || static_cast<std::uint64_t>(size) > sink.limit || !Grow(sink, std::uint64_t(sink.at) + static_cast<std::uint64_t>(size))) return -1;
    sink.at += static_cast<std::size_t>(size);
    return size;
}
inline OPJ_BOOL SeekSink(OPJ_OFF_T position, void* data) {
    auto& sink = *static_cast<Sink*>(data);
    if (position < 0 || static_cast<std::uint64_t>(position) > sink.bytes.size()) return OPJ_FALSE;
    sink.at = static_cast<std::size_t>(position);
    return OPJ_TRUE;
}
} // namespace arken::fmt::jp2::detail
