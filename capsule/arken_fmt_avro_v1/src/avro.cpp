#include "detail.hpp"
#include "arken_file_conversion_v1/number_text.hpp"
#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstring>
#include <new>
#include <optional>
#include <stdexcept>

namespace arken::fmt::avro {
namespace detail {
void Fail(Error error, std::string detail) { throw Failure{error, std::move(detail)}; }

bool ValidUtf8(std::string_view text) noexcept {
    const auto* p = reinterpret_cast<const unsigned char*>(text.data());
    const std::size_t n = text.size();
    for (std::size_t i = 0; i < n;) {
        const unsigned c = p[i];
        if (c < 0x80) { ++i; continue; }
        const std::size_t length = c >= 0xc2 && c <= 0xdf ? 2 : c >= 0xe0 && c <= 0xef ? 3 : c >= 0xf0 && c <= 0xf4 ? 4 : 0;
        if (length == 0 || n - i < length) return false;
        for (std::size_t k = 1; k < length; ++k)
            if ((p[i + k] & 0xc0) != 0x80) return false;
        const unsigned second = p[i + 1];
        if ((c == 0xe0 && second < 0xa0) || (c == 0xed && second > 0x9f) || (c == 0xf0 && second < 0x90) || (c == 0xf4 && second > 0x8f)) return false;
        i += length;
    }
    return true;
}
std::string Printable(std::string_view text) {
    constexpr std::size_t limit = 96;
    bool cut = false;
    if (text.size() > limit) {
        std::size_t end = limit;
        while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xc0) == 0x80) --end;
        text = text.substr(0, end);
        cut = true;
    }
    if (!ValidUtf8(text)) return "(not UTF-8)";
    std::string out(text);
    for (auto& c : out)
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) c = '?';
    if (cut) out += "...";
    return out;
}

