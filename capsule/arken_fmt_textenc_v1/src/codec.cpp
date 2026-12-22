#include "internal.hpp"
#include <algorithm>
#include <iterator>

namespace arken::fmt::textenc {
namespace {
enum class Kind : std::uint8_t { Unicode, Single, Multi };
struct Info {
    Encoding encoding;
    std::string_view name;
    Kind kind;
    std::uint16_t row;
    bool ascii;
};
#include "names.inc"
#include "tables.inc"
constexpr std::uint16_t undefined = detail::undefined;

constexpr bool InfosInOrder() {
    for (std::size_t i = 0; i < std::size(kInfos); ++i)
        if (static_cast<std::size_t>(kInfos[i].encoding) != i) return false;
    return std::size(kInfos) == encodingCount;
}
static_assert(InfosInOrder());
constexpr const Info& Describe(Encoding encoding) noexcept { return kInfos[static_cast<std::size_t>(encoding)]; }

// Sorted (index, value) pairs that replace cells of a base table.
template <std::size_t N>
std::uint16_t Patched(const std::uint16_t (&pairs)[N], std::size_t index, std::uint16_t base) noexcept {
    std::size_t low = 0, high = N / 2;
    while (low < high) {
        const auto middle = (low + high) / 2;
        if (pairs[middle * 2] < index) low = middle + 1;
        else high = middle;
    }
    return low < N / 2 && pairs[low * 2] == index ? pairs[low * 2 + 1] : base;
}
constexpr bool Within(unsigned value, unsigned low, unsigned high) noexcept { return value >= low && value <= high; }

// The character of a one-byte code at or above 0x80 (multi-byte encodings).
std::uint16_t HighSingle(Encoding encoding, unsigned a) noexcept {
    if (encoding == Encoding::shift_jis || encoding == Encoding::windows_31j) {
        if (Within(a, 0xa1, 0xdf)) return static_cast<std::uint16_t>(0xff61 + a - 0xa1);
        if (encoding == Encoding::windows_31j) {
            if (a == 0x80) return 0x80;
            if (a == 0xa0) return 0xf8f0;
            if (a >= 0xfd) return static_cast<std::uint16_t>(0xf8f1 + a - 0xfd);
        }
    }
    return undefined;
}
bool IsLead(Encoding encoding, unsigned a) noexcept {
    switch (encoding) {
        case Encoding::shift_jis: return Within(a, 0x81, 0x9f) || Within(a, 0xe0, 0xef);
        case Encoding::windows_31j: return Within(a, 0x81, 0x9f) || Within(a, 0xe0, 0xfc);
        case Encoding::euc_jp: return a == 0x8e || Within(a, 0xa1, 0xfe);
        case Encoding::gb2312: return Within(a, 0xa1, 0xfe);
        case Encoding::gbk: case Encoding::gb18030: return Within(a, 0x81, 0xfe);
        case Encoding::big5: case Encoding::windows_950: return Within(a, 0xa1, 0xf9);
        case Encoding::euc_kr: return Within(a, 0xa1, 0xfd);
        case Encoding::windows_949: return Within(a, 0x81, 0xfd);
        default: return false;
    }
}
std::uint16_t Jis(const std::uint16_t (&table)[94 * 94], unsigned a, unsigned b) noexcept {
    return Within(a, 0xa1, 0xfe) && Within(b, 0xa1, 0xfe) ? table[(a - 0xa1) * 94 + b - 0xa1] : undefined;
}
std::uint16_t Double(Encoding encoding, unsigned a, unsigned b) noexcept {
    if (!IsLead(encoding, a)) return undefined;
    switch (encoding) {
        case Encoding::shift_jis: case Encoding::windows_31j: {
            if (!Within(b, 0x40, 0xfc) || b == 0x7f) return undefined;
            const std::size_t index = (a - (a < 0xa0 ? 0x81u : 0xc1u)) * 188 + b - (b < 0x7f ? 0x40u : 0x41u);
            if (encoding == Encoding::windows_31j) return kCp932[index];
            return index < std::size(kJis0208) ? kJis0208[index] : undefined;
        }
        case Encoding::euc_jp:
            if (a == 0x8e) return Within(b, 0xa1, 0xdf) ? static_cast<std::uint16_t>(0xff61 + b - 0xa1) : undefined;
            return Jis(kJis0208, a, b);
        case Encoding::gb2312: case Encoding::gbk: case Encoding::gb18030: {
            if (!Within(b, 0x40, 0xfe) || b == 0x7f) return undefined;
            const std::size_t index = (a - 0x81) * 190 + b - (b < 0x7f ? 0x40u : 0x41u);
            if (encoding == Encoding::gbk) return Patched(kGbkDiff, index, kGb18030[index]);
            if (encoding == Encoding::gb18030) return kGb18030[index];
            return b < 0xa1 ? undefined : Patched(kGb2312Diff, (a - 0xa1) * 94 + b - 0xa1, kGb18030[index]);
        }
        case Encoding::big5: case Encoding::windows_950: {
            if (!Within(b, 0x40, 0x7e) && !Within(b, 0xa1, 0xfe)) return undefined;
            const std::size_t index = (a - 0xa1) * 157 + b - (b < 0x7f ? 0x40u : 0x62u);
            return encoding == Encoding::big5 ? Patched(kBig5Diff, index, kCp950[index]) : kCp950[index];
        }
        case Encoding::euc_kr: case Encoding::windows_949: {
            unsigned trail = 0;
            if (Within(b, 0x41, 0x5a)) trail = b - 0x41;
            else if (Within(b, 0x61, 0x7a)) trail = b - 0x61 + 26;
            else if (Within(b, 0x81, 0xfe)) trail = b - 0x81 + 52;
            else return undefined;
            if (encoding == Encoding::euc_kr && (b < 0xa1 || (a == 0xa4 && b == 0xd4))) return undefined;
            return kCp949[(a - 0x81) * 178 + trail];
        }
        default: return undefined;
    }
}
// GB18030 four-byte codes. Returns 0x110000 for an unassigned index.
char32_t GbFromLinear(std::uint32_t linear) noexcept {
    if (linear >= 189000) return linear - 189000 < 0x100000 ? 0x10000 + linear - 189000 : 0x110000;
    if (linear >= 39420) return 0x110000;
    std::size_t low = 0, high = std::size(kGbRanges) / 2;
    while (high - low > 1) {
        const auto middle = (low + high) / 2;
        if (kGbRanges[middle * 2] <= linear) low = middle;
        else high = middle;
    }
    return kGbRanges[low * 2 + 1] + (linear - kGbRanges[low * 2]);
}
std::uint32_t GbToLinear(char32_t value) noexcept { // of a character without a two-byte code
    if (value >= 0x10000) return 189000 + static_cast<std::uint32_t>(value - 0x10000);
    std::size_t low = 0, high = std::size(kGbRanges) / 2;
    while (high - low > 1) {
        const auto middle = (low + high) / 2;
        if (kGbRanges[middle * 2 + 1] <= value) low = middle;
        else high = middle;
    }
    return kGbRanges[low * 2] + static_cast<std::uint32_t>(value - kGbRanges[low * 2 + 1]);
}
// KS X 1001 composed syllable: A4D4 followed by the codes of three letters (A4D4: no final).
bool Composed(unsigned lead, unsigned vowel, unsigned tail, char32_t& out) noexcept {
    // Position of each compatibility letter U+3131..U+314E among the initials and the finals.
    static constexpr std::int8_t initials[] = {0, 1, -1, 2, -1, -1, 3, 4, 5, -1, -1, -1, -1, -1, -1, -1, 6, 7, 8, -1, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18};
    static constexpr std::int8_t finals[] = {1, 2, 3, 4, 5, 6, 7, -1, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, -1, 18, 19, 20, 21, 22, -1, 23, 24, 25, 26, 27};
    if (!Within(lead, 0xa1, 0xbe) || !Within(vowel, 0xbf, 0xd3)) return false;
    const int first = initials[lead - 0xa1];
    const int last = tail == 0xd4 ? 0 : Within(tail, 0xa1, 0xbe) ? finals[tail - 0xa1] : -1;
    if (first < 0 || last < 0) return false;
    out = static_cast<char32_t>(0xac00 + (first * 21 + static_cast<int>(vowel - 0xbf)) * 28 + last);
    return true;
}
void AppendUtf8(std::string& out, char32_t c) {
    const auto put = [&](char32_t v) { out.push_back(static_cast<char>(static_cast<unsigned char>(v))); };
    if (c < 0x80) put(c);
    else if (c < 0x800) { put(0xc0 | (c >> 6)); put(0x80 | (c & 0x3f)); }
    else if (c < 0x10000) { put(0xe0 | (c >> 12)); put(0x80 | ((c >> 6) & 0x3f)); put(0x80 | (c & 0x3f)); }
    else { put(0xf0 | (c >> 18)); put(0x80 | ((c >> 12) & 0x3f)); put(0x80 | ((c >> 6) & 0x3f)); put(0x80 | (c & 0x3f)); }
}

constexpr std::uint32_t mapped = 0x01000000, lookAlike = 0x02000000;
// Character (below 0x10000) -> code, built per call so nothing global is mutable.
class Reverse {
public:
    explicit Reverse(Encoding encoding) : codes_(0x10000, 0) {
        const auto& info = Describe(encoding);
        const auto add = [&](std::uint16_t character, std::uint32_t code) {
            if (character != undefined && !codes_[character]) codes_[character] = mapped | code;
        };
        if (info.kind == Kind::Single) {
            for (unsigned b = 0; b < 256; ++b) add(detail::SingleByteTable(encoding)[b], b);
        } else {
            const auto table = encoding == Encoding::iso_2022_jp ? Encoding::euc_jp : encoding;
            const bool iso = encoding == Encoding::iso_2022_jp;
            for (unsigned a = 0x80; a < 256; ++a) {
                add(HighSingle(table, a), a);
                if (iso && a == 0x8e) continue; // no half-width katakana
                for (unsigned b = 0x40; b < 256; ++b) add(Double(table, a, b), a << 8 | b);
            }
            if (encoding == Encoding::euc_jp)
                for (unsigned a = 0xa1; a < 0xff; ++a)
                    for (unsigned b = 0xa1; b < 0xff; ++b) add(Jis(kJis0212, a, b), 0x8f0000 | a << 8 | b);
        }
        for (const auto& item : kEncodeOverrides) {
            if (item.encoding != encoding) continue;
            std::uint32_t back = 0;
            if (info.kind == Kind::Single) back = detail::SingleByteTable(encoding)[item.code & 0xff];
            else if (item.code < 0x80) back = item.code;
            else back = item.code < 0x100 ? HighSingle(encoding, item.code) : Double(encoding, item.code >> 8, item.code & 0xff);
            codes_[item.character] = mapped | item.code | (back == item.character ? 0 : lookAlike);
        }
    }
    [[nodiscard]] std::uint32_t operator[](char32_t c) const noexcept { return c < 0x10000 ? codes_[c] : 0; }

private:
    std::vector<std::uint32_t> codes_;
};

std::string Normalized(std::string_view name) {
    std::string key;
    for (char c : name) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) key.push_back(c);
        else if (c != '-' && c != '_' && c != '.' && c != ':' && c != ' ') return {};
    }
    return key;
}
} // namespace

