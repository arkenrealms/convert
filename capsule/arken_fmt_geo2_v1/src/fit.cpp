#include "fit_profile.hpp"
#include "internal.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

// Garmin FIT binary protocol reader: activity and course files.
namespace arken::fmt::geo2 {
namespace detail {
namespace {
using fit::FieldSpec;
using fit::Kind;
constexpr std::int64_t fitEpoch = 631065600; // 1989-12-31T00:00:00Z
constexpr std::uint32_t firstAbsoluteTime = 0x10000000; // smaller values count from power-on

std::uint16_t Crc16(registry::Bytes bytes) noexcept {
    constexpr std::array<std::uint16_t, 16> table{0x0000, 0xCC01, 0xD801, 0x1400, 0xF001, 0x3C00, 0x2800, 0xE401, 0xA001, 0x6C00, 0x7800,
        0xB401, 0x5000, 0x9C01, 0x8801, 0x4400};
    std::uint16_t crc = 0;
    for (const auto b : bytes) {
        const auto v = std::to_integer<std::uint8_t>(b);
        crc = static_cast<std::uint16_t>((crc >> 4) ^ table[crc & 15] ^ table[v & 15]);
        crc = static_cast<std::uint16_t>((crc >> 4) ^ table[crc & 15] ^ table[v >> 4]);
    }
    return crc;
}
std::uint32_t Little(registry::Bytes bytes, std::size_t at, std::size_t size) noexcept {
    std::uint32_t v = 0;
    for (std::size_t i = 0; i < size; ++i) v |= std::uint32_t(std::to_integer<std::uint8_t>(bytes[at + i])) << (8 * i);
    return v;
}
template <std::size_t N> std::optional<std::string_view> NameOf(const std::array<fit::EnumName, N>& names, std::int64_t value) {
    for (const auto& known : names)
        if (known.value == value) return known.name;
    return std::nullopt;
}

struct BaseType {
    std::uint8_t size;
    bool isSigned, isReal, zeroInvalid;
};
// Indexed by the low five bits of the base type byte: enum, sint8, uint8, sint16, uint16, sint32, uint32,
// string, float32, float64, uint8z, uint16z, uint32z, byte, sint64, uint64, uint64z.
constexpr std::array<BaseType, 17> baseTypes{{{1, false, false, false}, {1, true, false, false}, {1, false, false, false}, {2, true, false, false},
    {2, false, false, false}, {4, true, false, false}, {4, false, false, false}, {1, false, false, false}, {4, true, true, false}, {8, true, true, false},
    {1, false, false, true}, {2, false, false, true}, {4, false, false, true}, {1, false, false, false}, {8, true, false, false}, {8, false, false, false},
    {8, false, false, true}}};
constexpr std::uint8_t stringType = 7, byteType = 13;

struct Number {
    bool real = false;
    std::int64_t whole = 0;
    double fraction = 0;
    [[nodiscard]] double value() const noexcept { return real ? fraction : static_cast<double>(whole); }
};
struct Field {
    std::uint8_t number = 0, size = 0, type = 0;
};
struct Definition {
    bool present = false, bigEndian = false;
    std::uint16_t global = 0;
    std::vector<Field> fields;
    std::size_t size = 0, developer = 0, developerFields = 0;
};
struct Cell {
    std::uint8_t spec;
    Number number;
};
struct Record {
    std::optional<std::uint32_t> time;
    std::optional<std::int32_t> lat, lon;
    std::optional<double> elevation;
    std::size_t firstCell = 0, cells = 0;
};
struct Summary { // a lap or session
    std::optional<std::uint32_t> start;
    Value properties;
    std::optional<std::int64_t> sport;
};

double Degrees(std::int64_t semicircles) noexcept { return static_cast<double>(semicircles) * (180.0 / 2147483648.0); }

class FitReader {
public:
    FitReader(registry::Bytes source, const registry::Limits& limits, Budget& budget, Counts& counts, Shape& shape, bool flatten)
        : source_(source), maximumItems_(limits.maximumItems), budget_(budget), counts_(counts), shape_(shape), flatten_(flatten) {}

