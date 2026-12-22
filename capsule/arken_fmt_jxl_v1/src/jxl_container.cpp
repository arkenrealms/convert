#include "internal.hpp"
#include <algorithm>
#include <array>

namespace arken::fmt::jxl {
namespace {
using detail::Bytes;
constexpr std::array<unsigned char, 12> signature = {0, 0, 0, 12, 'J', 'X', 'L', ' ', 0x0d, 0x0a, 0x87, 0x0a};
std::uint32_t Be32(Bytes b, std::size_t p) {
    std::uint32_t value = 0;
    for (std::size_t i = 0; i < 4; ++i) value = (value << 8) | std::to_integer<std::uint32_t>(b[p + i]);
    return value;
}
constexpr std::uint32_t Tag(const char (&text)[5]) {
    std::uint32_t value = 0;
    for (std::size_t i = 0; i < 4; ++i) value = (value << 8) | static_cast<unsigned char>(text[i]);
    return value;
}
bool Boxed(Bytes b) noexcept {
    return b.size() >= signature.size()
        && std::equal(signature.begin(), signature.end(), b.begin(), [](unsigned char x, std::byte y) { return std::byte{x} == y; });
}
bool Bare(Bytes b) noexcept { return b.size() >= 2 && b[0] == std::byte{0xff} && b[1] == std::byte{0x0a}; }
}

bool Sniff(std::span<const std::byte> bytes) noexcept { return Bare(bytes) || Boxed(bytes); }

// The codestream of a container lies in one jxlc box or in numbered jxlp parts, which may be
// stored out of order. They are joined here so libjxl always sees one contiguous codestream.
detail::Container detail::ReadContainer(Bytes source) {
    Container result;
    const auto fail = [&](Error error) { Container failed; failed.error = error; return failed; };
    if (Bare(source)) { result.codestream = source; return result; }
    if (!Boxed(source)) {
        const std::size_t known = std::min(source.size(), signature.size());
        const bool prefix = std::equal(source.begin(), source.begin() + static_cast<std::ptrdiff_t>(known), signature.begin(),
            [](std::byte x, unsigned char y) { return x == std::byte{y}; }) || (source.size() == 1 && source[0] == std::byte{0xff});
        return fail(prefix ? Error::truncated : Error::wrong_magic);
    }
    result.boxed = true;
    struct Part { std::uint32_t index; bool last; Bytes bytes; };
    std::vector<Part> parts; // at most one per 12 source bytes
    bool whole = false, typed = false;
    for (std::size_t at = signature.size(); at < source.size();) {
        const std::size_t left = source.size() - at;
        if (left < 8) return fail(Error::truncated);
        std::uint64_t size = Be32(source, at);
        const std::uint32_t type = Be32(source, at + 4);
        std::size_t head = 8;
        if (size == 1) {
            if (left < 16) return fail(Error::truncated);
            size = (std::uint64_t(Be32(source, at + 8)) << 32) | Be32(source, at + 12);
            head = 16;
        } else if (size == 0) size = left;
        if (size < head) return fail(Error::invalid_container);
        if (size > left) return fail(Error::truncated);
        const Bytes body = source.subspan(at + head, static_cast<std::size_t>(size) - head);
        at += static_cast<std::size_t>(size);
        if (!typed) { // the file type box comes second, brand "jxl "
            if (type != Tag("ftyp") || body.size() < 12 || Be32(body, 0) != Tag("jxl ")) return fail(Error::invalid_container);
            typed = true;
        } else if (type == Tag("jxlc")) {
            if (whole || !parts.empty()) return fail(Error::invalid_container);
            whole = true;
            result.codestream = body;
        } else if (type == Tag("jxlp")) {
            if (whole || body.size() < 4) return fail(Error::invalid_container);
            const std::uint32_t index = Be32(body, 0);
            parts.push_back({index & 0x7fffffffu, (index >> 31) != 0, body.subspan(4)});
        } else if (type == Tag("jbrd")) result.jpegReconstruction = true;
        else if (type == Tag("ftyp")) return fail(Error::invalid_container);
        else if (type != Tag("jxll") && type != Tag("jxli") && type != Tag("free") && type != Tag("skip")) {
            // Level, frame index and padding carry no content. Everything else does, and is counted.
            const bool packedReconstruction = type == Tag("brob") && body.size() >= 4 && Be32(body, 0) == Tag("jbrd");
            if (packedReconstruction) result.jpegReconstruction = true;
            else if (result.metadataBoxes != 0xffffffffu) ++result.metadataBoxes;
        }
    }
    if (!whole && parts.empty()) return fail(Error::truncated); // boxes only: the codestream is missing
    if (!parts.empty()) {
        std::stable_sort(parts.begin(), parts.end(), [](const Part& a, const Part& b) { return a.index < b.index; });
        std::size_t total = 0;
        for (std::size_t i = 0; i < parts.size(); ++i) {
            if (i && parts[i].index == parts[i - 1].index) return fail(Error::invalid_container);
            if (parts[i].index != i) return fail(Error::truncated); // a part is missing
            if (parts[i].last && i + 1 != parts.size()) return fail(Error::invalid_container);
            total += parts[i].bytes.size();
        }
        if (!parts.back().last) return fail(Error::truncated);
        result.joined.reserve(total);
        for (const auto& part : parts) result.joined.insert(result.joined.end(), part.bytes.begin(), part.bytes.end());
        result.codestream = result.joined;
    }
    if (result.codestream.size() < 2) return fail(Error::truncated);
    if (!Bare(result.codestream)) return fail(Error::invalid_container);
    return result;
}
} // namespace arken::fmt::jxl
