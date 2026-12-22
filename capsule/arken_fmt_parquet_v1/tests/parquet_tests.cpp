#include "arken_fmt_parquet_v1/parquet.hpp"
#include <cstdio>
#include <cstring>
#include <functional>
#include <stdexcept>
#include <string>

// Self-contained checks: a small Parquet writer below builds every structure byte by byte, so
// rejections and boundaries need no other software. oracle_tests.cpp compares with pyarrow.
namespace {
namespace parquet = arken::fmt::parquet;
namespace registry = arken::file_conversion::v1::registry;
using parquet::CellKind;
using parquet::Error;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}

// ---- Thrift compact writer
std::string Varint(std::uint64_t v) {
    std::string out;
    for (; v >= 128; v >>= 7) out += static_cast<char>(v | 128);
    return out + static_cast<char>(v);
}
std::uint64_t Zig(std::int64_t v) { return (static_cast<std::uint64_t>(v) << 1) ^ (v < 0 ? ~0ull : 0); }
struct Thrift {
    std::string bytes;
    int last = 0;
    Thrift& head(int id, int wire) {
        if (id > last && id - last < 16) bytes += static_cast<char>(((id - last) << 4) | wire);
        else bytes += static_cast<char>(wire) + Varint(Zig(id));
        last = id;
        return *this;
    }
    Thrift& i32(int id, std::int64_t v) { head(id, 5); bytes += Varint(Zig(v)); return *this; }
    Thrift& i64(int id, std::int64_t v) { head(id, 6); bytes += Varint(Zig(v)); return *this; }
    Thrift& flag(int id, bool v) { return head(id, v ? 1 : 2); }
    Thrift& text(int id, const std::string& v) { head(id, 8); bytes += Varint(v.size()) + v; return *this; }
    Thrift& nest(int id, const std::string& body) { head(id, 12); bytes += body; return *this; }
    Thrift& list(int id, int wire, std::size_t count, const std::string& body) {
        head(id, 9);
        if (count < 15) bytes += static_cast<char>((count << 4) | static_cast<unsigned>(wire));
        else bytes += static_cast<char>(0xf0 | wire) + Varint(count);
        bytes += body;
        return *this;
    }
    [[nodiscard]] std::string end() const { return bytes + '\0'; }
};
std::string Le(std::uint64_t v, int width) {
    std::string out;
    for (int i = 0; i < width; ++i) out += static_cast<char>(i < 8 ? v >> (8 * i) : 0);
    return out;
}
std::string Str(const std::string& v) { return Le(v.size(), 4) + v; }

// ---- Pages
std::string Page(int count, int encoding, const std::string& data, int codec_uncompressed = -1, int levels = 3, const std::int64_t* crc = nullptr) {
    Thrift t;
    t.i32(1, 0).i32(2, codec_uncompressed < 0 ? static_cast<std::int64_t>(data.size()) : codec_uncompressed).i32(3, static_cast<std::int64_t>(data.size()));
    if (crc) t.i32(4, *crc);
    t.nest(5, Thrift().i32(1, count).i32(2, encoding).i32(3, levels).i32(4, 3).end());
    return t.end() + data;
}
std::string Dictionary(int count, const std::string& data, int encoding = 0) {
    return Thrift().i32(1, 2).i32(2, static_cast<std::int64_t>(data.size())).i32(3, static_cast<std::int64_t>(data.size()))
        .nest(7, Thrift().i32(1, count).i32(2, encoding).end()).end() + data;
}
std::string PageV2(int count, int nulls, int rows, int encoding, const std::string& levels, const std::string& data, int uncompressed = -1, int isCompressed = -1, int repetition = 0) {
    Thrift inner;
    inner.i32(1, count).i32(2, nulls).i32(3, rows).i32(4, encoding).i32(5, static_cast<std::int64_t>(levels.size())).i32(6, repetition);
    if (isCompressed >= 0) inner.flag(7, isCompressed != 0);
    return Thrift().i32(1, 3).i32(2, uncompressed < 0 ? static_cast<std::int64_t>(levels.size() + data.size()) : uncompressed)
        .i32(3, static_cast<std::int64_t>(levels.size() + data.size())).nest(8, inner.end()).end() + levels + data;
}