    Value run() {
        std::size_t at = 0;
        std::uint64_t files = 0;
        while (at < source_.size()) {
            const bool header = source_.size() - at >= 12 && std::memcmp(source_.data() + at + 8, ".FIT", 4) == 0;
            if (files && !header) { // padding after the last file is harmless; anything else is a damaged file
                const auto rest = source_.subspan(at);
                if (std::any_of(rest.begin(), rest.end(), [](std::byte b) { return b != std::byte{0}; }))
                    Fail("trailing_data", "The first FIT file is followed by bytes that are not another FIT file.");
                counts_.add("trailing_bytes_ignored", source_.size() - at);
                break;
            }
            at = file(at);
            ++files;
            emit();
        }
        if (files > 1) report_.emplace_back("chained_files", std::to_string(files));
        if (features_.array.empty())
            Fail("no_track_data", "The FIT file holds no record, lap, session or course point (it is a " + (type_.empty() ? std::string("settings") : type_) + " file).");
        return MakeCollection(budget_, std::move(features_));
    }
    [[nodiscard]] const registry::Report& report() const noexcept { return report_; }

private:
    // One header, data and CRC; returns the offset after it.
    std::size_t file(std::size_t at) {
        const auto bytes = source_.subspan(at);
        if (bytes.size() < 12) Fail(at || bytes.empty() || bytes[0] == std::byte{12} || bytes[0] == std::byte{14} ? "truncated" : "not_fit", "The file is shorter than a FIT header.");
        const std::size_t headerSize = std::to_integer<std::uint8_t>(bytes[0]);
        if (std::memcmp(bytes.data() + 8, ".FIT", 4) != 0) Fail("not_fit", "The file has no FIT signature.");
        if (headerSize < 12) Fail("invalid_header", "The FIT header is shorter than 12 bytes.");
        if (std::to_integer<unsigned>(bytes[1]) >> 4 > 2) Fail("unsupported_variant", "The file uses a FIT protocol version newer than 2.");
        const std::uint64_t dataSize = Little(bytes, 4, 4);
        if (!dataSize) Fail("invalid_header", "The FIT header declares no data: the recording was not finished.");
        if (headerSize + dataSize + 2 > bytes.size()) Fail("truncated", "The FIT file ends before the size its header declares.");
        if (headerSize >= 14) {
            const auto stored = Little(bytes, 12, 2);
            if (stored && stored != Crc16(bytes.first(12))) Fail("crc_mismatch", "The checksum of the FIT header does not match.");
            if (!stored) counts_.add("headers_without_crc");
        }
        const auto end = headerSize + static_cast<std::size_t>(dataSize);
        if (Crc16(bytes.first(end)) != Little(bytes, end, 2)) Fail("crc_mismatch", "The checksum of the FIT file does not match: the file is damaged.");
        messages(bytes.subspan(headerSize, static_cast<std::size_t>(dataSize)));
        return at + end + 2;
    }