namespace detail {
bool IsSingleByte(Encoding encoding) noexcept { return Describe(encoding).kind == Kind::Single; }
const std::uint16_t* SingleByteTable(Encoding encoding) noexcept { return kSingleByte + std::size_t(Describe(encoding).row) * 256; }

Reader::Reader(Bytes source, Encoding encoding, std::size_t position) noexcept
    : source_(source), at_(position), encoding_(encoding) {
    if (IsSingleByte(encoding)) table_ = SingleByteTable(encoding);
    else ascii_ = Describe(encoding).ascii;
}
Reader::Status Reader::bad(std::size_t length) noexcept { at_ += length; return Status::invalid; }
Reader::Status Reader::take(std::size_t length, char32_t value, char32_t& out) noexcept {
    at_ += length;
    out = value;
    return Status::character;
}
Reader::Status Reader::next(char32_t& value) noexcept {
    start_ = at_;
    if (at_ >= source_.size()) return Status::end;
    const auto a = byte(at_);
    if (table_) return table_[a] == undefined ? bad(1) : take(1, table_[a], value);
    if (ascii_ && a < 0x80) return take(1, a, value);
    switch (encoding_) {
        case Encoding::utf_8: return utf8(value);
        case Encoding::utf_16le: return utf16(value, false);
        case Encoding::utf_16be: return utf16(value, true);
        case Encoding::utf_32le: return utf32(value, false);
        case Encoding::utf_32be: return utf32(value, true);
        case Encoding::iso_2022_jp: return iso2022(value);
        default: return doubleByte(value);
    }
}
Reader::Status Reader::utf8(char32_t& value) noexcept {
    const unsigned a = byte(at_);
    unsigned length = 0, low = 0x80, high = 0xbf;
    char32_t c = 0;
    if (Within(a, 0xc2, 0xdf)) { length = 2; c = a & 0x1f; }
    else if (Within(a, 0xe0, 0xef)) {
        length = 3; c = a & 0x0f;
        if (a == 0xe0) low = 0xa0;
        if (a == 0xed) high = 0x9f;
    } else if (Within(a, 0xf0, 0xf4)) {
        length = 4; c = a & 0x07;
        if (a == 0xf0) low = 0x90;
        if (a == 0xf4) high = 0x8f;
    } else return bad(1);
    for (unsigned i = 1; i < length; ++i) {
        if (at_ + i >= source_.size()) return bad(i);
        const unsigned b = byte(at_ + i);
        if (!Within(b, low, high)) return bad(i);
        low = 0x80; high = 0xbf;
        c = (c << 6) | (b & 0x3f);
    }
    return take(length, c, value);
}
Reader::Status Reader::utf16(char32_t& value, bool big) noexcept {
    const auto left = source_.size() - at_;
    if (left < 2) return bad(left);
    const auto unit = [&](std::size_t i) { return static_cast<char32_t>(big ? byte(i) << 8 | byte(i + 1) : byte(i + 1) << 8 | byte(i)); };
    const auto first = unit(at_);
    if (first < 0xd800 || first > 0xdfff) return take(2, first, value);
    if (first > 0xdbff || left < 4) return bad(first > 0xdbff ? 2 : left);
    const auto second = unit(at_ + 2);
    if (second < 0xdc00 || second > 0xdfff) return bad(2);
    return take(4, 0x10000 + ((first - 0xd800) << 10) + (second - 0xdc00), value);
}
Reader::Status Reader::utf32(char32_t& value, bool big) noexcept {
    const auto left = source_.size() - at_;
    if (left < 4) return bad(left);
    char32_t c = 0;
    for (std::size_t i = 0; i < 4; ++i) c = (c << 8) | byte(at_ + (big ? i : 3 - i));
    if (c > 0x10ffff || (c >= 0xd800 && c <= 0xdfff)) return bad(4);
    return take(4, c, value);
}
Reader::Status Reader::doubleByte(char32_t& value) noexcept {
    const auto left = source_.size() - at_;
    const unsigned a = byte(at_);
    if (const auto single = HighSingle(encoding_, a); single != undefined) return take(1, single, value);
    if (encoding_ == Encoding::euc_jp && a == 0x8f) {
        if (left < 3) return bad(1);
        const auto c = Jis(kJis0212, byte(at_ + 1), byte(at_ + 2));
        return c == undefined ? bad(1) : take(3, c, value);
    }
    if (left < 2 || !IsLead(encoding_, a)) return bad(1);
    const unsigned b = byte(at_ + 1);
    if (encoding_ == Encoding::gb18030 && Within(b, 0x30, 0x39)) {
        if (left < 4 || !Within(byte(at_ + 2), 0x81, 0xfe) || !Within(byte(at_ + 3), 0x30, 0x39)) return bad(1);
        const auto c = GbFromLinear((((a - 0x81u) * 10 + b - 0x30u) * 126 + byte(at_ + 2) - 0x81u) * 10 + byte(at_ + 3) - 0x30u);
        return c > 0x10ffff ? bad(4) : take(4, c, value);
    }
    if (encoding_ == Encoding::euc_kr && a == 0xa4 && b == 0xd4) {
        char32_t c = 0;
        if (left >= 8 && byte(at_ + 2) == 0xa4 && byte(at_ + 4) == 0xa4 && byte(at_ + 6) == 0xa4
            && Composed(byte(at_ + 3), byte(at_ + 5), byte(at_ + 7), c)) return take(8, c, value);
        return bad(2);
    }
    const auto c = Double(encoding_, a, b);
    if (c == undefined) return bad(b < 0x80 ? 1 : 2);
    return take(2, c, value);
}
Reader::Status Reader::iso2022(char32_t& value) noexcept {
    while (at_ < source_.size() && byte(at_) == 0x1b) {
        const auto left = source_.size() - at_;
        const unsigned b = left > 1 ? byte(at_ + 1) : 0u, c = left > 2 ? byte(at_ + 2) : 0u;
        std::size_t length = 3;
        if (b == '(' && c == 'B') set_ = Set::ascii;
        else if (b == '(' && c == 'J') set_ = Set::roman;
        else if (b == '(' && c == 'I') set_ = Set::katakana;
        else if (b == '$' && (c == 'B' || c == '@')) set_ = Set::jis0208;
        else if (b == '$' && c == '(' && left > 3 && byte(at_ + 3) == 'D') { set_ = Set::jis0212; length = 4; }
        else { start_ = at_; return bad(1); }
        at_ += length;
        start_ = at_;
    }
    if (at_ >= source_.size()) return Status::end;
    const unsigned a = byte(at_);
    if (a >= 0x80) return bad(1);
    if (a < 0x20 || set_ == Set::ascii) return take(1, a, value);
    if (set_ == Set::roman) return take(1, a == 0x5c ? 0xa5 : a == 0x7e ? 0x203e : a, value);
    if (set_ == Set::katakana) return Within(a, 0x21, 0x5f) ? take(1, 0xff61 + a - 0x21, value) : bad(1);
    if (source_.size() - at_ < 2) return bad(1);
    const unsigned b = byte(at_ + 1);
    if (b >= 0x80) return bad(1);
    const auto c = Jis(set_ == Set::jis0208 ? kJis0208 : kJis0212, a | 0x80, b | 0x80);
    if (c == undefined) return bad(b < 0x21 ? 1 : 2);
    return take(2, c, value);
}
} // namespace detail

