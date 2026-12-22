#include "internal.hpp"
#include <algorithm>
#include <array>
#include <iterator>
#include <limits>

// Detection. In order: byte order mark, UTF-32/UTF-16 structure (only when NUL or control bytes
// rule out 8-bit text), ISO-2022-JP escapes, ASCII, UTF-8 validity, then a statistical choice.
// The statistic is the cost in bits of the decoded text under small letter-pair (alphabets) or
// character-frequency (Japanese, Chinese, Korean) models. All costs are integers in 1/8 bit.
namespace arken::fmt::textenc {
namespace {
#include "models.inc"
using detail::Reader;
constexpr std::uint64_t bit = 8;
constexpr std::size_t sampleBytes = 64 * 1024;
constexpr std::uint64_t marginBits = 7;      // closer than this to different text: ambiguous
constexpr std::uint64_t foreignBits = 8;     // a language that is not usually written in the encoding
constexpr std::uint64_t implausibleBits = 9; // average per scored event above which nothing fits
constexpr std::uint64_t implausibleIdeographBits = 15;

// Languages usually written in each encoding; any other pairing costs a few bits.
constexpr std::string_view western = " symbols fr de es pt it nl sv da nb fi is ga ca gl lb br gd ", central = " pl cs sk hu hr sl ro sq ",
    baltic = " et lv lt ", cyrillic = " ru uk bg be sr mk ";
struct Prior { Encoding encoding; std::uint32_t bits; std::string_view languages = {}; };
constexpr Prior singles[] = {
    {Encoding::windows_1252, 0, western}, {Encoding::windows_1250, 0, central}, {Encoding::windows_1251, 0, cyrillic}, {Encoding::windows_1253, 0, " el "},
    {Encoding::windows_1254, 1, " tr "}, {Encoding::windows_1255, 0, " he "}, {Encoding::windows_1256, 0, " ar fa "}, {Encoding::windows_1257, 1, baltic},
    {Encoding::windows_1258, 1, " vi "}, {Encoding::windows_874, 0, " th "}, {Encoding::koi8_r, 1, " ru bg "}, {Encoding::koi8_u, 2, " uk be "},
    {Encoding::iso_8859_1, 2, western}, {Encoding::iso_8859_2, 2, central}, {Encoding::iso_8859_3, 5, " eo mt "}, {Encoding::iso_8859_4, 4, baltic},
    {Encoding::iso_8859_5, 2, cyrillic}, {Encoding::iso_8859_6, 2, " ar "}, {Encoding::iso_8859_7, 2, " el "}, {Encoding::iso_8859_8, 2, " he "},
    {Encoding::iso_8859_9, 2, " tr "}, {Encoding::iso_8859_10, 5, " is sv da nb fi et "}, {Encoding::iso_8859_11, 2, " th "}, {Encoding::iso_8859_13, 4, baltic},
    {Encoding::iso_8859_14, 5, " cy ga gd br "}, {Encoding::iso_8859_15, 2, western}, {Encoding::iso_8859_16, 5, central}, {Encoding::mac_roman, 4, western},
    {Encoding::ibm437, 4, western}, {Encoding::ibm850, 4, western}, {Encoding::ibm852, 4, central}, {Encoding::ibm866, 3, cyrillic}, {Encoding::mac_cyrillic, 5, cyrillic},
    {Encoding::ibm855, 5, cyrillic}};
constexpr Prior multis[] = {{Encoding::windows_31j, 2}, {Encoding::euc_jp, 2}, {Encoding::gb18030, 2}, {Encoding::windows_950, 2}, {Encoding::windows_949, 2}};

constexpr bool Within(char32_t v, char32_t low, char32_t high) noexcept { return v >= low && v <= high; }
char32_t Fold(char32_t c) noexcept {
    if (c < 0x80) return c >= 'A' && c <= 'Z' ? c + 32 : c;
    std::size_t low = 0, high = std::size(kFold) / 2;
    while (low < high) {
        const auto middle = (low + high) / 2;
        if (kFold[middle * 2] < c) low = middle + 1;
        else high = middle;
    }
    return low < std::size(kFold) / 2 && kFold[low * 2] == c ? kFold[low * 2 + 1] : c;
}
bool IsLetter(char32_t c) noexcept {
    if (c < 0x80) return Within(c, 'a', 'z') || Within(c, 'A', 'Z');
    return (Within(c, 0xc0, 0x24f) && c != 0xd7 && c != 0xf7) || Within(c, 0x300, 0x36f) || (Within(c, 0x386, 0x3ff) && c != 0x387)
        || Within(c, 0x400, 0x52f) || Within(c, 0x5b0, 0x5f2) || Within(c, 0x620, 0x652) || Within(c, 0x66e, 0x6d3)
        || Within(c, 0xe01, 0xe3a) || Within(c, 0xe40, 0xe4e) || Within(c, 0x1e00, 0x1fff) || c == 0x200c || c == 0x200d;
}
bool IsBox(char32_t c) noexcept { return Within(c, 0x2500, 0x259f); }
// Cost of a character that is not a letter, whatever the language.
std::uint64_t SymbolCost(char32_t c) noexcept {
    switch (c) {
        case 0x2018: case 0x2019: case 0x201c: case 0x201d: case 0x201e: case 0x201a: case 0x2013: case 0x2014: case 0x2026:
        case 0xab: case 0xbb: case 0xa0: case 0x20ac: case 0xb0: return 7 * bit;
        case 0x2022: case 0x2122: case 0xa9: case 0xae: case 0xa7: case 0xb7: case 0xbf: case 0xa1: case 0xaa: case 0xba:
        case 0xa3: case 0x2039: case 0x203a: case 0x60c: case 0x61b: case 0x61f: case 0x2116: return 8 * bit;
        case 0xad: case 0x200e: case 0x200f: return 9 * bit;
        case 0xbd: return 10 * bit;
        case 0xa4: case 0xa6: case 0xa8: case 0xaf: case 0xb4: case 0xb8: return 16 * bit; // left out of ISO-8859-15 as rare
        default: break;
    }
    if (Within(c, 0x80, 0x9f)) return 25 * bit;
    if (IsBox(c)) return 8 * bit;
    if (Within(c, 0xe000, 0xf8ff)) return 30 * bit;
    return 13 * bit;
}

// Extra cost of a symbol inside a word: directly after, or directly before, a letter.
std::uint64_t AfterLetter(char32_t c) noexcept {
    switch (c) {
        case 0x2019: case 0xa0: case 0xad: case 0xb7: case 0x200e: case 0x200f: return 0;
        case 0x201c: case 0x2018: case 0xab: case 0xbb: return 2 * bit;
        case 0x201d: case 0x2026: case 0x2013: case 0x2014: case 0x2122: case 0xae: case 0x203a: case 0xb0: case 0xaa: case 0xba:
        case 0x60c: case 0x61b: case 0x61f: return 0;
        case 0x201e: case 0x201a: case 0x2039: case 0xbf: case 0xa1: case 0xa7: case 0xa3: case 0x20ac: return 8 * bit;
        default: return 4 * bit;
    }
}
std::uint64_t BeforeLetter(char32_t c) noexcept {
    switch (c) {
        case 0x2019: case 0xa0: case 0xad: case 0xb7: case 0x200e: case 0x200f: case 0x201e: case 0x201a: case 0x2039: case 0xbf:
        case 0xa1: case 0x201c: case 0x2018: case 0xab: return 0;
        case 0xbb: case 0x2026: case 0x2013: case 0x2014: return bit;
        case 0x201d: case 0x203a: return 3 * bit;
        default: return 5 * bit;
    }
}

struct Scored {
    Encoding encoding = Encoding::utf_8;
    std::uint64_t cost = 0; // prior included
    std::uint64_t events = 0;
    std::string_view language;
};
using PairCounts = std::vector<std::uint32_t>; // [previous << 8 | next]
struct ActivePair { std::uint8_t previous, next; std::uint32_t count; };

std::uint64_t LetterPairCost(const Language& language, char32_t a, char32_t b) noexcept { // folded letters or space
    const auto* first = kPairKeys + language.pairs;
    const auto* last = first + language.pairCount;
    const auto key = static_cast<std::uint32_t>(a << 16 | b);
    const auto* found = std::lower_bound(first, last, key);
    if (found != last && *found == key) return kPairCosts[found - kPairKeys];
    const auto knows = [&](char32_t c) {
        return std::binary_search(kAlphabets + language.letters, kAlphabets + language.letters + language.letterCount, static_cast<std::uint16_t>(c));
    };
    if (b >= 0x80) return (knows(b) ? 11 : 17) * bit;
    return (knows(a) ? 9 : 6) * bit;
}
bool Lists(std::string_view languages, std::string_view name) {
    return languages.find(" " + std::string(name) + " ") != std::string_view::npos;
}
Scored ScoreSingle(const Prior& prior, const std::vector<ActivePair>& pairs) {
    const auto* table = detail::SingleByteTable(prior.encoding);
    struct Class { char32_t letter; bool upper; };
    std::array<Class, 256> classes{};
    for (std::size_t i = 0; i < 256; ++i) {
        const char32_t c = table[i];
        const auto folded = Fold(c);
        classes[i] = IsLetter(c) ? Class{folded, folded != c} : Class{' ', false};
    }
    std::uint64_t common = prior.bits * bit;
    struct Weighted { char32_t a, b; std::uint64_t count; };
    std::vector<Weighted> letters;
    letters.reserve(pairs.size());
    std::uint64_t events = 0;
    for (const auto& pair : pairs) {
        const char32_t previous = table[pair.previous], next = table[pair.next];
        const auto& a = classes[pair.previous];
        const auto& b = classes[pair.next];
        events += pair.count;
        if (next >= 0x80 && !IsLetter(next)) {
            common += (IsBox(previous) && previous == next ? bit : SymbolCost(next)) * pair.count;
            if (a.letter != ' ') common += AfterLetter(next) * pair.count;
            if (a.letter < 0x80) continue;
        }
        if (previous >= 0x80 && a.letter == ' ' && b.letter != ' ') common += BeforeLetter(previous) * pair.count;
        if (a.letter != ' ' && !a.upper && b.upper) common += 5 * bit * pair.count;
        if (a.letter >= 0x80 || b.letter >= 0x80) letters.push_back({a.letter, b.letter, pair.count});
    }
    Scored best{prior.encoding, std::numeric_limits<std::uint64_t>::max(), events, {}};
    for (const auto& language : kLanguages) {
        const auto name = letters.empty() ? std::string_view("symbols") : language.name;
        auto cost = common + (Lists(prior.languages, name) ? 0 : foreignBits * bit);
        for (const auto& item : letters) {
            if (cost >= best.cost) break; // cannot win any more
            cost += LetterPairCost(language, item.a, item.b) * item.count;
        }
        if (cost < best.cost) { best.cost = cost; best.language = name; }
    }
    return best;
}

std::uint64_t IdeographCost(const Characters& set, bool japanese, bool korean, char32_t c, bool primary) noexcept {
    if (c < 0x10000) {
        const auto* first = kCharacters + set.first;
        const auto* last = first + set.count;
        const auto* found = std::lower_bound(first, last, static_cast<std::uint16_t>(c));
        if (found != last && *found == c) return kCharacterCosts[found - kCharacters];
    }
    if (Within(c, 0x80, 0x9f) || Within(c, 0xe000, 0xf8ff)) return 30 * bit;
    if (Within(c, 0x3040, 0x30ff)) return (japanese ? 9 : 15) * bit;
    if (Within(c, 0xac00, 0xd7a3)) return (korean ? (primary ? 12 : 18) : 24) * bit;
    if (Within(c, 0x4e00, 0x9fff)) return (korean ? 18 : primary ? 13 : 19) * bit;
    if (Within(c, 0xff61, 0xff9f)) return 9 * bit;
    if (Within(c, 0x3000, 0x303f) || Within(c, 0xff00, 0xffef)) return 11 * bit;
    if (IsBox(c)) return 11 * bit;
    if (c >= 0x10000 || Within(c, 0x3400, 0x4dbf)) return 26 * bit;
    return 16 * bit;
}
// False when the sample is invalid (an incomplete final character of a cut sample is accepted).
bool ScoreMulti(const Prior& prior, Bytes sample, bool cut, Scored& out) {
    std::array<std::uint64_t, std::size(kIdeographic)> costs{};
    costs.fill(prior.bits * bit);
    out.events = 0;
    Reader reader(sample, prior.encoding);
    char32_t c = 0;
    for (;;) {
        const auto status = reader.next(c);
        if (status == Reader::Status::end) break;
        if (status == Reader::Status::invalid) {
            if (cut && sample.size() - reader.start() < 4) break;
            return false;
        }
        if (c < 0x80) continue;
        ++out.events;
        const unsigned lead = std::to_integer<unsigned>(sample[reader.start()]);
        const unsigned trail = reader.start() + 1 < sample.size() ? std::to_integer<unsigned>(sample[reader.start() + 1]) : 0u;
        bool primary = true; // the commonly used first level of the character set
        switch (prior.encoding) {
            case Encoding::windows_31j: primary = lead < 0x98 || (lead == 0x98 && trail < 0x9f); break;
            case Encoding::euc_jp: primary = Within(lead, 0xb0, 0xcf); break;
            case Encoding::gb18030: primary = Within(lead, 0xb0, 0xd7) && trail >= 0xa1; break;
            case Encoding::windows_950: primary = Within(lead, 0xa4, 0xc6); break;
            default: primary = Within(lead, 0xb0, 0xc8) && trail >= 0xa1; break;
        }
        // Latin letters touching the character: usual for accented letters, less so here.
        std::uint64_t attached = 0;
        const auto latin = [&](std::size_t at) {
            const auto v = at < sample.size() ? std::to_integer<char32_t>(sample[at]) : 0u;
            return v < 0x80 && IsLetter(v);
        };
        if (reader.start() && latin(reader.start() - 1)) attached += 3 * bit;
        if (latin(reader.position())) attached += 3 * bit;
        for (std::size_t i = 0; i < costs.size(); ++i)
            costs[i] += IdeographCost(kIdeographic[i], i == 0, i == 3, c, primary) + attached;
    }
    const auto at = [&](std::size_t i) { out.cost = costs[i]; out.language = kIdeographic[i].name; };
    static_assert(std::size(kIdeographic) == 4);
    out.encoding = prior.encoding;
    switch (prior.encoding) {
        case Encoding::windows_31j: case Encoding::euc_jp: at(0); break;
        case Encoding::gb18030: at(costs[1] <= costs[2] ? 1 : 2); break;
        case Encoding::windows_950: at(2); break;
        default: at(3); break;
    }
    return true;
}

bool Valid(Bytes source, Encoding encoding) {
    Reader reader(source, encoding);
    char32_t c = 0;
    for (;;) {
        const auto status = reader.next(c);
        if (status == Reader::Status::end) return true;
        if (status == Reader::Status::invalid) return false;
    }
}
bool SameText(Bytes source, Encoding a, Encoding b) {
    Reader left(source, a), right(source, b);
    char32_t x = 0, y = 0;
    for (;;) {
        const auto first = left.next(x), second = right.next(y);
        if (first != second || first == Reader::Status::invalid) return false;
        if (first == Reader::Status::end) return true;
        if (x != y) return false;
    }
}
struct Histogram {
    std::array<std::uint64_t, 256> count{};
    [[nodiscard]] bool admits(Encoding encoding) const noexcept { // every byte has a meaning
        const auto* table = detail::SingleByteTable(encoding);
        for (std::size_t i = 0; i < 256; ++i)
            if (count[i] && table[i] == detail::undefined) return false;
        return true;
    }
    [[nodiscard]] bool same(Encoding a, Encoding b) const noexcept {
        const auto* x = detail::SingleByteTable(a);
        const auto* y = detail::SingleByteTable(b);
        for (std::size_t i = 0; i < 256; ++i)
            if (count[i] && x[i] != y[i]) return false;
        return true;
    }
};

// Average cost in 1/8 bit of UTF-16 text read in this byte order; false when invalid.
bool ScoreUtf16(Bytes source, Encoding encoding, std::uint64_t& total, std::uint64_t& characters) {
    if (!Valid(source, encoding)) return false;
    Reader reader(source.first(std::min(source.size(), sampleBytes)), encoding);
    char32_t c = 0, previous = 0;
    total = characters = 0;
    while (reader.next(c) == Reader::Status::character) {
        ++characters;
        if (c < 0x80) total += (c >= 0x20 || c == '\n' || c == '\r' || c == '\t' ? 5 : 26) * bit;
        else if (Within(c, 0x80, 0x9f) || Within(c, 0xe000, 0xf8ff) || Within(c, 0xfdd0, 0xfdef) || (c & 0xfffe) == 0xfffe) total += 26 * bit;
        else {
            if (c >> 8 == previous >> 8) total += 8 * bit;
            else if (Within(c, 0x3040, 0x30ff) || Within(c, 0x3000, 0x3020) || Within(c, 0xff00, 0xffef)) total += 9 * bit;
            else if (Within(c, 0xac00, 0xd7a3) || Within(c, 0x4e00, 0x9fff)) total += 12 * bit;
            else if (Within(c, 0xa0, 0x6ff) || Within(c, 0xe00, 0xe7f) || Within(c, 0x2010, 0x206f) || c >= 0x1f300) total += 12 * bit;
            else total += 17 * bit;
            previous = c;
        }
    }
    return characters > 0;
}
std::optional<Encoding> Utf16(Bytes source) {
    if (source.size() < 2 || source.size() % 2) return std::nullopt;
    std::uint64_t little = 0, big = 0, n = 0, m = 0;
    const bool isLittle = ScoreUtf16(source, Encoding::utf_16le, little, n);
    const bool isBig = ScoreUtf16(source, Encoding::utf_16be, big, m);
    constexpr auto plausible = 13 * bit;
    const bool littleWins = isLittle && little <= plausible * n && (!isBig || little + 7 * bit <= big);
    const bool bigWins = isBig && big <= plausible * m && (!isLittle || big + 7 * bit <= little);
    if (littleWins) return Encoding::utf_16le;
    if (bigWins) return Encoding::utf_16be;
    return std::nullopt;
}
// Text of an 8-bit encoding that happens to hold a NUL or control byte (NUL-terminated or NUL-separated
// strings, a stray control character) also reads as well-formed UTF-16 ideographs. True when the bytes
// look like that rather than like UTF-16.
bool LooksEightBit(Bytes source, const Histogram& bytes, std::uint64_t high, std::uint64_t controls) {
    const std::uint64_t size = source.size(), nuls = bytes.count[0];
    if ((nuls + controls) * 4 >= size) return false; // as in UTF-16 of an alphabet
    if ((nuls + controls) * 100 < size) return true;  // UTF-16 text has far more of them
    std::uint64_t letters = bytes.count[' '] + bytes.count['\n'] + bytes.count['\r'] + bytes.count['\t'];
    for (std::size_t i = 'a'; i <= 'z'; ++i) letters += bytes.count[i] + bytes.count[i - 32];
    if (letters * 5 > size * 3 || (!high && !controls)) return true;
    if (!high) return false;
    if (Valid(source, Encoding::utf_8)) return true;
    const bool cut = source.size() > sampleBytes;
    for (const auto& prior : multis) {
        Scored entry;
        if (ScoreMulti(prior, source.first(std::min(source.size(), sampleBytes)), cut, entry) && entry.cost <= entry.events * 12 * bit
            && Valid(source, prior.encoding)) return true;
    }
    return false;
}
std::optional<Encoding> Utf32(Bytes source) {
    if (source.size() < 4 || source.size() % 4) return std::nullopt;
    for (const auto encoding : {Encoding::utf_32le, Encoding::utf_32be}) {
        Reader reader(source, encoding);
        char32_t c = 0;
        bool ok = true;
        for (;;) {
            const auto status = reader.next(c);
            if (status == Reader::Status::end) break;
            // A NUL or other control character is not text, and rules out zero-filled data.
            if (status == Reader::Status::invalid || (c < 0x20 && !Within(c, 0x07, 0x0d) && c != 0x1b)) { ok = false; break; }
        }
        if (ok) return encoding;
    }
    return std::nullopt;
}
std::optional<Encoding> MarkedAs(Bytes source) {
    // UTF-32LE before UTF-16LE: its mark starts with the other one.
    for (const auto encoding : {Encoding::utf_32le, Encoding::utf_32be, Encoding::utf_8, Encoding::utf_16le, Encoding::utf_16be, Encoding::gb18030}) {
        const auto mark = ByteOrderMark(encoding);
        if (source.size() < mark.size()) continue;
        bool match = true;
        for (std::size_t i = 0; i < mark.size(); ++i)
            match = match && std::to_integer<unsigned char>(source[i]) == static_cast<unsigned char>(mark[i]);
        if (match && encoding == Encoding::utf_32le && !Valid(source, encoding)) continue;
        if (match) return encoding;
    }
    return std::nullopt;
}
} // namespace

Detection Detect(Bytes source, const Limits& limits) {
    Detection result;
    const auto fail = [&](Error error) { result.error = error; result.confidence = 0; return result; };
    const auto found = [&](Encoding encoding, std::uint32_t confidence, std::string_view method) {
        result.encoding = encoding;
        result.confidence = confidence;
        result.method = method;
        return result;
    };
    if (source.size() > limits.maximumSourceBytes) return fail(Error::source_limit);
    if (source.empty()) return fail(Error::empty_source);
    if (const auto marked = MarkedAs(source)) {
        result.bomBytes = static_cast<std::uint32_t>(ByteOrderMark(*marked).size());
        return found(*marked, 100, "bom");
    }
    Histogram bytes;
    for (const auto b : source) ++bytes.count[std::to_integer<std::size_t>(b)];
    std::uint64_t high = 0, controls = 0;
    for (std::size_t i = 0x80; i < 256; ++i) high += bytes.count[i];
    for (std::size_t i = 1; i < 0x20; ++i)
        if (!(i >= 0x07 && i <= 0x0d) && i != 0x1a && i != 0x1b) controls += bytes.count[i];
    if (bytes.count[0]) {
        if (const auto wide = Utf32(source)) return found(*wide, 99, "utf32");
        if (const auto wide = Utf16(source); wide && !LooksEightBit(source, bytes, high, controls)) return found(*wide, 95, "utf16");
        return fail(Error::binary_data);
    }
    if (bytes.count[0x1b] && !high) {
        const std::string_view text(reinterpret_cast<const char*>(source.data()), source.size());
        for (const auto escape : {"\x1b$)C", "\x1b$)A", "\x1b$)G", "\x1b$)E", "\x1b$A", "\x1b$(C", "\x1b$(O", "\x1b$(P", "\x1b$(Q"})
            if (text.find(escape) != std::string_view::npos) return fail(Error::unsupported_encoding);
        for (const auto escape : {"\x1b$B", "\x1b$@", "\x1b$(D", "\x1b(J", "\x1b(I"})
            if (text.find(escape) != std::string_view::npos) // when damaged: named so that the decoder reports where
                return found(Encoding::iso_2022_jp, Valid(source, Encoding::iso_2022_jp) ? 99 : 80, "escape");
    }
    const bool many = controls * 20 > source.size();
    if (!high && many && source.size() >= 16) // alphabets whose UTF-16 bytes are all below 0x80 (Cyrillic, Thai, ...)
        if (const auto wide = Utf16(source); wide && !LooksEightBit(source, bytes, high, controls)) return found(*wide, 85, "utf16");
    if (!high) return many ? fail(Error::binary_data) : found(Encoding::us_ascii, 100, "ascii");
    {
        Reader reader(source, Encoding::utf_8);
        char32_t c = 0;
        std::uint64_t good = 0, bad = 0;
        for (;;) {
            const auto status = reader.next(c);
            if (status == Reader::Status::end) break;
            if (status == Reader::Status::invalid) ++bad;
            else if (c >= 0x80) ++good;
        }
        if (!bad && !many) return found(Encoding::utf_8, good == 1 ? 90 : 99, "utf8");
        // Damaged UTF-8: named so that the decoder reports where it is broken.
        if (bad && good >= 20 && bad * 50 <= good && !many) return found(Encoding::utf_8, 80, "utf8");
    }
    if (controls)
        if (const auto wide = Utf16(source); wide && !LooksEightBit(source, bytes, high, controls)) return found(*wide, 85, "utf16");
    if (many) return fail(Error::binary_data);

    // Sample: the lines that hold non-ASCII bytes. LF is never part of a multi-byte code.
    std::vector<std::byte> sample;
    bool cut = false;
    for (std::size_t begin = 0; begin < source.size() && !cut;) {
        std::size_t end = begin;
        bool useful = false;
        for (; end < source.size() && source[end] != std::byte{'\n'}; ++end) useful = useful || source[end] >= std::byte{0x80};
        if (useful) {
            const auto length = std::min(end - begin, sampleBytes - sample.size());
            cut = length < end - begin;
            sample.insert(sample.end(), source.begin() + static_cast<std::ptrdiff_t>(begin), source.begin() + static_cast<std::ptrdiff_t>(begin + length));
            if (sample.size() < sampleBytes) sample.push_back(std::byte{'\n'});
            else cut = true;
        }
        begin = end + 1;
    }
    PairCounts counts(0x10000, 0);
    std::uint8_t previous = '\n';
    for (const auto b : sample) {
        const auto next = std::to_integer<std::uint8_t>(b);
        if ((previous | next) & 0x80) ++counts[static_cast<std::size_t>(previous) << 8 | next];
        previous = next;
    }
    std::vector<ActivePair> pairs;
    for (std::size_t i = 0; i < counts.size(); ++i)
        if (counts[i]) pairs.push_back({static_cast<std::uint8_t>(i >> 8), static_cast<std::uint8_t>(i), counts[i]});

    std::vector<Scored> scored;
    for (const auto& prior : singles)
        if (bytes.admits(prior.encoding)) scored.push_back(ScoreSingle(prior, pairs));
    for (const auto& prior : multis) {
        Scored entry;
        if (ScoreMulti(prior, sample, cut, entry) && Valid(source, prior.encoding)) scored.push_back(entry);
    }
    std::stable_sort(scored.begin(), scored.end(), [](const Scored& a, const Scored& b) { return a.cost < b.cost; });
    if (scored.empty()) return fail(Error::unrecognized_encoding);
    const auto best = scored.front();
    const auto same = [&](Encoding other) {
        if (detail::IsSingleByte(best.encoding) != detail::IsSingleByte(other)) return false;
        return detail::IsSingleByte(other) ? bytes.same(best.encoding, other) : SameText(source, best.encoding, other);
    };
    std::uint64_t margin = std::numeric_limits<std::uint64_t>::max();
    for (std::size_t i = 1; i < scored.size() && result.alternatives.size() < 4; ++i) {
        if (same(scored[i].encoding)) { result.equivalent.push_back(scored[i].encoding); continue; }
        const auto distance = (scored[i].cost - best.cost) / bit;
        if (margin == std::numeric_limits<std::uint64_t>::max()) margin = distance;
        result.alternatives.push_back({scored[i].encoding, static_cast<std::uint32_t>(std::min<std::uint64_t>(distance, 0xffffffff))});
    }
    result.encoding = best.encoding;
    result.language = best.language;
    result.method = "statistics";
    if (best.cost > (best.events * (detail::IsSingleByte(best.encoding) ? implausibleBits : implausibleIdeographBits) + 10) * bit) return fail(Error::unrecognized_encoding);
    if (margin < marginBits) return fail(Error::ambiguous_encoding);
    result.confidence = static_cast<std::uint32_t>(60 + std::min<std::uint64_t>(38, margin));
    // Name the narrowest member of a family that reads the same text.
    std::vector<Encoding> family;
    switch (best.encoding) {
        case Encoding::windows_31j: family = {Encoding::shift_jis}; break;
        case Encoding::gb18030: family = {Encoding::gb2312, Encoding::gbk}; break;
        case Encoding::windows_950: family = {Encoding::big5}; break;
        case Encoding::windows_949: family = {Encoding::euc_kr}; break;
        default: break;
    }

    for (const auto narrow : family)
        if (SameText(source, narrow, best.encoding)) {
            result.equivalent.insert(result.equivalent.begin(), best.encoding);
            result.encoding = narrow;
            break;
        }
    return result;
}
} // namespace arken::fmt::textenc