// ---- Files
struct Col {
    std::string name = "c";
    int type = 1, repetition = 0;
    std::string pages;
    int typeLength = 0, converted = -1, scale = -1, precision = -1, codec = 0;
    std::string logical; // body of the LogicalType union
    std::int64_t values = -1, compressed = -1, offset = -1;
    bool external = false, encrypted = false, hasMetadata = true;
    int chunkType = -1;
    std::string path;
};
std::string Element(const Col& c) {
    Thrift t;
    t.i32(1, c.type);
    if (c.typeLength) t.i32(2, c.typeLength);
    t.i32(3, c.repetition).text(4, c.name);
    if (c.converted >= 0) t.i32(6, c.converted);
    if (c.scale >= 0) t.i32(7, c.scale);
    if (c.precision >= 0) t.i32(8, c.precision);
    if (!c.logical.empty()) t.nest(10, c.logical);
    return t.end();
}
std::string Assemble(const std::string& body, const std::string& footer) { return body + footer + Le(footer.size(), 4) + "PAR1"; }
std::string File(const std::vector<Col>& columns, std::int64_t rows, std::int64_t fileRows = -1, const std::string& createdBy = "test") {
    std::string body = "PAR1", schema = Thrift().text(4, "schema").i32(5, static_cast<std::int64_t>(columns.size())).end(), chunks;
    for (const auto& c : columns) {
        schema += Element(c);
        Thrift chunk;
        if (c.external) chunk.text(1, "part-0.parquet");
        chunk.i64(2, 0);
        if (c.hasMetadata) {
            const auto path = c.path.empty() ? c.name : c.path;
            chunk.nest(3, Thrift().i32(1, c.chunkType < 0 ? c.type : c.chunkType).list(2, 5, 1, Varint(0)).list(3, 8, 1, Varint(path.size()) + path)
                .i32(4, c.codec).i64(5, c.values < 0 ? rows : c.values).i64(6, static_cast<std::int64_t>(c.pages.size()))
                .i64(7, c.compressed < 0 ? static_cast<std::int64_t>(c.pages.size()) : c.compressed)
                .i64(9, c.offset < 0 ? static_cast<std::int64_t>(body.size()) : c.offset).end());
        }
        if (c.encrypted) chunk.nest(8, Thrift().nest(1, Thrift().end()).end());
        chunks += chunk.end();
        body += c.pages;
    }
    const auto group = Thrift().list(1, 12, columns.size(), chunks).i64(2, 0).i64(3, rows).end();
    return Assemble(body, Thrift().i32(1, 1).list(2, 12, columns.size() + 1, schema).i64(3, fileRows < 0 ? rows : fileRows)
        .list(4, 12, 1, group).text(6, createdBy).end());
}
parquet::DecodeResult Read(const std::string& bytes, const parquet::Limits& limits = {}, const parquet::Options& options = {}) {
    return parquet::Decode(std::as_bytes(std::span(bytes)), options, limits);
}
void Fails(const std::string& bytes, Error error, const std::string& what, const std::string& mentions = {}) {
    const auto got = Read(bytes);
    Check(got.error == error, what + ": got " + std::string(parquet::ErrorCode(got.error)) + " " + got.detail);
    Check(got.table.rows.empty() && !got.detail.empty(), what + ": partial result");
    Check(got.detail.find(mentions) != std::string::npos, what + ": message does not mention " + mentions + ": " + got.detail);
}
// One column whose cells must be `expected` ("" is an empty cell).
void Expect(const std::string& bytes, CellKind kind, const std::vector<std::string>& expected, const std::string& what, const parquet::Options& options = {}) {
    const auto got = Read(bytes, {}, options);
    Check(bool(got), what + ": " + std::string(parquet::ErrorCode(got.error)) + " " + got.detail);
    Check(got.table.columns == 1 && got.table.rows.size() == expected.size() + 1, what + ": wrong size");
    for (std::size_t i = 0; i < expected.size(); ++i) {
        const auto& cell = got.table.rows[i + 1][0];
        Check(cell.value == expected[i], what + ": row " + std::to_string(i) + " is '" + cell.value + "', expected '" + expected[i] + "'");
        Check(cell.kind == (expected[i].empty() ? CellKind::empty : kind), what + ": wrong cell kind");
    }
}
Col Make(int type, const std::string& pages, int converted = -1) {
    Col c;
    c.type = type;
    c.pages = pages;
    c.converted = converted;
    return c;
}
Col Fixed(int length, const std::string& values, int count, int converted = -1, const std::string& logical = {}) {
    auto c = Make(7, Page(count, 0, values), converted);
    c.typeLength = length;
    c.logical = logical;
    return c;
}
std::string Logical(int id, const std::string& body = std::string(1, '\0')) { return Thrift().nest(id, body).end(); }
std::string Unit(int id, bool utc, int unit) { return Logical(id, Thrift().flag(1, utc).nest(2, Logical(unit)).end()); }
std::string Ints(const std::vector<std::int64_t>& values, int width) {
    std::string out;
    for (const auto v : values) out += Le(static_cast<std::uint64_t>(v), width);
    return out;
}
std::string Int32File(const std::vector<std::int64_t>& values, int converted, const std::string& logical = {}) {
    auto c = Make(1, Page(static_cast<int>(values.size()), 0, Ints(values, 4)), converted);
    c.logical = logical;
    return File({c}, static_cast<std::int64_t>(values.size()));
}
std::string Int64File(const std::vector<std::int64_t>& values, int converted, const std::string& logical = {}) {
    auto c = Make(2, Page(static_cast<int>(values.size()), 0, Ints(values, 8)), converted);
    c.logical = logical;
    return File({c}, static_cast<std::int64_t>(values.size()));
}