namespace {
namespace models = arken::file_conversion::v1::models;
namespace tabular = arken::document::v1::tabular;
using models::Value;
using models::ValueKind;

class Cursor {
public:
    // `error` is what running out of bytes means: a truncated file or a corrupt block.
    Cursor(Bytes bytes, Error error) : bytes_(bytes), error_(error) {}
    [[nodiscard]] std::size_t remaining() const noexcept { return bytes_.size() - at_; }
    [[nodiscard]] std::size_t position() const noexcept { return at_; }
    [[nodiscard]] Error exhausted() const noexcept { return error_; }
    [[nodiscard]] Bytes take(std::uint64_t count) {
        if (count > remaining()) Fail(error_);
        const auto part = bytes_.subspan(at_, static_cast<std::size_t>(count));
        at_ += static_cast<std::size_t>(count);
        return part;
    }
    // Zig-zag variable-length integer: at most ten bytes, the tenth at most 1.
    [[nodiscard]] std::int64_t integer() {
        std::uint64_t raw = 0;
        for (unsigned shift = 0;; shift += 7) {
            if (at_ >= bytes_.size()) Fail(error_);
            const auto b = std::to_integer<std::uint64_t>(bytes_[at_++]);
            if (shift == 63 && b > 1) Fail(Error::invalid_value, "a variable-length integer is longer than 64 bits");
            raw |= (b & 0x7f) << shift;
            if (!(b & 0x80)) break;
        }
        return static_cast<std::int64_t>(raw >> 1) ^ -static_cast<std::int64_t>(raw & 1);
    }
    [[nodiscard]] std::uint64_t length() {
        const auto value = integer();
        if (value < 0) Fail(Error::invalid_value, "a length is negative");
        return static_cast<std::uint64_t>(value);
    }

private:
    Bytes bytes_;
    std::size_t at_ = 0;
    Error error_;
};
// Item count of one array or map block; a negative count is followed by the block's byte size.
struct ItemBlock {
    std::uint64_t count = 0;
    bool sized = false;
    std::size_t end = 0;
};
ItemBlock ReadItemBlock(Cursor& in) {
    ItemBlock block;
    const auto count = in.integer();
    if (count >= 0) { block.count = static_cast<std::uint64_t>(count); return block; }
    block.count = std::uint64_t(0) - static_cast<std::uint64_t>(count);
    block.sized = true;
    const auto size = in.length();
    if (size > in.remaining()) {
        if (in.exhausted() == Error::truncated) Fail(Error::truncated); // the file metadata: the file itself ends early
        Fail(Error::invalid_value, "an item block is larger than its container");
    }
    block.end = in.position() + static_cast<std::size_t>(size);
    return block;
}
void CheckItemBlock(const Cursor& in, const ItemBlock& block) {
    if (block.sized && in.position() != block.end) Fail(Error::invalid_value, "an item block does not match its byte size");
}
std::string Text(Bytes bytes) {
    std::string out(bytes.size(), '\0');
    if (!bytes.empty()) std::memcpy(out.data(), bytes.data(), bytes.size());
    return out;
}

// ---- Logical values --------------------------------------------------------
void Pad(std::string& out, std::uint64_t value, int width) {
    char digits[20];
    int n = 0;
    do { digits[n++] = static_cast<char>('0' + value % 10); value /= 10; } while (value);
    for (int i = n; i < width; ++i) out.push_back('0');
    while (n) out.push_back(digits[--n]);
}
bool AppendDate(std::string& out, std::int64_t days) {
    if (days < -719'162 || days > 2'932'896) return false; // 0001-01-01 .. 9999-12-31
    const std::int64_t z = days + 719'468;
    const std::int64_t era = z / 146'097; // z is positive in this range
    const std::int64_t doe = z - era * 146'097;
    const std::int64_t yoe = (doe - doe / 1460 + doe / 36'524 - doe / 146'096) / 365;
    const std::int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const std::int64_t mp = (5 * doy + 2) / 153;
    const std::int64_t month = mp < 10 ? mp + 3 : mp - 9;
    const std::int64_t year = yoe + era * 400 + (month <= 2 ? 1 : 0);
    Pad(out, static_cast<std::uint64_t>(year), 4);
    out.push_back('-');
    Pad(out, static_cast<std::uint64_t>(month), 2);
    out.push_back('-');
    Pad(out, static_cast<std::uint64_t>(doy - (153 * mp + 2) / 5 + 1), 2);
    return true;
}
// The fraction is written at the full precision of the unit, or not at all when it is zero.
void AppendTime(std::string& out, std::uint64_t ticks, std::uint64_t perSecond, int digits) {
    const auto seconds = ticks / perSecond;
    Pad(out, seconds / 3600, 2);
    out.push_back(':');
    Pad(out, seconds / 60 % 60, 2);
    out.push_back(':');
    Pad(out, seconds % 60, 2);
    if (const auto fraction = ticks % perSecond) { out.push_back('.'); Pad(out, fraction, digits); }
}
bool FormatTime(std::string& out, std::int64_t ticks, std::int64_t perSecond, int digits) {
    if (ticks < 0 || ticks >= 86'400 * perSecond) return false;
    AppendTime(out, static_cast<std::uint64_t>(ticks), static_cast<std::uint64_t>(perSecond), digits);
    return true;
}
bool FormatTimestamp(std::string& out, std::int64_t ticks, std::int64_t perSecond, int digits, bool utc) {
    const std::int64_t perDay = 86'400 * perSecond;
    std::int64_t days = ticks / perDay, rest = ticks % perDay;
    if (rest < 0) { rest += perDay; --days; }
    if (!AppendDate(out, days)) return false;
    out.push_back('T');
    AppendTime(out, static_cast<std::uint64_t>(rest), static_cast<std::uint64_t>(perSecond), digits);
    if (utc) out.push_back('Z');
    return true;
}
std::uint32_t Le32(Bytes b, std::size_t at) {
    std::uint32_t v = 0;
    for (std::size_t i = 0; i < 4; ++i) v |= std::to_integer<std::uint32_t>(b[at + i]) << (8 * i);
    return v;
}
// Months, days and milliseconds as ISO 8601; zero parts are left out ("PT0S" for zero).
std::string FormatDuration(Bytes b) {
    const auto months = Le32(b, 0), days = Le32(b, 4), millis = Le32(b, 8);
    std::string out = "P";
    if (months) out += std::to_string(months) + "M";
    if (days) out += std::to_string(days) + "D";
    if (millis || (!months && !days)) {
        out += "T" + std::to_string(millis / 1000);
        if (millis % 1000) { out.push_back('.'); Pad(out, millis % 1000, 3); }
        out.push_back('S');
    }
    return out;
}
std::string FormatUuid(Bytes b) {
    constexpr char hex[] = "0123456789abcdef";
    std::string out;
    for (std::size_t i = 0; i < 16; ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) out.push_back('-');
        const auto v = std::to_integer<unsigned>(b[i]);
        out.push_back(hex[v >> 4]);
        out.push_back(hex[v & 15]);
    }
    return out;
}
// Big-endian two's-complement integer divided by 10^scale, as exact decimal text.
std::string FormatDecimal(Bytes b, std::int64_t scale, std::uint64_t& digitCount) {
    if (b.empty()) Fail(Error::invalid_value, "a decimal has no bytes");
    const bool negative = (std::to_integer<unsigned>(b[0]) & 0x80) != 0;
    const auto sign = negative ? std::byte{0xff} : std::byte{0};
    while (b.size() > 1 && b[0] == sign) b = b.subspan(1); // the lost sign bit is `negative`
    if (b.size() > maximumDecimalBytes) Fail(Error::value_limit, "a decimal is too long");
    std::vector<std::uint32_t> limbs((b.size() + 3) / 4, 0); // least significant first
    for (std::size_t i = 0; i < b.size(); ++i) {
        const auto place = b.size() - 1 - i;
        limbs[place / 4] |= std::to_integer<std::uint32_t>(negative ? ~b[i] : b[i]) << (8 * (place % 4));
    }
    if (negative) { // magnitude = ~x + 1; at most one more limb
        bool carry = true;
        for (auto& limb : limbs) {
            if (!carry) break;
            carry = ++limb == 0;
        }
        if (carry) limbs.push_back(1);
    }
    std::string reversed;
    while (!limbs.empty()) {
        std::uint64_t rest = 0;
        for (std::size_t i = limbs.size(); i-- > 0;) {
            const std::uint64_t v = (rest << 32) | limbs[i];
            limbs[i] = static_cast<std::uint32_t>(v / 1'000'000'000);
            rest = v % 1'000'000'000;
        }
        while (!limbs.empty() && limbs.back() == 0) limbs.pop_back();
        for (int i = 0; i < 9; ++i, rest /= 10) reversed.push_back(static_cast<char>('0' + rest % 10));
    }
    while (reversed.size() > 1 && reversed.back() == '0') reversed.pop_back();
    const bool zero = reversed == "0";
    digitCount = zero ? 0 : reversed.size();
    if (scale > 0) {
        const auto places = static_cast<std::size_t>(scale);
        if (reversed.size() <= places) reversed.append(places + 1 - reversed.size(), '0');
        reversed.insert(places, 1, '.');
    } else if (scale < 0 && !zero) reversed.insert(0, static_cast<std::size_t>(-scale), '0');
    if (negative) reversed.push_back('-');
    std::reverse(reversed.begin(), reversed.end());
    return reversed;
}
std::string Base64(Bytes b) {
    constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((b.size() + 2) / 3 * 4);
    for (std::size_t i = 0; i < b.size(); i += 3) {
        const auto at = [&](std::size_t k) { return i + k < b.size() ? std::to_integer<std::uint32_t>(b[i + k]) : 0u; };
        const std::uint32_t v = (at(0) << 16) | (at(1) << 8) | at(2);
        out.push_back(alphabet[v >> 18]);
        out.push_back(alphabet[(v >> 12) & 63]);
        out.push_back(i + 1 < b.size() ? alphabet[(v >> 6) & 63] : '=');
        out.push_back(i + 2 < b.size() ? alphabet[v & 63] : '=');
    }
    return out;
}

// ---- Values ---------------------------------------------------------------
class Reader {
public:
    Reader(const Limits& limits, Info& info) : limits_(limits), info_(info) {}

    // Reads the container and calls block(cursor, count) for every block, already decompressed.
    template <class Prepare, class Block> void container(Bytes source, Prepare prepare, Block block) {
        if (source.size() > limits_.maximumSourceBytes) Fail(Error::source_limit);
        constexpr unsigned char magic[] = {'O', 'b', 'j', 1};
        for (std::size_t i = 0; i < 3; ++i)
            if (i < source.size() && source[i] != std::byte{magic[i]}) Fail(Error::wrong_magic);
        if (source.size() < 4) Fail(Error::truncated);
        if (source[3] != std::byte{magic[3]}) Fail(Error::unsupported_version);
        Cursor file(source.subspan(4), Error::truncated);
        const Codec codec = metadata(file);
        const Bytes sync = file.take(16);
        prepare();
        std::uint64_t expanded = 0;
        while (file.remaining() > 0) {
            const auto count = file.integer(), size = file.integer();
            if (count < 0 || size < 0) Fail(Error::invalid_block, "a block count or size is negative");
            if (static_cast<std::uint64_t>(size) > file.remaining()) Fail(Error::truncated);
            const Bytes stored = file.take(static_cast<std::uint64_t>(size));
            const Bytes marker = file.take(16);
            if (!std::equal(marker.begin(), marker.end(), sync.begin())) Fail(Error::sync_mismatch);
            if (++info_.blocks > limits_.maximumItems) Fail(Error::item_limit);
            if (count == 0 && size == 0) continue;
            const auto maximum = std::min(limits_.maximumBlockBytes, limits_.maximumModelBytes - expanded);
            Bytes bytes = stored;
            if (codec == Codec::deflate) bytes = decompressor_.deflate(stored, maximum);
            if (codec == Codec::snappy) bytes = decompressor_.snappy(stored, maximum);
            if (bytes.size() > maximum) Fail(Error::expansion_limit);
            expanded += bytes.size();
            Cursor in(bytes, Error::invalid_block);
            block(in, static_cast<std::uint64_t>(count));
            if (in.remaining() > 0) Fail(Error::invalid_block, "a block holds more bytes than its records");
            info_.records += static_cast<std::uint64_t>(count);
        }
    }
    [[nodiscard]] const Schema& schema() const noexcept { return schema_; }
    [[nodiscard]] const Type& typeAt(std::uint32_t index) const noexcept { return schema_.types[index]; }

    void item() {
        if (items_ >= limits_.maximumItems) Fail(Error::item_limit);
        ++items_;
    }
    void charge(std::uint64_t bytes) {
        if (bytes > limits_.maximumModelBytes - model_) Fail(Error::model_limit);
        model_ += bytes;
    }
    // Resolves a union to the branch that the data selects.
    [[nodiscard]] std::uint32_t resolve(Cursor& in, std::uint32_t index) {
        const auto& type = typeAt(index);
        if (type.kind != Kind::unionType) return index;
        const auto branch = in.integer();
        if (branch < 0 || static_cast<std::uint64_t>(branch) >= type.branches.size()) Fail(Error::invalid_value, "a union branch does not exist");
        const auto chosen = type.branches[static_cast<std::size_t>(branch)];
        if (type.valueBranches > 1 && typeAt(chosen).kind != Kind::null) ++info_.unionBranchesDropped;
        return chosen;
    }
    // depth: nesting level of `out` in the model. The caller has charged the node itself.
    void value(Cursor& in, std::uint32_t index, std::uint32_t depth, Value& out) {
        if (depth > models::maximumValueDepth) Fail(Error::depth_limit);
        const auto& type = typeAt(resolve(in, index));
        switch (type.kind) {
            case Kind::record:
                out = Value::Object();
                out.object.reserve(std::min<std::size_t>(type.fields.size(), 1024));
                for (const auto& field : type.fields) {
                    item();
                    charge(sizeof(models::Member) + field.name.size());
                    out.object.push_back({field.name, {}});
                    value(in, field.type, depth + 1, out.object.back().value);
                }
                return;
            case Kind::array:
                out = Value::Array();
                for (auto block = ReadItemBlock(in); block.count; block = ReadItemBlock(in)) {
                    for (std::uint64_t i = 0; i < block.count; ++i) {
                        item();
                        charge(sizeof(Value));
                        out.array.emplace_back();
                        value(in, type.item, depth + 1, out.array.back());
                    }
                    CheckItemBlock(in, block);
                }
                return;
            case Kind::map:
                out = Value::Object();
                for (auto block = ReadItemBlock(in); block.count; block = ReadItemBlock(in)) {
                    for (std::uint64_t i = 0; i < block.count; ++i) {
                        item();
                        const auto key = in.take(in.length());
                        charge(sizeof(models::Member) + key.size());
                        out.object.push_back({utf8(key), {}});
                        value(in, type.item, depth + 1, out.object.back().value);
                    }
                    CheckItemBlock(in, block);
                }
                uniqueKeys(out);
                return;
            default: scalar(in, type, out);
        }
    }
    // Everything except records, arrays, maps and unions.
    void scalar(Cursor& in, const Type& type, Value& out) {
        switch (type.kind) {
            case Kind::null: out = Value::Null(); return;
            case Kind::boolean: {
                const auto b = std::to_integer<unsigned>(in.take(1)[0]);
                if (b > 1) Fail(Error::invalid_value, "a boolean is neither 0 nor 1");
                out = Value::Boolean(b == 1);
                return;
            }
            case Kind::int32: case Kind::int64: {
                const auto v = in.integer();
                if (type.kind == Kind::int32 && (v < INT32_MIN || v > INT32_MAX)) Fail(Error::invalid_value, "an int is outside 32 bits");
                integer(type, v, out);
                return;
            }
            case Kind::float32: out = Value::Real(static_cast<double>(std::bit_cast<float>(Le32(in.take(4), 0)))); return;
            case Kind::float64: {
                const auto b = in.take(8);
                out = Value::Real(std::bit_cast<double>(std::uint64_t(Le32(b, 0)) | (std::uint64_t(Le32(b, 4)) << 32)));
                return;
            }
            case Kind::string: {
                const auto b = in.take(in.length());
                charge(b.size());
                out = Value::Text(utf8(b));
                return;
            }
            case Kind::enumeration: {
                const auto v = in.integer();
                if (v < 0 || static_cast<std::uint64_t>(v) >= type.symbols.size()) Fail(Error::invalid_value, "an enum index has no symbol");
                const auto& symbol = type.symbols[static_cast<std::size_t>(v)];
                charge(symbol.size());
                out = Value::Text(symbol);
                return;
            }
            case Kind::bytes: binary(type, in.take(in.length()), out); return;
            case Kind::fixed: binary(type, in.take(type.size), out); return;
            default: Fail(Error::invalid_schema);
        }
    }

private:
    Codec metadata(Cursor& file) {
        std::string schema, codec = "null";
        bool haveSchema = false, haveCodec = false;
        std::uint64_t entries = 0;
        for (auto block = ReadItemBlock(file); block.count; block = ReadItemBlock(file)) {
            for (std::uint64_t i = 0; i < block.count; ++i) {
                if (++entries > limits_.maximumMetadataEntries) Fail(Error::invalid_metadata, "too many metadata entries");
                const auto key = Text(file.take(file.length()));
                const auto value = file.take(file.length());
                if (key == "avro.schema") {
                    if (haveSchema) Fail(Error::invalid_metadata, "the schema is given twice");
                    if (value.size() > limits_.maximumSchemaBytes) Fail(Error::schema_limit);
                    haveSchema = true;
                    schema = Text(value);
                } else if (key == "avro.codec") {
                    if (haveCodec) Fail(Error::invalid_metadata, "the codec is given twice");
                    haveCodec = true;
                    codec = Printable(Text(value.first(std::min<std::size_t>(value.size(), 64))));
                } else ++info_.metadataDropped;
            }
            CheckItemBlock(file, block);
        }
        if (!haveSchema) Fail(Error::missing_schema);
        if (codec.empty()) codec = "null"; // written by some producers for "no codec"
        if (codec != "null" && codec != "deflate" && codec != "snappy") Fail(Error::unsupported_codec, "codec '" + codec + "'");
        info_.codec = codec;
        schema_ = ParseSchema(schema, limits_, info_);
        const auto& root = typeAt(schema_.root);
        info_.schemaName = root.name.empty() ? std::string(KindName(root.kind)) : Printable(root.name);
        return codec == "null" ? Codec::null : codec == "deflate" ? Codec::deflate : Codec::snappy;
    }
    static std::string utf8(Bytes bytes) {
        auto text = Text(bytes);
        if (!ValidUtf8(text)) Fail(Error::invalid_utf8);
        return text;
    }
    void uniqueKeys(const Value& map) {
        if (map.object.size() < 2) return;
        names_.clear();
        for (const auto& member : map.object) names_.push_back(member.name);
        std::sort(names_.begin(), names_.end());
        if (std::adjacent_find(names_.begin(), names_.end()) != names_.end()) Fail(Error::duplicate_key);
    }
    void temporal(bool ok, std::string text, std::int64_t raw, Value& out) {
        if (ok) { charge(text.size()); out = Value::Timestamp(std::move(text)); return; }
        ++info_.datesOutOfRange;
        out = Value::Integer(raw);
    }
    void integer(const Type& type, std::int64_t v, Value& out) {
        std::string text;
        bool ok = false;
        switch (type.logical) {
            case Logical::date: ok = AppendDate(text, v); break;
            case Logical::timeMillis: ok = FormatTime(text, v, 1000, 3); break;
            case Logical::timeMicros: ok = FormatTime(text, v, 1'000'000, 6); break;
            case Logical::timestampMillis: ok = FormatTimestamp(text, v, 1000, 3, true); break;
            case Logical::timestampMicros: ok = FormatTimestamp(text, v, 1'000'000, 6, true); break;
            case Logical::timestampNanos: ok = FormatTimestamp(text, v, 1'000'000'000, 9, true); break;
            case Logical::localTimestampMillis: ok = FormatTimestamp(text, v, 1000, 3, false); break;
            case Logical::localTimestampMicros: ok = FormatTimestamp(text, v, 1'000'000, 6, false); break;
            case Logical::localTimestampNanos: ok = FormatTimestamp(text, v, 1'000'000'000, 9, false); break;
            default: out = Value::Integer(v); return;
        }
        temporal(ok, std::move(text), v, out);
    }
    void binary(const Type& type, Bytes b, Value& out) {
        std::string text;
        std::uint64_t digits = 0;
        switch (type.logical) {
            case Logical::decimal:
                text = FormatDecimal(b, type.scale, digits);
                if (digits > type.precision) ++info_.decimalsOverPrecision;
                break;
            case Logical::bigDecimal: { // Avro bytes (the unscaled value) followed by an int scale
                Cursor in(b, Error::invalid_value);
                const auto unscaled = in.take(in.length());
                const auto scale = in.integer();
                if (in.remaining()) Fail(Error::invalid_value, "a big-decimal has trailing bytes");
                if (scale < -4096 || scale > 4096) Fail(Error::value_limit, "a big-decimal scale is too large");
                text = FormatDecimal(unscaled, scale, digits);
                break;
            }
            case Logical::duration: text = FormatDuration(b); break;
            case Logical::uuid: text = FormatUuid(b); break;
            default:
                charge(b.size());
                out = Value::Bytes(std::vector<std::byte>(b.begin(), b.end()));
                return;
        }
        charge(text.size());
        out = Value::Text(std::move(text));
    }
    const Limits limits_;
    Info& info_;
    Schema schema_;
    Decompressor decompressor_;
    std::vector<std::string_view> names_;
    std::uint64_t items_ = 0, model_ = 0;
};

// ---- Table ----------------------------------------------------------------
using tabular::CellKind;
using tabular::TableCell;

class TableReader {
public:
    TableReader(Reader& reader, const TableOptions& options, const Limits& limits, Info& info, tabular::Table& table)
        : reader_(reader), options_(options), limits_(limits), info_(info), table_(table) {}

    void prepare() {
        const auto& root = reader_.typeAt(reader_.schema().root);
        if (root.kind != Kind::record) Fail(Error::not_records, "the root type is " + std::string(KindName(root.kind)));
        std::vector<TableCell> header;
        const auto column = [&](std::string name) {
            if (header.size() >= limits_.maximumColumns) Fail(Error::column_limit);
            reader_.item();
            reader_.charge(sizeof(TableCell) + name.size());
            header.push_back({CellKind::text, std::move(name), {}});
        };
        for (const auto& field : root.fields) {
            Slot slot;
            slot.type = field.type;
            if (scalar(field.type)) { column(field.name); slots_.push_back(slot); continue; }
            const auto nested = recordOf(field.type);
            if (!nested) refuse(field.name, field.type);
            if (!options_.flatten) Fail(Error::nested_schema, "field '" + Printable(field.name) + "' is a record (option flatten expands one level)");
            slot.record = nested;
            for (const auto& inner : reader_.typeAt(*nested).fields) {
                const auto name = field.name + "." + inner.name;
                if (!scalar(inner.type)) refuse(name, inner.type);
                column(name);
            }
            ++info_.flattenedFields;
            slots_.push_back(slot);
        }
        if (header.empty()) Fail(Error::nested_schema, "the record has no columns");
        std::vector<std::string_view> names;
        for (const auto& cell : header) names.push_back(cell.value);
        std::sort(names.begin(), names.end());
        if (const auto it = std::adjacent_find(names.begin(), names.end()); it != names.end())
            Fail(Error::duplicate_column, "column '" + Printable(*it) + "'");
        info_.columns = table_.columns = header.size();
        table_.rows.push_back(std::move(header));
    }
    void block(Cursor& in, std::uint64_t count) {
        for (std::uint64_t i = 0; i < count; ++i) {
            reader_.charge(sizeof(std::vector<TableCell>));
            table_.rows.emplace_back();
            auto& row = table_.rows.back();
            row.reserve(static_cast<std::size_t>(table_.columns));
            for (const auto& slot : slots_) {
                if (!slot.record) { cell(in, slot.type, row); continue; }
                const auto& chosen = reader_.typeAt(reader_.resolve(in, slot.type));
                const auto& fields = reader_.typeAt(*slot.record).fields;
                if (fields.empty()) reader_.item(); // no cells and perhaps no data: still bounded work per row
                for (const auto& inner : fields) {
                    if (chosen.kind == Kind::null) add(row);
                    else cell(in, inner.type, row);
                }
            }
        }
    }

private:
    struct Slot {
        std::uint32_t type = 0;
        std::optional<std::uint32_t> record; // flattened record, possibly behind a union with null
    };
    [[nodiscard]] static bool scalarKind(Kind kind) noexcept {
        return kind != Kind::record && kind != Kind::array && kind != Kind::map && kind != Kind::unionType;
    }
    [[nodiscard]] bool scalar(std::uint32_t index) const {
        const auto& type = reader_.typeAt(index);
        if (type.kind != Kind::unionType) return scalarKind(type.kind);
        for (const auto branch : type.branches)
            if (!scalarKind(reader_.typeAt(branch).kind)) return false;
        return true;
    }
    [[nodiscard]] std::optional<std::uint32_t> recordOf(std::uint32_t index) const {
        const auto& type = reader_.typeAt(index);
        if (type.kind == Kind::record) return index;
        if (type.kind != Kind::unionType || type.valueBranches != 1) return std::nullopt;
        for (const auto branch : type.branches)
            if (reader_.typeAt(branch).kind == Kind::record) return branch;
        return std::nullopt;
    }
    [[noreturn]] void refuse(std::string_view name, std::uint32_t index) const {
        const auto& type = reader_.typeAt(index);
        auto kind = type.kind;
        if (kind == Kind::unionType)
            for (const auto branch : type.branches)
                if (!scalarKind(reader_.typeAt(branch).kind)) { kind = reader_.typeAt(branch).kind; break; }
        const auto what = KindName(kind);
        Fail(Error::nested_schema, "field '" + Printable(name) + "' holds " + (kind == Kind::array ? "an " : "a ") + std::string(what)
            + (type.kind == Kind::unionType && type.valueBranches > 1 ? " in a union" : ""));
    }
    TableCell& add(std::vector<TableCell>& row) {
        reader_.item();
        reader_.charge(sizeof(TableCell));
        return row.emplace_back();
    }
    void cell(Cursor& in, std::uint32_t index, std::vector<TableCell>& row) {
        auto& out = add(row);
        const auto& type = reader_.typeAt(reader_.resolve(in, index));
        Value value;
        reader_.scalar(in, type, value);
        switch (value.kind) {
            case ValueKind::boolean: out.kind = CellKind::boolean; out.value = value.boolean ? "true" : "false"; return;
            case ValueKind::integer: out.kind = CellKind::number; out.value = std::to_string(value.integer); break;
            case ValueKind::real: real(value.real, type.kind == Kind::float32, out); break;
            case ValueKind::text:
                out.kind = type.logical == Logical::decimal || type.logical == Logical::bigDecimal ? CellKind::number : CellKind::text;
                out.value = std::move(value.text);
                return;
            case ValueKind::timestamp:
                // The table model's date grammar has no zone, so UTC instants stay text with their Z.
                out.kind = value.text.back() == 'Z' ? CellKind::text : CellKind::date;
                out.value = std::move(value.text);
                return;
            case ValueKind::bytes:
                out.kind = CellKind::text;
                out.value = Base64(value.bytes);
                ++info_.binaryCells;
                break;
            default: return;
        }
        reader_.charge(out.value.size());
    }
    static void real(double value, bool single, TableCell& out) {
        if (!std::isfinite(value)) {
            out.kind = CellKind::text;
            out.value = std::isnan(value) ? "NaN" : value < 0 ? "-Infinity" : "Infinity";
            return;
        }
        char text[40]; // shortest form that reads back as the same float or double
        const auto end = single ? arken::number_text::ToChars(text, text + sizeof text, static_cast<float>(value))
                                : arken::number_text::ToChars(text, text + sizeof text, value);
        out.kind = CellKind::number;
        out.value.assign(text, end.ptr);
    }
    Reader& reader_;
    const TableOptions& options_;
    const Limits& limits_;
    Info& info_;
    tabular::Table& table_;
    std::vector<Slot> slots_;
};

template <class Result, class Work> Result Guard(Work work) noexcept {
    const auto failed = [](Error error, std::string detail) noexcept {
        Result result;
        result.error = error;
        result.detail = std::move(detail);
        return result;
    };
    try {
        Result result;
        work(result);
        return result;
    } catch (Failure& failure) {
        return failed(failure.error, std::move(failure.detail));
    } catch (const std::bad_alloc&) {
        return failed(Error::allocation_failed, {});
    } catch (const std::length_error&) {
        return failed(Error::allocation_failed, {});
    }
}
} // namespace
} // namespace detail

DecodeResult Decode(std::span<const std::byte> source, const Limits& limits) noexcept {
    return detail::Guard<DecodeResult>([&](DecodeResult& result) {
        using arken::file_conversion::v1::models::Value;
        detail::Reader reader(limits, result.info);
        result.value = Value::Array();
        auto& list = result.value.array;
        reader.container(source, [] {}, [&](detail::Cursor& in, std::uint64_t count) {
            for (std::uint64_t i = 0; i < count; ++i) {
                reader.item();
                reader.charge(sizeof(Value));
                list.emplace_back();
                reader.value(in, reader.schema().root, 2, list.back());
            }
        });
    });
}
TableResult DecodeTable(std::span<const std::byte> source, const TableOptions& options, const Limits& limits) noexcept {
    return detail::Guard<TableResult>([&](TableResult& result) {
        detail::Reader reader(limits, result.info);
        detail::TableReader table(reader, options, limits, result.info, result.table);
        reader.container(source, [&] { table.prepare(); }, [&](detail::Cursor& in, std::uint64_t count) { table.block(in, count); });
    });
}

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::source_limit: return "source_limit";
        case Error::truncated: return "truncated";
        case Error::wrong_magic: return "wrong_magic";
        case Error::unsupported_version: return "unsupported_version";
        case Error::invalid_metadata: return "invalid_metadata";
        case Error::missing_schema: return "missing_schema";
        case Error::invalid_schema: return "invalid_schema";
        case Error::schema_limit: return "schema_limit";
        case Error::depth_limit: return "depth_limit";
        case Error::unsupported_codec: return "unsupported_codec";
        case Error::sync_mismatch: return "sync_mismatch";
        case Error::invalid_block: return "invalid_block";
        case Error::corrupt_data: return "corrupt_data";
        case Error::checksum_mismatch: return "checksum_mismatch";
        case Error::expansion_limit: return "expansion_limit";
        case Error::item_limit: return "item_limit";
        case Error::model_limit: return "model_limit";
        case Error::invalid_value: return "invalid_value";
        case Error::value_limit: return "value_limit";
        case Error::invalid_utf8: return "invalid_utf8";
        case Error::duplicate_key: return "duplicate_key";
        case Error::not_records: return "not_records";
        case Error::nested_schema: return "nested_schema";
        case Error::duplicate_column: return "duplicate_column";
        case Error::column_limit: return "column_limit";
        case Error::allocation_failed: return "allocation_failed";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "Avro data converted.";
        case Error::source_limit: return "The Avro file is larger than this conversion admits.";
        case Error::truncated: return "The Avro file is truncated.";
        case Error::wrong_magic: return "The file is not an Avro object container file.";
        case Error::unsupported_version: return "Only version 1 of the Avro object container format is supported.";
        case Error::invalid_metadata: return "The Avro file metadata is inconsistent.";
        case Error::missing_schema: return "The Avro file does not name its schema.";
        case Error::invalid_schema: return "The Avro schema is invalid.";
        case Error::schema_limit: return "The Avro schema is larger than this conversion admits.";
        case Error::depth_limit: return "The Avro schema or data is nested too deeply.";
        case Error::unsupported_codec: return "Only the null, deflate and snappy Avro codecs are supported.";
        case Error::sync_mismatch: return "An Avro block does not end with the file's sync marker.";
        case Error::invalid_block: return "An Avro block does not match its declared count and size.";
        case Error::corrupt_data: return "The compressed data of an Avro block is corrupt.";
        case Error::checksum_mismatch: return "The checksum of a snappy Avro block does not match.";
        case Error::expansion_limit: return "The decompressed Avro data is larger than this conversion admits.";
        case Error::item_limit: return "The Avro file holds more values than this conversion admits.";
        case Error::model_limit: return "The decoded Avro data needs more memory than this conversion admits.";
        case Error::invalid_value: return "An Avro value is invalid.";
        case Error::value_limit: return "An Avro decimal is larger than this conversion admits.";
        case Error::invalid_utf8: return "An Avro string is not valid UTF-8.";
        case Error::duplicate_key: return "An Avro map repeats a key.";
        case Error::not_records: return "A table needs an Avro file of records.";
        case Error::nested_schema: return "The Avro schema does not fit a table.";
        case Error::duplicate_column: return "Two Avro fields give the same column name.";
        case Error::column_limit: return "The Avro schema has more columns than this conversion admits.";
        case Error::allocation_failed: return "The Avro conversion ran out of memory.";
    }
    return "Avro conversion failed.";
}
} // namespace arken::fmt::avro