std::string_view Name(Encoding encoding) noexcept {
    return static_cast<std::size_t>(encoding) < encodingCount ? Describe(encoding).name : std::string_view("unknown");
}
bool FindEncoding(std::string_view name, Encoding& out) {
    if (name.size() > 40) return false;
    const auto key = Normalized(name);
    const auto* end = std::end(kAliases);
    const auto* found = std::lower_bound(std::begin(kAliases), end, key, [](const Alias& a, const std::string& k) { return a.key < k; });
    if (key.empty() || found == end || found->key != key) return false;
    out = found->encoding;
    return true;
}
std::string_view ByteOrderMark(Encoding encoding) noexcept {
    using namespace std::string_view_literals;
    switch (encoding) {
        case Encoding::utf_8: return "\xef\xbb\xbf"sv;
        case Encoding::utf_16le: return "\xff\xfe"sv;
        case Encoding::utf_16be: return "\xfe\xff"sv;
        case Encoding::utf_32le: return "\xff\xfe\0\0"sv;
        case Encoding::utf_32be: return "\0\0\xfe\xff"sv;
        case Encoding::gb18030: return "\x84\x31\x95\x33"sv;
        default: return {};
    }
}

DecodeResult Decode(Bytes source, Encoding encoding, const DecodeOptions& options, const Limits& limits) {
    DecodeResult result;
    const auto fail = [&](Error error, std::uint64_t offset) {
        DecodeResult failed;
        failed.error = error;
        failed.offset = offset;
        return failed;
    };
    if (source.size() > limits.maximumSourceBytes) return fail(Error::source_limit, 0);
    const auto startsWith = [&](Encoding which) {
        const auto mark = ByteOrderMark(which);
        if (mark.empty() || source.size() < mark.size()) return false;
        for (std::size_t i = 0; i < mark.size(); ++i)
            if (std::to_integer<unsigned char>(source[i]) != static_cast<unsigned char>(mark[i])) return false;
        return true;
    };
    // The swapped mark is a noncharacter: the stated byte order is wrong.
    if ((encoding == Encoding::utf_16le && startsWith(Encoding::utf_16be)) || (encoding == Encoding::utf_16be && startsWith(Encoding::utf_16le))
        || (encoding == Encoding::utf_32le && startsWith(Encoding::utf_32be)) || (encoding == Encoding::utf_32be && startsWith(Encoding::utf_32le)))
        return fail(Error::bom_mismatch, 0);
    std::size_t begin = 0;
    if (options.stripBom && startsWith(encoding)) begin = ByteOrderMark(encoding).size();
    result.bomBytes = static_cast<std::uint32_t>(begin);
    result.text.reserve(static_cast<std::size_t>(std::min<std::uint64_t>(source.size() - begin, limits.maximumOutputBytes)));
    detail::Reader reader(source, encoding, begin);
    char32_t c = 0;
    for (;;) {
        const auto status = reader.next(c);
        if (status == detail::Reader::Status::end) break;
        if (status == detail::Reader::Status::invalid) {
            if (!options.lossy) return fail(Error::invalid_sequence, reader.start());
            ++result.replaced;
            c = 0xfffd;
        }
        AppendUtf8(result.text, c);
        ++result.characters;
        if (result.text.size() > limits.maximumOutputBytes) return fail(Error::output_limit, reader.start());
    }
    return result;
}

