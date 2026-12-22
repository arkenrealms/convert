#include "detail.hpp"
#include <algorithm>
#include <iterator>

namespace arken::fmt::msg::detail {
namespace {
#include "code_pages.inc"

constexpr std::uint32_t bad = 0xfffd;
std::uint8_t At(Bytes in, std::size_t i) { return std::to_integer<std::uint8_t>(in[i]); }

struct DoubleByte {
    std::uint32_t codePage;
    const char16_t* table;
    std::uint8_t trailFirst, trailLast;
};
constexpr DoubleByte doubleBytes[] = {
    {932, cp932, 0x40, 0xfc}, {936, cp936, 0x40, 0xfe}, {949, cp949, 0x40, 0xfe}, {950, cp950, 0x40, 0xfe}};

std::uint32_t Pair(const DoubleByte& page, std::uint8_t lead, std::uint8_t trail) {
    if (trail < page.trailFirst || trail > page.trailLast) return bad;
    std::size_t row = 0;
    if (page.codePage == 932) {
        if (lead >= 0x81 && lead <= 0x9f) row = lead - 0x81u;
        else if (lead >= 0xe0 && lead <= 0xfc) row = lead - 0xe0u + 31;
        else return bad;
    } else {
        if (lead < 0x81 || lead > 0xfe) return bad;
        row = lead - 0x81u;
    }
    return page.table[row * (page.trailLast - page.trailFirst + 1u) + (trail - page.trailFirst)];
}
// JIS X 0208 row and cell (0x21..0x7E each) through the Shift-JIS table.
std::uint32_t Jis(std::uint8_t row, std::uint8_t cell) {
    if (row < 0x21 || row > 0x7e || cell < 0x21 || cell > 0x7e) return bad;
    const unsigned k = row - 0x20u, c = cell - 0x20u;
    const unsigned lead = (k - 1) / 2 + (k <= 62 ? 0x81 : 0xc1);
    const unsigned trail = k % 2 ? c + 0x3f + (c >= 64 ? 1 : 0) : c + 0x9e;
    return Pair(doubleBytes[0], static_cast<std::uint8_t>(lead), static_cast<std::uint8_t>(trail));
}
std::uint32_t Alias(std::uint32_t page) {
    switch (page) {
    case 20127: case 28591: case 0: return 1252;
    case 28599: return 1254;
    case 54936: case 51936: case 20936: return 936;
    case 51949: return 949;
    case 10001: return 932;
    case 10002: return 950;
    case 10003: return 949;
    case 10008: return 936;
    case 38598: return 28598;
    default: return page;
    }
}

void DecodeUtf8(Bytes in, std::string& out, std::uint64_t& replaced) {
    std::size_t i = 0;
    while (i < in.size()) {
        const std::uint8_t lead = At(in, i);
        if (lead < 0x80) {
            out.push_back(static_cast<char>(lead));
            ++i;
            continue;
        }
        const unsigned need = lead >= 0xc2 && lead <= 0xdf ? 1 : (lead & 0xf0) == 0xe0 ? 2 : lead >= 0xf0 && lead <= 0xf4 ? 3 : 0;
        std::uint32_t value = need == 1 ? lead & 0x1fu : need == 2 ? lead & 0x0fu : lead & 0x07u;
        unsigned got = 0;
        while (got < need && i + 1 + got < in.size() && (At(in, i + 1 + got) & 0xc0) == 0x80) {
            value = value << 6 | (At(in, i + 1 + got) & 0x3fu);
            ++got;
        }
        const bool fine = need && got == need && !(need == 2 && (value < 0x800 || (value >= 0xd800 && value < 0xe000)))
            && !(need == 3 && (value < 0x10000 || value > 0x10ffff));
        AppendUtf8(out, fine ? value : bad);
        replaced += fine ? 0 : 1;
        i += fine ? 1 + need : 1;
    }
}
void DecodeUtf16(Bytes in, bool bigEndian, std::string& out, std::uint64_t& replaced) {
    const auto unit = [&](std::size_t i) {
        const unsigned a = At(in, i), b = At(in, i + 1);
        return bigEndian ? a << 8 | b : b << 8 | a;
    };
    for (std::size_t i = 0; i + 1 < in.size(); i += 2) {
        std::uint32_t value = unit(i);
        if (value >= 0xd800 && value < 0xe000) {
            const std::uint32_t next = value < 0xdc00 && i + 3 < in.size() ? unit(i + 2) : 0;
            if (next >= 0xdc00 && next < 0xe000) {
                value = 0x10000 + ((value - 0xd800) << 10) + (next - 0xdc00);
                i += 2;
            } else {
                value = bad;
                ++replaced;
            }
        }
        AppendUtf8(out, value);
    }
    if (in.size() % 2) ++replaced;
}
void DecodeEucJp(Bytes in, std::string& out, std::uint64_t& replaced) {
    for (std::size_t i = 0; i < in.size(); ++i) {
        const std::uint8_t lead = At(in, i);
        std::uint32_t value = lead;
        if (lead >= 0x80) {
            const std::uint8_t next = i + 1 < in.size() ? At(in, i + 1) : 0;
            value = bad;
            if (lead == 0x8e && next >= 0xa1 && next <= 0xdf) {
                value = 0xff61u + (next - 0xa1u);
                ++i;
            } else if (lead == 0x8f && next >= 0xa1) { // JIS X 0212: no table
                i = std::min(i + 2, in.size() - 1);
            } else if (lead >= 0xa1 && next >= 0xa1) {
                value = Jis(lead & 0x7f, next & 0x7f);
                ++i;
            }
            replaced += value == bad;
        }
        AppendUtf8(out, value);
    }
}
void DecodeIso2022Jp(Bytes in, std::string& out, std::uint64_t& replaced) {
    enum class Set { ascii, kana, kanji, unknown } set = Set::ascii;
    for (std::size_t i = 0; i < in.size(); ++i) {
        const std::uint8_t value = At(in, i);
        if (value == 0x1b && i + 2 < in.size()) {
            const std::uint8_t a = At(in, i + 1), b = At(in, i + 2);
            if (a == '(' && (b == 'B' || b == 'J' || b == 'I')) {
                set = b == 'I' ? Set::kana : Set::ascii;
                i += 2;
                continue;
            }
            if (a == '$' && (b == '@' || b == 'B')) {
                set = Set::kanji;
                i += 2;
                continue;
            }
            if (a == '$' && b == '(' && i + 3 < in.size()) {
                set = Set::unknown;
                i += 3;
                continue;
            }
        }
        if (value == '\n' || value == '\r') set = Set::ascii;
        std::uint32_t scalar = value < 0x80 ? value : value >= 0xa1 && value <= 0xdf ? 0xff61u + (value - 0xa1u) : bad;
        if (set == Set::kana && value >= 0x21 && value <= 0x5f) scalar = 0xff61u + (value - 0x21u);
        if ((set == Set::kanji || set == Set::unknown) && value > 0x20 && i + 1 < in.size()) {
            scalar = set == Set::kanji ? Jis(value, At(in, i + 1)) : bad;
            ++i;
        }
        replaced += scalar == bad;
        AppendUtf8(out, scalar);
    }
}
char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; }
}

