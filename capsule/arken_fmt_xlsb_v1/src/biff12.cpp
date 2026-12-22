#include "biff12.hpp"
#include <bit>

namespace arken::fmt::xlsb::detail {
void Fail(Error error) { throw Failure{error}; }

std::uint8_t Records::Byte() {
    if (at_ >= part_.size()) Fail(Error::malformed_record);
    return std::to_integer<std::uint8_t>(part_[at_++]);
}
bool Records::Next(Record& record) {
    if (at_ == part_.size()) return false;
    record.type = Byte();
    if (record.type & 0x80u) {
        const std::uint32_t high = Byte();
        if (high & 0x80u) Fail(Error::malformed_record);
        record.type = (record.type & 0x7fu) | (high << 7);
    }
    std::uint32_t size = 0;
    for (unsigned shift = 0;; shift += 7) {
        if (shift == 28) Fail(Error::malformed_record);
        const std::uint32_t byte = Byte();
        size |= (byte & 0x7fu) << shift;
        if (!(byte & 0x80u)) break;
    }
    if (size > part_.size() - at_) Fail(Error::malformed_record);
    record.data = part_.subspan(at_, size);
    at_ += size;
    return true;
}

void Fields::Skip(std::uint64_t bytes) {
    if (bytes > data_.size() - at_) Fail(malformed_);
    at_ += static_cast<std::size_t>(bytes);
}
std::uint8_t Fields::U8() {
    const auto start = at_;
    Skip(1);
    return std::to_integer<std::uint8_t>(data_[start]);
}
std::uint16_t Fields::U16() {
    const std::uint32_t low = U8();
    return static_cast<std::uint16_t>(low | (std::uint32_t(U8()) << 8));
}
std::uint32_t Fields::U32() {
    const std::uint32_t low = U16();
    return low | (std::uint32_t(U16()) << 16);
}
double Fields::F64() {
    const std::uint64_t low = U32();
    return std::bit_cast<double>(low | (std::uint64_t(U32()) << 32));
}
WideText Fields::Wide() {
    WideText text;
    text.count = U32();
    const auto start = at_;
    Skip(std::uint64_t(text.count) * 2);
    text.units = data_.data() + start;
    return text;
}
bool Fields::NullableWide(WideText& text) {
    const auto start = at_;
    if (U32() == 0xffffffffu) return false;
    at_ = start;
    text = Wide();
    return true;
}
RichText Fields::Rich() {
    RichText rich;
    const auto flags = U8();
    rich.text = Wide();
    if (flags & 1u) {
        const std::uint64_t runs = U32();
        Skip(runs * 4);
        rich.runs = runs != 0;
    }
    if (flags & 2u) {
        const auto phonetic = Wide();
        Skip(std::uint64_t(U32()) * 6 + 4); // Runs, then the phonetic font and alignment.
        rich.phonetic = phonetic.count != 0;
    }
    return rich;
}
void Fields::Formula() {
    Skip(2);
    Skip(U32());
    Skip(U32());
}

namespace {
template <class F> std::uint64_t EachScalar(WideText text, F&& visit) {
    const auto unit = [&](std::uint32_t i) {
        return std::to_integer<std::uint32_t>(text.units[std::size_t(i) * 2])
            | (std::to_integer<std::uint32_t>(text.units[std::size_t(i) * 2 + 1]) << 8);
    };
    std::uint64_t replaced = 0;
    for (std::uint32_t i = 0; i < text.count; ++i) {
        std::uint32_t c = unit(i);
        if (c >= 0xd800 && c < 0xe000) {
            const std::uint32_t low = c < 0xdc00 && i + 1 < text.count ? unit(i + 1) : 0;
            if (low >= 0xdc00 && low < 0xe000) {
                c = 0x10000 + ((c - 0xd800) << 10) + (low - 0xdc00);
                ++i;
            } else {
                c = 0xfffd;
                ++replaced;
            }
        }
        visit(c);
    }
    return replaced;
}
}
Utf8Size MeasureUtf8(WideText text) {
    Utf8Size size;
    size.replaced = EachScalar(text, [&](std::uint32_t c) { size.bytes += c < 0x80 ? 1u : c < 0x800 ? 2u : c < 0x10000 ? 3u : 4u; });
    return size;
}
std::string ToUtf8(WideText text) {
    std::string out;
    out.reserve(static_cast<std::size_t>(MeasureUtf8(text).bytes));
    const auto put = [&](std::uint32_t byte) { out.push_back(static_cast<char>(static_cast<unsigned char>(byte))); };
    EachScalar(text, [&](std::uint32_t c) {
        if (c < 0x80) {
            put(c);
        } else if (c < 0x800) {
            put(0xc0 | (c >> 6)); put(0x80 | (c & 0x3f));
        } else if (c < 0x10000) {
            put(0xe0 | (c >> 12)); put(0x80 | ((c >> 6) & 0x3f)); put(0x80 | (c & 0x3f));
        } else {
            put(0xf0 | (c >> 18)); put(0x80 | ((c >> 12) & 0x3f)); put(0x80 | ((c >> 6) & 0x3f)); put(0x80 | (c & 0x3f));
        }
    });
    return out;
}
double DecodeRk(std::uint32_t rk) noexcept {
    // Bit 0: value was multiplied by 100. Bit 1: a signed 30-bit integer rather than the
    // 30 high bits of a binary64.
    const double value = (rk & 2u) ? static_cast<double>(static_cast<std::int32_t>(rk & ~3u) / 4)
                                   : std::bit_cast<double>(std::uint64_t(rk & ~3u) << 32);
    return (rk & 1u) ? value / 100.0 : value;
}
} // namespace arken::fmt::xlsb::detail
