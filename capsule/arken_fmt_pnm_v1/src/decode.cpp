#include "arken_fmt_pnm_v1/pnm.hpp"
#include "arken_file_conversion_v1/number_text.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cmath>

namespace arken::fmt::pnm {
namespace {
using Bytes = std::span<const std::byte>;

bool Space(char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
bool Digit(char c) { return c >= '0' && c <= '9'; }
bool LineEnd(char c) { return c == '\n' || c == '\r'; }

struct Header {
    char kind = 0;              // '1'..'7', 'f' or 'F'
    std::uint32_t width = 0, height = 0, depth = 1, maxval = 1;
    double scale = 0;
    std::string tupleType;
    bool tupleTypeAssumed = false, delimiterInferred = false;
    std::uint64_t comments = 0;
    std::size_t raster = 0;     // offset of the first raster byte
};

bool Plain(char kind) { return kind >= '1' && kind <= '3'; }

// Bytes of a binary raster. Both sides are at most 2^32 - 1, depth at most 4 and samples at most
// 4 bytes, so callers must have applied the dimension and pixel limits first (CheckExtent).
std::uint64_t RasterBytes(const Header& h) {
    if (h.kind == '4') return (std::uint64_t(h.width) + 7) / 8 * h.height;
    const std::uint64_t sample = h.kind == 'f' || h.kind == 'F' ? 4 : h.maxval > 255 ? 2 : 1;
    return std::uint64_t(h.width) * h.height * h.depth * sample;
}
Error CheckExtent(const Header& h, const Limits& limits) {
    if (h.width == 0 || h.height == 0) return Error::invalid_dimensions;
    if (h.width > limits.maximumDimension || h.height > limits.maximumDimension) return Error::dimension_limit;
    if (std::uint64_t(h.width) * h.height > limits.maximumPixels) return Error::pixel_limit;
    return Error::none;
}

class Reader {
public:
    Reader(Bytes bytes, std::size_t at, const Limits& limits) : bytes_(bytes), at_(at), limits_(limits) {
        end_ = bytes.size() - at > limits.maximumHeaderBytes ? at + limits.maximumHeaderBytes : bytes.size();
    }
    // Header of the picture at the current offset. `first` admits the size-based repair of a
    // malformed header end; later pictures of a stream follow the specification to the letter.
    Error header(Header& h, bool first) {
        if (left() < 2) return left() == 1 && peek() != 'P' ? Error::wrong_magic : Error::truncated;
        if (peek() != 'P') return Error::wrong_magic;
        const char kind = peek(1);
        if (!((kind >= '1' && kind <= '7') || kind == 'f' || kind == 'F' || kind == 'h' || kind == 'H')) return Error::wrong_magic;
        h.kind = kind;
        if (left() == 2) return Error::truncated;
        if (kind == 'h' || kind == 'H' || (kind == 'F' && peek(2) == '4')) return Error::pfm_variant;
        if (!Space(peek(2)) && peek(2) != '#') return Error::wrong_magic;
        at_ += 2;
        if (kind == '7') return pam(h);
        if (kind == 'f' || kind == 'F') return pfm(h);
        return classic(h, first);
    }

private:
    [[nodiscard]] std::size_t left() const { return end_ - at_; }
    [[nodiscard]] char peek(std::size_t ahead = 0) const { return static_cast<char>(bytes_[at_ + ahead]); }
    // Ran out of header: either the file ends here or the header budget does.
    [[nodiscard]] Error exhausted() const { return end_ == bytes_.size() ? Error::truncated : Error::header_limit; }
    // From '#' to and including the next carriage return or line feed.
    bool comment(Header& h) {
        while (left() && !LineEnd(peek())) ++at_;
        if (!left()) return false;
        ++at_;
        ++h.comments;
        return true;
    }
    bool skip(Header& h) {
        while (left()) {
            if (peek() == '#') {
                if (!comment(h)) return false;
            } else if (Space(peek())) {
                ++at_;
            } else {
                return true;
            }
        }
        return false;
    }
    [[nodiscard]] bool exactFit(const Header& h, std::size_t at) const {
        return bytes_.size() - at == RasterBytes(h);
    }
    // A decimal number and the one white-space character that ends it. A comment may stand in the
    // middle of a number (the specification says so) and does not end it. In the last field of a
    // binary header (`last`), software disagrees about a comment directly after the digits: Netpbm's
    // own readers let its line end delimit the raster. The exact file size, or the absence of any
    // other delimiter, selects that reading.
    Error number(Header& h, std::uint32_t& out, bool last, bool first) {
        if (!skip(h)) return exhausted();
        if (!Digit(peek())) return Error::invalid_header;
        std::uint64_t value = 0;
        bool afterComment = false;
        while (left()) {
            const char c = peek();
            if (Digit(c)) {
                value = std::min<std::uint64_t>(value * 10 + static_cast<std::uint64_t>(c - '0'), 0xffffffffu);
                out = static_cast<std::uint32_t>(value);
                afterComment = false;
                ++at_;
            } else if (c == '#') {
                if (!comment(h)) return exhausted();
                afterComment = true;
                if (last && first && admissible(h) && exactFit(h, at_)) {
                    h.delimiterInferred = true;
                    return Error::none;
                }
            } else if (Space(c)) {
                ++at_;
                return Error::none;
            } else if (afterComment && last && first) {
                h.delimiterInferred = true;
                return Error::none;
            } else {
                return Error::invalid_header;
            }
        }
        return exhausted();
    }
    [[nodiscard]] bool admissible(const Header& h) const {
        return CheckExtent(h, limits_) == Error::none && h.maxval >= 1 && h.maxval <= 65535;
    }
    // "\r\n" after the last field, or a comment line of its own there: by the specification the
    // raster starts right after the first white-space character. When that leaves too many bytes and
    // the other reading fits the file exactly, the other reading is right.
    void repair(Header& h) {
        const auto need = RasterBytes(h), have = std::uint64_t(bytes_.size() - at_);
        if (have <= need) return;
        const auto extra = have - need;
        const auto at = [&](std::uint64_t i) { return static_cast<char>(bytes_[at_ + static_cast<std::size_t>(i)]); };
        bool other = static_cast<char>(bytes_[at_ - 1]) == '\r' && extra == 1 && at(0) == '\n';
        if (!other && at(0) == '#' && LineEnd(at(extra - 1)) && extra <= limits_.maximumHeaderBytes) {
            std::uint64_t i = 0;
            while (!LineEnd(at(i))) ++i;
            other = i + 1 == extra || (i + 2 == extra && at(i) == '\r' && at(i + 1) == '\n');
            if (other) ++h.comments;
        }
        if (!other) return;
        at_ += static_cast<std::size_t>(extra);
        h.delimiterInferred = true;
    }
    Error classic(Header& h, bool first) {
        const bool binary = !Plain(h.kind), bitmap = h.kind == '1' || h.kind == '4';
        h.depth = h.kind == '3' || h.kind == '6' ? 3 : 1;
        if (const auto e = number(h, h.width, false, first); e != Error::none) return e;
        if (const auto e = number(h, h.height, binary && bitmap, first); e != Error::none) return e;
        if (!bitmap)
            if (const auto e = number(h, h.maxval, binary, first); e != Error::none) return e;
        if (const auto e = CheckExtent(h, limits_); e != Error::none) return e;
        if (h.maxval == 0 || h.maxval > 65535) return Error::invalid_maxval;
        if (binary && first && !h.delimiterInferred) repair(h);
        h.raster = at_;
        return Error::none;
    }
    Error pfm(Header& h) {
        h.depth = h.kind == 'F' ? 3 : 1;
        if (const auto e = number(h, h.width, false, true); e != Error::none) return e;
        if (const auto e = number(h, h.height, false, true); e != Error::none) return e;
        if (!skip(h)) return exhausted();
        std::string text;
        while (left() && !Space(peek())) {
            if (text.size() == 64) return Error::invalid_scale;
            text.push_back(peek());
            ++at_;
        }
        if (!left()) return exhausted();
        ++at_;
        const char* begin = text.data();
        if (text.starts_with('+') && !text.starts_with("+-")) ++begin;
        const auto parsed = arken::number_text::FromChars(begin, text.data() + text.size(), h.scale);
        if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || !std::isfinite(h.scale) || h.scale == 0)
            return Error::invalid_scale;
        if (const auto e = CheckExtent(h, limits_); e != Error::none) return e;
        repair(h);
        h.raster = at_;
        return Error::none;
    }
    Error pam(Header& h) {
        // The first line holds the magic number alone. "P7 332" is XV's thumbnail format.
        while (left() && !LineEnd(peek())) {
            if (!Space(peek())) return Digit(peek()) ? Error::xv_thumbnail : Error::invalid_header;
            ++at_;
        }
        if (!left()) return exhausted();
        ++at_;
        std::array<bool, 4> seen{};
        while (true) {
            const auto start = at_;
            while (left() && peek() != '\n') ++at_;
            if (!left()) return exhausted();
            std::string_view line(reinterpret_cast<const char*>(bytes_.data()) + start, at_ - start);
            ++at_;
            const auto trim = [](std::string_view text) {
                while (!text.empty() && Space(text.front())) text.remove_prefix(1);
                while (!text.empty() && Space(text.back())) text.remove_suffix(1);
                return text;
            };
            line = trim(line);
            if (line.empty()) continue;
            if (line.front() == '#') {
                ++h.comments;
                continue;
            }
            std::size_t split = 0;
            while (split < line.size() && !Space(line[split])) ++split;
            const auto name = line.substr(0, split), value = trim(line.substr(split));
            if (name == "ENDHDR") {
                if (!value.empty()) return Error::invalid_header;
                break;
            }
            if (name == "TUPLTYPE") { // repeated lines are joined with one space
                if (value.empty()) return Error::invalid_header;
                if (!h.tupleType.empty()) h.tupleType += ' ';
                h.tupleType += value;
                continue;
            }
            constexpr std::array<std::string_view, 4> names{"WIDTH", "HEIGHT", "DEPTH", "MAXVAL"};
            const std::array<std::uint32_t*, 4> targets{&h.width, &h.height, &h.depth, &h.maxval};
            const auto index = static_cast<std::size_t>(std::find(names.begin(), names.end(), name) - names.begin());
            if (index == names.size() || seen[index] || value.empty()) return Error::invalid_header;
            seen[index] = true;
            std::uint64_t number = 0;
            for (const char c : value) {
                if (!Digit(c)) return Error::invalid_header;
                number = std::min<std::uint64_t>(number * 10 + static_cast<std::uint64_t>(c - '0'), 0xffffffffu);
            }
            *targets[index] = static_cast<std::uint32_t>(number);
        }
        if (!std::all_of(seen.begin(), seen.end(), [](bool b) { return b; })) return Error::invalid_header;
        if (const auto e = CheckExtent(h, limits_); e != Error::none) return e;
        if (h.maxval == 0 || h.maxval > 65535) return Error::invalid_maxval;
        if (h.depth == 0 || h.depth > 4) return Error::unsupported_depth;
        if (h.tupleType.empty()) {
            constexpr std::array<std::string_view, 4> assumed{"GRAYSCALE", "GRAYSCALE_ALPHA", "RGB", "RGB_ALPHA"};
            h.tupleType = assumed[h.depth - 1];
            h.tupleTypeAssumed = true;
        }
        std::uint32_t expected = 0;
        if (h.tupleType == "BLACKANDWHITE" || h.tupleType == "GRAYSCALE") expected = 1;
        else if (h.tupleType == "BLACKANDWHITE_ALPHA" || h.tupleType == "GRAYSCALE_ALPHA") expected = 2;
        else if (h.tupleType == "RGB") expected = 3;
        else if (h.tupleType == "RGB_ALPHA") expected = 4;
        else return Error::unsupported_tuple_type;
        if (h.depth != expected) return Error::unsupported_depth;
        h.raster = at_;
        return Error::none;
    }

    Bytes bytes_;
    std::size_t at_, end_ = 0;
    const Limits& limits_;
};

std::uint8_t U8(std::byte b) { return std::to_integer<std::uint8_t>(b); }

void PutPixel(std::vector<std::uint8_t>& rgba, std::size_t pixel, std::uint32_t channel, std::uint32_t depth, std::uint8_t value) {
    auto* p = rgba.data() + pixel * 4;
    if (depth <= 2) {
        if (channel == 1) p[3] = value;
        else p[0] = p[1] = p[2] = value;
    } else {
        p[channel] = value;
    }
}
// value * 255 / maxval rounded to nearest, halves up.
std::uint8_t Scale(std::uint32_t value, std::uint32_t maxval) {
    return static_cast<std::uint8_t>((value * 255u + maxval / 2) / maxval);
}

// Plain raster: '#' comments are skipped here too, as Netpbm's own readers do.
Error ReadPlain(Bytes source, Header& h, std::vector<std::uint8_t>& rgba, std::uint64_t& trailing) {
    std::size_t at = h.raster;
    const auto peek = [&] { return static_cast<char>(source[at]); };
    const auto skip = [&] {
        while (at < source.size()) {
            if (peek() == '#') {
                ++h.comments;
                while (at < source.size() && !LineEnd(peek())) ++at;
            } else if (Space(peek())) {
                ++at;
            } else {
                return true;
            }
        }
        return false;
    };
    const std::size_t pixels = rgba.size() / 4;
    for (std::size_t pixel = 0; pixel < pixels; ++pixel)
        for (std::uint32_t channel = 0; channel < h.depth; ++channel) {
            if (!skip()) return Error::truncated;
            if (h.kind == '1') {
                const char c = peek();
                if (c != '0' && c != '1') return Error::invalid_sample;
                PutPixel(rgba, pixel, 0, 1, c == '1' ? 0 : 255);
                ++at;
                continue;
            }
            if (!Digit(peek())) return Error::invalid_sample;
            std::uint32_t value = 0;
            for (; at < source.size() && Digit(peek()); ++at)
                value = std::min<std::uint32_t>(value * 10 + static_cast<std::uint32_t>(peek() - '0'), 65536);
            if (at < source.size() && !Space(peek()) && peek() != '#') return Error::invalid_sample;
            if (value > h.maxval) return Error::invalid_sample;
            PutPixel(rgba, pixel, channel, h.depth, Scale(value, h.maxval));
        }
    trailing = skip() ? source.size() - at : 0;
    return Error::none;
}

Error ReadBinary(Bytes raster, const Header& h, std::vector<std::uint8_t>& rgba) {
    if (h.kind == '4') {
        const std::size_t stride = (std::size_t(h.width) + 7) / 8;
        for (std::size_t y = 0; y < h.height; ++y)
            for (std::size_t x = 0; x < h.width; ++x)
                PutPixel(rgba, y * h.width + x, 0, 1, (U8(raster[y * stride + x / 8]) >> (7 - x % 8)) & 1 ? 0 : 255);
        return Error::none;
    }
    const std::size_t pixels = rgba.size() / 4;
    std::size_t at = 0;
    for (std::size_t pixel = 0; pixel < pixels; ++pixel)
        for (std::uint32_t channel = 0; channel < h.depth; ++channel) {
            std::uint32_t value = U8(raster[at++]);
            if (h.maxval > 255) value = value << 8 | U8(raster[at++]);
            if (value > h.maxval) return Error::invalid_sample;
            PutPixel(rgba, pixel, channel, h.depth, Scale(value, h.maxval));
        }
    return Error::none;
}

void ReadFloats(Bytes raster, const Header& h, Transfer transfer, std::vector<std::uint8_t>& rgba, Details& details) {
    // limits[k] is the linear value of sRGB (k + 0.5) / 255: the level is the count of limits not above the value.
    std::array<double, 255> limits{};
    for (std::size_t k = 0; k < limits.size(); ++k) {
        const double v = (static_cast<double>(k) + 0.5) / 255;
        limits[k] = transfer == Transfer::linear ? v : v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
    }
    const bool little = h.scale < 0;
    std::size_t at = 0;
    for (std::size_t row = h.height; row-- > 0;) // bottom row first
        for (std::size_t x = 0; x < h.width; ++x)
            for (std::uint32_t channel = 0; channel < h.depth; ++channel, at += 4) {
                std::uint32_t bits = 0;
                for (std::size_t i = 0; i < 4; ++i) bits = bits << 8 | U8(raster[at + (little ? 3 - i : i)]);
                const double value = std::bit_cast<float>(bits);
                std::uint8_t level = 0;
                if (std::isnan(value)) {
                    ++details.notANumberSamples;
                } else {
                    if (value < 0 || value > 1) ++details.clampedSamples;
                    level = static_cast<std::uint8_t>(std::upper_bound(limits.begin(), limits.end(), value) - limits.begin());
                }
                PutPixel(rgba, row * h.width + x, channel, h.depth, level);
            }
}

// Walks the pictures that follow a binary one directly. Extents only; the samples are not read.
Error CountFrames(Bytes source, std::size_t at, const Limits& limits, Details& details) {
    while (at < source.size()) {
        const auto left = source.size() - at;
        const auto c = [&](std::size_t i) { return static_cast<char>(source[at + i]); };
        // The file ends within a next magic number.
        if (c(0) == 'P' && (left == 1 || (left == 2 && c(1) >= '4' && c(1) <= '7'))) return Error::truncated;
        if (left < 3 || c(0) != 'P' || c(1) < '4' || c(1) > '7' || (!Space(c(2)) && c(2) != '#')) break;
        Header next;
        const auto error = Reader(source, at, limits).header(next, false);
        // A picture beyond the limits is still a picture: never pass it off as stray trailing bytes.
        if (error == Error::truncated || error == Error::header_limit || error == Error::dimension_limit || error == Error::pixel_limit)
            return error;
        if (error != Error::none) break;
        const auto need = RasterBytes(next);
        if (need > source.size() - next.raster) return Error::truncated;
        if (details.frames >= limits.maximumFrames) return Error::frame_limit;
        ++details.frames;
        at = next.raster + static_cast<std::size_t>(need);
    }
    details.trailingBytes = source.size() - at;
    return Error::none;
}
DecodeResult Fail(Error error) {
    DecodeResult result;
    result.error = error;
    return result;
}
} // namespace

DecodeResult Decode(Bytes source, Format format, Transfer transfer, const Limits& limits) noexcept {
    try {
        if (source.size() > limits.maximumSourceBytes) return Fail(Error::source_limit);
        if (source.size() >= 3 && static_cast<char>(source[0]) == 'P') {
            const char kind = static_cast<char>(source[1]), next = static_cast<char>(source[2]);
            if (Space(next) || next == '#') {
                const bool pam = kind == '7', pfm = kind == 'f' || kind == 'F', classic = kind >= '1' && kind <= '6';
                if (pam && format != Format::pam) return Fail(Error::magic_is_pam);
                if (pfm && format != Format::pfm) return Fail(Error::magic_is_pfm);
                if (classic && (format == Format::pam || format == Format::pfm)) return Fail(Error::magic_is_pnm);
            }
        }
        Header h;
        if (const auto error = Reader(source, 0, limits).header(h, true); error != Error::none) return Fail(error);
        const std::uint64_t pixels = std::uint64_t(h.width) * h.height, have = source.size() - h.raster;
        // Fewest bytes the raster can take; settled before the pixels are allocated.
        std::uint64_t need = RasterBytes(h);
        if (h.kind == '1') need = pixels;
        else if (Plain(h.kind)) need = pixels * h.depth * 2 - 1;
        if (have < need) return Fail(Error::truncated);

        DecodeResult result;
        auto& details = result.details;
        auto& image = result.image;
        if (!Plain(h.kind) && h.kind != 'f' && h.kind != 'F') {
            if (const auto error = CountFrames(source, h.raster + static_cast<std::size_t>(need), limits, details); error != Error::none)
                return Fail(error);
        }
        image.width = h.width;
        image.height = h.height;
        image.frameCount = static_cast<std::uint32_t>(std::min<std::uint64_t>(details.frames, 0xffffffffu));
        image.rgba8.assign(static_cast<std::size_t>(pixels * 4), 255);
        if (Plain(h.kind)) {
            if (const auto error = ReadPlain(source, h, image.rgba8, details.trailingBytes); error != Error::none) return Fail(error);
        } else {
            const auto raster = source.subspan(h.raster, static_cast<std::size_t>(need));
            if (h.kind == 'f' || h.kind == 'F') {
                ReadFloats(raster, h, transfer, image.rgba8, details);
                details.trailingBytes = have - need;
                h.maxval = 0;
            } else if (const auto error = ReadBinary(raster, h, image.rgba8); error != Error::none) {
                return Fail(error);
            }
        }
        image.sourceBitsPerChannel = h.maxval == 0 ? 32 : h.maxval > 255 ? 16 : 8;
        details.magic = {'P', h.kind};
        details.tupleType = std::move(h.tupleType);
        details.tupleTypeAssumed = h.tupleTypeAssumed;
        details.maxval = h.maxval;
        details.scale = h.scale;
        details.comments = h.comments;
        details.delimiterInferred = h.delimiterInferred;
        return result;
    } catch (...) { // only allocation can throw
        return Fail(Error::pixel_limit);
    }
}

bool Sniff(Bytes bytes, Format format) noexcept {
    if (bytes.size() < 4 || static_cast<char>(bytes[0]) != 'P') return false;
    const auto at = [&](std::size_t i) { return static_cast<char>(bytes[i]); };
    const char kind = at(1);
    bool match = false;
    switch (format) {
        case Format::pbm: match = kind == '1' || kind == '4'; break;
        case Format::pgm: match = kind == '2' || kind == '5'; break;
        case Format::ppm: match = kind == '3' || kind == '6'; break;
        case Format::pam: return kind == '7' && LineEnd(at(2));
        case Format::pfm: match = kind == 'f' || kind == 'F'; break;
        case Format::pnm: break;
    }
    if (!match || (!Space(at(2)) && at(2) != '#')) return false;
    // A digit follows the white space and comments (looked for in the first 4 KiB only).
    const std::size_t end = std::min<std::size_t>(bytes.size(), 4096);
    bool comment = false;
    for (std::size_t i = 2; i < end; ++i) {
        if (comment) comment = !LineEnd(at(i));
        else if (at(i) == '#') comment = true;
        else if (!Space(at(i))) return Digit(at(i));
    }
    return comment;
}
} // namespace arken::fmt::pnm
