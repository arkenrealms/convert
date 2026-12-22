#include "common.hpp"
#include "arken_format_contract_v1/number_text.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <map>

namespace arken::fmt::plist {
namespace detail {
namespace {
class Sink {
public:
    Sink(std::vector<std::byte>& out, std::uint64_t limit) : out_(out), limit_(limit) {}
    void bytes(const void* data, std::size_t size) {
        if (size > limit_ - out_.size()) throw Stop{Error::output_limit};
        const auto* first = static_cast<const std::byte*>(data);
        out_.insert(out_.end(), first, first + size);
    }
    void text(std::string_view value) { bytes(value.data(), value.size()); }
    void repeat(char c, std::size_t count) {
        if (count > limit_ - out_.size()) throw Stop{Error::output_limit};
        out_.insert(out_.end(), count, std::byte(static_cast<unsigned char>(c)));
    }
    void number(std::uint64_t value, std::size_t size) {
        std::byte parts[8];
        for (std::size_t i = 0; i < size; ++i) parts[i] = std::byte((value >> ((size - 1 - i) * 8)) & 0xff);
        bytes(parts, size);
    }
    [[nodiscard]] std::uint64_t size() const noexcept { return out_.size(); }

private:
    std::vector<std::byte>& out_;
    std::uint64_t limit_;
};

// What both writers share: validation, null policy, member order and timestamps.
class Common {
public:
    Common(const WriteOptions& options, const Limits& limits, WriteResult& result)
        : options_(options), budget_(limits), result_(result), sink_(result.bytes, limits.maximumOutputBytes) {}

protected:
    void utf8(std::string_view text) const {
        for (std::size_t i = 0; i < text.size();) {
            const auto length = SequenceLength(text, i);
            if (!length) throw Stop{Error::invalid_text};
            i += length;
        }
    }
    bool omitted(const Value& value) {
        if (value.kind != ValueKind::null || options_.nullValues != NullValues::omit) return false;
        ++result_.nullsOmitted;
        return true;
    }
    // Members in output order without the omitted ones; rejects repeated names.
    std::vector<const Member*> members(const Value& object) {
        std::vector<const Member*> out;
        out.reserve(object.object.size());
        const auto order = OrderByName(object.object);
        for (std::size_t i = 1; i < order.size(); ++i)
            if (object.object[order[i]].name == object.object[order[i - 1]].name) throw Stop{Error::duplicate_name};
        for (std::size_t i = 0; i < order.size(); ++i) {
            const auto& member = object.object[options_.sortKeys ? order[i] : i];
            if (!omitted(member.value)) out.push_back(&member);
        }
        return out;
    }
    // False when the text is not a point in time; it is then written as a string.
    // cut: the text was finer than the nanoseconds of out; the caller counts it once per date.
    bool instant(const std::string& text, Instant& out, bool& cut) {
        DateTraits traits;
        if (ParseDate(text, out, traits) != DateParse::ok) {
            ++result_.timestampsAsText;
            return false;
        }
        result_.datesAssumedUtc += traits.noOffset;
        cut = traits.rounded;
        return true;
    }