void AppendUtf8(std::string& out, std::uint32_t v) {
    if (v < 0x80) {
        out.push_back(static_cast<char>(v));
    } else if (v < 0x800) {
        out.push_back(static_cast<char>(0xc0 | v >> 6));
        out.push_back(static_cast<char>(0x80 | (v & 0x3f)));
    } else if (v < 0x10000) {
        out.push_back(static_cast<char>(0xe0 | v >> 12));
        out.push_back(static_cast<char>(0x80 | (v >> 6 & 0x3f)));
        out.push_back(static_cast<char>(0x80 | (v & 0x3f)));
    } else {
        out.push_back(static_cast<char>(0xf0 | v >> 18));
        out.push_back(static_cast<char>(0x80 | (v >> 12 & 0x3f)));
        out.push_back(static_cast<char>(0x80 | (v >> 6 & 0x3f)));
        out.push_back(static_cast<char>(0x80 | (v & 0x3f)));
    }
}
bool IsUtf8(Bytes in) noexcept {
    std::uint64_t replaced = 0;
    try {
        std::string out;
        DecodeUtf8(in, out, replaced);
    } catch (...) {
        return false;
    }
    return !replaced;
}
bool SameText(std::string_view a, std::string_view b) noexcept {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return Lower(x) == Lower(y); });
}
bool Blank(std::string_view text) noexcept {
    for (std::size_t i = 0; i < text.size(); ++i) {
        const auto c = static_cast<unsigned char>(text[i]);
        if (c <= ' ') continue;
        if (c == 0xc2 && i + 1 < text.size() && static_cast<unsigned char>(text[i + 1]) == 0xa0) {
            ++i;
            continue;
        }
        return false;
    }
    return true;
}