void Types() {
    Expect(Int32File({0, -1, 2147483647, -2147483648LL}, -1), CellKind::number, {"0", "-1", "2147483647", "-2147483648"}, "int32");
    Expect(Int32File({0, -1, 2932897, -719529}, 6), CellKind::date, {"1970-01-01", "1969-12-31", "+10000-01-01", "-0001-12-31"}, "date");
    Expect(Int32File({-1, 5}, 13), CellKind::number, {"4294967295", "5"}, "uint32");
    Expect(Int32File({255, 7}, 11), CellKind::number, {"255", "7"}, "uint8");
    Expect(Int32File({-128, 127}, 15), CellKind::number, {"-128", "127"}, "int8");
    Check(Read(Int32File({-1, 300}, 11)).report.wrappedIntegers == 2, "values outside uint8 are not reported");
    Expect(Int32File({0, 86399999, 3723000}, 7), CellKind::date, {"00:00:00", "23:59:59.999", "01:02:03"}, "time millis");
    // The converted type is UTC-adjusted: a time that crossed midnight wraps, others are errors.
    Expect(Int32File({86400000, -1, 86400001, -86400000}, 7), CellKind::date, {"24:00:00", "23:59:59.999", "00:00:00.001", "00:00:00"}, "UTC time across midnight");
    Check(Read(Int32File({86400000, -1, 86400001}, 7)).report.wrappedTimes == 2, "wrapped times not reported");
    Fails(Int32File({86400000 * 2}, 7), Error::invalid_value, "48:00", "'c'");
    Fails(Int32File({-86400001}, 7), Error::invalid_value, "less than a day before midnight");
    Fails(Int32File({86400001}, -1, Unit(7, false, 1)), Error::invalid_value, "local time after midnight");
    Fails(Int32File({-1}, -1, Unit(7, false, 1)), Error::invalid_value, "negative local time");
    Expect(Int64File({-1, INT64_MIN, INT64_MAX}, -1), CellKind::number, {"-1", "-9223372036854775808", "9223372036854775807"}, "int64");
    Expect(Int64File({-1}, 14), CellKind::number, {"18446744073709551615"}, "uint64");
    Expect(Int64File({0, -1, 1709168523004}, 9), CellKind::date, {"1970-01-01T00:00:00Z", "1969-12-31T23:59:59.999Z", "2024-02-29T01:02:03.004Z"}, "timestamp millis");
    Expect(Int64File({1, INT64_MIN}, -1, Unit(8, false, 3)), CellKind::date, {"1970-01-01T00:00:00.000000001", "1677-09-21T00:12:43.145224192"}, "timestamp nanos local");
    Expect(Int64File({INT64_MAX, INT64_MIN}, -1, Unit(8, true, 1)), CellKind::date, {"+292278994-08-17T07:12:55.807Z", "-292275055-05-16T16:47:04.192Z"}, "timestamp extremes");
    Expect(Int64File({86399999999999, 1000}, -1, Unit(7, true, 3)), CellKind::date, {"23:59:59.999999999", "00:00:00.000001000"}, "time nanos");
    Check(Read(Int64File({0}, -1, Unit(7, true, 3))).report.utcTimeColumns == 1, "UTC time flag not reported");
    // Decimals: exact, sign and leading zeros, legacy and logical annotations, any storage.
    auto decimal = Make(1, Page(5, 0, Ints({0, 5, -5, 12345, -2147483648LL}, 4)), 5);
    decimal.scale = 3;
    decimal.precision = 9;
    Expect(File({decimal}, 5), CellKind::number, {"0.000", "0.005", "-0.005", "12.345", "-2147483.648"}, "int32 decimal");
    const auto wide = Logical(5, Thrift().i32(1, 2).i32(2, 38).end());
    Expect(File({Fixed(16, std::string("\x4b\x3b\x4c\xa8\x5a\x86\xc4\x7a\x09\x8a\x22\x3f\xff\xff\xff\xff", 16) + std::string(16, '\xff') + '\x80' + std::string(15, '\0'), 3, -1, wide)}, 3),
        CellKind::number, {"999999999999999999999999999999999999.99", "-0.01", "-1701411834604692317316873037158841057.28"}, "decimal128");
    auto bytes = Make(6, Page(3, 0, Str("\xff\x85") + Str(std::string("\0\0\0\x01\0", 5)) + Str(std::string(20, '\xff'))), 5);
    bytes.scale = 0;
    bytes.precision = 40;
    Expect(File({bytes}, 3), CellKind::number, {"-123", "256", "-1"}, "byte array decimal");
    bytes.pages = Page(1, 0, Str(""));
    Fails(File({bytes}, 1), Error::invalid_value, "empty decimal");
    bytes.pages = Page(1, 0, Str('\x01' + std::string(64, '\0')));
    Fails(File({bytes}, 1), Error::invalid_value, "520-bit decimal");
    bytes.pages = Page(1, 0, Str(std::string(64, '\x7f')));
    Check(bool(Read(File({bytes}, 1))), "512-bit decimal rejected");
    bytes.pages = Page(1, 0, Str(std::string(511, '\0') + '\x07'));
    Expect(File({bytes}, 1), CellKind::number, {"7"}, "sign-extended decimal");
    bytes.pages = Page(1, 0, Str(std::string(512, '\0') + '\x07'));
    Fails(File({bytes}, 1), Error::invalid_value, "decimal stored in 513 bytes");
    decimal.precision = 2;
    Fails(File({decimal}, 5), Error::invalid_schema, "scale over precision");
    // Fixed-length types.
    Expect(File({Fixed(16, "\x01\x23\x45\x67\x89\xab\xcd\xef\x01\x23\x45\x67\x89\xab\xcd\xef", 1, -1, Logical(14))}, 1), CellKind::text, {"01234567-89ab-cdef-0123-456789abcdef"}, "uuid");
    Expect(File({Fixed(2, Le(0x3c00, 2) + Le(0x8001, 2) + Le(0x7bff, 2) + Le(0x3555, 2), 4, -1, Logical(15))}, 4), CellKind::number, {"1", "-5.9604645e-08", "65504", "0.33325195"}, "float16");
    Expect(File({Fixed(12, Le(14, 4) + Le(3, 4) + Le(61005, 4) + Le(0, 12), 2, 21)}, 2), CellKind::text, {"P14M3DT61.005S", "P0M0DT0S"}, "interval");
    Expect(File({Fixed(12, Le(1000, 12) + Le(static_cast<std::uint64_t>(-1000), 8) + Le(0xffffffffu, 4), 2, -1, Unit(8, true, 1))}, 2), CellKind::date,
        {"1970-01-01T00:00:01Z", "1969-12-31T23:59:59Z"}, "wide timestamp");
    Fails(File({Fixed(12, std::string(11, '\xff') + '\x7f', 1, -1, Unit(8, true, 1))}, 1), Error::invalid_value, "absurd wide timestamp");
    Expect(File({Fixed(3, "abc", 1)}, 1), CellKind::text, {"616263"}, "fixed binary");
    auto int96 = Make(3, Page(2, 0, Le(45296123456000, 8) + Le(2460311, 4) + Le(0, 8) + Le(2440588, 4)));
    Expect(File({int96}, 2), CellKind::date, {"2024-01-01T12:34:56.123456000", "1970-01-01T00:00:00"}, "int96");
    // Floating point: shortest text, plain in the everyday range, non-finite as text.
    auto real = Make(5, Page(5, 0, Le(0x3fb999999999999aull, 8) + Le(0x40f86a0000000000ull, 8) + Le(0x4341c37937e08000ull, 8) + Le(1, 8) + Le(0x8000000000000000ull, 8)));
    Expect(File({real}, 5), CellKind::number, {"0.1", "100000", "1e+16", "5e-324", "-0"}, "double");
    real.pages = Page(3, 0, Le(0x7ff8000000000000ull, 8) + Le(0x7ff0000000000000ull, 8) + Le(0xfff0000000000000ull, 8));
    Expect(File({real}, 3), CellKind::text, {"NaN", "Infinity", "-Infinity"}, "non-finite double");
    Expect(File({Make(0, Page(10, 0, "\x35\x02"))}, 10), CellKind::boolean, {"true", "false", "true", "false", "true", "true", "false", "false", "false", "true"}, "boolean");
    // Text and binary.
    const auto two = Page(2, 0, Str("caf\xc3\xa9") + Str("b"));
    Expect(File({Make(6, two, 0)}, 2), CellKind::text, {"caf\xc3\xa9", "b"}, "utf8");
    Expect(File({Make(6, two, 4)}, 2), CellKind::text, {"caf\xc3\xa9", "b"}, "enum");
    Expect(File({Make(6, two, 20)}, 2), CellKind::text, {"636166c3a9", "62"}, "bson is hexadecimal");
    Expect(File({Make(6, two)}, 2), CellKind::text, {"caf\xc3\xa9", "b"}, "printable binary");
    Expect(File({Make(6, two)}, 2), CellKind::text, {"636166c3a9", "62"}, "binary=hex", {parquet::Binary::hex});
    Expect(File({Make(6, two)}, 2), CellKind::text, {"Y2Fmw6k=", "Yg=="}, "binary=base64", {parquet::Binary::base64});
    const auto mixed = Page(2, 0, Str("ok") + Str("\xff\x01"));
    Expect(File({Make(6, mixed)}, 2), CellKind::text, {"6f6b", "ff01"}, "one binary value makes the column hexadecimal");
    Check(Read(File({Make(6, mixed)}, 2)).report.hexColumns == 1, "hexadecimal column not reported");
    Check(Read(File({Make(6, mixed)}, 2), {}, {parquet::Binary::text}).error == Error::invalid_text, "binary=text accepted bytes");
    for (const std::string bad : {"\xff", "\xc0\x80", "\xed\xa0\x80", "\xf4\x90\x80\x80", "\xe2\x82"})
        Fails(File({Make(6, Page(1, 0, Str(bad)), 0)}, 1), Error::invalid_text, "invalid UTF-8", "'c'");
    // Annotations that are unknown or do not fit the storage are ignored and counted.
    for (const auto& file : {Int32File({7}, -1, Logical(14)), Int32File({7}, 0), Int32File({7}, 99), Int32File({7}, -1, Logical(200)), Int32File({7}, 3)}) {
        Expect(file, CellKind::number, {"7"}, "ignored annotation");
        Check(Read(file).report.ignoredAnnotations == 1, "ignored annotation not reported");
    }
}