    void messages(registry::Bytes data) {
        for (auto& definition : definitions_) definition = Definition{};
        lastTime_.reset();
        distance_.reset();
        records_.clear();
        cells_.clear();
        laps_.clear();
        sessions_.clear();
        points_.clear();
        course_ = false;
        courseName_.reset();
        sport_.reset();
        std::size_t at = 0;
        while (at < data.size()) {
            const auto header = std::to_integer<std::uint8_t>(data[at++]);
            const bool compressed = header & 0x80;
            if (!compressed && (header & 0x40)) {
                at = define(data, at, header);
                continue;
            }
            const auto& definition = definitions_[compressed ? (header >> 5) & 3 : header & 15];
            if (!definition.present) Fail("invalid_data", "A FIT data message uses a local message type that was not defined.");
            if (definition.size + definition.developer > data.size() - at) Fail("invalid_data", "A FIT message runs past the end of the data.");
            std::optional<std::uint32_t> time;
            if (compressed) {
                if (lastTime_) {
                    const std::uint32_t offset = header & 31;
                    time = *lastTime_ + ((offset - *lastTime_) & 31);
                    lastTime_ = time;
                } else {
                    counts_.add("compressed_times_without_base");
                }
            }
            counts_.add("developer_values_skipped", definition.developerFields);
            message(definition, data.subspan(at, definition.size), time);
            at += definition.size + definition.developer;
        }
    }
    std::size_t define(registry::Bytes data, std::size_t at, std::uint8_t header) {
        if (data.size() - at < 5) Fail("invalid_data", "A FIT definition message runs past the end of the data.");
        auto& definition = definitions_[header & 15];
        definition = Definition{};
        definition.present = true;
        const auto architecture = std::to_integer<std::uint8_t>(data[at + 1]);
        if (architecture > 1) Fail("invalid_data", "A FIT definition message names an unknown byte order.");
        definition.bigEndian = architecture == 1;
        const auto a = std::to_integer<unsigned>(data[at + 2]), b = std::to_integer<unsigned>(data[at + 3]);
        definition.global = static_cast<std::uint16_t>(definition.bigEndian ? a << 8 | b : b << 8 | a);
        const std::size_t count = std::to_integer<std::uint8_t>(data[at + 4]);
        at += 5;
        if (data.size() - at < count * 3) Fail("invalid_data", "A FIT definition message runs past the end of the data.");
        for (std::size_t i = 0; i < count; ++i, at += 3) {
            const Field field{std::to_integer<std::uint8_t>(data[at]), std::to_integer<std::uint8_t>(data[at + 1]),
                static_cast<std::uint8_t>(std::to_integer<std::uint8_t>(data[at + 2]) & 31)};
            if (!field.size) { // holds nothing, but would cost work in every message, even one of a single byte
                counts_.add("empty_field_definitions_ignored");
                continue;
            }
            definition.fields.push_back(field);
            definition.size += field.size;
        }
        if (header & 0x20) { // developer data: number, size, index
            if (at >= data.size()) Fail("invalid_data", "A FIT definition message runs past the end of the data.");
            definition.developerFields = std::to_integer<std::uint8_t>(data[at++]);
            if (data.size() - at < definition.developerFields * 3) Fail("invalid_data", "A FIT definition message runs past the end of the data.");
            for (std::size_t i = 0; i < definition.developerFields; ++i, at += 3) definition.developer += std::to_integer<std::uint8_t>(data[at + 1]);
        }
        return at;
    }