std::string DecodeText(Bytes in, std::uint32_t requested, std::uint64_t& replaced) {
    std::string out;
    out.reserve(in.size());
    if (requested == utf8Page) {
        DecodeUtf8(in, out, replaced);
        return out;
    }
    if (requested == utf16Page || requested == 1201) {
        DecodeUtf16(in, requested == 1201, out, replaced);
        return out;
    }
    if (requested >= 50220 && requested <= 50222) {
        DecodeIso2022Jp(in, out, replaced);
        return out;
    }
    if (requested == 51932 || requested == 20932) {
        DecodeEucJp(in, out, replaced);
        return out;
    }
    const auto page = Alias(requested);
    const char16_t* high = nullptr;
    const DoubleByte* wide = nullptr;
    for (const auto& single : singleBytes)
        if (single.codePage == page) high = single.high;
    for (const auto& entry : doubleBytes)
        if (entry.codePage == page) wide = &entry;
    if (!high && !wide) {
        // UTF-7 and the stateful ISO-2022 pages use only 7-bit bytes, so the escape bytes count too.
        for (const auto b : in)
            if (b >= std::byte{0x80} || b == std::byte{0x1b} || (page == 65000 && b == std::byte{'+'}))
                throw Error{"unsupported_code_page", "The message text uses a code page this reader has no table for."};
        for (const auto b : in) out.push_back(static_cast<char>(b));
        return out;
    }
    for (std::size_t i = 0; i < in.size(); ++i) {
        const std::uint8_t value = At(in, i);
        if (value < 0x80) {
            out.push_back(static_cast<char>(value));
            continue;
        }
        std::uint32_t scalar = bad;
        if (high) {
            scalar = high[value - 0x80];
        } else if (page == 932 && value >= 0xa1 && value <= 0xdf) {
            scalar = 0xff61u + (value - 0xa1u);
        } else if (page == 936 && value == 0x80) {
            scalar = 0x20ac;
        } else if (page == 936 && i + 3 < in.size() && At(in, i + 1) >= '0' && At(in, i + 1) <= '9') {
            // GB 18030 four-byte form: only the supplementary planes map without a table.
            const std::uint32_t linear = (value - 0x81u) * 12600 + (At(in, i + 1) - 0x30u) * 1260
                + (At(in, i + 2) - 0x81u) * 10 + (At(in, i + 3) - 0x30u);
            const bool shaped = At(in, i + 2) >= 0x81 && At(in, i + 2) <= 0xfe && At(in, i + 3) >= '0' && At(in, i + 3) <= '9';
            if (shaped) {
                if (linear >= 189000 && linear < 189000 + 0x100000) scalar = 0x10000 + (linear - 189000);
                i += 3;
            }
        } else if (i + 1 < in.size()) {
            scalar = Pair(*wide, value, At(in, i + 1));
            if (page == 936 && value == 0xa2 && At(in, i + 1) == 0xe3) scalar = 0x20ac; // GB 18030; undefined in 936
            // An impossible pair must not swallow a following ASCII character.
            if (scalar != bad || At(in, i + 1) >= 0x80) ++i;
        }
        replaced += scalar == bad;
        AppendUtf8(out, scalar);
    }
    return out;
}

std::uint32_t CodePageForLocale(std::uint32_t lcid) noexcept {
    const bool cyrillic = lcid == 0x0c1a || lcid == 0x1c1a || lcid == 0x201a || lcid == 0x281a || lcid == 0x301a
        || lcid == 0x082c || lcid == 0x0843;
    if (cyrillic) return 1251;
    switch (lcid & 0x3ff) {
    case 0x01: case 0x20: case 0x29: return 1256;
    case 0x02: case 0x19: case 0x22: case 0x23: case 0x2f: case 0x3f: case 0x40: case 0x44: case 0x50: return 1251;
    case 0x04: return lcid == 0x0404 || lcid == 0x0c04 || lcid == 0x1404 ? 950 : 936;
    case 0x05: case 0x0e: case 0x15: case 0x18: case 0x1a: case 0x1b: case 0x1c: case 0x24: return 1250;
    case 0x08: return 1253;
    case 0x0d: return 1255;
    case 0x11: return 932;
    case 0x12: return 949;
    case 0x1e: return 874;
    case 0x1f: case 0x2c: case 0x43: return 1254;
    case 0x25: case 0x26: case 0x27: return 1257;
    case 0x2a: return 1258;
    default: return 1252;
    }
}

