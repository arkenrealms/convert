#include "arken_fmt_textenc_v1/textenc.hpp"
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {
namespace T = arken::fmt::textenc;
// Line protocol for tools/oracle.py: "D encoding hex", "E encoding hex", "X encoding hex" (lossy
// encode) and "T path" (detect). The tests themselves never use it.
std::string Hex(T::Bytes bytes) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string text;
    for (const auto b : bytes) { text += digits[std::to_integer<unsigned>(b) >> 4]; text += digits[std::to_integer<unsigned>(b) & 15]; }
    return text;
}
std::vector<std::byte> Unhex(const std::string& text) {
    std::vector<std::byte> out;
    const auto digit = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
    for (std::size_t i = 0; i + 1 < text.size(); i += 2) out.push_back(std::byte(digit(text[i]) << 4 | digit(text[i + 1])));
    return out;
}
int Probe() {
    std::string line;
    while (std::getline(std::cin, line)) {
        std::istringstream words(line);
        std::string mode, name, hex;
        words >> mode;
        if (mode == "T") {
            std::ifstream file(line.substr(2), std::ios::binary);
            const std::string data((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
            const auto found = T::Detect(std::as_bytes(std::span(data.data(), data.size())));
            std::cout << T::ErrorCode(found.error) << ' ' << T::Name(found.encoding) << ' ' << found.confidence << ' '
                      << (found.language.empty() ? "-" : found.language);
            for (const auto& other : found.alternatives) std::cout << ' ' << T::Name(other.encoding) << ':' << other.cost;
            std::cout << '\n';
            continue;
        }
        words >> name >> hex;
        T::Encoding encoding{};
        if (!T::FindEncoding(name, encoding)) { std::cout << "unknown\n"; continue; }
        const auto bytes = Unhex(hex);
        if (mode != "D") {
            T::EncodeOptions options;
            options.lossy = mode == "X";
            const auto encoded = T::Encode({reinterpret_cast<const char*>(bytes.data()), bytes.size()}, encoding, options);
            if (encoded) std::cout << "ok " << (options.lossy ? encoded.replaced : encoded.bestFit) << ' ' << Hex(encoded.bytes) << '\n';
            else std::cout << T::ErrorCode(encoded.error) << ' ' << encoded.offset << '\n';
        } else {
            T::DecodeOptions options;
            options.stripBom = false;
            const auto decoded = T::Decode(bytes, encoding, options);
            if (decoded) std::cout << "ok " << decoded.replaced << ' ' << Hex(std::as_bytes(std::span(decoded.text.data(), decoded.text.size()))) << '\n';
            else std::cout << T::ErrorCode(decoded.error) << ' ' << decoded.offset << '\n';
        }
    }
    return 0;
}

#include "oracle.inc"
namespace registry = arken::file_conversion::v1::registry;
using T::Encoding;
using T::Error;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
std::vector<std::byte> B(std::string_view text) {
    const auto view = std::as_bytes(std::span(text.data(), text.size()));
    return {view.begin(), view.end()};
}
std::string S(const std::vector<std::byte>& bytes) { return {reinterpret_cast<const char*>(bytes.data()), bytes.size()}; }
struct Fnv {
    std::uint64_t hash = 0xcbf29ce484222325u;
    void add(unsigned b) { hash = (hash ^ b) * 0x100000001b3u; }
    void add32(std::uint32_t v) { for (int s = 0; s < 32; s += 8) add((v >> s) & 0xff); }
};
std::uint64_t Hash(const std::vector<std::byte>& bytes) {
    Fnv f;
    for (const auto b : bytes) f.add(std::to_integer<unsigned>(b));
    return f.hash;
}
void Append(std::string& out, char32_t c) {
    const auto put = [&](char32_t v) { out.push_back(static_cast<char>(static_cast<unsigned char>(v))); };
    if (c < 0x80) put(c);
    else if (c < 0x800) { put(0xc0 | (c >> 6)); put(0x80 | (c & 63)); }
    else if (c < 0x10000) { put(0xe0 | (c >> 12)); put(0x80 | ((c >> 6) & 63)); put(0x80 | (c & 63)); }
    else { put(0xf0 | (c >> 18)); put(0x80 | ((c >> 12) & 63)); put(0x80 | ((c >> 6) & 63)); put(0x80 | (c & 63)); }
}
Encoding Find(std::string_view name) {
    Encoding e{};
    Check(T::FindEncoding(name, e), "unknown encoding " + std::string(name));
    return e;
}
// Every code of every table, both directions, against hashes computed by CPython's codecs.
void Tables() {
    std::string bmp;
    for (char32_t c = 0; c < 0x10000; ++c)
        if (c < 0xd800 || c > 0xdfff) { Append(bmp, c); bmp.push_back('\n'); }
    unsigned tables = 0;
    for (const auto& oracle : kTables) {
        const auto encoding = Find(oracle.name);
        Check(T::Name(encoding) == oracle.name, "canonical name");
        Fnv f;
        const auto one = [&](std::initializer_list<unsigned> code) {
            std::vector<std::byte> bytes;
            for (const auto b : code) bytes.push_back(std::byte(b));
            T::DecodeOptions options;
            options.stripBom = false;
            const auto decoded = T::Decode(bytes, encoding, options);
            std::uint32_t value = 0xffffffff;
            if (decoded && decoded.characters == 1) {
                const auto wide = T::Encode(decoded.text, Encoding::utf_32le).bytes;
                value = 0;
                for (std::size_t i = 4; i-- > 0;) value = value << 8 | std::to_integer<std::uint32_t>(wide.at(i));
            }
            f.add32(value);
        };
        const bool multi = encoding >= Encoding::shift_jis;
        if (encoding == Encoding::iso_2022_jp) {
            for (unsigned a = 0x21; a < 0x7f; ++a)
                for (unsigned b = 0x21; b < 0x7f; ++b) one({0x1b, '$', 'B', a, b});
        } else {
            for (unsigned a = 0; a < 256; ++a) one({a});
            if (multi)
                for (unsigned a = 128; a < 256; ++a)
                    for (unsigned b = 0; b < 256; ++b) one({a, b});
            if (encoding == Encoding::euc_jp)
                for (unsigned a = 0xa1; a < 0xff; ++a)
                    for (unsigned b = 0xa1; b < 0xff; ++b) one({0x8f, a, b});
            if (encoding == Encoding::gb18030)
                for (unsigned n = 0; n < 50400; ++n) one({0x81 + n / 12600, 0x30 + n / 1260 % 10, 0x81 + n / 10 % 126, 0x30 + n % 10});
        }
        Check(f.hash == oracle.decoded, std::string("decoding table of ") + oracle.name);
        T::EncodeOptions lossy;
        lossy.lossy = true;
        const auto encoded = T::Encode(bmp, encoding, lossy);
        Check(bool(encoded) && encoded.replaced == oracle.absent, std::string("characters without a code in ") + oracle.name + " " + std::to_string(encoded.replaced));
        Check(Hash(encoded.bytes) == oracle.encoded, std::string("encoding table of ") + oracle.name);
        ++tables;
    }
    Check(tables + 5 == T::encodingCount, "a table is untested");
}
struct Tally { unsigned right = 0, ambiguous = 0; };
// Real text in every encoding: bytes equal CPython's, decoding restores the text, detection
// yields the same text or says that it cannot tell.
void Texts() {
    Tally whole, brief;
    std::string problems;
    for (const auto& item : kTexts) {
        const std::string text = item.text;
        std::istringstream list(item.encodings);
        std::string entry;
        while (list >> entry) {
            const auto name = entry.substr(0, entry.find('='));
            const auto encoding = Find(name);
            const auto where = std::string(item.language) + " in " + name;
            const auto encoded = T::Encode(text, encoding);
            Check(bool(encoded) && Hash(encoded.bytes) == std::stoull(entry.substr(name.size() + 1), nullptr, 16), "encode " + where);
            const auto decoded = T::Decode(encoded.bytes, encoding);
            Check(bool(decoded) && decoded.text == text && decoded.characters == encoded.characters, "decode " + where);
            const auto judge = [&](T::Bytes bytes, Tally& tally, bool mustKnow) {
                const auto expected = T::Decode(bytes, encoding);
                const auto found = T::Detect(bytes);
                if (!found) {
                    if (mustKnow || (found.error != Error::ambiguous_encoding && found.error != Error::unrecognized_encoding)) problems += "\nnot detected: " + where;
                    ++tally.ambiguous;
                    return;
                }
                const auto read = T::Decode(bytes, found.encoding);
                if (!read || read.text != expected.text) problems += "\ndetected " + where + " as " + std::string(T::Name(found.encoding));
                ++tally.right;
            };
            // Only Chinese is expected in GB18030.
            if (name == "gb18030" && std::string_view(item.language).substr(0, 3) != "cmn") continue;
            // Documented limits: Romanian ISO-8859-16 reads as windows-1250 (cedilla forms), and
            // Welsh has too few accented letters for certainty.
            const bool known = where != "cym in iso-8859-14";
            if (where != "ron_2006 in iso-8859-16") judge(encoded.bytes, whole, known);
            // The first line that is long enough to say something.
            std::size_t begin = 0;
            const auto wide = std::string_view(name).substr(0, 4) == "utf-" && name != "utf-8";
            if (wide) continue;
            const auto flat = S(encoded.bytes);
            for (std::size_t i = 0; i < flat.size(); ++i)
                if (flat[i] == '\n') {
                    if (i - begin > 100) { judge(std::span(encoded.bytes).subspan(begin, i - begin), brief, false); break; }
                    begin = i + 1;
                }
        }
    }
    Check(problems.empty(), problems);
    std::printf("detection: whole texts %u right, %u undecided; single paragraphs %u right, %u undecided\n",
        whole.right, whole.ambiguous, brief.right, brief.ambiguous);
    Check(whole.right >= 280 && brief.right >= brief.ambiguous * 8, "detection is too often undecided");
}
void Names() {
    for (std::size_t i = 0; i < T::encodingCount; ++i) {
        const auto encoding = static_cast<Encoding>(i);
        Check(Find(T::Name(encoding)) == encoding, "name does not find itself");
    }
    const std::pair<const char*, Encoding> aliases[] = {{"UTF8", Encoding::utf_8}, {"Latin-1", Encoding::iso_8859_1}, {"latin1", Encoding::iso_8859_1},
        {"cp1252", Encoding::windows_1252}, {"CP932", Encoding::windows_31j}, {"SJIS", Encoding::shift_jis}, {"macintosh", Encoding::mac_roman},
        {"cp437", Encoding::ibm437}, {"437", Encoding::ibm437}, {"IBM-850", Encoding::ibm850}, {"UHC", Encoding::windows_949}, {"eucKR", Encoding::euc_kr},
        {"cp936", Encoding::gbk}, {"ISO_8859-15", Encoding::iso_8859_15}, {"ascii", Encoding::us_ascii}, {"cp950", Encoding::windows_950}, {"utf_8_sig", Encoding::utf_8}};
    for (const auto& [name, encoding] : aliases) Check(Find(name) == encoding, std::string("alias ") + name);
    Encoding e{};
    for (const auto* name : {"", "-", "iso-8859-12", "utf-7", "utf-9", "hz", "windows-1259", "big5hkscs", "utf-8\n", "utf/8"})
        Check(!T::FindEncoding(name, e), std::string("accepted encoding name ") + name);
    Check(!T::FindEncoding(std::string(1000, 'a'), e), "endless name");
}
void DetectAs(std::string_view bytes, Error error, Encoding encoding, const std::string& what) {
    const auto found = T::Detect(B(bytes));
    Check(found.error == error && (error != Error::none || found.encoding == encoding),
        what + ": " + std::string(T::ErrorCode(found.error)) + " " + std::string(T::Name(found.encoding)));
    Check(error == Error::none ? found.confidence > 0 : found.confidence == 0, what + ": confidence");
}
void Detection() {
    using namespace std::string_view_literals;
    using namespace std::string_literals;
    const auto ok = Error::none;
    DetectAs("plain\ttext\r\n"sv, ok, Encoding::us_ascii, "ascii");
    DetectAs("\xef\xbb\xbfx"sv, ok, Encoding::utf_8, "utf-8 mark");
    DetectAs("\xff\xfex\0"sv, ok, Encoding::utf_16le, "utf-16le mark");
    DetectAs("\xfe\xff\0x"sv, ok, Encoding::utf_16be, "utf-16be mark");
    DetectAs("\xff\xfe\0\0x\0\0\0"sv, ok, Encoding::utf_32le, "utf-32le mark");
    DetectAs("\0\0\xfe\xff\0\0\0x"sv, ok, Encoding::utf_32be, "utf-32be mark");
    DetectAs("\xff\xfe\0\0x\0"sv, ok, Encoding::utf_16le, "utf-16le mark before a NUL");
    DetectAs("\x84\x31\x95\x33\xc4\xe3"sv, ok, Encoding::gb18030, "gb18030 mark");
    DetectAs("H\0i\0"sv, ok, Encoding::utf_16le, "utf-16le");
    DetectAs("\0H\0i"sv, ok, Encoding::utf_16be, "utf-16be");
    DetectAs("H\0\0\0i\0\0\0"sv, ok, Encoding::utf_32le, "utf-32le");
    DetectAs("\0\0\0H\0\0\0i"sv, ok, Encoding::utf_32be, "utf-32be");
    DetectAs("caf\xc3\xa9"sv, ok, Encoding::utf_8, "short utf-8");
    DetectAs("un caf\xe9 cr\xe8me"sv, ok, Encoding::windows_1252, "short French");
    DetectAs("\x1b$B$3$s\x1b(B\n"sv, ok, Encoding::iso_2022_jp, "iso-2022-jp");
    DetectAs("\x1b[31mred\x1b[0m"sv, ok, Encoding::us_ascii, "terminal colours");
    DetectAs("\x1b$)C\x0e\x30\x21\x0f"sv, Error::unsupported_encoding, Encoding::utf_8, "iso-2022-kr");
    DetectAs("\x1b$)A\x0e\x30\x21\x0f"sv, Error::unsupported_encoding, Encoding::utf_8, "iso-2022-cn");
    DetectAs(""sv, Error::empty_source, Encoding::utf_8, "empty");
    DetectAs("\0"sv, Error::binary_data, Encoding::utf_8, "one NUL");
    DetectAs("\x7f" "ELF\2\1\1\0\0\0\0\0\0\0\0\0\3\0\x3e\0\1\0\0\0\x80\x10\0"sv, Error::binary_data, Encoding::utf_8, "executable");
    DetectAs("\x89PNG\r\n\x1a\n\0\0\0\rIHDR\0\0\0\1\0\0\0\1\x08\6\0\0\0\x1f\x15\xc4\x89"sv, Error::binary_data, Encoding::utf_8, "png");
    DetectAs("a\1\2\3\4\5\6"sv, Error::binary_data, Encoding::utf_8, "control characters");
    // 8-bit text with a NUL or control byte also reads as UTF-16 ideographs; it is not UTF-16.
    DetectAs("abcdefg\0"sv, Error::binary_data, Encoding::utf_8, "NUL-terminated ASCII");
    std::string list;
    for (int i = 0; i < 60; ++i) { list += "/usr/lib/file" + std::to_string(i + 100) + ".txt"; list += '\0'; }
    DetectAs(list, Error::binary_data, Encoding::utf_8, "NUL-separated names");
    const std::string japanese = "\u65e5\u672c\u8a9e\u306e\u30c6\u30ad\u30b9\u30c8\u3067\u3059\u3002\u3053\u308c\u306f\u666e\u901a\u306e\u6587\u7ae0\u3067\u3059\u3002";
    for (const auto encoding : {Encoding::shift_jis, Encoding::euc_jp}) {
        const auto text = S(T::Encode(japanese + japanese, encoding).bytes);
        DetectAs(text + "\1a", ok, encoding, "Japanese with a control character");
        DetectAs(text + "\0a"s, Error::binary_data, Encoding::utf_8, "Japanese with a NUL");
    }
    for (const auto encoding : {Encoding::utf_16le, Encoding::utf_16be}) {
        DetectAs(S(T::Encode(japanese, encoding).bytes), ok, encoding, "Japanese UTF-16 without ASCII");
        DetectAs(S(T::Encode("\u0e20\u0e32\u0e29\u0e32\u0e44\u0e17\u0e22\u0e40\u0e1b\u0e47\u0e19\u0e20\u0e32\u0e29\u0e32", encoding).bytes), ok, encoding, "Thai UTF-16 without ASCII");
    }
    DetectAs("d\0i\0e\0 \0\xdc\0b\0"sv, ok, Encoding::utf_16le, "UTF-16 with one accented letter");
    DetectAs(S(T::Encode("\u041f\u0440\u0438\u0432\u0435\u0442, \u044d\u0442\u043e \u043f\u0440\u043e\u0441\u0442\u043e\u0439 \u0442\u0435\u043a\u0441\u0442 \u043d\u0430 \u0440\u0443\u0441\u0441\u043a\u043e\u043c \u044f\u0437\u044b\u043a\u0435.", Encoding::ibm855).bytes),
        ok, Encoding::ibm855, "Russian IBM855");
    // ISO-2022 text that cannot be read is not passed off as ASCII.
    DetectAs("\x1b$B$3$s\x1b(B \x1b$B$"sv, ok, Encoding::iso_2022_jp, "cut iso-2022-jp");
    DetectAs("\x1b$(O\x2e\x21\x1b(B"sv, Error::unsupported_encoding, Encoding::utf_8, "iso-2022-jp-3");
    DetectAs("\x1b$A\x30\x21\x1b(B"sv, Error::unsupported_encoding, Encoding::utf_8, "iso-2022-jp-2");
    // One byte that several encodings read as different letters.
    const auto unclear = T::Detect(B("\xd0"));
    Check(unclear.error == Error::ambiguous_encoding || unclear.error == Error::unrecognized_encoding, "a lone byte was decided");
    Check(!unclear.alternatives.empty(), "no alternatives named");
    // Damaged UTF-8 is still named, and then refused with the position.
    std::string damaged;
    for (int i = 0; i < 100; ++i) damaged += "\xd0\xbf\xd1\x80 ";
    damaged[250] = 'x';
    DetectAs(damaged, ok, Encoding::utf_8, "damaged utf-8");
    Check(T::Decode(B(damaged), Encoding::utf_8).error == Error::invalid_sequence, "damaged utf-8 decoded");
    // The names of a family: the narrow one unless the wide one is needed.
    const auto nec = T::Encode("\u65e5\u672c\u8a9e\u306e\u30c6\u30ad\u30b9\u30c8\u3067\u3059\u3002\u2460\u756a\u76ee\u306e\u9805\u76ee\u3092\u898b\u3066\u304f\u3060\u3055\u3044\u3002", Encoding::windows_31j);
    Check(bool(nec), "windows-31j text");
    DetectAs(S(nec.bytes), ok, Encoding::windows_31j, "circled digits need windows-31j");
}
void Rejections() {
    using namespace std::string_view_literals;
    const auto refuse = [](std::string_view bytes, Encoding encoding, std::uint64_t offset, Error error = Error::invalid_sequence) {
        const auto result = T::Decode(B(bytes), encoding);
        Check(result.error == error && result.offset == offset && result.text.empty(), "accepted invalid " + std::string(T::Name(encoding)) + " at " + std::to_string(result.offset));
    };
    for (const auto text : {"a\x80"sv, "a\xc0\x80"sv, "a\xc1\xbf"sv, "a\xe0\x9f\xbf"sv, "a\xed\xa0\x80"sv, "a\xf0\x8f\xbf\xbf"sv, "a\xf4\x90\x80\x80"sv, "a\xf5\x80\x80\x80"sv,
             "a\xc3"sv, "a\xe2\x82"sv, "a\xf0\x9f\x98"sv, "a\xff"sv, "a\xc3("sv}) refuse(text, Encoding::utf_8, 1);
    refuse("a\0\0\xd8"sv, Encoding::utf_16le, 2);
    refuse("a\0\0\xdc"sv, Encoding::utf_16le, 2);
    refuse("a\0b"sv, Encoding::utf_16le, 2);
    refuse("\xd8\0\0a"sv, Encoding::utf_16be, 0);
    refuse("\0\0\x11\0"sv, Encoding::utf_32le, 0);
    refuse("\0\0\xd8\0"sv, Encoding::utf_32be, 0);
    refuse("a\0\0\0b\0"sv, Encoding::utf_32le, 4);
    refuse("\xfe\xff\0a"sv, Encoding::utf_16le, 0, Error::bom_mismatch);
    refuse("\xff\xfe" "a\0"sv, Encoding::utf_16be, 0, Error::bom_mismatch);
    refuse("ab\x81"sv, Encoding::windows_1252, 2);
    refuse("\xe9"sv, Encoding::us_ascii, 0);
    refuse("a\x82"sv, Encoding::shift_jis, 1);
    refuse("a\x82\x20"sv, Encoding::shift_jis, 1);
    refuse("\x8f\xb0"sv, Encoding::euc_jp, 0);
    refuse("\x81\x30\x81"sv, Encoding::gb18030, 0);
    refuse("\x84\x31\xa5\x30"sv, Encoding::gb18030, 0);
    refuse("\xe3\x32\x9a\x36"sv, Encoding::gb18030, 0);
    refuse("\xa4\xd4\xa4\xa1\xa4\xbf\xa4"sv, Encoding::euc_kr, 0);
    refuse("\x1b$B$"sv, Encoding::iso_2022_jp, 3);
    refuse("\x1b$)C"sv, Encoding::iso_2022_jp, 0);
    refuse("a\x1b"sv, Encoding::iso_2022_jp, 1);
    refuse("\xb0"sv, Encoding::iso_2022_jp, 0);
    // Accepted corners.
    Check(T::Decode(B("\xe3\x32\x9a\x35"), Encoding::gb18030).text == "\xf4\x8f\xbf\xbf", "last GB18030 code");
    Check(T::Decode(B("\xa4\xd4\xa4\xa1\xa4\xbf\xa4\xa1"), Encoding::euc_kr).text == "\uac01", "composed syllable");
    Check(T::Decode(B("\x1b(I1\x1b(J\\\x1b(B\\"), Encoding::iso_2022_jp).text == "\uff71\u00a5\\", "ISO-2022-JP katakana and Roman sets");
    Check(T::Decode(B("\x1b$(D\x30\x21"), Encoding::iso_2022_jp).text == "\u4e02", "ISO-2022-JP supplementary set");
    // Encoding.
    const auto unmappable = T::Encode("ab\u20ac", Encoding::iso_8859_1);
    Check(unmappable.error == Error::unmappable_character && unmappable.offset == 2 && unmappable.character == 0x20ac && unmappable.bytes.empty(), "unmappable character");
    for (const auto encoding : {Encoding::shift_jis, Encoding::euc_jp, Encoding::iso_2022_jp, Encoding::gb2312, Encoding::gbk, Encoding::big5, Encoding::euc_kr, Encoding::koi8_r})
        Check(T::Encode("\U0001F600", encoding).error == Error::unmappable_character, "emoji encoded");
    Check(T::Encode("a\xff", Encoding::utf_16le).error == Error::invalid_utf8, "invalid UTF-8 encoded");
    T::EncodeOptions mark;
    mark.bom = true;
    Check(T::Encode("a", Encoding::windows_1252, mark).error == Error::bom_unsupported, "mark in windows-1252");
    for (const auto encoding : {Encoding::utf_8, Encoding::utf_16le, Encoding::utf_16be, Encoding::utf_32le, Encoding::utf_32be, Encoding::gb18030}) {
        const auto marked = T::Encode("\u00e9", encoding, mark);
        const auto back = T::Decode(marked.bytes, encoding);
        Check(back.text == "\u00e9" && back.bomBytes == T::ByteOrderMark(encoding).size() && back.bomBytes, "mark round trip");
        T::DecodeOptions keep;
        keep.stripBom = false;
        Check(T::Decode(marked.bytes, encoding, keep).text == "\ufeff\u00e9", "mark kept");
        Check(T::Detect(marked.bytes).encoding == encoding && T::Detect(marked.bytes).confidence == 100, "mark detected");
    }
    // Look-alikes and decompositions are counted.
    Check(T::Encode("\u00a5", Encoding::shift_jis).bestFit == 1 && S(T::Encode("\u00a5", Encoding::shift_jis).bytes) == "\\", "yen sign");
    const auto vietnamese = T::Encode("Ti\u1ebfng Vi\u1ec7t", Encoding::windows_1258);
    Check(vietnamese.decomposed == 2 && S(vietnamese.bytes) == "Ti\xea\xecng Vi\xea\xf2t", "Vietnamese decomposition");
    // Lossy.
    T::DecodeOptions lossyIn;
    lossyIn.lossy = true;
    const auto repaired = T::Decode(B("a\xe2\x82z\xff\xc3\xa9"), Encoding::utf_8, lossyIn);
    Check(repaired.text == "a\ufffdz\ufffd\u00e9" && repaired.replaced == 2, "lossy UTF-8");
    Check(T::Decode(B("\x82" "a\x81" " b"), Encoding::shift_jis, lossyIn).replaced == 1, "lossy Shift_JIS");
    T::EncodeOptions lossyOut;
    lossyOut.lossy = true;
    const auto replaced = T::Encode("\u65e5a\u20ac", Encoding::iso_8859_1, lossyOut);
    Check(S(replaced.bytes) == "?a?" && replaced.replaced == 2, "lossy Latin-1");
}
void Newlines() {
    const auto run = [](std::string_view text, T::Newline newline, std::uint64_t changed) {
        T::EncodeOptions options;
        options.newline = newline;
        const auto result = T::Encode(text, Encoding::utf_8, options);
        Check(bool(result) && result.newlinesChanged == changed, "newline count " + std::to_string(result.newlinesChanged));
        return S(result.bytes);
    };
    const std::string_view mixed = "a\r\nb\rc\nd\n\r\r\n\n";
    Check(run(mixed, T::Newline::keep, 0) == mixed, "newline keep");
    Check(run(mixed, T::Newline::lf, 4) == "a\nb\nc\nd\n\n\n\n", "newline lf");
    Check(run(mixed, T::Newline::crlf, 5) == "a\r\nb\r\nc\r\nd\r\n\r\n\r\n\r\n", "newline crlf");
    T::EncodeOptions options;
    options.newline = T::Newline::crlf;
    Check(S(T::Encode("\n", Encoding::utf_16be, options).bytes) == std::string("\0\r\0\n", 4), "newline in UTF-16");
}
void LimitsAndMutations() {
    const auto text = std::string("\u00e9\u00e8 text\n");
    T::Limits limits;
    limits.maximumSourceBytes = text.size();
    limits.maximumOutputBytes = 8;
    Check(T::Encode(text, Encoding::windows_1252, {}, limits).bytes.size() == 8, "encode at the limit");
    limits.maximumOutputBytes = 7;
    Check(T::Encode(text, Encoding::windows_1252, {}, limits).error == Error::output_limit, "encode output limit");
    limits.maximumOutputBytes = text.size();
    Check(bool(T::Decode(B(text), Encoding::utf_8, {}, limits)), "decode at the limit");
    limits.maximumOutputBytes = text.size() - 1;
    Check(T::Decode(B(text), Encoding::utf_8, {}, limits).error == Error::output_limit, "decode output limit");
    limits.maximumSourceBytes = text.size() - 1;
    Check(T::Decode(B(text), Encoding::utf_8, {}, limits).error == Error::source_limit && T::Detect(B(text), limits).error == Error::source_limit
        && T::Encode(text, Encoding::utf_8, {}, limits).error == Error::source_limit, "source limit");
    std::uint32_t seed = 2024;
    unsigned probes = 0;
    const auto random = [&] { return (seed = seed * 1664525u + 1013904223u) >> 8; };
    T::DecodeOptions lossyIn;
    lossyIn.lossy = true;
    T::EncodeOptions lossyOut;
    lossyOut.lossy = true;
    for (std::size_t i = 0; i < T::encodingCount; ++i) {
        const auto encoding = static_cast<Encoding>(i);
        const auto* source = kTexts[(i * 7) % std::size(kTexts)].text;
        const auto original = T::Encode(std::string_view(source).substr(0, std::string_view(source).find(' ', 200)), encoding, lossyOut).bytes;
        Check(!original.empty(), "no text to mutate");
        const auto probe = [&](T::Bytes bytes) {
            const auto strict = T::Decode(bytes, encoding);
            const auto lossy = T::Decode(bytes, encoding, lossyIn);
            if (strict) {
                Check(lossy.text == strict.text && lossy.replaced == 0, "lossy changed valid text");
                Check(bool(T::Encode(strict.text, Encoding::utf_16le)), "decoder produced invalid UTF-8");
            } else {
                Check(strict.text.empty() && (strict.error == Error::bom_mismatch || (strict.offset < bytes.size() && lossy.replaced > 0)), "failure without a position");
                Check(bool(T::Encode(lossy.text, Encoding::utf_16le)), "lossy decoder produced invalid UTF-8");
            }
            if (++probes % 3) return; // detection costs far more than decoding
            const auto found = T::Detect(bytes);
            if (found && found.method != "bom" && found.method != "utf8") Check(bool(T::Decode(bytes, found.encoding)), "detected an encoding that does not decode");
        };
        for (std::size_t cut = 0; cut < original.size(); cut += 3) probe(std::span(original).first(cut));
        for (int round = 0; round < 150; ++round) {
            auto bytes = original;
            for (unsigned n = 1 + random() % 6; n > 0; --n) bytes[random() % bytes.size()] = std::byte(random() & 0xff);
            probe(bytes);
        }
        for (int round = 0; round < 50; ++round) {
            std::vector<std::byte> noise(1 + random() % 64);
            for (auto& b : noise) b = std::byte(random() & 0xff);
            probe(noise);
        }
    }
    // A line far longer than the detection sample, cut inside multi-byte characters.
    std::string longLine;
    while (longLine.size() < 400000) longLine += "\u3053\u308c\u306f\u65e5\u672c\u8a9e\u306e\u6587\u7ae0\u3067\u3059\u3002a";
    for (const auto encoding : {Encoding::euc_jp, Encoding::shift_jis}) Check(T::Detect(T::Encode(longLine, encoding).bytes).encoding == encoding, "long line");
}
std::string Value(const registry::Report& report, std::string_view name) {
    for (const auto& [key, value] : report)
        if (key == name) return value;
    return "(absent)";
}
void Registry() {
    using namespace std::string_view_literals;
    registry::Registry formats;
    registry::FormatInfo info;
    info.id = "txt"; info.name = "Plain text"; info.family = "document"; info.extensions = {"txt"}; info.mediaType = "text/plain";
    formats.addFormat(info); // the converter registers txt itself
    arken_fmt_textenc_register(formats);
    Check(formats.formats().size() == 1 && formats.canConvert("txt", "txt") && formats.samples().size() == 3, "registration");
    const auto convert = [&](const std::vector<std::byte>& bytes, std::initializer_list<std::pair<const char*, const char*>> list, const registry::Limits& limits = {}) {
        registry::Options options;
        for (const auto& [name, value] : list) options.set(name, value);
        return formats.convert("txt", "txt", bytes, options, limits);
    };
    for (const auto& sample : formats.samples()) {
        const auto first = convert(sample.bytes, {}), second = convert(sample.bytes, {});
        Check(bool(first) && first.route == "transcode" && first.bytes == second.bytes && first.report == second.report, "sample " + sample.name);
        Check(bool(T::Decode(first.bytes, Encoding::utf_8)), "sample output is not UTF-8");
        const auto name = Value(first.report, "source_encoding");
        registry::Options options;
        options.set("target_encoding", name);
        if (Value(first.report, "source_bom_removed") == "true") options.set("bom", "true");
        Check(formats.convert("txt", "txt", first.bytes, options).bytes == sample.bytes, "sample does not round trip through " + name);
    }
    const auto& french = formats.samples()[0].bytes;
    auto result = convert(french, {{"newline", "lf"}});
    Check(S(result.bytes) == "Les \u00e9l\u00e8ves fran\u00e7ais ont \u00e9t\u00e9 re\u00e7us \u00e0 l\u2019\u00e9cole apr\u00e8s No\u00ebl.\n", "French sample");
    Check(Value(result.report, "source_encoding") == "windows-1252" && Value(result.report, "detection_method") == "statistics"
        && Value(result.report, "detection_language") == "fr" && Value(result.report, "closest_other_encoding") != "(absent)" && Value(result.report, "newlines_changed") == "1", "French report");
    Check(S(convert(formats.samples()[1].bytes, {}).bytes) == "\u65e5\u672c\u8a9e\u306e\u30c6\u30ad\u30b9\u30c8\u3067\u3059\u3002\n", "Japanese sample");
    const auto code = [&](const registry::Registry::Conversion& c) { return c.failure ? c.failure->code : std::string("ok"); };
    Check(code(convert(french, {{"target_encoding", "iso-8859-1"}})) == "unmappable_character", "typographic apostrophe in Latin-1");
    result = convert(french, {{"target_encoding", "iso-8859-1"}, {"lossy", "true"}});
    Check(bool(result) && Value(result.report, "unmappable_characters_replaced") == "1", "lossy report");
    Check(code(convert(french, {{"source_encoding", "utf-8"}})) == "invalid_sequence", "wrong source encoding");
    Check(code(convert(french, {{"source_encoding", "klingon"}})) == "unknown_encoding" && code(convert(french, {{"target_encoding", "utf-7"}})) == "unknown_encoding", "unknown names");
    Check(code(convert(french, {{"bom", "maybe"}})) == "invalid_options" && code(convert(french, {{"lossy", "1"}})) == "invalid_options"
        && code(convert(french, {{"newline", "cr"}})) == "invalid_options" && code(convert(french, {{"quality", "5"}})) == "invalid_options", "invalid options");
    Check(code(convert(french, {{"bom", "true"}, {"target_encoding", "koi8-r"}})) == "bom_unsupported", "mark in koi8-r");
    result = convert(B("\xd0"), {});
    Check(result.failure && result.failure->message.find("source_encoding") != std::string::npos, "undecided message");
    Check(S(convert(B("\xd0"), {{"source_encoding", "windows-1251"}}).bytes) == "\u0420", "explicit source encoding");
    Check(S(convert(B("a"), {{"target_encoding", "utf-16"}}).bytes) == "\xff\xfe" "a\0"sv, "utf-16 target");
    Check(S(convert(B("a"), {{"target_encoding", "UTF_16"}, {"bom", "false"}}).bytes) == "a\0"sv, "utf-16 target without a mark");
    Check(S(convert(B("\xfe\xff\0a"sv), {{"source_encoding", "utf-16"}}).bytes) == "a", "utf-16 source with a mark");
    Check(S(convert(B("a\0\0\0"sv), {{"source_encoding", "utf-32"}}).bytes) == "a", "utf-32 source without a mark");
    Check(code(convert(B("abcd"), {{"source_encoding", "utf-16"}})) == "ambiguous_encoding", "utf-16 source of unknown order");
    Check(code(convert(B("\xef\xbb\xbf"), {})) == "empty_source", "only a mark");
    Check(S(convert(B("a"), {{"target_encoding", "utf-8-sig"}}).bytes) == "\xef\xbb\xbf" "a"
        && S(convert(B("a"), {{"target_encoding", "UTF_8_SIG"}, {"bom", "false"}}).bytes) == "a", "utf-8-sig target");
    Check(code(convert(B("\x1b$B$3$s\x1b(B \x1b$B$"), {})) == "invalid_sequence", "cut ISO-2022-JP");
    Check(S(convert(B("a"), {{"bom", "true"}}).bytes) == "\xef\xbb\xbf" "a", "mark written");
    registry::Limits limits;
    limits.maximumOutputBytes = 3;
    Check(code(convert(B("a\xc3\xa9"), {}, limits)) == "ok" && code(convert(B("ab\xc3\xa9"), {}, limits)) == "output_limit", "registry output limit");
    limits = {};
    limits.maximumModelBytes = 3;
    Check(code(convert(B("ab\xc3\xa9"), {}, limits)) == "output_limit", "registry model limit");
}
} // namespace
int main(int argc, char** argv) {
    if (argc > 1 && !std::strcmp(argv[1], "--version")) {
        std::printf("%s\n", std::string(T::revision).c_str());
        return 0;
    }
    if (argc > 1 && !std::strcmp(argv[1], "--probe")) return Probe();
    try {
        Names();
        Tables();
        Texts();
        Detection();
        Rejections();
        Newlines();
        LimitsAndMutations();
        Registry();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED after %u checks: %s\n", checks, error.what());
        return 1;
    }
    std::printf("Text encoding checks passed: %u\n", checks);
    return 0;
}