    // The value of a scalar field; nothing when it is invalid. Arrays and odd sizes are counted.
    std::optional<Number> read(registry::Bytes bytes, const Field& field, bool bigEndian) {
        if (field.type >= baseTypes.size() || field.type == stringType) {
            counts_.add("unreadable_fields_dropped");
            return std::nullopt;
        }
        const auto& type = baseTypes[field.type];
        if (bytes.size() != type.size) {
            // An array whose elements are all invalid holds nothing.
            if (std::any_of(bytes.begin(), bytes.end(), [](std::byte b) { return b != std::byte{0xFF}; })) counts_.add("array_fields_dropped");
            return std::nullopt;
        }
        std::uint64_t raw = 0;
        for (std::size_t i = 0; i < bytes.size(); ++i)
            raw |= std::uint64_t(std::to_integer<std::uint8_t>(bytes[bigEndian ? bytes.size() - 1 - i : i])) << (8 * i);
        const unsigned bits = type.size * 8u;
        const std::uint64_t all = bits == 64 ? ~std::uint64_t{0} : (std::uint64_t{1} << bits) - 1;
        if (type.zeroInvalid ? raw == 0 : raw == (type.isSigned && !type.isReal ? all >> 1 : all)) return std::nullopt;
        Number out;
        if (type.isReal) {
            out.real = true;
            out.fraction = type.size == 4 ? static_cast<double>(std::bit_cast<float>(static_cast<std::uint32_t>(raw))) : std::bit_cast<double>(raw);
            if (!std::isfinite(out.fraction)) return std::nullopt;
        } else if (type.isSigned) {
            const std::uint64_t sign = std::uint64_t{1} << (bits - 1);
            out.whole = static_cast<std::int64_t>((raw ^ sign) - sign);
        } else if (raw > static_cast<std::uint64_t>(INT64_MAX)) {
            out.real = true;
            out.fraction = static_cast<double>(raw);
            counts_.add("integers_rounded");
        } else {
            out.whole = static_cast<std::int64_t>(raw);
        }
        return out;
    }
    std::optional<Value> text(registry::Bytes bytes) {
        std::string out;
        for (const auto b : bytes) {
            if (b == std::byte{0}) break;
            out.push_back(static_cast<char>(b));
        }
        if (out.empty()) return std::nullopt;
        if (!ValidUtf8(out)) {
            counts_.add("invalid_text_dropped");
            return std::nullopt;
        }
        budget_.take(1, out.size());
        return Value::Text(std::move(out));
    }
    template <class F> void eachField(const Definition& d, registry::Bytes data, F&& visit) {
        std::size_t at = 0;
        for (const auto& field : d.fields) {
            visit(field, data.subspan(at, field.size));
            at += field.size;
        }
    }
    std::optional<std::uint32_t> unsigned32(const std::optional<Number>& n) const {
        if (!n || n->real || n->whole < 0 || n->whole > UINT32_MAX) return std::nullopt;
        return static_cast<std::uint32_t>(n->whole);
    }
    std::optional<std::int32_t> signed32(const std::optional<Number>& n) const {
        if (!n || n->real || n->whole < INT32_MIN || n->whole > INT32_MAX) return std::nullopt;
        return static_cast<std::int32_t>(n->whole);
    }
    std::string time(std::uint32_t t) {
        if (t < firstAbsoluteTime) counts_.add("times_since_power_on");
        return FormatTime(fitEpoch + t);
    }

    void message(const Definition& d, registry::Bytes data, std::optional<std::uint32_t> time) {
        for (std::size_t at = 0, i = 0; i < d.fields.size(); at += d.fields[i++].size)
            if (d.fields[i].number == 253)
                if (const auto t = unsigned32(read(data.subspan(at, d.fields[i].size), d.fields[i], d.bigEndian))) time = lastTime_ = t;
        switch (d.global) {
        case 0: fileId(d, data); break;
        case 12: sportMessage(d, data); break;
        case 18: sessions_.push_back(summary(d, data, fit::sessionFields)); break;
        case 19: laps_.push_back(summary(d, data, fit::lapFields)); break;
        case 20: record(d, data, time); break;
        case 31: course(d, data); break;
        case 32: coursePoint(d, data, time); break;
        default: counts_.add("messages_dropped"); break;
        }
    }
    void fileId(const Definition& d, registry::Bytes data) {
        eachField(d, data, [&](const Field& f, registry::Bytes bytes) {
            const auto put = [&](const char* name, std::string value) { report_.emplace_back(name, std::move(value)); };
            if (f.number == 8 && f.type == stringType) {
                if (const auto name = text(bytes)) put("product_name", name->text);
                return;
            }
            if (f.number > 5) return counts_.add("file_id_fields_dropped");
            const auto n = read(bytes, f, d.bigEndian);
            if (!n || n->real) return;
            if (f.number == 0) {
                type_ = std::string(NameOf(fit::fileTypes, n->whole).value_or(""));
                if (type_.empty()) type_ = std::to_string(n->whole);
                put("file_type", type_);
            } else if (f.number == 1) {
                const auto name = NameOf(fit::manufacturers, n->whole);
                put("manufacturer", name ? std::string(*name) : std::to_string(n->whole));
            } else if (f.number == 2) {
                put("product", std::to_string(n->whole));
            } else if (f.number == 3) {
                put("serial_number", std::to_string(n->whole));
            } else if (f.number == 4) {
                if (const auto t = unsigned32(n)) put("time_created", this->time(*t));
            } else if (f.number == 5) {
                put("file_number", std::to_string(n->whole));
            }
        });
    }
    void sportMessage(const Definition& d, registry::Bytes data) {
        eachField(d, data, [&](const Field& f, registry::Bytes bytes) {
            if (f.number != 0) return;
            if (const auto n = read(bytes, f, d.bigEndian); n && !n->real) sport_ = n->whole;
        });
    }
    std::string sportName(std::int64_t value) const {
        const auto name = NameOf(fit::sports, value);
        return name ? std::string(*name) : std::to_string(value);
    }

