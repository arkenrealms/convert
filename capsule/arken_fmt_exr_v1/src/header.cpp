#include "internal.hpp"
#include <algorithm>
#include <bit>
#include <cmath>

namespace arken::fmt::exr::detail {
[[noreturn]] void Reject(Error error, std::string message) { throw Rejection{error, std::move(message)}; }

std::string CompressionName(std::uint32_t value) {
    static constexpr std::string_view names[] = {"NONE", "RLE", "ZIPS", "ZIP", "PIZ", "PXR24", "B44", "B44A",
        "DWAA", "DWAB", "HTJ2K256", "HTJ2K32"};
    if (value < std::size(names)) return std::string(names[value]);
    return "number " + std::to_string(value);
}
std::uint32_t LinesPerChunk(std::uint32_t compression) noexcept {
    switch (compression) {
        case 3: case 5: return 16;
        case 4: case 6: case 7: return 32;
        default: return 1;
    }
}
std::int64_t SampleCount(std::int32_t s, std::int64_t first, std::int64_t last) noexcept {
    if (last < first) return 0;
    if (s == 1) return last - first + 1;
    const auto floorDiv = [](std::int64_t a, std::int64_t b) { return a >= 0 ? a / b : -((-a + b - 1) / b); };
    return floorDiv(last, s) - floorDiv(first - 1, s);
}
std::uint64_t ChunkBytes(const Part& part, const Rect& rect) noexcept {
    std::uint64_t total = 0;
    for (const auto& channel : part.channels)
        total += std::uint64_t(SampleCount(channel.xSampling, rect.x, rect.x + rect.width - 1))
            * std::uint64_t(SampleCount(channel.ySampling, rect.y, rect.y + rect.height - 1)) * SampleBytes(channel.type);
    return total;
}

namespace {
class Reader {
public:
    explicit Reader(Raw bytes) : bytes_(bytes) {}
    [[nodiscard]] std::size_t position() const noexcept { return at_; }
    [[nodiscard]] std::size_t remaining() const noexcept { return bytes_.size() - at_; }
    [[nodiscard]] Raw take(std::size_t count) {
        if (count > remaining()) Reject(error_, message_);
        const auto result = bytes_.subspan(at_, count);
        at_ += count;
        return result;
    }
    [[nodiscard]] std::uint8_t u8() { return take(1)[0]; }
    [[nodiscard]] std::uint32_t u32() {
        const auto b = take(4);
        return std::uint32_t(b[0]) | (std::uint32_t(b[1]) << 8) | (std::uint32_t(b[2]) << 16) | (std::uint32_t(b[3]) << 24);
    }
    [[nodiscard]] std::int32_t i32() { return static_cast<std::int32_t>(u32()); }
    [[nodiscard]] float f32() { return std::bit_cast<float>(u32()); }
    // NUL-terminated, at most 255 characters.
    [[nodiscard]] std::string name() {
        std::string result;
        for (;;) {
            const auto c = u8();
            if (c == 0) return result;
            if (result.size() == 255) Reject(Error::invalid_header, "The EXR header holds a name longer than 255 characters.");
            result.push_back(static_cast<char>(c));
        }
    }
    void onOverrun(Error error, const char* message) {
        error_ = error;
        message_ = message;
    }

private:
    Raw bytes_;
    std::size_t at_ = 0;
    Error error_ = Error::truncated;
    const char* message_ = "The EXR file is truncated inside its header.";
};
[[noreturn]] void Invalid(const char* what) { Reject(Error::invalid_header, std::string("The EXR header is invalid: ") + what + "."); }

void ParseChannels(Raw value, const Limits& limits, Part& part) {
    Reader reader(value);
    reader.onOverrun(Error::invalid_header, "The EXR header is invalid: the channel list is cut short.");
    for (;;) {
        Channel channel;
        channel.name = reader.name();
        if (channel.name.empty()) break;
        if (part.channels.size() == limits.maximumChannels) Reject(Error::header_limit, "The EXR file has more channels than this conversion admits.");
        const auto type = reader.u32();
        if (type > 2) Invalid("a channel has an unknown pixel type");
        channel.type = static_cast<PixelType>(type);
        channel.perceptual = reader.u8() != 0;
        (void)reader.take(3);
        channel.xSampling = reader.i32();
        channel.ySampling = reader.i32();
        if (channel.xSampling < 1 || channel.ySampling < 1) Invalid("a channel has a sampling factor below 1");
        // Pixel data follow the list order, which the format fixes as sorted.
        if (!part.channels.empty() && channel.name <= part.channels.back().name) Invalid("the channel list is not sorted or repeats a name");
        part.channels.push_back(std::move(channel));
    }
    if (reader.remaining()) Invalid("the channel list has trailing bytes");
    if (part.channels.empty()) Invalid("the channel list is empty");
}
Window ParseWindow(Reader& reader) {
    Window window;
    window.xMin = reader.i32();
    window.yMin = reader.i32();
    window.xMax = reader.i32();
    window.yMax = reader.i32();
    return window;
}
// False when the header list ends (an empty attribute name straight away).
bool ParseHeader(Reader& reader, const Limits& limits, bool multipart, bool tiledFlag, bool deepFlag, Part& part) {
    enum : std::uint32_t { channels = 1, compression = 2, data = 4, display = 8, tiles = 16, type = 32, chunks = 64,
        lineOrder = 128, aspect = 256, chroma = 512, name = 1024 };
    std::uint32_t seen = 0, chunkCount = 0;
    std::string typeText;
    for (std::uint32_t count = 0;; ++count) {
        const auto attribute = reader.name();
        if (attribute.empty()) {
            if (count == 0) return false;
            break;
        }
        if (count == limits.maximumAttributes) Reject(Error::header_limit, "The EXR header has more attributes than this conversion admits.");
        const auto kind = reader.name();
        const auto size = reader.i32();
        if (kind.empty() || size < 0) Invalid("an attribute has no type or a negative size");
        const auto value = reader.take(static_cast<std::size_t>(size));
        const auto once = [&](std::uint32_t bit, std::string_view expected, std::int64_t bytes) {
            if (seen & bit) Invalid("a required attribute is repeated");
            if (kind != expected || (bytes >= 0 && size != bytes)) Invalid("a required attribute has the wrong type or size");
            seen |= bit;
        };
        Reader field(value);
        if (attribute == "channels") {
            once(channels, "chlist", -1);
            ParseChannels(value, limits, part);
        } else if (attribute == "compression") {
            once(compression, "compression", 1);
            part.compression = field.u8();
        } else if (attribute == "dataWindow") {
            once(data, "box2i", 16);
            part.data = ParseWindow(field);
        } else if (attribute == "displayWindow") {
            once(display, "box2i", 16);
            part.display = ParseWindow(field);
        } else if (attribute == "lineOrder") {
            once(lineOrder, "lineOrder", 1);
            if (field.u8() > 2) Invalid("the line order is unknown");
        } else if (attribute == "pixelAspectRatio") {
            once(aspect, "float", 4);
            part.pixelAspectRatio = field.f32();
        } else if (attribute == "chromaticities") {
            once(chroma, "chromaticities", 32);
            for (auto& number : part.chromaticities) number = field.f32();
        } else if (attribute == "tiles") {
            once(tiles, "tiledesc", 9);
            part.tileWidth = field.u32();
            part.tileHeight = field.u32();
            const auto mode = field.u8();
            part.levelMode = mode & 15;
            part.roundingMode = mode >> 4;
        } else if (attribute == "type" && kind == "string") {
            once(type, "string", -1);
            typeText.assign(value.begin(), value.end());
        } else if (attribute == "name" && kind == "string") {
            once(name, "string", -1);
            if (value.size() > 255) Invalid("the part name is longer than 255 characters");
            part.name.assign(value.begin(), value.end());
        } else if (attribute == "chunkCount" && kind == "int") {
            once(chunks, "int", 4);
            chunkCount = field.u32();
        } else if (attribute != "screenWindowCenter" && attribute != "screenWindowWidth" && attribute != "version") {
            ++part.attributesDropped;
        }
    }
    constexpr std::uint32_t required = channels | compression | data | display;
    if ((seen & required) != required) Invalid("a required attribute is missing");
    if (typeText.empty()) {
        if (multipart) Invalid("a part has no type");
        part.tiled = tiledFlag;
        part.deep = deepFlag;
    } else if (typeText == "scanlineimage") part.tiled = !multipart && tiledFlag; // the version flag rules in single-part files
    else if (typeText == "tiledimage") part.tiled = true;
    else if (typeText == "deepscanline") part.deep = true;
    else if (typeText == "deeptile") part.deep = part.tiled = true;
    else Invalid("a part has an unknown type");
    if (deepFlag && !multipart) part.deep = true;

    if (part.data.xMax < part.data.xMin || part.data.yMax < part.data.yMin) Invalid("the data window is empty");
    if (part.deep) {
        // Never decoded; only the extent of its offset table matters, and only between other parts.
        if (multipart && !(seen & chunks)) Invalid("a part has no chunk count");
        part.offsetCount = chunkCount;
        return true;
    }
    if (part.tiled) {
        if (!(seen & tiles)) Invalid("a tiled image has no tile description");
        if (part.tileWidth == 0 || part.tileHeight == 0 || part.tileWidth > 0x7fffffffu || part.tileHeight > 0x7fffffffu) Invalid("the tile size is zero or absurd");
        if (part.levelMode > 2 || part.roundingMode > 1) Invalid("the tile level mode is unknown");
    }
    for (const auto& channel : part.channels) {
        if (channel.xSampling == 1 && channel.ySampling == 1) continue;
        if (part.tiled) Invalid("a tiled image has subsampled channels");
        if (part.data.xMin % channel.xSampling || part.data.width() % channel.xSampling || part.data.yMin % channel.ySampling
            || part.data.height() % channel.ySampling)
            Invalid("the data window is not a multiple of a channel's sampling factors");
    }
    if (part.compression > 7) {
        // Never decoded: only the extent of its offset table matters, and only between other parts.
        if (multipart && !(seen & chunks)) Invalid("a part has no chunk count");
        part.offsetCount = chunkCount;
        return true;
    }
    const auto width = static_cast<std::uint64_t>(part.data.width()), height = static_cast<std::uint64_t>(part.data.height());
    if (!part.tiled) {
        const std::uint64_t lines = LinesPerChunk(part.compression);
        part.offsetCount = (height + lines - 1) / lines;
    } else {
        const auto levelCount = [&](std::uint64_t size) {
            std::uint32_t count = 1;
            for (; size > 1; ++count) size = part.roundingMode ? (size + 1) / 2 : size / 2;
            return count;
        };
        const auto tilesAt = [&](std::uint64_t size, std::uint32_t level, std::uint64_t tile) {
            const std::uint64_t scale = std::uint64_t(1) << level;
            const auto reduced = std::max<std::uint64_t>(1, part.roundingMode ? (size + scale - 1) / scale : size / scale);
            return (reduced + tile - 1) / tile;
        };
        if (part.levelMode < 2) {
            part.levels = part.levelMode == 0 ? 1 : levelCount(std::max(width, height));
            // Each factor is below 2^32 and halves per level, so the sums stay below 2^64.
            for (std::uint32_t level = 0; level < part.levels; ++level) {
                const auto across = tilesAt(width, level, part.tileWidth), down = tilesAt(height, level, part.tileHeight);
                if (across * down > (std::uint64_t(1) << 40)) Reject(Error::truncated, "The EXR file is truncated: it cannot hold its tile offset table.");
                part.offsetCount += across * down;
            }
        } else {
            const auto acrossLevels = levelCount(width), downLevels = levelCount(height);
            part.levels = acrossLevels * downLevels;
            std::uint64_t across = 0, down = 0;
            for (std::uint32_t level = 0; level < acrossLevels; ++level) across += tilesAt(width, level, part.tileWidth);
            for (std::uint32_t level = 0; level < downLevels; ++level) down += tilesAt(height, level, part.tileHeight);
            if (across > (std::uint64_t(1) << 40) / down) Reject(Error::truncated, "The EXR file is truncated: it cannot hold its tile offset table.");
            part.offsetCount = across * down;
        }
    }
    if ((seen & chunks) && chunkCount != part.offsetCount) Invalid("the chunk count disagrees with the windows");
    return true;
}
}

File ParseFile(Raw bytes, const Limits& limits) {
    Reader reader(bytes);
    if (reader.u32() != 20000630u) Reject(Error::wrong_magic, "The file is not an OpenEXR image.");
    const auto version = reader.u32();
    if ((version & 0xff) != 2) Reject(Error::unsupported_version, "Only version 2 OpenEXR files are supported.");
    if (version & ~0x1effu) Reject(Error::unsupported_version, "The OpenEXR file uses unknown version flags.");
    const bool tiled = version & 0x200, deep = version & 0x800;
    File file;
    file.multipart = version & 0x1000;
    if (tiled && (deep || file.multipart)) Invalid("the version flags contradict each other");
    if (!file.multipart) {
        Part part;
        if (!ParseHeader(reader, limits, false, tiled, deep, part)) Invalid("it has no attributes");
        file.parts.push_back(std::move(part));
    } else {
        for (;;) {
            Part part;
            if (!ParseHeader(reader, limits, true, false, deep, part)) break;
            if (file.parts.size() == limits.maximumParts) Reject(Error::header_limit, "The EXR file has more parts than this conversion admits.");
            file.parts.push_back(std::move(part));
        }
        if (file.parts.empty()) Invalid("a multipart file has no parts");
    }
    std::uint64_t at = reader.position();
    for (auto& part : file.parts) {
        part.offsetTable = at;
        // Written without a multiplication that could wrap; the table must fit in the file.
        if (part.offsetCount > (bytes.size() - at) / 8) {
            if (!file.multipart && (part.deep || part.compression > 7)) continue;
            Reject(Error::truncated, "The EXR file is truncated inside its offset table.");
        }
        at += part.offsetCount * 8;
    }
    file.dataStart = at;
    return file;
}
} // namespace arken::fmt::exr::detail