std::string Bits(const std::string& pattern) { // RLE hybrid, one bit-packed run
    std::string out(1, static_cast<char>(((pattern.size() + 7) / 8) * 2 + 1));
    for (std::size_t i = 0; i < pattern.size(); i += 8) {
        int b = 0;
        for (std::size_t k = 0; k < 8 && i + k < pattern.size(); ++k) b |= (pattern[i + k] == '1') << k;
        out += static_cast<char>(b);
    }
    return out;
}
// DELTA_BINARY_PACKED with one miniblock width for all deltas.
std::string Delta(const std::vector<std::int64_t>& values) {
    std::string out = Varint(128) + Varint(4) + Varint(values.size()) + Varint(values.empty() ? 0 : Zig(values[0]));
    for (std::size_t i = 1; i < values.size(); i += 128) {
        out += Varint(0) + std::string(4, '\x40'); // minimum delta 0, 64-bit miniblocks (wrapping)
        for (std::size_t k = i; k < i + 128 && k < values.size(); ++k)
            out += Le(static_cast<std::uint64_t>(values[k]) - static_cast<std::uint64_t>(values[k - 1]), 8);
        const auto used = std::min<std::size_t>(128, values.size() - i);
        out += std::string((32 - used % 32) % 32 * 8, '\0');
    }
    return out;
}
void Encodings() {
    // Levels: hybrid, legacy bit-packed, V2; nulls keep their place.
    auto optional = Make(1, Page(5, 0, Le(2, 4) + Bits("10110") + Ints({1, 3, 4}, 4)));
    optional.repetition = 1;
    const std::vector<std::string> holes = {"1", "", "3", "4", ""};
    Expect(File({optional}, 5), CellKind::number, holes, "optional V1");
    optional.pages = Page(5, 0, "\xb0" + Ints({1, 3, 4}, 4), -1, 4);
    Expect(File({optional}, 5), CellKind::number, holes, "BIT_PACKED levels");
    optional.pages = PageV2(5, 2, 5, 0, Bits("10110"), Ints({1, 3, 4}, 4));
    Expect(File({optional}, 5), CellKind::number, holes, "optional V2");
    Check(Read(File({optional}, 5)).report.nullCells == 2, "null count");
    Expect(File({Make(1, PageV2(2, 0, 2, 0, "", std::string("\x04\0", 2) + Ints({1, 2}, 4), -1, -1, 2))}, 2), CellKind::number, {"1", "2"}, "V2 with zero repetition levels");
    Expect(File({Make(1, PageV2(2, 0, 0, 0, "", Ints({1, 2}, 4)))}, 2), CellKind::number, {"1", "2"}, "V2 without a row count");
    optional.pages = Page(5, 0, Le(2, 4) + "\x0a" + '\0');
    Expect(File({optional}, 5), CellKind::number, {"", "", "", "", ""}, "all null");
    // Dictionaries: both encoding numbers, runs, zero width, several pages, plain fallback.
    const auto words = Dictionary(3, Str("x") + Str("yy") + Str("zzz"));
    for (const int encoding : {2, 8}) {
        Expect(File({Make(6, words + Page(4, encoding, std::string("\x02\x06\x01\x03\x02", 5)), 0)}, 4), CellKind::text, {"yy", "yy", "yy", "zzz"}, "dictionary");
        Expect(File({Make(6, words + Page(1, encoding, std::string("\0\x02", 2)) + Page(1, 0, Str("w")), 0)}, 2), CellKind::text, {"x", "w"}, "dictionary then plain");
    }
    // Empty data pages and index pages carry no values.
    const auto index = Thrift().i32(1, 1).i32(2, 3).i32(3, 3).nest(6, Thrift().end()).end() + "abc";
    Expect(File({Make(1, Page(0, 0, "") + index + Page(1, 0, Ints({9}, 4)) + Page(0, 0, "") + Page(1, 0, Ints({8}, 4)))}, 2), CellKind::number, {"9", "8"}, "empty pages");
    Check(Read(File({Make(1, Page(1, 0, Ints({9}, 4)) + Page(0, 0, ""))}, 1)).report.unreadChunkBytes > 0, "trailing page not reported");
    // Boolean RLE, delta (wrapping, more than one block), lengths, prefixes, stream split.
    Expect(File({Make(0, Page(3, 3, Le(2, 4) + Bits("101")))}, 3), CellKind::boolean, {"true", "false", "true"}, "boolean RLE");
    std::vector<std::int64_t> numbers = {INT64_MIN, INT64_MAX, 0, -1};
    for (int i = 0; i < 300; ++i) numbers.push_back(i * 7919LL * (i % 2 ? 1 : -1));
    std::vector<std::string> texts;
    for (const auto v : numbers) texts.push_back(std::to_string(v));
    Expect(File({Make(2, Page(304, 5, Delta(numbers)))}, 304), CellKind::number, texts, "delta int64");
    Expect(File({Make(1, Page(3, 5, Delta({INT32_MAX, INT32_MIN, 5})))}, 3), CellKind::number, {"2147483647", "-2147483648", "5"}, "delta int32");
    Expect(File({Make(6, Page(3, 6, Delta({2, 1, 3}) + "aabccc"), 0)}, 3), CellKind::text, {"aa", "b", "ccc"}, "delta length");
    Expect(File({Make(6, Page(3, 7, Delta({0, 3, 4}) + Delta({4, 1, 2}) + "axisexy"), 0)}, 3), CellKind::text, {"axis", "axie", "axiexy"}, "delta byte array");
    Expect(File({Make(4, Page(2, 9, std::string("\0\0\0\0\x80\0\x3f\x40", 8)))}, 2), CellKind::number, {"1", "2"}, "byte stream split");
    // Snappy: literals, all copy forms, overlap. Uncompressed: "abcdabcdabcdabcdabcd" as four plain integers + one.
    const std::string plain = "abcdabcdabcdabcdabcd";
    auto packed = Make(1, "");
    packed.codec = 1;
    const std::vector<std::string> same(5, std::to_string(0x64636261));
    for (const std::string& body : {std::string("\x0c" "abcd" "\x3e\x04\x00", 8), std::string("\x0c" "abcd" "\x3f\x04\0\0\0", 10), std::string("\x0c" "abcd" "\x11\x04\x11\x04", 9),
             "\xf0\x13" + plain, std::string("\xf4\x13\0", 3) + plain, std::string("\xfc\x13\0\0\0", 5) + plain}) {
        packed.pages = Page(5, 0, "\x14" + body, 20);
        Expect(File({packed}, 5), CellKind::number, same, "snappy");
    }
    for (const std::string& body : {std::string("\x0c" "abcd" "\x3e\x05\x00", 8), std::string("\x0c" "abcd" "\x3e\x00\x00", 8), std::string("\x0c" "abcd"), std::string("\x0c" "abcd" "\x42\x04\x00", 8),
             "\xf0\x14" + plain, std::string("\x0c" "ab"), std::string("\x0c" "abcd" "\x3e\x04"), std::string("\xfc\xff\xff\xff\xff")}) {
        packed.pages = Page(5, 0, "\x14" + body, 20);
        Fails(File({packed}, 5), Error::corrupt_compressed_data, "damaged snappy", "'c'");
    }
    // Stored gzip members, concatenated, with every optional header field.
    const auto member = [](const std::string& data, const std::string& flags, std::uint32_t crc) {
        const auto n = data.size();
        return "\x1f\x8b\x08" + flags + '\x01' + Le(n, 2) + Le(~n & 0xffff, 2) + data + Le(crc, 4) + Le(n, 4);
    };
    const std::string none(7, '\0'), named = '\x1c' + std::string(6, '\0') + std::string("\x02\0xy", 4) + std::string("name\0note\0", 10);
    auto zipped = Make(1, Page(2, 0, member("abcd", none, 0xed82cd11u) + member("abcd", named, 0xed82cd11u), 8));
    zipped.codec = 2;
    Expect(File({zipped}, 2), CellKind::number, {same[0], same[0]}, "gzip members");
    zipped.pages = Page(1, 0, member("abcd", none, 0xed82cd10u), 4);
    Fails(File({zipped}, 1), Error::corrupt_compressed_data, "gzip checksum");
    zipped.pages = Page(1, 0, member("abcdabcd", none, 0), 4);
    Fails(File({zipped}, 1), Error::corrupt_compressed_data, "gzip longer than declared");
    zipped.pages = Page(1, 0, member("ab", none, 0), 4);
    Fails(File({zipped}, 1), Error::corrupt_compressed_data, "gzip shorter than declared");
    zipped.pages = Page(1, 0, member("abcd", none, 0xed82cd11u), 60'000'000);
    Fails(File({zipped}, 1), Error::expansion_limit, "implausible gzip expansion");
    // V2 pages may leave a page uncompressed, and an empty value section needs no codec.
    packed.pages = PageV2(1, 0, 1, 0, "", Ints({4}, 4), -1, 0);
    Expect(File({packed}, 1), CellKind::number, {"4"}, "V2 without compression");
    optional.codec = 6;
    optional.pages = PageV2(2, 2, 2, 0, std::string("\x04\0", 2), "junk", 3);
    Expect(File({optional}, 2), CellKind::number, {"", ""}, "ZSTD column without values");
    // Checksums.
    const std::int64_t good = static_cast<std::int32_t>(0xed82cd11u), bad = good + 1;
    Check(Read(File({Make(1, Page(1, 0, "abcd", -1, 3, &good))}, 1)).report.checkedPages == 1, "page checksum rejected");
    Fails(File({Make(1, Page(1, 0, "abcd", -1, 3, &bad))}, 1), Error::checksum_mismatch, "page checksum", "'c'");
}