    // A field of a lap or session as a property value.
    std::optional<Value> property(const FieldSpec& spec, const Field& f, registry::Bytes bytes, bool bigEndian) {
        if (spec.kind == Kind::text) return f.type == stringType ? text(bytes) : std::nullopt;
        const auto n = read(bytes, f, bigEndian);
        if (!n) return std::nullopt;
        budget_.take(1, 24);
        const auto named = [&](std::optional<std::string_view> name) {
            return name ? Value::Text(std::string(*name)) : n->real ? Value::Real(n->fraction) : Value::Integer(n->whole);
        };
        switch (spec.kind) {
        case Kind::time:
            if (const auto t = unsigned32(n)) return Value::Timestamp(time(*t));
            return std::nullopt;
        case Kind::semicircles:
            if (const auto angle = signed32(n)) return Value::Real(Degrees(*angle));
            counts_.add("unreadable_fields_dropped");
            return std::nullopt;
        case Kind::sport: return named(NameOf(fit::sports, n->whole));
        case Kind::subSport: return named(NameOf(fit::subSports, n->whole));
        case Kind::intensity: return named(NameOf(fit::intensities, n->whole));
        case Kind::lapTrigger: return named(NameOf(fit::lapTriggers, n->whole));
        case Kind::coursePoint: return named(NameOf(fit::coursePoints, n->whole));
        default: return scaled(spec, *n);
        }
    }
    static Value scaled(const FieldSpec& spec, const Number& n) {
        if (n.real) return Value::Real(n.fraction); // floating-point fields carry the value itself
        if (spec.scale == 1 && !spec.offset) return Value::Integer(n.whole);
        return Value::Real((static_cast<double>(n.whole) - double(spec.offset) * spec.scale) / spec.scale);
    }
    template <std::size_t N> static const FieldSpec* specOf(const std::array<FieldSpec, N>& specs, std::uint8_t number) {
        for (const auto& spec : specs)
            if (spec.number == number) return &spec;
        return nullptr;
    }
    template <std::size_t N> Summary summary(const Definition& d, registry::Bytes data, const std::array<FieldSpec, N>& specs) {
        Summary out;
        budget_.take(1);
        out.properties = Value::Object();
        eachField(d, data, [&](const Field& f, registry::Bytes bytes) {
            const auto* spec = specOf(specs, f.number);
            if (!spec) {
                counts_.add("summary_fields_dropped");
                return;
            }
            if (f.number == 2) out.start = unsigned32(read(bytes, f, d.bigEndian));
            auto value = property(*spec, f, bytes, d.bigEndian);
            if (!value) return;
            for (auto& member : out.properties.object)
                if (member.name == spec->name) {
                    if (spec->enhanced) member.value = std::move(*value);
                    return;
                }
            budget_.take(0, spec->name.size());
            Put(out.properties, std::string(spec->name), std::move(*value));
        });
        return out;
    }

