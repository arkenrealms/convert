#pragma once
#include "arken_fmt_shapefile_v1/shapefile.hpp"
#include <array>
#include <bit>
#include <string>
#include <string_view>
#include <vector>

namespace arken::fmt::shapefile::detail {
using Bytes = std::span<const std::byte>;
using models::Value;

// Internal control flow only: every public entry point turns it into a typed failure.
struct Problem {
    std::string code, message;
};
[[noreturn]] inline void Fail(std::string code, std::string message) { throw Problem{std::move(code), std::move(message)}; }

// Callers have checked the range.
inline std::uint8_t U8(Bytes b, std::uint64_t p) { return std::to_integer<std::uint8_t>(b[static_cast<std::size_t>(p)]); }
inline std::uint32_t Le16(Bytes b, std::uint64_t p) { return std::uint32_t(U8(b, p)) | std::uint32_t(U8(b, p + 1)) << 8; }
inline std::uint32_t Le32(Bytes b, std::uint64_t p) { return Le16(b, p) | Le16(b, p + 2) << 16; }
inline std::uint64_t Le64(Bytes b, std::uint64_t p) { return std::uint64_t(Le32(b, p)) | std::uint64_t(Le32(b, p + 4)) << 32; }
inline std::uint32_t Be32(Bytes b, std::uint64_t p) {
    return std::uint32_t(U8(b, p)) << 24 | std::uint32_t(U8(b, p + 1)) << 16 | std::uint32_t(U8(b, p + 2)) << 8 | U8(b, p + 3);
}
inline double LeDouble(Bytes b, std::uint64_t p) { return std::bit_cast<double>(Le64(b, p)); }
inline bool Range(Bytes b, std::uint64_t offset, std::uint64_t size) { return offset <= b.size() && size <= b.size() - offset; }
inline std::string_view Text(Bytes b) { return {reinterpret_cast<const char*>(b.data()), b.size()}; }

// Charged before the matching allocation.
class Budget {
public:
    explicit Budget(const Limits& limits) : nodes_(limits.maximumNodes), bytes_(limits.maximumModelBytes), steps_(limits.maximumAssemblySteps) {}
    void nodes(std::uint64_t count, std::uint64_t extraBytes = 0) {
        if (count > nodes_) Fail("item_limit", "The shapefile holds more values than this conversion admits.");
        nodes_ -= count;
        // count <= maximumNodes; compare by division so that no product overflows.
        if (count > bytes_ / sizeof(models::Member)) tooLarge();
        bytes_ -= count * sizeof(models::Member);
        bytes(extraBytes);
    }
    void bytes(std::uint64_t count) {
        if (count > bytes_) tooLarge();
        bytes_ -= count;
    }
    [[nodiscard]] std::uint64_t remainingNodes() const noexcept { return nodes_; }
    void steps(std::uint64_t count) {
        if (count > steps_) Fail("polygon_complexity_limit", "Assigning polygon holes to their outer rings needs more work than this conversion admits.");
        steps_ -= count;
    }

private:
    [[noreturn]] static void tooLarge() { Fail("model_limit", "The decoded shapefile is larger than this conversion admits."); }
    std::uint64_t nodes_, bytes_, steps_;
};

// ---- geometry.cpp
struct GeometryStats {
    std::uint64_t nullGeometries = 0, emptyGeometries = 0, positions = 0;
    std::uint64_t measures = 0, measuresNoData = 0;            // M values dropped: real ones, and "no data" ones
    std::uint64_t zDropped = 0;                                // geometries written without Z because one was not finite
    std::uint64_t emptyParts = 0, shortLines = 0;              // parts without points dropped, one-point lines kept
    std::uint64_t ringsClosed = 0, degenerateRings = 0;        // rings with a repeated first point, rings below four positions
    std::uint64_t holes = 0, orphanHoles = 0;                  // interior rings; those outside every outer ring
    std::uint64_t withoutOuterRing = 0;                        // polygons whose rings all wind counterclockwise
    std::uint64_t reversedWinding = 0;                         // polygons stored with every ring wound the wrong way
    std::uint64_t ringsReversed = 0;                           // by Winding::rfc7946
    std::uint64_t paddedRecords = 0, otherTypes = 0;           // records with unused bytes, records not of the file's type
    std::uint64_t trailingBytes = 0;                           // after the last record of the main file
    std::uint64_t recordsAfterEnd = 0;                         // whole records past the declared length, not read
    std::uint64_t gapBytes = 0, misnumbered = 0;               // stale bytes between records; records numbered out of order
    std::uint64_t strayPoints = 0;                             // points of a line or polygon that belong to no part, dropped
    bool hasZ = false;
};
struct RecordSpan {
    std::uint64_t offset = 0, length = 0; // record content (after its 8-byte header); length 0 = no shape
};
struct MainFile {
    std::uint32_t shapeType = 0;
    double box[4] = {0, 0, 0, 0};
    std::vector<RecordSpan> records;
    bool usedIndex = false;             // records located through the .shx
    std::string_view indexProblem;      // why a present .shx was not used
    std::uint64_t recordsOutsideIndex = 0;
};
[[nodiscard]] std::string_view ShapeTypeName(std::uint32_t) noexcept;
// Reads the header and locates the records, through the .shx when one is given and usable.
[[nodiscard]] MainFile OpenMainFile(Bytes shp, std::optional<Bytes> shx, const Budget&, GeometryStats&);
// Null value for a null shape, otherwise {"type", "coordinates"}. The nodes are charged here.
[[nodiscard]] Value ReadGeometry(Bytes shp, const RecordSpan&, std::uint32_t fileType, Winding, Budget&, GeometryStats&);

// ---- encoding.cpp
struct CodePage {
    Encoding encoding = Encoding::automatic; // automatic = known name without a table here
    std::string name;
};
[[nodiscard]] bool ValidUtf8(std::string_view) noexcept;
// .cpg contents; empty name when they are not the name of a code page.
[[nodiscard]] CodePage CodePageFromCpg(std::string_view);
// dBASE language driver id; empty name for 0 and unknown ids.
[[nodiscard]] CodePage CodePageFromDriver(std::uint8_t);
[[nodiscard]] std::string_view EncodingName(Encoding) noexcept;
struct TextStats {
    std::uint64_t cutCharacters = 0;       // a UTF-8 sequence cut by the end of its field, removed
    std::uint64_t undefinedCharacters = 0; // bytes the code page leaves undefined, kept as C1 controls
};
// What a text says about being UTF-8. `cut`: valid up to a sequence interrupted by the end of
// a field the text fills completely.
enum class Utf8Evidence { ascii, valid, cut, invalid };
[[nodiscard]] Utf8Evidence TestUtf8(std::string_view, bool fullWidth) noexcept;
// UTF-8 text, or a failure when the bytes are not valid in the encoding. `mayBeCut`: the text
// fills its fixed-width field, so an interrupted last character is removed and counted.
[[nodiscard]] std::string DecodeText(std::string_view, Encoding, bool mayBeCut, TextStats&);

// ---- dbf.cpp
struct DbfStats {
    std::uint64_t deleted = 0, invalidNumbers = 0, invalidLogicals = 0, invalidDates = 0, roundedIntegers = 0;
    std::uint64_t overflowed = 0;       // numbers a writer replaced by asterisks
    std::uint64_t unknownFlags = 0;     // record markers other than ' ' and '*'
    TextStats text;
};
struct DbfField {
    std::string name;
    char type = 0;
    std::uint32_t offset = 0, width = 0, decimals = 0;
};
class Dbf {
public:
    Dbf(Bytes bytes, const std::optional<CodePage>& cpg, Encoding chosen, const Budget&);
    [[nodiscard]] std::uint64_t rows() const noexcept { return rows_; }
    [[nodiscard]] const std::vector<DbfField>& fields() const noexcept { return fields_; }
    [[nodiscard]] Value row(std::uint64_t index, Budget&, DbfStats&) const; // null for a deleted record
    [[nodiscard]] const std::string& encodingName() const noexcept { return encodingName_; }
    [[nodiscard]] std::string_view encodingSource() const noexcept { return encodingSource_; }
    [[nodiscard]] std::uint64_t renamedFields() const noexcept { return renamed_; }
    [[nodiscard]] std::uint64_t paddingPerRecord() const noexcept { return padding_; }
    [[nodiscard]] std::uint64_t bytesAfterRows() const noexcept { return bytesAfterRows_; }

private:
    void chooseEncoding(const std::optional<CodePage>& cpg, Encoding chosen, std::uint8_t driver);
    // Counts of each Utf8Evidence over the field names and the text fields.
    [[nodiscard]] std::array<std::uint64_t, 4> utf8Evidence() const;
    Bytes bytes_;
    std::uint64_t rows_ = 0, first_ = 0;
    std::uint32_t recordLength_ = 0;
    std::vector<DbfField> fields_;
    std::vector<std::string> rawNames_;
    Encoding encoding_ = Encoding::utf8;
    std::string encodingName_;
    std::string_view encodingSource_;
    std::uint64_t renamed_ = 0, padding_ = 0, bytesAfterRows_ = 0;
};

// ---- zip.cpp / inflate.cpp
enum class InflateStatus { ok, corrupt, overflow };
[[nodiscard]] InflateStatus InflateRaw(Bytes, std::size_t expected, std::vector<std::byte>& output);
struct ZipEntry {
    std::string name; // UTF-8
    std::string_view rawName;
    std::uint32_t flags = 0, method = 0, crc = 0;
    std::uint64_t compressed = 0, expanded = 0, localOffset = 0;
    bool badExtra = false;
};
class Zip {
public:
    Zip(Bytes, const Limits&);
    [[nodiscard]] const std::vector<ZipEntry>& entries() const noexcept { return entries_; }
    // Verified contents (sizes and CRC-32), charged against the expansion budget.
    [[nodiscard]] std::vector<std::byte> read(const ZipEntry&);

private:
    Bytes bytes_;
    std::uint64_t directory_ = 0, expansion_ = 0;
    std::vector<ZipEntry> entries_;
};
} // namespace arken::fmt::shapefile::detail