void Rejections() {
    const auto page = Page(2, 0, Ints({1, 2}, 4));
    const auto good = Make(1, page);
    const auto file = File({good}, 2);
    Check(bool(Read(file)), "base file rejected");
    auto bad = file;
    bad[0] = 'X';
    Fails(bad, Error::wrong_magic, "wrong magic");
    Fails("", Error::truncated, "empty");
    Fails("PARE" + file.substr(4, file.size() - 8) + "PARE", Error::encrypted, "encrypted footer");
    Fails(Assemble("PAR1", ""), Error::malformed_metadata, "empty footer");
    Fails("PAR1" + Le(1, 4) + "PAR1", Error::truncated, "footer longer than the file");
    // Schema shapes.
    const auto schema = [](std::size_t count, const std::string& elements) {
        return Assemble("PAR1", Thrift().i32(1, 1).list(2, 12, count, elements).i64(3, 0).list(4, 12, 0, "").end());
    };
    const auto root = [](int n) { return Thrift().text(4, "schema").i32(5, n).end(); };
    const auto leaf = Element(good);
    Fails(schema(3, root(1) + Thrift().i32(3, 1).text(4, "point").i32(5, 1).end() + leaf), Error::nested_schema, "struct", "'point'");
    Fails(schema(4, root(2) + leaf + Thrift().i32(3, 2).text(4, "rows").i32(5, 1).end() + leaf), Error::nested_schema, "repeated group", "'rows'");
    auto repeated = good;
    repeated.repetition = 2;
    Fails(File({good, repeated}, 2), Error::nested_schema, "repeated column", "repeated");
    Fails(schema(1, root(0)), Error::no_columns, "no columns");
    Fails(schema(3, root(1) + leaf + leaf), Error::invalid_schema, "unreachable element");
    Fails(schema(2, root(5) + leaf), Error::invalid_schema, "missing elements");
    Fails(schema(2, root(-1) + leaf), Error::invalid_schema, "negative child count");
    Fails(schema(2, root(1) + Thrift().i32(3, 0).text(4, "c").end()), Error::invalid_schema, "no type");
    Check(Read(schema(2, root(1) + leaf)).table.rows.size() == 1, "file without row groups rejected");
    auto c = good;
    c.type = 7;
    Fails(File({c}, 2), Error::invalid_schema, "fixed length missing");
    c = good;
    c.name = "\xff";
    Fails(File({c}, 2), Error::invalid_schema, "column name");
    // Thrift: depth, sizes, wrong wire types, trailing bytes.
    std::string deep;
    for (int i = 0; i < 5000; ++i) deep += '\x1c';
    Fails(Assemble("PAR1", deep), Error::malformed_metadata, "deep structure");
    Fails(Assemble("PAR1", Thrift().list(9, 9, 1, std::string(5000, '\x19')).end()), Error::malformed_metadata, "deep list");
    Fails(Assemble("PAR1", '\x29' + std::string("\xfc") + Varint(1ull << 40) + '\0'), Error::malformed_metadata, "absurd list");
    Fails(Assemble("PAR1", Thrift().i64(2, 5).end()), Error::malformed_metadata, "schema is a number");
    Fails(Assemble(file.substr(0, 4), std::string(1, '\0') + "x"), Error::malformed_metadata, "bytes after the footer structure");
    // Column chunks against the schema and the file.
    const auto chunk = [&](Error error, const std::string& what, const std::function<void(Col&)>& edit) {
        auto changed = good;
        edit(changed);
        Fails(File({changed}, 2), error, what, "'c'");
    };
    chunk(Error::external_column_data, "external data", [](Col& x) { x.external = true; });
    chunk(Error::encrypted, "encrypted column", [](Col& x) { x.encrypted = true; });
    chunk(Error::malformed_metadata, "missing chunk metadata", [](Col& x) { x.hasMetadata = false; });
    chunk(Error::malformed_metadata, "chunk type", [](Col& x) { x.chunkType = 2; });
    chunk(Error::malformed_metadata, "chunk path", [](Col& x) { x.path = "d"; });
    chunk(Error::malformed_metadata, "chunk value count", [](Col& x) { x.values = 3; });
    chunk(Error::malformed_metadata, "chunk offset", [](Col& x) { x.offset = 1 << 20; });
    chunk(Error::malformed_metadata, "chunk size", [](Col& x) { x.compressed = 1 << 20; });
    chunk(Error::malformed_page, "chunk cut short", [](Col& x) { x.compressed = static_cast<std::int64_t>(x.pages.size()) - 1; });
    for (const auto& [codec, name] : {std::pair{3, "LZO"}, {4, "BROTLI"}, {5, "LZ4"}, {6, "ZSTD"}, {7, "LZ4_RAW"}, {42, "UNKNOWN"}}) {
        auto changed = good;
        changed.codec = codec;
        Fails(File({changed}, 2), Error::unsupported_compression, "codec", name);
    }
    Fails(File({good}, 2, 3), Error::malformed_metadata, "file row count");
    Fails(File({good}, 1LL << 40), Error::row_limit, "absurd row count");
    // Forty columns that all claim the same bytes would multiply the work of a small file.
    std::vector<Col> many;
    for (int i = 0; i < 40; ++i) {
        auto x = Make(1, i ? "" : Page(100, 0, std::string(400, 'x')));
        x.name = "c" + std::to_string(i);
        x.offset = 4;
        x.compressed = static_cast<std::int64_t>(i ? many[0].pages.size() : x.pages.size());
        many.push_back(x);
    }
    Fails(File(many, 100), Error::malformed_metadata, "overlapping chunks", "overlaps");
    // Pages.
    const auto pages = [&](Error error, const std::string& what, const std::string& body, int type = 1, int repetition = 0, int rows = 2) {
        auto changed = Make(type, body);
        changed.repetition = repetition;
        Fails(File({changed}, rows), error, what, "'c'");
    };
    pages(Error::malformed_page, "missing pages", "");
    pages(Error::malformed_page, "too few values", Page(1, 0, Ints({1}, 4)));
    pages(Error::malformed_page, "too many values", Page(3, 0, Ints({1, 2, 3}, 4)));
    pages(Error::malformed_page, "negative values", Page(-1, 0, Ints({1, 2, 3}, 4)));
    pages(Error::malformed_page, "size mismatch", Page(2, 0, Ints({1, 2}, 4), 9));
    pages(Error::malformed_page, "unknown page type", Thrift().i32(1, 9).i32(2, 0).i32(3, 0).end());
    pages(Error::malformed_page, "header without a body", Thrift().i32(1, 0).i32(2, 0).i32(3, 0).end());
    pages(Error::malformed_page, "negative page size", Thrift().i32(1, 0).i32(2, -1).i32(3, -1).end());
    pages(Error::corrupt_values, "short values", Page(2, 0, Ints({1}, 4)));
    pages(Error::malformed_page, "missing levels", Page(2, 0, "ab"), 1, 1);
    pages(Error::malformed_page, "short levels", Page(2, 0, Le(2, 4) + std::string("\x02\x01", 2) + Ints({1, 2}, 4)), 1, 1);
    pages(Error::unsupported_encoding, "level encoding", Page(2, 0, Le(0, 4), -1, 5), 1, 1);
    pages(Error::malformed_page, "V2 null count", PageV2(2, 1, 2, 0, "", Ints({1, 2}, 4)));
    pages(Error::malformed_page, "V2 row count", PageV2(2, 0, 1, 0, "", Ints({1, 2}, 4)));
    pages(Error::malformed_page, "V2 negative repetition levels", PageV2(2, 0, 2, 0, "", Ints({1, 2}, 4), -1, -1, -1));
    pages(Error::malformed_page, "V2 levels past the page", PageV2(2, 0, 2, 0, "", Ints({1, 2}, 4), -1, -1, 9));
    pages(Error::malformed_page, "no dictionary", Page(2, 8, std::string("\0\x04", 2)));
    const auto dictionary = Dictionary(1, Ints({5}, 4));
    pages(Error::malformed_page, "two dictionaries", dictionary + dictionary + Page(2, 8, std::string("\0\x04", 2)));
    pages(Error::malformed_page, "dictionary encoding", Dictionary(1, Ints({5}, 4), 3) + Page(2, 8, std::string("\0\x04", 2)));
    pages(Error::malformed_page, "negative dictionary", Dictionary(-1, Ints({5}, 4)) + Page(2, 8, std::string("\0\x04", 2)));
    pages(Error::corrupt_values, "dictionary index", dictionary + Page(2, 8, std::string("\x01\x04\x01", 3)));
    pages(Error::corrupt_values, "index width", dictionary + Page(2, 8, std::string("\x21\x04\x01", 3)));
    pages(Error::corrupt_values, "indices cut short", dictionary + Page(2, 8, std::string("\x01\x02\0", 3)));
    pages(Error::corrupt_values, "short dictionary", Dictionary(2, Ints({5}, 4)) + Page(2, 8, std::string("\0\x04", 2)));
    pages(Error::unsupported_encoding, "stream split booleans", Page(2, 9, "ab"), 0);
    pages(Error::unsupported_encoding, "delta doubles", Page(2, 5, Delta({1, 2})), 5);
    pages(Error::unsupported_encoding, "ALP", Page(2, 10, "ab"), 5);
    pages(Error::unsupported_encoding, "unknown encoding", Page(2, 77, "ab"), 5);
    pages(Error::corrupt_values, "delta count", Page(2, 5, Delta({1, 2, 3})));
    pages(Error::corrupt_values, "delta block size", Page(2, 5, Varint(100) + Varint(4) + Varint(2) + Varint(0)));
    pages(Error::corrupt_values, "delta without miniblocks", Page(2, 5, Varint(128) + Varint(0) + Varint(2) + Varint(0)));
    pages(Error::corrupt_values, "delta width", Page(2, 5, Varint(128) + Varint(4) + Varint(2) + Varint(0) + Varint(0) + std::string(4, '\x41') + std::string(2000, 'x')));
    pages(Error::corrupt_values, "delta negative length", Page(2, 6, Delta({-1, 2}) + "abc"), 6);
    pages(Error::corrupt_values, "delta length past the end", Page(2, 6, Delta({2, 2}) + "abc"), 6);
    pages(Error::corrupt_values, "delta prefix too long", Page(2, 7, Delta({0, 3}) + Delta({2, 1}) + "abc"), 6);
    pages(Error::corrupt_values, "stream split size", Page(2, 9, "abcdefg"), 4);
    pages(Error::corrupt_values, "string past the end", Page(2, 0, Str("a") + Le(5, 4) + "b"), 6);
}