    void record(const Definition& d, registry::Bytes data, std::optional<std::uint32_t> time) {
        if (records_.size() >= maximumItems_) Fail("limit_exceeded", "The FIT file holds more records than this conversion admits.");
        Record r;
        r.time = time;
        r.firstCell = cells_.size();
        bool enhancedAltitude = false;
        const auto put = [&](const FieldSpec& spec, Number n) {
            const auto index = static_cast<std::uint8_t>(&spec - fit::recordFields.data());
            for (std::size_t i = r.firstCell; i < cells_.size(); ++i)
                if (fit::recordFields[cells_[i].spec].name == spec.name) {
                    if (spec.enhanced) cells_[i] = Cell{index, n};
                    return;
                }
            if (cells_.size() >= maximumItems_) Fail("limit_exceeded", "The FIT file holds more values than this conversion admits.");
            cells_.push_back(Cell{index, n});
        };
        eachField(d, data, [&](const Field& f, registry::Bytes bytes) {
            if (f.number == 253) return;
            if (f.number == 8) return speedDistance(bytes, put);
            const auto* spec = specOf(fit::recordFields, f.number);
            const bool place = f.number <= 2 || f.number == 78;
            if (!spec && !place) {
                counts_.add("record_fields_dropped");
                return;
            }
            const auto n = read(bytes, f, d.bigEndian);
            if (!n) return;
            if (f.number == 0) {
                r.lat = signed32(n);
            } else if (f.number == 1) {
                r.lon = signed32(n);
            } else if (place) {
                if (f.number == 78 || !enhancedAltitude) r.elevation = n->real ? n->fraction : (static_cast<double>(n->whole) - 2500) / 5;
                enhancedAltitude = enhancedAltitude || f.number == 78;
            } else {
                put(*spec, *n);
            }
        });
        r.cells = cells_.size() - r.firstCell;
        records_.push_back(r);
    }
    // 12-bit speed in 1/100 m/s, then 12-bit distance in 1/16 m that wraps and accumulates.
    void speedDistance(registry::Bytes bytes, const auto& put) {
        if (bytes.size() != 3) return counts_.add("unreadable_fields_dropped");
        const auto b = Little(bytes, 0, 3);
        if (b == 0xFFFFFF) return;
        const std::uint32_t speed = b & 0xFFF, distance = b >> 12;
        distance_ = distance_ ? *distance_ + ((distance - *distance_) & 0xFFF) : distance;
        put(*specOf(fit::recordFields, 6), Number{true, 0, speed / 100.0});
        put(*specOf(fit::recordFields, 5), Number{true, 0, static_cast<double>(*distance_) / 16.0});
    }
    void course(const Definition& d, registry::Bytes data) {
        course_ = true;
        eachField(d, data, [&](const Field& f, registry::Bytes bytes) {
            if (f.number == 5 && f.type == stringType) {
                courseName_ = text(bytes);
            } else if (f.number == 4) {
                if (const auto n = read(bytes, f, d.bigEndian); n && !n->real) sport_ = n->whole;
            } else {
                counts_.add("course_fields_dropped");
            }
        });
    }
    void coursePoint(const Definition& d, registry::Bytes data, std::optional<std::uint32_t> time) {
        std::optional<std::int32_t> lat, lon;
        Properties properties(budget_, counts_);
        budget_.take(1);
        properties.add("kind", Value::Text("course_point"));
        eachField(d, data, [&](const Field& f, registry::Bytes bytes) {
            if (f.number == 6 && f.type == stringType) {
                if (auto name = text(bytes); name && !properties.has("name")) properties.add("name", std::move(*name));
                return;
            }
            const bool known = f.number >= 1 && f.number <= 5;
            if (!known) {
                if (f.number != 254 && f.number != 253) counts_.add("course_fields_dropped");
                return;
            }
            const auto n = read(bytes, f, d.bigEndian);
            if (!n) return;
            if (f.number == 1) {
                time = unsigned32(n);
            } else if (f.number == 2) {
                lat = signed32(n);
            } else if (f.number == 3) {
                lon = signed32(n);
            } else if (f.number == 4 && !properties.has("distance")) {
                budget_.take(1);
                properties.add("distance", Value::Real(n->value() / (n->real ? 1 : 100)));
            } else if (f.number == 5 && !properties.has("point_type")) {
                budget_.take(1, 24);
                const auto name = NameOf(fit::coursePoints, n->whole);
                properties.add("point_type", name ? Value::Text(std::string(*name)) : Value::Integer(n->whole));
            }
        });
        if (time) {
            budget_.take(1, 24);
            properties.add("time", Value::Timestamp(this->time(*time)));
        }
        auto at = place(lat, lon);
        auto geometry = Value::Null();
        if (at) {
            geometry = Geometry(budget_, "Point", Position(budget_, at->lon, at->lat, std::nullopt));
            ++shape_.positions;
        } else {
            counts_.add("points_without_position");
        }
        points_.push_back(MakeFeature(budget_, std::nullopt, std::move(geometry), properties.take()));
    }
    std::optional<Location> place(std::optional<std::int32_t> lat, std::optional<std::int32_t> lon) {
        if (!lat || !lon) return std::nullopt;
        const Location at{Degrees(*lon), Degrees(*lat)};
        if (std::fabs(at.lat) > 90) {
            counts_.add("invalid_positions_dropped");
            return std::nullopt;
        }
        return at;
    }

