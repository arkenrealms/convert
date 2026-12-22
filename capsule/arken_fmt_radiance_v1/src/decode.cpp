#include "arken_fmt_radiance_v1/radiance.hpp"
#include "arken_format_contract_v1/number_text.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <new>

namespace arken::fmt::radiance {
namespace {
using Bytes = std::span<const std::byte>;
using Pixel = std::array<std::uint8_t, 4>;
constexpr std::uint32_t minimumRleWidth = 8, maximumRleWidth = 0x7fff;

std::uint8_t At(Bytes bytes, std::size_t at) { return std::to_integer<std::uint8_t>(bytes[at]); }
bool Space(char c) { return c == ' ' || c == '\t' || c == '\r'; }
std::string_view Trim(std::string_view text) {
    while (!text.empty() && Space(text.front())) text.remove_prefix(1);
    while (!text.empty() && Space(text.back())) text.remove_suffix(1);
    return text;
}
std::string_view Token(std::string_view& text) {
    text = Trim(text);
    std::size_t end = 0;
    while (end < text.size() && !Space(text[end])) ++end;
    const auto token = text.substr(0, end);
    text.remove_prefix(end);
    return token;
}
bool Number(std::string_view token, double& out) {
    if (token.starts_with('+')) token.remove_prefix(1);
    double value = 0;
    const auto result = number_text::FromChars(token.data(), token.data() + token.size(), value);
    if (result.ec != std::errc{} || result.ptr != token.data() + token.size() || !std::isfinite(value)) return false;
    out = value;
    return true;
}
// One positive number. Repeated lines multiply when `accumulate` is set, as Radiance defines.
bool Positive(std::string_view text, std::optional<double>& out, bool accumulate) {
    double value = 0;
    if (!Number(Token(text), value) || !Trim(text).empty() || value <= 0) return false;
    if (accumulate && out) value *= *out;
    if (!std::isfinite(value) || value <= 0) return false;
    out = value;
    return true;
}
bool Primaries(std::string_view text, std::optional<std::array<double, 8>>& out) {
    std::array<double, 8> values{};
    for (auto& value : values)
        if (!Number(Token(text), value)) return false;
    if (!Trim(text).empty()) return false;
    out = values;
    return true;
}

class Reader {
public:
    Reader(Bytes source, const DecodeOptions& options, const Limits& limits) : source_(source), options_(options), limits_(limits) {}
    DecodeResult run() {
        const auto error = decode();
        if (error == Error::none) return std::move(result_);
        DecodeResult failed;
        failed.error = error;
        return failed;
    }

private:
    Error decode() {
        if (source_.size() > limits_.maximumSourceBytes) return Error::source_limit;
        if (options_.exposureMilliStops > maximumMilliStops || options_.exposureMilliStops < -maximumMilliStops) return Error::invalid_options;
        if (const auto error = header(); error != Error::none) return error;
        if (const auto error = resolution(); error != Error::none)
            return result_.details.signatureMissing && result_.details.formatAssumed ? Error::wrong_magic : error;
        const std::uint64_t pixels = std::uint64_t{length_} * scanlines_;
        if (length_ > limits_.maximumDimension || scanlines_ > limits_.maximumDimension) return Error::dimension_limit;
        if (pixels > limits_.maximumPixels) return Error::pixel_limit;
        // Every encoding spends at least one pixel per scanline, so a tiny file cannot
        // make the decoder allocate for scanlines it cannot hold.
        if ((source_.size() - at_) / 4 < scanlines_) return Error::truncated;
        auto& image = result_.image;
        image.width = columnMajor_ ? scanlines_ : length_;
        image.height = columnMajor_ ? length_ : scanlines_;
        std::vector<Pixel> scanline(length_);
        image.rgba8.resize(static_cast<std::size_t>(pixels * 4));
        gain_ = std::exp2(options_.exposureMilliStops / 1000.0);
        for (std::uint32_t row = 0; row < scanlines_; ++row) {
            if (const auto error = read(scanline); error != Error::none) return error;
            for (std::uint32_t column = 0; column < length_; ++column) {
                const std::uint32_t major = majorReversed_ ? scanlines_ - 1 - row : row;
                const std::uint32_t minor = minorReversed_ ? length_ - 1 - column : column;
                const std::size_t x = columnMajor_ ? major : minor, y = columnMajor_ ? minor : major;
                render(scanline[column], &image.rgba8[(y * image.width + x) * 4]);
            }
        }
        result_.details.trailingBytes = source_.size() - at_;
        return Error::none;
    }

    // Next line without its newline. `end` is the first byte that may not be read.
    Error line(std::size_t end, std::string_view& out) {
        const auto* text = reinterpret_cast<const char*>(source_.data());
        const std::size_t stop = std::min(end, source_.size());
        for (std::size_t i = at_; i < stop; ++i) {
            if (text[i] == '\0') return Error::invalid_header;
            if (text[i] != '\n') continue;
            out = std::string_view(text + at_, i - at_);
            at_ = i + 1;
            return Error::none;
        }
        return stop < source_.size() ? Error::header_limit : Error::truncated;
    }