void LimitBoundaries() {
    const auto check = [](const std::string& file, Error error, const std::function<std::uint64_t&(parquet::Limits&)>& field, std::uint64_t enough, const std::string& what) {
        parquet::Limits limits;
        field(limits) = enough;
        const auto fits = Read(file, limits);
        Check(bool(fits), what + " rejected at its limit: " + fits.detail);
        field(limits) = enough - 1;
        const auto over = Read(file, limits);
        Check(over.error == error && over.table.rows.empty(), what + " limit ignored: " + std::string(parquet::ErrorCode(over.error)));
    };
    auto name = Make(6, Page(3, 0, Str("one") + Str("three") + Str("seven77")), 0), number = Make(1, Page(3, 0, Ints({1, 2, 3}, 4)));
    name.name = "name";
    const auto file = File({name, number}, 3);
    using L = parquet::Limits;
    check(file, Error::source_limit, [](L& l) -> std::uint64_t& { return l.maximumSourceBytes; }, file.size(), "source");
    check(file, Error::metadata_limit, [](L& l) -> std::uint64_t& { return l.maximumMetadataBytes; },
        static_cast<unsigned char>(file[file.size() - 8]) + 256u * static_cast<unsigned char>(file[file.size() - 7]), "footer");
    check(file, Error::column_limit, [](L& l) -> std::uint64_t& { return l.maximumColumns; }, 2, "columns");
    check(file, Error::row_limit, [](L& l) -> std::uint64_t& { return l.maximumRows; }, 3, "rows");
    check(file, Error::cell_limit, [](L& l) -> std::uint64_t& { return l.maximumCells; }, 8, "cells");
    check(file, Error::cell_size_limit, [](L& l) -> std::uint64_t& { return l.maximumCellBytes; }, 7, "cell size");
    check(file, Error::text_limit, [](L& l) -> std::uint64_t& { return l.maximumTextBytes; }, 4 + 1 + 15 + 3, "text");
    check(file, Error::model_limit, [](L& l) -> std::uint64_t& { return l.maximumModelBytes; }, 4 * (2 * sizeof(parquet::TableCell) + 40), "model");
    check(file, Error::page_limit, [](L& l) -> std::uint64_t& { return l.maximumPageBytes; }, 27, "page");
    check(file, Error::expansion_limit, [](L& l) -> std::uint64_t& { return l.maximumExpandedBytes; }, 27 + 12, "expansion");
    check(file, Error::metadata_limit, [](L& l) -> std::uint64_t& { return l.maximumColumnChunks; }, 2, "chunks");
    // A tiny file that repeats one long dictionary entry stops at the text budget.
    const auto bomb = File({Make(6, Dictionary(1, Str(std::string(1000, 'x'))) + Page(1'000'000, 8, '\0' + Varint(2'000'000)), 0)}, 1'000'000);
    Check(bomb.size() < 2000 && Read(bomb).error == Error::text_limit, "dictionary bomb not stopped");
    // One long sign-extended decimal that every row refers to would cost its length per row.
    auto scan = Make(6, Dictionary(1, Str(std::string(1 << 20, '\0'))) + Page(1'000'000, 8, '\0' + Varint(2'000'000)), 5);
    scan.scale = 0;
    scan.precision = 10;
    Check(Read(File({scan}, 1'000'000)).error == Error::invalid_value, "decimal scan bomb not stopped");
    // DELTA_BYTE_ARRAY prefixes grow quadratically; the expansion budget stops them.
    std::vector<std::int64_t> prefixes, suffixes(20000, 100);
    for (int i = 0; i < 20000; ++i) prefixes.push_back(i * 100);
    const auto growth = File({Make(6, Page(20000, 7, Delta(prefixes) + Delta(suffixes) + std::string(2'000'000, 'x')), 0)}, 20000);
    Check(Read(growth).error == Error::expansion_limit, "prefix bomb not stopped");
}