    // Splits the records between the sessions, and within each session between its laps, by start time.
    void emit() {
        const auto earlier = [](const Summary& a, const Summary& b) { return a.start.value_or(0) < b.start.value_or(0); };
        std::stable_sort(sessions_.begin(), sessions_.end(), earlier);
        std::stable_sort(laps_.begin(), laps_.end(), earlier);
        report_.emplace_back("records", std::to_string(records_.size()));
        report_.emplace_back("laps", std::to_string(laps_.size()));
        report_.emplace_back("sessions", std::to_string(sessions_.size()));
        if (sport_) report_.emplace_back("sport", sportName(*sport_));
        std::size_t record = 0, lap = 0;
        const auto count = std::max<std::size_t>(sessions_.size(), records_.empty() && laps_.empty() && !course_ ? 0 : 1);
        for (std::size_t s = 0; s < count; ++s) {
            const auto next = s + 1 < sessions_.size() ? sessions_[s + 1].start : std::nullopt;
            auto recordEnd = records_.size(), lapEnd = laps_.size();
            if (s + 1 < sessions_.size()) {
                recordEnd = record;
                while (recordEnd < records_.size() && (!records_[recordEnd].time || !next || *records_[recordEnd].time < *next)) ++recordEnd;
                lapEnd = lap;
                while (lapEnd < laps_.size() && (!laps_[lapEnd].start || !next || *laps_[lapEnd].start < *next)) ++lapEnd;
            }
            activity(s < sessions_.size() ? &sessions_[s] : nullptr, record, recordEnd, lap, lapEnd);
            record = recordEnd;
            lap = lapEnd;
        }
        for (auto& point : points_) {
            budget_.take(1);
            features_.array.push_back(std::move(point));
            ++shape_.features;
        }
    }
    void activity(Summary* session, std::size_t record, std::size_t recordEnd, std::size_t lap, std::size_t lapEnd) {
        Properties properties(budget_, counts_);
        budget_.take(1, 24);
        properties.add("kind", Value::Text(course_ ? "course" : "activity"));
        if (courseName_) properties.add("name", *courseName_);
        if (session) {
            if (!sport_)
                if (const auto* sport = Find(session->properties, "sport"))
                    report_.emplace_back("sport", sport->kind == ValueKind::text ? sport->text : std::to_string(sport->integer));
            for (auto& member : session->properties.object) properties.add(member.name, std::move(member.value));
        }
        if (sport_ && !properties.has("sport")) {
            budget_.take(1, 24);
            properties.add("sport", Value::Text(sportName(*sport_)));
        }
        bool located = false;
        for (auto i = record; i < recordEnd; ++i) {
            const auto& r = records_[i];
            located = located || (r.lat && r.lon && std::fabs(Degrees(*r.lat)) <= 90);
        }
        TrackBuilder track(budget_, counts_, shape_, located);
        std::vector<std::uint64_t> points(lapEnd - lap);
        std::size_t current = lap;
        for (auto i = record; i < recordEnd; ++i) {
            const auto& r = records_[i];
            while (r.time && current + 1 < lapEnd && laps_[current + 1].start.value_or(0) <= *r.time) ++current;
            const auto at = place(r.lat, r.lon);
            if (located && !at) {
                counts_.add("points_without_position_dropped");
                continue;
            }
            track.row(at, r.elevation);
            if (current < lapEnd) ++points[current - lap];
            if (r.time) {
                budget_.take(1, 24);
                track.set("times", Value::Timestamp(time(*r.time)));
            }
            if (flatten_ && current < lapEnd) {
                budget_.take(1);
                track.set("lap", Value::Integer(static_cast<std::int64_t>(current - lap)));
            }
            for (auto c = r.firstCell; c < r.firstCell + r.cells; ++c) {
                budget_.take(1);
                const auto& spec = fit::recordFields[cells_[c].spec];
                track.set(spec.name, scaled(spec, cells_[c].number));
            }
        }
        if (lap < lapEnd) {
            if (flatten_) {
                counts_.add("laps_dropped", lapEnd - lap); // the rows carry the lap number
            } else {
                budget_.take(1);
                auto list = Value::Array();
                for (auto i = lap; i < lapEnd; ++i) {
                    budget_.take(1, 6);
                    Put(laps_[i].properties, "points", Value::Integer(static_cast<std::int64_t>(points[i - lap])));
                    list.array.push_back(std::move(laps_[i].properties));
                }
                properties.add("laps", std::move(list));
            }
        }
        budget_.take(1);
        auto geometry = track.finish(properties);
        features_.array.push_back(MakeFeature(budget_, std::nullopt, std::move(geometry), properties.take()));
        ++shape_.features;
    }