std::uint32_t CodePageForCharset(std::string_view name) noexcept {
    struct Entry {
        std::string_view name;
        std::uint32_t page;
    };
    static constexpr Entry names[] = {{"utf-8", 65001}, {"utf8", 65001}, {"us-ascii", 1252}, {"ascii", 1252},
        {"iso-8859-1", 1252}, {"latin1", 1252}, {"unicode", 1200}, {"utf-16", 1200}, {"utf-16le", 1200}, {"utf-16be", 1201},
        {"iso-8859-2", 28592}, {"iso-8859-3", 28593}, {"iso-8859-4", 28594}, {"iso-8859-5", 28595}, {"iso-8859-6", 28596},
        {"iso-8859-7", 28597}, {"iso-8859-8", 28598}, {"iso-8859-8-i", 28598}, {"iso-8859-9", 1254}, {"iso-8859-13", 28603},
        {"iso-8859-15", 28605}, {"koi8-r", 20866}, {"koi8-u", 21866}, {"shift_jis", 932}, {"shift-jis", 932}, {"sjis", 932},
        {"x-sjis", 932}, {"windows-31j", 932}, {"iso-2022-jp", 50220}, {"euc-jp", 51932}, {"gb2312", 936}, {"gbk", 936},
        {"gb18030", 936}, {"big5", 950}, {"euc-kr", 949}, {"ks_c_5601-1987", 949}, {"ks_c_5601", 949}, {"macintosh", 10000},
        {"windows-874", 874}, {"tis-620", 874}, {"ibm852", 852}, {"cp866", 866}, {"ibm866", 866}, {"utf-7", 65000}};
    for (const auto& entry : names)
        if (SameText(entry.name, name)) return entry.page;
    for (const std::string_view prefix : {"windows-", "cp"})
        if (name.size() == prefix.size() + 4 && SameText(name.substr(0, prefix.size()), prefix)) {
            std::uint32_t page = 0;
            for (const char c : name.substr(prefix.size())) {
                if (c < '0' || c > '9') return 0;
                page = page * 10 + static_cast<std::uint32_t>(c - '0');
            }
            return page >= 1250 && page <= 1258 ? page : 0;
        }
    return 0;
}

std::string DecodeHeaderWords(std::string_view in, std::uint64_t& replaced) {
    const auto hex = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; };
    std::string out;
    bool afterWord = false;
    std::size_t gap = 0; // output length when the last encoded word ended
    for (std::size_t i = 0; i < in.size();) {
        if (in.substr(i, 2) == "=?") {
            const auto near = in.substr(0, std::min(in.size(), i + 1024)); // an encoded word is short
            const auto q1 = near.find('?', i + 2);
            const auto q2 = q1 == near.npos ? q1 : near.find('?', q1 + 1);
            const auto end = q2 == near.npos ? q2 : near.find("?=", q2 + 1);
            if (end != near.npos && q2 == q1 + 2) {
                auto charset = in.substr(i + 2, q1 - i - 2);
                charset = charset.substr(0, charset.find('*'));
                const auto page = CodePageForCharset(charset);
                const char mode = Lower(in[q1 + 1]);
                const auto word = in.substr(q2 + 1, end - q2 - 1);
                if (page && (mode == 'q' || mode == 'b')) {
                    std::string raw;
                    if (mode == 'q') {
                        for (std::size_t k = 0; k < word.size(); ++k) {
                            if (word[k] == '=' && k + 2 < word.size() && hex(word[k + 1]) >= 0 && hex(word[k + 2]) >= 0) {
                                raw.push_back(static_cast<char>(hex(word[k + 1]) * 16 + hex(word[k + 2])));
                                k += 2;
                            } else {
                                raw.push_back(word[k] == '_' ? ' ' : word[k]);
                            }
                        }
                    } else {
                        std::uint32_t bits = 0;
                        unsigned count = 0;
                        for (const char c : word) {
                            const int digit = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1;
                            if (digit < 0) continue;
                            bits = (bits << 6 | static_cast<std::uint32_t>(digit)) & 0xffffff;
                            count += 6;
                            if (count >= 8) {
                                count -= 8;
                                raw.push_back(static_cast<char>(bits >> count & 0xff));
                            }
                        }
                    }
                    if (afterWord && Blank(std::string_view(out).substr(gap))) out.resize(gap);
                    out += DecodeText(AsBytes(raw), page, replaced);
                    afterWord = true;
                    gap = out.size();
                    i = end + 2;
                    continue;
                }
            }
        }
        out.push_back(in[i++]);
    }
    return out;
}
} // namespace arken::fmt::msg::detail