bool Consistent(const parquet::DecodeResult& got) {
    if (!got) return got.table.rows.empty() && (!got.detail.empty() || got.error == Error::allocation_failed);
    for (const auto& row : got.table.rows)
        if (row.size() != got.table.columns) return false;
    return got.table.rows.size() == got.report.rows + 1;
}
void Damage(const std::vector<registry::Sample>& samples) {
    std::vector<std::string> files;
    for (const auto& sample : samples) files.emplace_back(reinterpret_cast<const char*>(sample.bytes.data()), sample.bytes.size());
    auto strings = Make(6, Dictionary(3, Str("x") + Str("yy") + Str("zzz")) + Page(3, 8, std::string("\x02\x06\x01", 3)) + Page(3, 7, Delta({0, 3, 4}) + Delta({4, 1, 2}) + "axisexy"));
    auto levels = Make(2, PageV2(6, 2, 6, 5, Bits("101101"), Delta({1, 5, -9, 100})));
    levels.repetition = 1;
    levels.name = "d";
    files.push_back(File({strings, levels}, 6));
    parquet::Limits limits; // keeps a mutated count from costing much
    limits.maximumCells = 100'000;
    unsigned accepted = 0;
    std::uint32_t seed = 2463534242u;
    const auto random = [&] {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        return seed;
    };
    for (const auto& file : files) {
        const auto whole = Read(file);
        Check(bool(whole), "damage base rejected: " + whole.detail);
        Check(Read(file).table.rows == whole.table.rows, "not deterministic");
        for (std::size_t cut = 0; cut < file.size(); ++cut) {
            const auto got = Read(file.substr(0, cut));
            Check(got.error == Error::truncated && got.table.rows.empty(), "truncated file accepted");
        }
        for (int round = 0; round < 12000; ++round) {
            auto changed = file;
            for (unsigned edits = 1 + random() % 3; edits; --edits) {
                const auto at = random() % changed.size();
                if (random() % 2) changed[at] = static_cast<char>(random());
                else changed[at] = static_cast<char>(changed[at] ^ (1 << random() % 8));
            }
            const auto got = Read(changed, limits);
            Check(Consistent(got), "inconsistent result for a damaged file");
            accepted += bool(got);
        }
    }
    std::printf("damaged files: %zu, still readable: %u\n", files.size() * 12000, accepted);
}