    const WriteOptions& options_;
    Budget budget_;
    WriteResult& result_;
    Sink sink_;
};

class XmlWriter : Common {
public:
    using Common::Common;
    // The layout of Apple's writer and of Python's plistlib: tabs, one element per line.
    void document(const Value& root) {
        if (omitted(root)) throw Stop{Error::null_value};
        sink_.text("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                   "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
                   "<plist version=\"1.0\">\n");
        value(root, 0);
        sink_.text("</plist>\n");
    }

private:
    void line(std::uint32_t level, std::string_view text) {
        sink_.repeat('\t', level);
        sink_.text(text);
        sink_.text("\n");
    }
    void escaped(std::string_view text) {
        utf8(text);
        std::size_t start = 0;
        for (std::size_t i = 0; i < text.size(); ++i) {
            const char c = text[i];
            std::string_view replacement;
            if (c == '&') replacement = "&amp;";
            else if (c == '<') replacement = "&lt;";
            else if (c == '>') replacement = "&gt;";
            else if (c == '\r') replacement = "&#13;"; // a bare CR would be read back as LF
            else {
                // U+FFFE and U+FFFF are outside XML 1.0 too.
                const bool noncharacter = c == '\xef' && (text.substr(i, 3) == "\xef\xbf\xbe" || text.substr(i, 3) == "\xef\xbf\xbf");
                if (noncharacter || (static_cast<unsigned char>(c) < 0x20 && c != '\t' && c != '\n')) {
                    if (!options_.rawControlCharacters || !c) throw Stop{Error::control_character};
                    ++result_.controlCharacters;
                }
                continue;
            }
            sink_.text(text.substr(start, i - start));
            sink_.text(replacement);
            start = i + 1;
        }
        sink_.text(text.substr(start));
    }
    void element(std::uint32_t level, std::string_view name, std::string_view text) {
        sink_.repeat('\t', level);
        sink_.text("<");
        sink_.text(name);
        sink_.text(">");
        escaped(text);
        sink_.text("</");
        sink_.text(name);
        sink_.text(">\n");
    }
    void real(std::uint32_t level, double number) {
        if (std::isnan(number)) return element(level, "real", "nan");
        if (std::isinf(number)) return element(level, "real", number < 0 ? "-infinity" : "+infinity");
        char text[40];
        // Shortest digits that read back exactly; an exponent only where Python's repr has one.
        const double size = std::fabs(number);
        const auto form = size == 0 || (size >= 1e-4 && size < 1e16) ? std::chars_format::fixed : std::chars_format::scientific;
        auto* end = arken::number_text::ToChars(text, text + 36, number, form).ptr;
        if (std::string_view(text, static_cast<std::size_t>(end - text)).find_first_of(".e") == std::string_view::npos) {
            *end++ = '.';
            *end++ = '0';
        }
        element(level, "real", std::string_view(text, static_cast<std::size_t>(end - text)));
    }
    void data(std::uint32_t level, const std::vector<std::byte>& bytes) {
        static constexpr char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        line(level, "<data>");
        const std::size_t width = level < 8 ? 76 - level * 8 : 16; // columns, a tab counting as eight
        const std::size_t group = width / 4 * 3;
        std::string row;
        for (std::size_t start = 0; start < bytes.size(); start += group) {
            row.clear();
            const auto end = std::min(bytes.size(), start + group);
            for (std::size_t i = start; i < end; i += 3) {
                const auto part = [&](std::size_t at) { return at < end ? std::to_integer<std::uint32_t>(bytes[at]) : 0u; };
                const auto bits = (part(i) << 16) | (part(i + 1) << 8) | part(i + 2);
                row += digits[bits >> 18];
                row += digits[(bits >> 12) & 63];
                row += i + 1 < end ? digits[(bits >> 6) & 63] : '=';
                row += i + 2 < end ? digits[bits & 63] : '=';
            }
            line(level, row);
        }
        line(level, "</data>");
    }
    void value(const Value& v, std::uint32_t level) {
        budget_.node(0);
        switch (v.kind) {
            case ValueKind::null:
                if (options_.nullValues != NullValues::emptyText) throw Stop{Error::null_value};
                ++result_.nullsAsText;
                return element(level, "string", "");
            case ValueKind::boolean: return line(level, v.boolean ? "<true/>" : "<false/>");
            case ValueKind::integer: return element(level, "integer", std::to_string(v.integer));
            case ValueKind::unsignedInteger: return element(level, "integer", std::to_string(v.unsignedInteger));
            case ValueKind::real: return real(level, v.real);
            case ValueKind::text: return element(level, "string", v.text);
            case ValueKind::bytes: return data(level, v.bytes);
            case ValueKind::timestamp: {
                Instant at;
                bool cut = false;
                if (!instant(v.text, at, cut)) return element(level, "string", v.text);
                if (at.nanoseconds || cut) ++result_.dateFractions;
                at.nanoseconds = 0;
                return element(level, "date", FormatDate(at));
            }
            case ValueKind::array: {
                budget_.enter(level + 1, 0);
                bool open = false;
                for (const auto& item : v.array) {
                    if (omitted(item)) continue;
                    if (!open) line(level, "<array>");
                    open = true;
                    value(item, level + 1);
                }
                return line(level, open ? "</array>" : "<array/>");
            }
            case ValueKind::object: {
                budget_.enter(level + 1, 0);
                const auto ordered = members(v);
                if (ordered.empty()) return line(level, "<dict/>");
                line(level, "<dict>");
                for (const auto* member : ordered) {
                    element(level + 1, "key", member->name);
                    value(member->value, level + 1);
                }
                return line(level, "</dict>");
            }
        }
        throw Stop{Error::invalid_model};
    }
};

// Object order and integer widths follow Apple's writer and plistlib: containers before their
// contents, keys before values. Equal scalars and UIDs are stored once, containers never shared.
class BinaryWriter : Common {
public:
    using Common::Common;
    void document(const Value& root) {
        if (omitted(root)) throw Stop{Error::null_value};
        (void)add(root, 1);
        sink_.text("bplist00");
        const std::size_t referenceBytes = width(items_.size());
        std::vector<std::uint64_t> offsets;
        offsets.reserve(items_.size());
        for (const auto& item : items_) {
            offsets.push_back(sink_.size());
            write(item, referenceBytes);
        }
        const auto table = sink_.size();
        const std::size_t offsetBytes = width(table);
        for (const auto offset : offsets) sink_.number(offset, offsetBytes);
        sink_.repeat('\0', 6);
        sink_.number(offsetBytes, 1);
        sink_.number(referenceBytes, 1);
        sink_.number(items_.size(), 8);
        sink_.number(0, 8);
        sink_.number(table, 8);
        result_.objects = items_.size();
    }

private:
    enum class Kind : std::uint8_t { null, no, yes, integer, large, real, date, text, bytes, uid, array, dictionary };
    struct Item {
        Kind kind = Kind::null;
        std::uint64_t number = 0;     // integer, UID, real and date bits; first reference of a container
        std::uint64_t count = 0;      // elements or members of a container
        std::string_view text;        // text and bytes
    };
    using Key = std::pair<Kind, std::uint64_t>;