    // Radiance takes any program output as header text. A file whose first line is not one of
    // the two signatures (Radiance before 1992, other writers) is recognised by a FORMAT line or,
    // without one, by the resolution string after the blank line, as Radiance itself does.
    Error header() {
        auto& details = result_.details;
        std::string_view text;
        std::optional<bool> xyze;
        const auto* begin = reinterpret_cast<const char*>(source_.data());
        const std::string_view start(begin, std::min<std::size_t>(source_.size(), 10));
        const bool prefix = std::string_view("#?RADIANCE").starts_with(start) || std::string_view("#?RGBE").starts_with(start.substr(0, 6));
        bool signature = false, first = true;
        for (;;) {
            if (const auto error = line(limits_.maximumHeaderBytes, text); error != Error::none)
                return signature || xyze || (first && prefix) ? error : Error::wrong_magic;
            if (first) {
                first = false;
                const auto name = Trim(text);
                signature = name == "#?RADIANCE" || name == "#?RGBE";
                if (signature) continue;
            }
            if (text.empty() || text == "\r") break; // a line of spaces is a comment, not the end
            if (text.starts_with("FORMAT=")) {
                const auto format = Trim(text.substr(7));
                const bool isXyze = format == "32-bit_rle_xyze";
                if (!isXyze && format != "32-bit_rle_rgbe") return signature ? Error::unsupported_variant : Error::wrong_magic;
                if (xyze && *xyze != isXyze) return Error::invalid_header;
                xyze = isXyze;
            } else if (text.starts_with("EXPOSURE=")) {
                if (!Positive(text.substr(9), details.exposure, true)) ++details.malformedLines;
            } else if (text.starts_with("GAMMA=")) {
                if (!Positive(text.substr(6), details.gamma, false)) ++details.malformedLines;
            } else if (text.starts_with("PIXASPECT=")) {
                if (!Positive(text.substr(10), details.pixelAspect, true)) ++details.malformedLines;
            } else if (text.starts_with("PRIMARIES=")) {
                if (!Primaries(text.substr(10), details.primaries)) ++details.malformedLines;
            } else if (variable(text)) ++details.otherVariables;
            else ++details.comments;
        }
        details.signatureMissing = !signature;
        details.formatAssumed = !xyze;
        details.xyze = xyze.value_or(false);
        return Error::none;
    }
    // NAME=value at the start of a line. Command lines and indented (nested) headers are comments.
    static bool variable(std::string_view text) {
        std::size_t i = 0;
        while (i < text.size() && ((text[i] >= 'A' && text[i] <= 'Z') || text[i] == '_' || (i && text[i] >= '0' && text[i] <= '9'))) ++i;
        return i > 0 && i < text.size() && text[i] == '=';
    }

    static bool axis(std::string_view token, bool& vertical, bool& positive) {
        if (token.size() != 2 || (token[0] != '-' && token[0] != '+') || (token[1] != 'X' && token[1] != 'Y')) return false;
        positive = token[0] == '+';
        vertical = token[1] == 'Y';
        return true;
    }
    static Error extent(std::string_view token, std::uint32_t& out) {
        const auto result = std::from_chars(token.data(), token.data() + token.size(), out);
        if (token.empty() || result.ptr != token.data() + token.size()) return Error::invalid_resolution;
        if (result.ec == std::errc::result_out_of_range) return Error::dimension_limit;
        return result.ec == std::errc{} && out > 0 ? Error::none : Error::invalid_resolution;
    }
    // "-Y 480 +X 640": scanlines run along the second axis and follow the first one. X grows to
    // the right and Y grows upwards, so -Y is top to bottom.
    Error resolution() {
        std::string_view text;
        if (const auto error = line(at_ + 256, text); error != Error::none)
            return error == Error::truncated ? error : Error::invalid_resolution;
        bool firstVertical = false, firstPositive = false, secondVertical = false, secondPositive = false;
        const auto first = Token(text), firstExtent = Token(text), second = Token(text), secondExtent = Token(text);
        if (!axis(first, firstVertical, firstPositive) || !axis(second, secondVertical, secondPositive)
            || firstVertical == secondVertical || !Trim(text).empty()) return Error::invalid_resolution;
        if (const auto error = extent(firstExtent, scanlines_); error != Error::none) return error;
        if (const auto error = extent(secondExtent, length_); error != Error::none) return error;
        columnMajor_ = !firstVertical;
        majorReversed_ = firstVertical ? firstPositive : !firstPositive;
        minorReversed_ = secondVertical ? secondPositive : !secondPositive;
        result_.details.orientation = std::string(first) + " " + std::string(second);
        return Error::none;
    }

