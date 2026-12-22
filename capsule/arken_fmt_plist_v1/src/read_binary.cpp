#include "common.hpp"
#include <bit>

namespace arken::fmt::plist::detail {
namespace {
using Bytes = std::span<const std::byte>;

class Reader {
public:
    Reader(Bytes source, const ReadOptions& options, Budget& budget, ReadStatistics& statistics)
        : source_(source), options_(options), budget_(budget), statistics_(statistics) {}

    Value document() {
        constexpr std::size_t headerBytes = 8, trailerBytes = 32;
        if (source_.size() < headerBytes) throw Stop{Error::truncated, source_.size()};
        if (byte(6) != '0' || (byte(7) != '0' && byte(7) != '1')) throw Stop{Error::unsupported_version, 6};
        if (source_.size() < headerBytes + 1 + 1 + trailerBytes) throw Stop{Error::truncated, source_.size()};
        const std::size_t trailer = source_.size() - trailerBytes;
        offsetBytes_ = byte(trailer + 6);
        referenceBytes_ = byte(trailer + 7);
        objects_ = number(trailer + 8, 8);
        const std::uint64_t top = number(trailer + 16, 8), table = number(trailer + 24, 8);
        if (offsetBytes_ < 1 || offsetBytes_ > 8 || referenceBytes_ < 1 || referenceBytes_ > 8) throw Stop{Error::invalid_trailer, trailer + 6};
        if (table <= headerBytes || table >= trailer) throw Stop{Error::invalid_trailer, trailer + 24};
        if (!objects_ || objects_ > (trailer - table) / offsetBytes_) throw Stop{Error::invalid_trailer, trailer + 8};
        if (top >= objects_) throw Stop{Error::invalid_trailer, trailer + 16};
        table_ = static_cast<std::size_t>(table);
        // At most one flag byte per source byte.
        budget_.charge(objects_, trailer + 8);
        state_.resize(static_cast<std::size_t>(objects_));
        auto value = object(top, trailer + 16, 1);
        for (const auto state : state_) statistics_.unreferencedObjects += state == 0;
        return value;
    }

private:
    static constexpr std::uint8_t seen = 1, active = 2;
    struct Head {
        std::size_t at = 0;   // of the marker
        std::size_t body = 0; // first byte after the marker and count
        unsigned type = 0, low = 0;
        std::uint64_t count = 0;
    };