    static std::size_t width(std::uint64_t value) {
        return value < 0x100 ? 1 : value < 0x10000 ? 2 : value < 0x100000000 ? 4 : 8;
    }
    std::uint32_t push(const Item& item) {
        if (items_.size() >= UINT32_MAX) throw Stop{Error::item_limit};
        items_.push_back(item);
        return static_cast<std::uint32_t>(items_.size() - 1);
    }
    // One object per kind and value.
    std::uint32_t scalar(Kind kind, std::uint64_t number) {
        const auto found = numbers_.find(Key{kind, number});
        if (found != numbers_.end()) return found->second;
        const auto index = push(Item{kind, number, 0, {}});
        numbers_.emplace(Key{kind, number}, index);
        return index;
    }
    std::uint32_t text(Kind kind, std::string_view value) {
        auto& known = kind == Kind::text ? texts_ : blobs_;
        const auto found = known.find(value);
        if (found != known.end()) return found->second;
        if (kind == Kind::text) utf8(value);
        const auto index = push(Item{kind, 0, 0, value});
        known.emplace(value, index);
        return index;
    }
    // {"CF$UID": n}: how XML property lists and this capsule's reader spell a UID.
    static bool uid(const Value& v, std::uint64_t& number) {
        if (v.object.size() != 1 || v.object.front().name != uidName) return false;
        const auto& value = v.object.front().value;
        if (value.kind == ValueKind::unsignedInteger) number = value.unsignedInteger;
        else if (value.kind == ValueKind::integer && value.integer >= 0) number = static_cast<std::uint64_t>(value.integer);
        else return false;
        return true;
    }
    std::uint32_t add(const Value& v, std::uint32_t depth) {
        budget_.node(0);
        switch (v.kind) {
            case ValueKind::null:
                if (options_.nullValues == NullValues::keep) return scalar(Kind::null, 0);
                ++result_.nullsAsText;
                return text(Kind::text, {});
            case ValueKind::boolean: return scalar(v.boolean ? Kind::yes : Kind::no, 0);
            case ValueKind::integer: return scalar(Kind::integer, std::bit_cast<std::uint64_t>(v.integer));
            case ValueKind::unsignedInteger:
                return scalar(v.unsignedInteger >> 63 ? Kind::large : Kind::integer, v.unsignedInteger);
            case ValueKind::real:
                return scalar(Kind::real, std::isnan(v.real) ? 0x7ff8000000000000u : std::bit_cast<std::uint64_t>(v.real));
            case ValueKind::text: return text(Kind::text, v.text);
            case ValueKind::bytes: return text(Kind::bytes, {reinterpret_cast<const char*>(v.bytes.data()), v.bytes.size()});
            case ValueKind::timestamp: {
                Instant at;
                bool cut = false;
                if (!instant(v.text, at, cut)) return text(Kind::text, v.text);
                const double seconds = ToDouble(at);
                Instant back;
                bool rounded = false;
                if (cut || FromDouble(seconds, back, rounded) != DateParse::ok || back.seconds != at.seconds || back.nanoseconds != at.nanoseconds)
                    ++result_.datesRounded;
                return scalar(Kind::date, std::bit_cast<std::uint64_t>(seconds));
            }
            case ValueKind::array: {
                budget_.enter(depth, 0);
                std::vector<const Value*> kept;
                kept.reserve(v.array.size());
                for (const auto& item : v.array)
                    if (!omitted(item)) kept.push_back(&item);
                const auto first = references_.size();
                const auto index = push(Item{Kind::array, first, kept.size(), {}});
                references_.resize(first + kept.size());
                for (std::size_t i = 0; i < kept.size(); ++i) {
                    const auto child = add(*kept[i], depth + 1);
                    references_[first + i] = child;
                }
                return index;
            }
            case ValueKind::object: {
                budget_.enter(depth, 0);
                std::uint64_t number = 0;
                if (uid(v, number)) {
                    budget_.node(0);
                    ++result_.uids;
                    return scalar(Kind::uid, number);
                }
                const auto ordered = members(v);
                const auto first = references_.size(), count = ordered.size();
                const auto index = push(Item{Kind::dictionary, first, count, {}});
                references_.resize(first + count * 2);
                for (std::size_t i = 0; i < count; ++i) {
                    const auto key = text(Kind::text, ordered[i]->name);
                    references_[first + i] = key;
                }
                for (std::size_t i = 0; i < count; ++i) {
                    const auto child = add(ordered[i]->value, depth + 1);
                    references_[first + count + i] = child;
                }
                return index;
            }
        }
        throw Stop{Error::invalid_model};
    }