    Error read(std::vector<Pixel>& scanline) {
        if (source_.size() - at_ < 4) return Error::truncated;
        if (length_ >= minimumRleWidth && length_ <= maximumRleWidth && At(source_, at_) == 2 && At(source_, at_ + 1) == 2
            && At(source_, at_ + 2) < 128) return readRle(scanline);
        // Flat pixels; a pixel with mantissas 1,1,1 repeats the previous one, consecutive repeat
        // pixels supplying successively higher bytes of the count.
        std::size_t filled = 0;
        unsigned shift = 0;
        bool runs = false;
        while (filled < scanline.size()) {
            if (source_.size() - at_ < 4) return Error::truncated;
            const Pixel pixel{At(source_, at_), At(source_, at_ + 1), At(source_, at_ + 2), At(source_, at_ + 3)};
            at_ += 4;
            if (pixel[0] != 1 || pixel[1] != 1 || pixel[2] != 1) {
                scanline[filled++] = pixel;
                shift = 0;
                continue;
            }
            if (!filled || shift > 24) return Error::corrupt_scanline;
            const std::uint64_t count = std::uint64_t{pixel[3]} << shift;
            if (count > scanline.size() - filled) return Error::corrupt_scanline;
            std::fill_n(scanline.begin() + static_cast<std::ptrdiff_t>(filled), count, Pixel(scanline[filled - 1]));
            filled += static_cast<std::size_t>(count);
            shift += 8;
            runs = true;
        }
        ++(runs ? result_.details.oldRleScanlines : result_.details.flatScanlines);
        return Error::none;
    }
    Error readRle(std::vector<Pixel>& scanline) {
        if ((std::uint32_t{At(source_, at_ + 2)} << 8 | At(source_, at_ + 3)) != length_) return Error::corrupt_scanline;
        at_ += 4;
        for (std::size_t component = 0; component < 4; ++component)
            for (std::size_t filled = 0; filled < scanline.size();) {
                if (source_.size() - at_ < 2) return Error::truncated;
                std::size_t count = At(source_, at_++);
                const bool run = count > 128;
                if (run) count -= 128;
                if (!count || count > scanline.size() - filled) return Error::corrupt_scanline;
                if (source_.size() - at_ < (run ? 1 : count)) return Error::truncated;
                for (std::size_t i = 0; i < count; ++i) scanline[filled++][component] = At(source_, run ? at_ : at_ + i);
                at_ += run ? 1 : count;
            }
        ++result_.details.rleScanlines;
        return Error::none;
    }

    static std::uint8_t encoded(double linear) {
        if (!(linear > 0)) return 0;
        if (linear >= 1) return 255;
        const double value = linear <= 0.0031308 ? linear * 12.92 : 1.055 * std::pow(linear, 1 / 2.4) - 0.055;
        return static_cast<std::uint8_t>(value * 255 + 0.5);
    }
    void render(const Pixel& pixel, std::uint8_t* out) {
        auto& details = result_.details;
        std::array<double, 3> c{};
        if (pixel[3])
            for (std::size_t i = 0; i < 3; ++i) c[i] = std::ldexp(static_cast<double>(pixel[i]), int{pixel[3]} - 136);
        double luminance = 0;
        if (details.xyze) {
            luminance = c[1];
            c = {3.2404542 * c[0] - 1.5371385 * c[1] - 0.4985314 * c[2],
                -0.9692660 * c[0] + 1.8760108 * c[1] + 0.0415560 * c[2],
                0.0556434 * c[0] - 0.2040259 * c[1] + 1.0572252 * c[2]};
        } else luminance = 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2];
        details.maximumLuminance = std::max(details.maximumLuminance, luminance);
        const double scale = options_.tonemap == Tonemap::reinhard ? gain_ / (1 + luminance * gain_) : gain_;
        bool clipped = false, outside = false;
        for (std::size_t i = 0; i < 3; ++i) {
            const double value = c[i] * scale;
            clipped = clipped || value > 1 + 1e-6; // the XYZ matrix is rounded to seven decimals
            outside = outside || value < -1e-6;
            out[i] = encoded(value);
        }
        out[3] = 255;
        details.clippedPixels += clipped;
        details.outOfGamutPixels += outside;
    }

    Bytes source_;
    const DecodeOptions& options_;
    const Limits& limits_;
    DecodeResult result_;
    std::size_t at_ = 0;
    std::uint32_t scanlines_ = 0, length_ = 0;
    bool columnMajor_ = false, majorReversed_ = false, minorReversed_ = false;
    double gain_ = 1;
};
DecodeResult Fail(Error error) {
    DecodeResult result;
    result.error = error;
    return result;
}
}

DecodeResult Decode(Bytes source, const DecodeOptions& options, const Limits& limits) noexcept {
    try { return Reader(source, options, limits).run(); }
    catch (const std::bad_alloc&) { return Fail(Error::allocation_failed); }
}
} // namespace arken::fmt::radiance
