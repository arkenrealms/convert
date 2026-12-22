#include "detail.hpp"
#include <limits>

// Thrift compact protocol, only what the Parquet footer and page headers need. Unknown fields
// are skipped; a known field with the wrong wire type is a failure. Structures nest at most
// `maximumDepth` deep and every element count is checked against the bytes that remain.
namespace arken::fmt::parquet::detail {
namespace {
enum Wire : std::uint8_t {
    stop = 0, yes = 1, no = 2, i8 = 3, i16 = 4, i32 = 5, i64 = 6, real = 7, binary = 8, list = 9, set = 10, map = 11,
    structure = 12, uuid = 13
};
constexpr unsigned maximumDepth = 24;

class Reader {
public:
    Reader(Bytes data, Error error) noexcept : data_(data), error_(error) {}
    [[nodiscard]] std::size_t position() const noexcept { return at_; }
    [[noreturn]] void bad() const { Raise(error_); }

    // Calls field(id, wire) for each field; the callback returns false to have it skipped.
    template <class F> void fields(F&& field) {
        if (++depth_ > maximumDepth) bad();
        std::int32_t last = 0;
        for (;;) {
            const auto head = byte();
            const auto wire = std::uint8_t(head & 15);
            if (wire == stop) {
                if (head != 0) bad();
                break;
            }
            std::int64_t id = 0;
            if (head >> 4) id = last + (head >> 4);
            else id = ZigZag(varint());
            if (id < std::numeric_limits<std::int16_t>::min() || id > std::numeric_limits<std::int16_t>::max()) bad();
            last = static_cast<std::int32_t>(id);
            if (!field(last, wire)) skip(wire, false);
        }
        --depth_;
    }
    template <class F> void structs(std::uint8_t wire, std::uint64_t maximum, F&& element) {
        std::uint8_t inner = 0;
        const auto count = listHeader(wire, inner);
        if (count && inner != structure) bad();
        if (count > maximum) Raise(Error::metadata_limit);
        for (std::uint64_t i = 0; i < count; ++i) element();
    }
    std::uint64_t listHeader(std::uint8_t wire, std::uint8_t& inner) {
        if (wire != list && wire != set) bad();
        const auto head = byte();
        inner = head & 15;
        std::uint64_t count = head >> 4;
        if (count == 15) count = varint();
        if (count > data_.size() - at_) bad(); // every element takes at least one byte
        return count;
    }
    [[nodiscard]] std::int64_t integer(std::uint8_t wire) {
        if (wire == i8) return static_cast<std::int8_t>(byte());
        if (wire != i16 && wire != i32 && wire != i64) bad();
        return ZigZag(varint());
    }
    [[nodiscard]] std::int32_t integer32(std::uint8_t wire) {
        const auto value = integer(wire);
        if (value < std::numeric_limits<std::int32_t>::min() || value > std::numeric_limits<std::int32_t>::max()) bad();
        return static_cast<std::int32_t>(value);
    }
    [[nodiscard]] bool boolean(std::uint8_t wire) const {
        if (wire != yes && wire != no) bad();
        return wire == yes;
    }
    [[nodiscard]] std::string_view text(std::uint8_t wire) {
        if (wire != binary) bad();
        const auto size = varint();
        if (size > data_.size() - at_) bad();
        const auto* first = reinterpret_cast<const char*>(data_.data() + at_);
        at_ += static_cast<std::size_t>(size);
        return {first, static_cast<std::size_t>(size)};
    }
    void skip(std::uint8_t wire, bool element) {
        switch (wire) {
            case yes: case no:
                if (element) advance(1);
                break;
            case i8: advance(1); break;
            case i16: case i32: case i64: (void)varint(); break;
            case real: advance(8); break;
            case binary: (void)text(wire); break;
            case uuid: advance(16); break;
            case list: case set: {
                enter();
                std::uint8_t inner = 0;
                const auto count = listHeader(wire, inner);
                for (std::uint64_t i = 0; i < count; ++i) skip(inner, true);
                --depth_;
                break;
            }
            case map: {
                enter();
                const auto count = varint();
                if (count > data_.size() - at_) bad();
                if (count) {
                    const auto kinds = byte();
                    for (std::uint64_t i = 0; i < count; ++i) {
                        skip(kinds >> 4, true);
                        skip(kinds & 15, true);
                    }
                }
                --depth_;
                break;
            }
            case structure: fields([](std::int32_t, std::uint8_t) { return false; }); break;
            default: bad();
        }
    }
private:
    void enter() { if (++depth_ > maximumDepth) bad(); }
    void advance(std::size_t n) {
        if (n > data_.size() - at_) bad();
        at_ += n;
    }
    std::uint8_t byte() {
        if (at_ >= data_.size()) bad();
        return data_[at_++];
    }
    std::uint64_t varint() {
        std::uint64_t value = 0;
        if (!Varint(data_, at_, value)) bad();
        return value;
    }
    Bytes data_;
    Error error_;
    std::size_t at_ = 0;
    unsigned depth_ = 0;
};

unsigned TimeUnit(Reader& in, std::uint8_t wire) {
    if (wire != structure) in.bad();
    unsigned digits = 0;
    in.fields([&](std::int32_t id, std::uint8_t) {
        if (id >= 1 && id <= 3) digits = unsigned(id) * 3;
        return false;
    });
    return digits;
}
Annotation ParseLogical(Reader& in, std::uint8_t wire) {
    Annotation out;
    if (wire != structure) in.bad();
    in.fields([&](std::int32_t id, std::uint8_t inner) {
        if (inner != structure) in.bad();
        out = {};
        switch (id) {
            case 1: case 4: out.kind = Logical::string; return false; // STRING, ENUM
            case 2: case 3: out.kind = Logical::none; return false;   // MAP, LIST annotate groups
            case 5:
                out.kind = Logical::decimal;
                in.fields([&](std::int32_t f, std::uint8_t w) {
                    if (f == 1) out.scale = in.integer32(w);
                    else if (f == 2) out.precision = in.integer32(w);
                    else return false;
                    return true;
                });
                return true;
            case 6: out.kind = Logical::date; return false;
            case 7: case 8:
                out.kind = id == 7 ? Logical::time : Logical::timestamp;
                in.fields([&](std::int32_t f, std::uint8_t w) {
                    if (f == 1) out.utc = in.boolean(w);
                    else if (f == 2) out.fraction = TimeUnit(in, w);
                    else return false;
                    return true;
                });
                if (!out.fraction) out.kind = Logical::ignored;
                return true;
            case 10:
                out.kind = Logical::integer;
                in.fields([&](std::int32_t f, std::uint8_t w) {
                    if (f == 1) {
                        const auto bits = in.integer32(w);
                        out.bits = bits == 8 || bits == 16 || bits == 32 || bits == 64 ? unsigned(bits) : 0;
                    } else if (f == 2) out.isSigned = in.boolean(w);
                    else return false;
                    return true;
                });
                if (!out.bits) out.kind = Logical::ignored;
                return true;
            case 11: out.kind = Logical::none; return false; // UNKNOWN: an always-null column
            case 12: out.kind = Logical::json; return false;
            case 13: case 17: case 18: out.kind = Logical::binary; return false; // BSON, GEOMETRY, GEOGRAPHY
            case 14: out.kind = Logical::uuid; return false;
            case 15: out.kind = Logical::float16; return false;
            default: out.kind = Logical::ignored; return false;
        }
    });
    return out;
}
SchemaElement ParseElement(Reader& in) {
    SchemaElement out;
    in.fields([&](std::int32_t id, std::uint8_t wire) {
        switch (id) {
            case 1: out.type = in.integer32(wire); return true;
            case 2: out.typeLength = in.integer32(wire); return true;
            case 3: out.repetition = in.integer32(wire); return true;
            case 4: out.name = in.text(wire); return true;
            case 5: out.children = in.integer32(wire); return true;
            case 6: out.converted = in.integer32(wire); return true;
            case 7: out.scale = in.integer32(wire); return true;
            case 8: out.precision = in.integer32(wire); return true;
            case 10: out.logical = ParseLogical(in, wire); return true;
            default: return false;
        }
    });
    return out;
}
void ParseColumnMetadata(Reader& in, ColumnChunk& out) {
    out.hasMetadata = true;
    in.fields([&](std::int32_t id, std::uint8_t wire) {
        switch (id) {
            case 1: out.type = in.integer32(wire); return true;
            case 3: {
                std::uint8_t inner = 0;
                const auto count = in.listHeader(wire, inner);
                if (count && inner != binary) in.bad();
                for (std::uint64_t i = 0; i < count; ++i) {
                    const auto part = in.text(binary);
                    if (i == 0) out.path = part;
                }
                out.pathParts = static_cast<std::uint32_t>(count);
                return true;
            }
            case 4: out.codec = in.integer32(wire); return true;
            case 5: out.values = in.integer(wire); return true;
            case 7: out.compressedBytes = in.integer(wire); return true;
            case 9: out.dataOffset = in.integer(wire); return true;
            case 11: out.dictionaryOffset = in.integer(wire); return true;
            default: return false;
        }
    });
}
ColumnChunk ParseChunk(Reader& in) {
    ColumnChunk out;
    in.fields([&](std::int32_t id, std::uint8_t wire) {
        switch (id) {
            case 1: out.external = !in.text(wire).empty(); return true;
            case 3:
                if (wire != structure) in.bad();
                ParseColumnMetadata(in, out);
                return true;
            case 8: out.encrypted = true; return false;
            default: return false;
        }
    });
    return out;
}
} // namespace

bool Varint(Bytes data, std::size_t& at, std::uint64_t& value) noexcept {
    value = 0;
    for (unsigned shift = 0; shift < 70; shift += 7) {
        if (at >= data.size()) return false;
        const auto b = data[at++];
        if (shift == 63 && b > 1) return false;
        value |= std::uint64_t(b & 0x7f) << shift;
        if (!(b & 0x80)) return true;
    }
    return false;
}

FileMetadata ParseMetadata(Bytes footer, const Limits& limits) {
    Reader in(footer, Error::malformed_metadata);
    FileMetadata out;
    std::uint64_t chunks = 0;
    // A nested file may have more elements than columns; it still has to be named as nested.
    const auto maximumElements = limits.maximumColumns > 1'000'000 ? 4'000'001 : limits.maximumColumns * 4 + 1;
    in.fields([&](std::int32_t id, std::uint8_t wire) {
        switch (id) {
            case 2:
                out.schema.clear();
                in.structs(wire, maximumElements, [&] { out.schema.push_back(ParseElement(in)); });
                return true;
            case 3: out.rows = in.integer(wire); return true;
            case 4:
                out.rowGroups.clear();
                in.structs(wire, limits.maximumColumnChunks, [&] {
                    RowGroup group;
                    in.fields([&](std::int32_t field, std::uint8_t w) {
                        if (field == 1) {
                            group.chunks.clear();
                            in.structs(w, limits.maximumColumnChunks - chunks, [&] {
                                ++chunks;
                                group.chunks.push_back(ParseChunk(in));
                            });
                        } else if (field == 3) group.rows = in.integer(w);
                        else return false;
                        return true;
                    });
                    out.rowGroups.push_back(std::move(group));
                });
                return true;
            case 5: {
                std::uint8_t inner = 0;
                const auto count = in.listHeader(wire, inner);
                for (std::uint64_t i = 0; i < count; ++i) in.skip(inner, true);
                out.keyValues = count;
                return true;
            }
            case 6: out.createdBy = in.text(wire); return true;
            case 8: out.encrypted = true; return false;
            default: return false;
        }
    });
    // Only a signed plaintext footer has anything (nonce and tag) after the structure.
    if (in.position() != footer.size() && !out.encrypted) in.bad();
    return out;
}

PageHeader ParsePageHeader(Bytes data, std::size_t& size) {
    Reader in(data, Error::malformed_page);
    PageHeader out;
    in.fields([&](std::int32_t id, std::uint8_t wire) {
        switch (id) {
            case 1: out.type = in.integer32(wire); return true;
            case 2: out.uncompressed = in.integer32(wire); return true;
            case 3: out.compressed = in.integer32(wire); return true;
            case 4: out.crc = static_cast<std::uint32_t>(in.integer32(wire)); return true;
            case 5: case 7: case 8:
                if (wire != structure) in.bad();
                if (out.hasBody) in.bad(); // one body per header
                if ((id == 5 && out.type != 0) || (id == 7 && out.type != 2) || (id == 8 && out.type != 3)) return false;
                out.hasBody = true;
                in.fields([&](std::int32_t field, std::uint8_t w) {
                    if (field == 1) out.values = in.integer32(w);
                    else if (id != 8 && field == 2) out.encoding = in.integer32(w);
                    else if (id == 5 && field == 3) out.definitionEncoding = in.integer32(w);
                    else if (id == 8 && field == 2) out.nulls = in.integer32(w);
                    else if (id == 8 && field == 3) out.rows = in.integer32(w);
                    else if (id == 8 && field == 4) out.encoding = in.integer32(w);
                    else if (id == 8 && field == 5) out.definitionBytes = in.integer32(w);
                    else if (id == 8 && field == 6) out.repetitionBytes = in.integer32(w);
                    else if (id == 8 && field == 7) out.isCompressed = in.boolean(w);
                    else return false;
                    return true;
                });
                return true;
            default: return false;
        }
    });
    size = in.position();
    return out;
}
} // namespace arken::fmt::parquet::detail