    [[nodiscard]] unsigned byte(std::size_t at) const { return std::to_integer<unsigned>(source_[at]); }
    [[nodiscard]] std::uint64_t number(std::size_t at, std::size_t size) const {
        std::uint64_t value = 0;
        for (std::size_t i = 0; i < size; ++i) value = (value << 8) | byte(at + i);
        return value;
    }
    // Checks that count elements of size bytes at `at` stay inside the object area.
    void inside(std::size_t at, std::uint64_t count, std::uint64_t size, std::size_t object) const {
        if (at > table_ || count > (table_ - at) / size) throw Stop{Error::invalid_object, object};
    }
    [[nodiscard]] Head head(std::uint64_t reference, std::size_t from) {
        if (reference >= objects_) throw Stop{Error::invalid_reference, from};
        const auto entry = table_ + static_cast<std::size_t>(reference) * offsetBytes_;
        const auto offset = number(entry, offsetBytes_);
        if (offset < 8 || offset >= table_) throw Stop{Error::invalid_offset, entry};
        state_[static_cast<std::size_t>(reference)] |= seen;
        Head head;
        head.at = static_cast<std::size_t>(offset);
        head.body = head.at + 1;
        head.type = byte(head.at) >> 4;
        head.low = byte(head.at) & 15;
        head.count = head.low;
        const bool counted = (head.type >= 4 && head.type <= 7) || (head.type >= 10 && head.type <= 13);
        if (counted && head.low == 15) {
            inside(head.body, 1, 1, head.at);
            const auto marker = byte(head.body);
            if (marker < 0x10 || marker > 0x13) throw Stop{Error::invalid_object, head.at};
            const std::size_t size = std::size_t(1) << (marker & 15);
            inside(head.body + 1, size, 1, head.at);
            head.count = number(head.body + 1, size);
            head.body += 1 + size;
        }
        return head;
    }
    std::string text(const Head& head) {
        std::string out;
        if (head.type == 5 || head.type == 7) {
            inside(head.body, head.count, 1, head.at);
            const auto size = static_cast<std::size_t>(head.count);
            budget_.charge(size, head.at);
            out.assign(reinterpret_cast<const char*>(source_.data()) + head.body, size);
            bool ascii = true;
            for (std::size_t i = 0; i < size;) {
                const auto length = SequenceLength(out, i);
                if (!length) throw Stop{Error::invalid_text, head.body + i};
                ascii = ascii && length == 1;
                i += length;
            }
            // Some writers store UTF-8 behind the ASCII marker.
            if (head.type == 5 && !ascii) ++statistics_.mislabelledStrings;
            return out;
        }
        inside(head.body, head.count, 2, head.at);
        const auto units = static_cast<std::size_t>(head.count);
        const auto unit = [&](std::size_t i) { return (byte(head.body + i * 2) << 8) | byte(head.body + i * 2 + 1); };
        std::uint64_t size = 0; // an upper bound: a surrogate half counts as three bytes
        for (std::size_t i = 0; i < units; ++i) size += unit(i) < 0x80 ? 1 : unit(i) < 0x800 ? 2 : 3;
        budget_.charge(size, head.at);
        out.reserve(static_cast<std::size_t>(size));
        for (std::size_t i = 0; i < units; ++i) {
            std::uint32_t c = unit(i);
            if (c >= 0xd800 && c < 0xe000) {
                const std::uint32_t low = c < 0xdc00 && i + 1 < units ? unit(i + 1) : 0;
                if (low >= 0xdc00 && low < 0xe000) {
                    c = 0x10000 + ((c - 0xd800) << 10) + (low - 0xdc00);
                    ++i;
                } else {
                    if (!options_.replaceLoneSurrogates) throw Stop{Error::lone_surrogate, head.body + i * 2};
                    ++statistics_.loneSurrogates;
                    c = 0xfffd;
                }
            }
            AppendUtf8(out, c);
        }
        return out;
    }
    Value integer(const Head& head) const {
        if (head.low > 4) throw Stop{Error::invalid_object, head.at};
        const std::size_t size = std::size_t(1) << head.low;
        inside(head.body, size, 1, head.at);
        if (size < 8) return Value::Unsigned(number(head.body, size));
        if (size == 8) return Value::Integer(std::bit_cast<std::int64_t>(number(head.body, 8)));
        // 128-bit two's complement: how 64-bit unsigned values are stored.
        const auto high = number(head.body, 8), low = number(head.body + 8, 8);
        if (!high) return Value::Unsigned(low);
        if (high == UINT64_MAX && low >> 63) return Value::Integer(std::bit_cast<std::int64_t>(low));
        throw Stop{Error::integer_range, head.at};
    }
    Value date(const Head& head) {
        if (head.low != 3) throw Stop{Error::invalid_object, head.at};
        inside(head.body, 8, 1, head.at);
        Instant instant;
        bool rounded = false;
        const auto parsed = FromDouble(std::bit_cast<double>(number(head.body, 8)), instant, rounded);
        if (parsed != DateParse::ok) throw Stop{parsed == DateParse::outOfRange ? Error::date_range : Error::invalid_date, head.at};
        statistics_.datesRounded += rounded;
        auto out = FormatDate(instant);
        budget_.charge(out.size(), head.at);
        return Value::Timestamp(std::move(out));
    }
    Value uid(const Head& head, std::uint32_t depth) {
        budget_.enter(depth, head.at);
        const std::size_t size = std::size_t(head.low) + 1;
        inside(head.body, size, 1, head.at);
        std::uint64_t value = 0;
        for (std::size_t i = 0; i < size; ++i) {
            if (value >> 56) throw Stop{Error::integer_range, head.at};
            value = (value << 8) | byte(head.body + i);
        }
        budget_.node(head.at);
        budget_.charge(sizeof(Member) + uidName.size(), head.at);
        ++statistics_.uids;
        auto out = Value::Object();
        out.object.reserve(1);
        out.object.push_back(Member{std::string(uidName), Value::Unsigned(value)});
        return out;
    }
    [[nodiscard]] std::uint64_t reference(std::size_t body, std::uint64_t index) const {
        return number(body + static_cast<std::size_t>(index) * referenceBytes_, referenceBytes_);
    }
    Value array(const Head& head, std::uint32_t depth) {
        inside(head.body, head.count, referenceBytes_, head.at);
        budget_.expectNodes(head.count, head.at);
        budget_.charge(head.count * sizeof(Value), head.at);
        auto out = Value::Array();
        out.array.reserve(static_cast<std::size_t>(head.count));
        for (std::uint64_t i = 0; i < head.count; ++i)
            out.array.push_back(object(reference(head.body, i), head.at, depth + 1));
        return out;
    }
    Value dictionary(const Head& head, std::uint32_t depth) {
        inside(head.body, head.count, std::uint64_t(referenceBytes_) * 2, head.at);
        budget_.expectNodes(head.count, head.at);
        budget_.charge(head.count * sizeof(Member), head.at);
        auto out = Value::Object();
        out.object.reserve(static_cast<std::size_t>(head.count));
        for (std::uint64_t i = 0; i < head.count; ++i) {
            const auto key = this->head(reference(head.body, i), head.at);
            if (key.type < 5 || key.type > 7) throw Stop{Error::non_text_key, key.at};
            Member member;
            member.name = text(key);
            member.value = object(reference(head.body, head.count + i), head.at, depth + 1);
            out.object.push_back(std::move(member));
        }
        ResolveDuplicates(out.object, options_.duplicateNames, statistics_.duplicateNames, head.at);
        return out;
    }
    Value object(std::uint64_t reference, std::size_t from, std::uint32_t depth) {
        const auto head = this->head(reference, from);
        auto& state = state_[static_cast<std::size_t>(reference)];
        budget_.node(head.at);
        switch (head.type) {
            case 0:
                if (head.low == 0) return Value::Null();
                if (head.low == 8 || head.low == 9) return Value::Boolean(head.low == 9);
                break;
            case 1: return integer(head);
            case 2:
                if (head.low != 2 && head.low != 3) throw Stop{Error::invalid_object, head.at};
                inside(head.body, std::uint64_t(1) << head.low, 1, head.at);
                return Value::Real(head.low == 3 ? std::bit_cast<double>(number(head.body, 8))
                    : static_cast<double>(std::bit_cast<float>(static_cast<std::uint32_t>(number(head.body, 4)))));
            case 3: return date(head);
            case 4: {
                inside(head.body, head.count, 1, head.at);
                budget_.charge(head.count, head.at);
                const auto bytes = source_.subspan(head.body, static_cast<std::size_t>(head.count));
                return Value::Bytes(std::vector<std::byte>(bytes.begin(), bytes.end()));
            }
            case 5:
            case 6:
            case 7: return Value::Text(text(head));
            case 8: return uid(head, depth);
            case 10:
            case 11:
            case 12:
            case 13: {
                if (state & active) throw Stop{Error::cyclic_reference, head.at};
                budget_.enter(depth, head.at);
                state |= active;
                if (head.type == 11 || head.type == 12) ++statistics_.sets;
                auto out = head.type == 13 ? dictionary(head, depth) : array(head, depth);
                state = seen;
                return out;
            }
            default: break;
        }
        throw Stop{Error::unsupported_object, head.at};
    }

    Bytes source_;
    const ReadOptions& options_;
    Budget& budget_;
    ReadStatistics& statistics_;
    std::size_t offsetBytes_ = 0, referenceBytes_ = 0, table_ = 0;
    std::uint64_t objects_ = 0;
    std::vector<std::uint8_t> state_;
};
}

Value ReadBinary(Bytes source, const ReadOptions& options, Budget& budget, ReadStatistics& statistics) {
    return Reader(source, options, budget, statistics).document();
}
} // namespace arken::fmt::plist::detail