    registry::Bytes source_;
    std::uint64_t maximumItems_;
    Budget& budget_;
    Counts& counts_;
    Shape& shape_;
    bool flatten_;
    registry::Report report_;
    std::string type_;
    Value features_ = Value::Array();

    std::array<Definition, 16> definitions_;
    std::optional<std::uint32_t> lastTime_;
    std::optional<std::uint64_t> distance_;
    std::vector<Record> records_;
    std::vector<Cell> cells_;
    std::vector<Summary> laps_, sessions_;
    std::vector<Value> points_;
    bool course_ = false;
    std::optional<Value> courseName_;
    std::optional<std::int64_t> sport_;
};
} // namespace
} // namespace detail

DecodeResult DecodeFit(registry::Bytes source, const registry::Limits& limits, const DecodeOptions& options) noexcept {
    return detail::Guard<DecodeResult>([&](DecodeResult& result) {
        using namespace detail;
        CheckSource(source, limits);
        Counts counts;
        Budget budget(limits);
        Shape shape;
        FitReader reader(source, limits, budget, counts, shape, options.flattenPoints);
        auto collection = reader.run();
        result.report = {{"features", std::to_string(shape.features)}, {"positions", std::to_string(shape.positions)}};
        result.report.insert(result.report.end(), reader.report().begin(), reader.report().end());
        Finish(result, std::move(collection), budget, counts, options);
    });
}
} // namespace arken::fmt::geo2