    void head(unsigned type, std::uint64_t count) {
        if (count < 15) return sink_.number((type << 4) | count, 1);
        sink_.number((type << 4) | 15, 1);
        const auto size = width(count);
        sink_.number(0x10 | static_cast<unsigned>(std::countr_zero(size)), 1);
        sink_.number(count, size);
    }
    void write(const Item& item, std::size_t referenceBytes) {
        switch (item.kind) {
            case Kind::null: return sink_.number(0x00, 1);
            case Kind::no: return sink_.number(0x08, 1);
            case Kind::yes: return sink_.number(0x09, 1);
            case Kind::integer: {
                const auto size = width(item.number); // negative values are eight bytes wide
                sink_.number(0x10 | static_cast<unsigned>(std::countr_zero(size)), 1);
                return sink_.number(item.number, size);
            }
            case Kind::large:
                sink_.number(0x14, 1);
                sink_.number(0, 8);
                return sink_.number(item.number, 8);
            case Kind::real:
            case Kind::date:
                sink_.number(item.kind == Kind::real ? 0x23 : 0x33, 1);
                return sink_.number(item.number, 8);
            case Kind::uid: {
                const auto size = width(item.number);
                sink_.number(0x80 | (size - 1), 1);
                return sink_.number(item.number, size);
            }
            case Kind::bytes:
                head(4, item.text.size());
                return sink_.text(item.text);
            case Kind::text: return string(item.text);
            case Kind::array:
            case Kind::dictionary: {
                head(item.kind == Kind::array ? 10 : 13, item.count);
                const auto total = item.kind == Kind::array ? item.count : item.count * 2;
                for (std::uint64_t i = 0; i < total; ++i)
                    sink_.number(references_[static_cast<std::size_t>(item.number + i)], referenceBytes);
                return;
            }
        }
    }
    void string(std::string_view text) {
        std::uint64_t units = 0;
        bool ascii = true;
        for (const char c : text) {
            const auto lead = static_cast<unsigned char>(c);
            ascii = ascii && lead < 0x80;
            units += (lead & 0xc0u) == 0x80u ? 0 : lead >= 0xf0 ? 2 : 1;
        }
        if (ascii) {
            head(5, text.size());
            return sink_.text(text);
        }
        head(6, units);
        for (std::size_t i = 0; i < text.size();) {
            const auto length = SequenceLength(text, i); // validated by text()
            auto c = CodePoint(text, i, length);
            i += length;
            if (c >= 0x10000) {
                c -= 0x10000;
                sink_.number(0xd800 | (c >> 10), 2);
                c = 0xdc00 | (c & 0x3ff);
            }
            sink_.number(c, 2);
        }
    }

    std::vector<Item> items_;
    std::vector<std::uint32_t> references_;
    std::map<Key, std::uint32_t> numbers_;
    std::map<std::string_view, std::uint32_t> texts_, blobs_;
};
}
} // namespace detail

WriteResult Write(const Value& root, const WriteOptions& options, const Limits& limits) noexcept {
    WriteResult result;
    const auto fail = [&](Error error) {
        result.error = error;
        result.bytes.clear();
    };
    try {
        if (options.flavour == Flavour::binary) detail::BinaryWriter(options, limits, result).document(root);
        else detail::XmlWriter(options, limits, result).document(root);
    } catch (const detail::Stop& stop) {
        fail(stop.error);
    } catch (...) {
        fail(Error::allocation_failed);
    }
    return result;
}
} // namespace arken::fmt::plist