void Samples(const std::vector<registry::Sample>& samples) {
    const auto text = [&](std::size_t index) {
        const auto got = parquet::Decode(samples.at(index).bytes);
        Check(bool(got), "sample rejected: " + got.detail);
        std::string out;
        for (const auto& row : got.table.rows) {
            for (const auto& cell : row) out += cell.value + "|";
            out += "\n";
        }
        return out;
    };
    Check(text(0) == "id|name|ok|price|\n1|alpha|true|1.50|\n2|beta||-20.25|\n3||false||\n", "plain sample:\n" + text(0));
    std::string expected = "city|day|at|\n";
    for (const auto* city : {"Oslo", "Lima", "Oslo", "Oslo", "Lima", "Kyoto", "Oslo", "Oslo"}) expected += std::string(city) + "|2024-02-29|2024-02-29T01:02:03.004000Z|\n";
    Check(text(1) == expected, "dictionary sample:\n" + text(1));
    expected = "n|key|x|\n";
    const char* quarters[] = {"", ".25", ".5", ".75"};
    for (int i = 0; i < 40; ++i) expected += std::to_string(i) + "|key-0" + (i < 10 ? "0" : "") + std::to_string(i) + "|" + std::to_string(i / 4) + quarters[i % 4] + "|\n";
    Check(text(2) == expected, "delta sample:\n" + text(2));
}

void Registry() {
    registry::Registry formats;
    arken_fmt_parquet_register(formats);
    Check(formats.format("parquet") && formats.formatForFileName("Data.PARQUET") == formats.format("parquet"), "format lookup failed");
    Samples(formats.samples());
    Damage(formats.samples());
    // Rows joined with tabs stand in for the converter's CSV encoder.
    formats.addFormat({"rows", "Rows", "table", {"rows"}, "text/plain", {}});
    registry::Encoder encoder;
    encoder.format = "rows";
    encoder.model = std::string(registry::kind::table);
    encoder.run = [](const registry::Model& model, const registry::Options&, const registry::Limits&) {
        registry::Encoded out;
        for (const auto& row : registry::ModelAs<parquet::Table>(model).rows)
            for (const auto& cell : row)
                for (const char ch : cell.Display() + "\t") out.bytes.push_back(static_cast<std::byte>(ch));
        return out;
    };
    formats.addEncoder(std::move(encoder));
    Check(formats.samples().size() == 3, "samples missing");
    for (const auto& sample : formats.samples()) {
        const auto converted = formats.convert("parquet", "rows", sample.bytes);
        Check(bool(converted) && converted.route == "decode:table:encode", "sample did not convert");
        Check(converted.bytes == formats.convert("parquet", "rows", sample.bytes).bytes, "route is not deterministic");
        Check(formats.format("parquet")->sniff(sample.bytes), "sniff rejected its own sample");
        for (const auto* choice : {"auto", "text", "hex", "base64"}) {
            registry::Options options;
            options.set("binary", choice);
            Check(bool(formats.convert("parquet", "rows", sample.bytes, options)), "binary option rejected");
        }
    }
    const auto& bytes = formats.samples().front().bytes;
    registry::Options options;
    options.set("binary", "octal");
    Check(formats.convert("parquet", "rows", bytes, options).failure->code == "invalid_options", "bad option value accepted");
    options = {};
    options.set("quality", "5");
    Check(formats.convert("parquet", "rows", bytes, options).failure->code == "invalid_options", "unknown option accepted");
    registry::Limits limits;
    limits.maximumItems = 15; // four columns by three rows and the header need sixteen cells
    Check(formats.convert("parquet", "rows", bytes, {}, limits).failure->code == "cell_limit", "registry item limit ignored");
    limits = {};
    limits.maximumModelBytes = 500;
    Check(formats.convert("parquet", "rows", bytes, {}, limits).failure->code == "model_limit", "registry model limit ignored");
}
} // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) {
            std::printf("%s\n", std::string(parquet::revision).c_str());
            return 0;
        }
    try {
        Types();
        Encodings();
        Rejections();
        LimitBoundaries();
        Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("Parquet format checks passed: %u\n", checks);
    return 0;
}