EncodeResult Encode(std::string_view utf8, Encoding encoding, const EncodeOptions& options, const Limits& limits) {
    EncodeResult result;
    const auto fail = [](Error error, std::uint64_t offset, char32_t character = 0) {
        EncodeResult failed;
        failed.error = error;
        failed.offset = offset;
        failed.character = character;
        return failed;
    };
    if (utf8.size() > limits.maximumSourceBytes) return fail(Error::source_limit, 0);
    if (options.bom && ByteOrderMark(encoding).empty()) return fail(Error::bom_unsupported, 0);
    const auto& info = Describe(encoding);
    std::optional<Reverse> reverse;
    if (info.kind != Kind::Unicode) reverse.emplace(encoding);
    auto& out = result.bytes;
    const auto put = [&](std::uint32_t v) { out.push_back(std::byte(v & 0xff)); };
    const auto code = [&](std::uint32_t v) {
        if (v > 0xffff) put(v >> 16);
        if (v > 0xff) put(v >> 8);
        put(v);
    };
    enum class Set : std::uint8_t { ascii, roman, jis0208 } set = Set::ascii;
    const auto select = [&](Set wanted) {
        if (set == wanted) return;
        set = wanted;
        put(0x1b); put(wanted == Set::jis0208 ? '$' : '('); put(wanted == Set::roman ? 'J' : 'B');
    };
    // Writes one character; false when the encoding has no code for it.
    const auto write = [&](char32_t c) {
        switch (encoding) {
            case Encoding::utf_8:
                if (c < 0x80) put(c);
                else if (c < 0x800) { put(0xc0 | (c >> 6)); put(0x80 | (c & 0x3f)); }
                else if (c < 0x10000) { put(0xe0 | (c >> 12)); put(0x80 | ((c >> 6) & 0x3f)); put(0x80 | (c & 0x3f)); }
                else { put(0xf0 | (c >> 18)); put(0x80 | ((c >> 12) & 0x3f)); put(0x80 | ((c >> 6) & 0x3f)); put(0x80 | (c & 0x3f)); }
                return true;
            case Encoding::utf_16le: case Encoding::utf_16be: {
                const auto unit = [&](std::uint32_t v) {
                    if (encoding == Encoding::utf_16be) { put(v >> 8); put(v); }
                    else { put(v); put(v >> 8); }
                };
                if (c < 0x10000) unit(c);
                else { unit(0xd800 + ((c - 0x10000) >> 10)); unit(0xdc00 + ((c - 0x10000) & 0x3ff)); }
                return true;
            }
            case Encoding::utf_32le: for (int s = 0; s < 32; s += 8) put(c >> s);
                return true;
            case Encoding::utf_32be: for (int s = 24; s >= 0; s -= 8) put(c >> s);
                return true;
            case Encoding::iso_2022_jp:
                if (c == 0x0e || c == 0x0f || c == 0x1b) return false; // would be read as code switching
                if (c < 0x80) { select(Set::ascii); put(c); return true; }
                if (c == 0xa5 || c == 0x203e) { select(Set::roman); put(c == 0xa5 ? 0x5c : 0x7e); return true; }
                if (const auto v = (*reverse)[c]) { select(Set::jis0208); put((v >> 8 & 0xff) & 0x7f); put(v & 0x7f); return true; }
                return false;
            default: break;
        }
        if (info.ascii && c < 0x80) { put(c); return true; }
        if (const auto v = (*reverse)[c]) {
            if (v & lookAlike) ++result.bestFit;
            code(v & 0xffffff);
            return true;
        }
        if (encoding == Encoding::gb18030) {
            auto linear = GbToLinear(c);
            const auto d = linear % 10; linear /= 10;
            const auto third = linear % 126; linear /= 126;
            put(0x81 + linear / 10); put(0x30 + linear % 10); put(0x81 + third); put(0x30 + d);
            return true;
        }
        return false;
    };
    const auto emit = [&](char32_t c, std::uint64_t position) {
        if (write(c)) return true;
        if (encoding == Encoding::windows_1258) {
            for (std::size_t i = 0; i < std::size(kVietnamese); i += 3)
                if (kVietnamese[i] == c) {
                    ++result.decomposed;
                    return write(kVietnamese[i + 1]) && write(kVietnamese[i + 2]);
                }
        }
        if (!options.lossy) { result.offset = position; result.character = c; return false; }
        ++result.replaced;
        return write('?');
    };
    if (options.bom)
        for (const char b : ByteOrderMark(encoding)) put(static_cast<unsigned char>(b));
    const auto source = std::as_bytes(std::span(utf8.data(), utf8.size()));
    detail::Reader reader(source, Encoding::utf_8);
    char32_t c = 0;
    bool afterReturn = false; // the previous character was CR, already written as a newline
    for (;; ++result.characters) {
        const auto status = reader.next(c);
        if (status == detail::Reader::Status::end) break;
        if (status == detail::Reader::Status::invalid) return fail(Error::invalid_utf8, reader.start());
        if (options.newline != Newline::keep && (c == '\r' || c == '\n')) {
            const bool wide = options.newline == Newline::crlf;
            const bool pairEnd = c == '\n' && afterReturn;
            const bool pairStart = c == '\r' && reader.position() < source.size() && source[reader.position()] == std::byte{'\n'};
            afterReturn = c == '\r';
            if (pairEnd) continue;
            if (pairStart ? !wide : (wide || c == '\r')) ++result.newlinesChanged;
            if ((wide && !emit('\r', result.characters)) || !emit('\n', result.characters))
                return fail(Error::unmappable_character, result.offset, result.character);
        } else {
            afterReturn = false;
            if (!emit(c, result.characters)) return fail(Error::unmappable_character, result.offset, result.character);
        }
        if (out.size() > limits.maximumOutputBytes) return fail(Error::output_limit, result.characters);
    }
    if (encoding == Encoding::iso_2022_jp) select(Set::ascii);
    if (out.size() > limits.maximumOutputBytes) return fail(Error::output_limit, result.characters);
    result.offset = 0;
    return result;
}

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::source_limit: return "source_limit";
        case Error::output_limit: return "output_limit";
        case Error::empty_source: return "empty_source";
        case Error::invalid_sequence: return "invalid_sequence";
        case Error::unmappable_character: return "unmappable_character";
        case Error::invalid_utf8: return "invalid_utf8";
        case Error::bom_mismatch: return "bom_mismatch";
        case Error::bom_unsupported: return "bom_unsupported";
        case Error::ambiguous_encoding: return "ambiguous_encoding";
        case Error::unrecognized_encoding: return "unrecognized_encoding";
        case Error::unsupported_encoding: return "unsupported_encoding";
        case Error::binary_data: return "binary_data";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "Text converted.";
        case Error::source_limit: return "The text file is larger than this conversion admits.";
        case Error::output_limit: return "The converted text is larger than this conversion admits.";
        case Error::empty_source: return "The file holds no text.";
        case Error::invalid_sequence: return "The file is not valid text in this encoding.";
        case Error::unmappable_character: return "The target encoding cannot represent a character of the text.";
        case Error::invalid_utf8: return "The text to encode is not valid UTF-8.";
        case Error::bom_mismatch: return "The byte order mark contradicts the stated byte order.";
        case Error::bom_unsupported: return "The target encoding has no byte order mark.";
        case Error::ambiguous_encoding: return "The encoding of the text could not be determined with confidence.";
        case Error::unrecognized_encoding: return "The text does not resemble any encoding that is detected automatically.";
        case Error::unsupported_encoding: return "The text uses an ISO-2022 variant that is not supported (ISO-2022-KR, ISO-2022-CN, ISO-2022-JP-2 or ISO-2022-JP-3).";
        case Error::binary_data: return "The file looks like binary data, not text.";
    }
    return "Text conversion failed.";
}
} // namespace arken::fmt::textenc
