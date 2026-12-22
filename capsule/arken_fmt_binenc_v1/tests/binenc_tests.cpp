#include "arken_fmt_binenc_v1/binenc.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>

namespace {
namespace b = arken::fmt::binenc;
namespace registry = arken::file_conversion::v1::registry;
using namespace std::string_view_literals;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
std::vector<std::byte> Raw(std::string_view text) {
    std::vector<std::byte> out;
    for (const char c : text) out.push_back(static_cast<std::byte>(c));
    return out;
}
std::string Text(const std::vector<std::byte>& bytes) { return {reinterpret_cast<const char*>(bytes.data()), bytes.size()}; }
std::uint32_t Next(std::uint32_t& seed) { return seed = seed * 1664525u + 1013904223u, seed >> 8; }
std::vector<std::byte> Random(std::size_t size, std::uint32_t seed) {
    std::vector<std::byte> out;
    for (std::size_t i = 0; i < size; ++i) out.push_back(static_cast<std::byte>(Next(seed) & 0xff));
    for (std::size_t i = 0; i + 8 <= size && i < 64; i += 16)
        for (std::size_t j = 0; j < 8; ++j) out[i + j] = std::byte{0}; // exercise the z shortcut
    return out;
}
std::string Entry(const b::Report& report, std::string_view name) {
    for (const auto& [key, value] : report)
        if (key == name) return value;
    return "<absent>";
}
void Gives(const b::Result& result, std::string_view expected, const std::string& what) {
    Check(bool(result), what + " failed: " + (result.failure ? result.failure->code : ""));
    Check(Text(result.bytes) == expected, what + " gives other bytes: " + Text(result.bytes));
}
void Rejects(const b::Result& result, std::string_view code, std::optional<std::uint64_t> offset, const std::string& what) {
    Check(!result && result.bytes.empty() && result.report.empty(), what + " was accepted");
    Check(result.failure->code == code, what + " gives " + result.failure->code + " instead of " + std::string(code));
    Check(result.failure->offset == offset, what + " gives offset " + (result.failure->offset ? std::to_string(*result.failure->offset) : "none"));
    Check(!offset || result.failure->message.ends_with(" at byte offset " + std::to_string(*offset) + "."), what + ": message lacks its offset");
}

void Vectors() { // RFC 4648 section 10
    const std::string_view plain[] = {"f", "fo", "foo", "foob", "fooba", "foobar"};
    const std::string_view b64[] = {"Zg==", "Zm8=", "Zm9v", "Zm9vYg==", "Zm9vYmE=", "Zm9vYmFy"};
    const std::string_view b32[] = {"MY======", "MZXQ====", "MZXW6===", "MZXW6YQ=", "MZXW6YTB", "MZXW6YTBOI======"};
    const std::string_view hex32[] = {"CO======", "CPNG====", "CPNMU===", "CPNMUOG=", "CPNMUOJ1", "CPNMUOJ1E8======"};
    const std::string_view hex[] = {"66", "666F", "666F6F", "666F6F62", "666F6F6261", "666F6F626172"};
    const auto bare = [](std::string_view text) { return std::string(text.substr(0, text.find('='))); };
    for (std::size_t i = 0; i < 6; ++i) {
        const auto source = Raw(plain[i]);
        const auto name = std::string(plain[i]);
        Gives(b::EncodeBase64(source, {false, true, 0}), b64[i], "base64 " + name);
        Gives(b::EncodeBase64(source, {false, false, 0}), bare(b64[i]), "unpadded base64 " + name);
        Gives(b::EncodeBase32(source, {false, true, 0}), b32[i], "base32 " + name);
        Gives(b::EncodeBase32(source, {true, true, 0}), hex32[i], "base32hex " + name);
        Gives(b::EncodeBase32(source, {true, false, 0}), bare(hex32[i]), "unpadded base32hex " + name);
        Gives(b::EncodeHex(source, {true, 0}), hex[i], "hex " + name);
        for (const auto& encoded : {std::string(b64[i]), bare(b64[i])}) Gives(b::DecodeBase64(Raw(encoded)), plain[i], "base64 " + encoded);
        for (const auto& encoded : {std::string(b32[i]), bare(b32[i])}) Gives(b::DecodeBase32(Raw(encoded)), plain[i], "base32 " + encoded);
        for (const auto& encoded : {std::string(hex32[i]), bare(hex32[i])}) Gives(b::DecodeBase32(Raw(encoded), true), plain[i], "base32hex " + encoded);
        Gives(b::DecodeHex(Raw(hex[i])), plain[i], "hex " + name);
    }
    Gives(b::EncodeBase64(Raw("\xfb\xff"), {true, true, 0}), "-_8=", "url-safe base64");
    Gives(b::EncodeBase64(Raw("foobar"), {false, true, 3}), "Zm9\nvYm\nFy\n", "wrapped base64");
    Gives(b::EncodeBase64(Raw("foobar"), {false, true, 4}), "Zm9v\nYmFy\n", "exactly wrapped base64");
    Gives(b::EncodeHex(Raw("abc"), {false, 4}), "6162\n63\n", "wrapped hex");
    Gives(b::EncodeAscii85(Raw("\0\0\0\0\0"sv), {false, 0}), "<~z!!~>", "ascii85 zeros");
    Gives(b::EncodeAscii85(Raw("Hello"), {true, 0}), "87cURDZ", "raw ascii85");
    Gives(b::EncodeAscii85(Raw("Hello"), {false, 5}), "<~87c\nURDZ\n~>\n", "ascii85 terminator is not split");
    Gives(b::EncodeAscii85(Raw("Hello"), {false, 9}), "<~87cURDZ\n~>\n", "ascii85 full line before the terminator");
    Gives(b::EncodeAscii85(Raw("Hello"), {false, 11}), "<~87cURDZ~>\n", "ascii85 on one line");
    Gives(b::EncodeUue(Raw("Hello"), {"600", "a b"}), "begin 600 a b\n%2&5L;&\\`\n`\nend\n", "uuencode");
}

struct Codec {
    std::string name;
    std::function<b::Result(b::Bytes, const b::Limits&)> encode, decode;
};
std::vector<Codec> Codecs() {
    std::vector<Codec> codecs;
    for (const std::uint32_t wrap : {0u, 1u, 7u, 64u, 76u, 65536u})
        for (const bool flag : {false, true})
            for (const bool padding : {false, true}) {
                const auto suffix = " " + std::to_string(wrap) + (flag ? " alternate" : "") + (padding ? " padded" : "");
                codecs.push_back({"base64" + suffix, [=](b::Bytes s, const b::Limits& l) { return b::EncodeBase64(s, {flag, padding, wrap}, l); },
                    [](b::Bytes s, const b::Limits& l) { return b::DecodeBase64(s, l); }});
                codecs.push_back({"base32" + suffix, [=](b::Bytes s, const b::Limits& l) { return b::EncodeBase32(s, {flag, padding, wrap}, l); },
                    [=](b::Bytes s, const b::Limits& l) { return b::DecodeBase32(s, flag, l); }});
                if (padding) continue;
                if (wrap % 2 == 0)
                    codecs.push_back({"hex" + suffix, [=](b::Bytes s, const b::Limits& l) { return b::EncodeHex(s, {flag, wrap}, l); },
                        [](b::Bytes s, const b::Limits& l) { return b::DecodeHex(s, l); }});
                if (flag || wrap != 1)
                    codecs.push_back({"ascii85" + suffix, [=](b::Bytes s, const b::Limits& l) { return b::EncodeAscii85(s, {flag, wrap}, l); },
                        [=](b::Bytes s, const b::Limits& l) { return b::DecodeAscii85(s, flag, l); }});
            }
    codecs.push_back({"uue", [](b::Bytes s, const b::Limits& l) { return b::EncodeUue(s, {}, l); },
        [](b::Bytes s, const b::Limits& l) { return b::DecodeUue(s, false, l); }});
    return codecs;
}
void RoundTrips() {
    for (const auto& codec : Codecs())
        for (std::size_t size = 1; size <= 200; ++size) {
            const auto source = Random(size, static_cast<std::uint32_t>(size));
            const auto label = codec.name + " size " + std::to_string(size);
            const auto encoded = codec.encode(source, {});
            Check(bool(encoded), label + " does not encode");
            Check(codec.encode(source, {}).bytes == encoded.bytes, label + " is not deterministic");
            const auto decoded = codec.decode(encoded.bytes, {});
            Check(bool(decoded) && decoded.bytes == source, label + " does not round trip");
            // The predicted sizes are exact: the limit admits the result and not one byte less.
            Check(bool(codec.encode(source, {size, encoded.bytes.size()})), label + " rejects an exact output limit");
            Rejects(codec.encode(source, {size, encoded.bytes.size() - 1}), "output_limit", {}, label + " above the output limit");
            Rejects(codec.encode(source, {size - 1, 1u << 20}), "source_limit", {}, label + " above the source limit");
            Check(bool(codec.decode(encoded.bytes, {encoded.bytes.size(), size})), label + " rejects exact decode limits");
            Rejects(codec.decode(encoded.bytes, {encoded.bytes.size(), size - 1}), "output_limit", {}, label + " decoded above the output limit");
            Rejects(codec.decode(encoded.bytes, {encoded.bytes.size() - 1, size}), "source_limit", {}, label + " decoded above the source limit");
        }
    std::vector<std::byte> every;
    for (int value = 0; value < 256; ++value) every.push_back(static_cast<std::byte>(value));
    for (const auto& codec : Codecs()) Check(codec.decode(codec.encode(every, {}).bytes, {}).bytes == every, codec.name + " loses a byte value");
}

void RadixDecoding() {
    const auto base64 = [](std::string_view text) { return b::DecodeBase64(Raw(text)); };
    Gives(base64(" Zm\r\n9v\t\f\vYg = =\n"), "foob", "base64 whitespace");
    Gives(base64("-_+/"), "\xfb\xff\xbf", "mixed alphabets");
    Check(Entry(base64("-_+/").report, "alphabet") == "mixed" && Entry(base64("-_AA").report, "alphabet") == "url_safe"
        && Entry(base64("+/AA").report, "alphabet") == "standard" && Entry(base64("AAAA").report, "alphabet") == "common_to_both", "alphabet report");
    Check(Entry(base64("Zg").report, "padding") == "absent" && Entry(base64("Zg==").report, "padding") == "present"
        && Entry(base64("Zm9v\n").report, "padding") == "not_needed" && Entry(base64("Zm9v\n").report, "whitespace_ignored") == "1", "padding report");
    Rejects(base64("Zm9v!"), "invalid_character", 4, "base64 !");
    Rejects(base64("Zm\n9\x80"), "invalid_character", 4, "base64 high byte");
    Rejects(base64("Zm\0v"sv), "invalid_character", 2, "base64 NUL");
    Rejects(base64("Zm9v="), "invalid_padding", 4, "base64 needless padding");
    Rejects(base64("Z==="), "invalid_padding", 1, "base64 early padding");
    Rejects(base64("="), "invalid_padding", 0, "base64 only padding");
    Rejects(base64("Zg==="), "invalid_padding", 4, "base64 excess padding");
    Rejects(base64("Zg="), "truncated", 3, "base64 incomplete padding");
    Rejects(base64("Zg==Zg=="), "trailing_data", 4, "concatenated base64");
    Rejects(base64("Zm9vZ"), "truncated", 5, "base64 single digit");
    Rejects(base64("Zh=="), "noncanonical_tail", 1, "base64 leftover bits");
    Rejects(base64("Zm9=\n"), "noncanonical_tail", 2, "base64 leftover bits of three");
    Rejects(base64(" \n"), "empty_payload", {}, "blank base64");
    Rejects(base64(""), "empty_payload", {}, "empty base64");

    const auto base32 = [](std::string_view text) { return b::DecodeBase32(Raw(text)); };
    Gives(base32("mzxw 6YTB\n"), "fooba", "lowercase base32");
    Rejects(base32("MZXW1"), "invalid_character", 4, "base32 digit 1");
    Rejects(b::DecodeBase32(Raw("CPNW"), true), "invalid_character", 3, "base32hex W");
    Rejects(base32("MY====="), "truncated", 7, "base32 incomplete padding");
    Rejects(base32("MY======="), "invalid_padding", 8, "base32 excess padding");
    Rejects(base32("M======="), "invalid_padding", 1, "base32 early padding");
    Rejects(base32("MZXW6YTB="), "invalid_padding", 8, "base32 needless padding");
    Rejects(base32("MY======MY"), "trailing_data", 8, "concatenated base32");
    for (const std::string_view text : {"M"sv, "MZX"sv, "MZXW6Y"sv}) Rejects(base32(text), "truncated", text.size(), "base32 impossible length");
    Rejects(base32("MZX====="), "truncated", 8, "base32 padded impossible length");
    Rejects(base32("MZ======"), "noncanonical_tail", 1, "base32 leftover bits");
    Rejects(base32("\n"), "empty_payload", {}, "blank base32");

    const auto hex = [](std::string_view text) { return b::DecodeHex(Raw(text)); };
    Gives(hex("DE:ad-Be ef\n0x01 0X02:0x0304\r\n"), "\xde\xad\xbe\xef\x01\x02\x03\x04", "hex notations");
    Gives(hex("61:62:\n    63"), "abc", "openssl style line ends");
    Gives(hex("0a0b"), "\x0a\x0b", "hex 0a");
    Check(Entry(hex("0x61:62 63").report, "prefixes_ignored") == "1" && Entry(hex("0x61:62 63").report, "separators_ignored") == "1", "hex report");
    Rejects(hex("616g"), "invalid_character", 3, "hex g");
    Rejects(hex("61,62"), "invalid_character", 2, "hex comma");
    Rejects(hex("61\0"sv), "invalid_character", 2, "hex NUL");
    Rejects(hex("616"), "truncated", 3, "odd hex");
    Rejects(hex("616 62"), "odd_digits", 3, "odd hex group");
    Rejects(hex("6 1"), "odd_digits", 1, "split hex byte");
    Rejects(hex("61::62"), "invalid_character", 3, "doubled separator");
    Rejects(hex("-61"), "invalid_character", 0, "leading separator");
    Rejects(hex("61:"), "truncated", 2, "trailing separator");
    Rejects(hex("0x"), "truncated", 2, "prefix alone");
    Rejects(hex("0x0x61"), "invalid_character", 3, "doubled prefix");
    Rejects(hex("610x62"), "invalid_character", 3, "prefix inside a group");
    Rejects(hex(":0300300002337A1E\n"), "unsupported_variant", 0, "Intel HEX");
    Rejects(hex("00000000: 6162 6364  abcd\n"), "unsupported_variant", 0, "xxd dump");
    Rejects(hex("0000 - 61 62 63 64   abcd\n"), "unsupported_variant", 0, "openssl dump");
    Rejects(hex("\t0x0000:  4500 0073\n"), "unsupported_variant", 1, "tcpdump dump");
    Rejects(hex("000000 61 62 63\n000003\n"), "unsupported_variant", 0, "od -Ax dump");
    Rejects(hex("\n0000  61 62 63 64\r\n0004  65\r\n"), "unsupported_variant", 1, "offset dump");
    Gives(hex("0000 6162\n6364 6566\n"), "\0\0abcdef"sv, "grouped hex that begins with zeros");
    Gives(hex("00000000\n00000004\n"), "\0\0\0\0\0\0\0\4"sv, "wrapped hex that begins with zeros");
    Gives(hex("0000:0001 0x0000"), "\0\0\0\1\0\0"sv, "separated hex that begins with zeros");
    Rejects(hex(" \n"), "empty_payload", {}, "blank hex");
    Check(b::EncodeHex(Raw("a"), {false, 3}).failure->code == "invalid_options", "odd hex wrap accepted");
    Check(b::EncodeBase64(Raw("a"), {false, true, 65537}).failure->code == "invalid_options", "huge wrap accepted");
}

void Ascii85Decoding() {
    const auto decode = [](std::string_view text, bool raw = false) { return b::DecodeAscii85(Raw(text), raw); };
    Gives(decode(" <~87c\nURD Z~>\r\n"), "Hello", "framed ascii85");
    Gives(decode("87cURDZ~>"), "Hello", "PDF ascii85");
    Gives(decode("87cURDZ", true), "Hello", "raw ascii85");
    Gives(decode("<~s8W-!~>"), "\xff\xff\xff\xff", "largest group");
    Gives(decode("<~s8W*~>"), "\xff\xff\xff", "largest tail");
    Gives(decode("<~!!!!!z~>"), "\0\0\0\0\0\0\0\0"sv, "both zero forms");
    Check(Entry(decode("<~z~>").report, "framing") == "adobe" && Entry(decode("z~>").report, "framing") == "terminator_only"
        && Entry(decode("z", true).report, "framing") == "none" && Entry(decode("<~z~>").report, "zero_groups") == "1", "ascii85 report");
    Check(Entry(decode("<~DZ~>").report, "canonical_tail") == "true" && Entry(decode("<~D[~>").report, "canonical_tail") == "false", "ascii85 tail report");
    Rejects(decode("<~s8W-\"~>"), "group_overflow", 2, "ascii85 overflow");
    Rejects(decode("<~zuuuuu~>"), "group_overflow", 3, "ascii85 largest digits");
    Rejects(decode("<~uu~>"), "group_overflow", 2, "ascii85 tail overflow");
    Rejects(decode("<~87cURD~>"), "truncated", 7, "ascii85 single digit");
    Rejects(decode("<~87z~>"), "invalid_character", 4, "z inside a group");
    Rejects(decode("<~87v~>"), "invalid_character", 4, "ascii85 v");
    Rejects(decode("<~87cUR~\n>"), "invalid_character", 8, "split terminator");
    Rejects(decode("<~87cUR~"), "truncated", 8, "half terminator");
    Rejects(decode("<~87cUR"), "truncated", 7, "ascii85 without terminator");
    Rejects(decode("87cURDZ"), "truncated", 7, "unframed ascii85 without raw");
    Rejects(decode("87cUR~>", true), "invalid_character", 5, "framed ascii85 with raw");
    Rejects(decode("<~87cUR~> x"), "trailing_data", 10, "ascii85 trailing data");
    Rejects(decode("<~~>"), "empty_payload", {}, "empty ascii85");
    Rejects(decode("  "), "empty_payload", {}, "blank ascii85");
    Check(b::EncodeAscii85(Raw("a"), {false, 1}).failure->code == "invalid_options", "framed wrap 1 accepted");
}

void UueDecoding() {
    const auto decode = [](std::string_view text, bool restore = false) { return b::DecodeUue(Raw(text), restore); };
    const auto full = decode("Mail text\r\nbegin 0755 a tool \r\n%2&5L;&\\`\r\n`\r\nend\r\nbye\nbegin 644 b\n#86)C\n`\nend\n");
    Gives(full, "Hello", "uue with surroundings");
    Check(Entry(full.report, "mode") == "0755" && Entry(full.report, "name") == "a tool" && Entry(full.report, "further_files_dropped") == "1"
        && Entry(full.report, "leading_text_bytes_dropped") == "11" && Entry(full.report, "trailing_bytes_dropped") == "28"
        && Entry(full.report, "lossy_output") == "true", "uue report");
    Gives(decode("begin 644 a\n#86)C\nend\n"), "abc", "uue without the zero line");
    Gives(decode("begin 644 a\n#86)C\n \nend"), "abc", "uue space zero line");
    Gives(decode("begin 644 a\n#86)C\n\nend\n"), "abc", "uue stripped zero line");
    Gives(decode("begin 644 a\n!80\n`\nend\n"), "a", "uue minimal last group");
    Gives(decode("begin 644 a\n!80``  \n`\nend\n"), "a", "uue padded line");
    Check(Entry(decode("begin 644 a\n!86)C\n`\nend\n").report, "lines_with_nonzero_padding") == "1", "uue residue report");
    Rejects(decode("begin 644 a\n#``\n`\nend\n"), "truncated_line", 15, "uue short line");
    const auto restored = decode("begin 644 a\n#\n`\nend\n", true);
    Gives(restored, "\0\0\0"sv, "uue restored line");
    Check(Entry(restored.report, "lines_restored") == "1" && Entry(restored.report, "lossy_output") == "true", "uue restore report");
    Rejects(decode("begin 644 a\n#86)Cxx\n`\nend\n"), "trailing_data", 17, "uue long line");
    Rejects(decode("begin 644 a\n#86)a\n`\nend\n"), "invalid_character", 16, "uue character");
    Rejects(decode("begin 644 a\nx86)C\n`\nend\n"), "invalid_character", 12, "uue length character");
    Rejects(decode("begin 644 a\n#86)C\n`\n"), "truncated", 20, "uue without end");
    Rejects(decode("begin 644 a\n#86)C\n"), "truncated", 18, "uue without zero line and end");
    Rejects(decode("begin 644 a\n#86)C\n`\nEND\n"), "missing_end_line", 20, "uue other end");
    Rejects(decode("begin 644 a\n`\nend\n"), "empty_payload", {}, "empty uue");
    for (const std::string_view text : {"begin 644\nend\n"sv, "begin 64 a\n"sv, "begin 888 a\n"sv, "begin 1234567 a\n"sv, " begin 644 a\n"sv, ""sv})
        Rejects(decode(text), "no_uue_block", {}, "uue header " + std::string(text));
    Gives(decode("begin-base64 644 a\nSGVs\nbG8=\n====\n"), "Hello", "begin-base64");
    Check(Entry(decode("begin-base64 644 a\nSGVsbG8=\n====\n").report, "encoding") == "base64", "begin-base64 report");
    Rejects(decode("begin-base64 644 a\nSGVsbG8=\n"), "truncated", 28, "begin-base64 without end");
    Rejects(decode("begin-base64 644 a\nSGVs-G8=\n====\n"), "invalid_character", 23, "begin-base64 url alphabet");
    Rejects(decode("begin-base64 644 a\nSGVsbG8\n====\n"), "truncated", 27, "begin-base64 unpadded");
    Check(Entry(decode("begin 644 \xc3\xa9\n#86)C\n`\nend\n").report, "name_omitted") == "true", "non-ASCII uue name");
    for (const std::string_view mode : {"64"sv, "06444"sv, "648"sv, ""sv})
        Check(b::EncodeUue(Raw("a"), {std::string(mode), "a"}).failure->code == "invalid_options", "uue mode accepted");
    for (const auto& name : {std::string(), std::string("a\nb"), std::string(" a"), std::string("a "), std::string(256, 'a')})
        Check(b::EncodeUue(Raw("a"), {"644", name}).failure->code == "invalid_options", "uue name accepted");
    Check(bool(b::EncodeUue(Raw("a"), {"644", std::string(255, 'a')})), "longest uue name rejected");
}

std::string Pem(std::string_view label, std::string_view body) {
    return "-----BEGIN " + std::string(label) + "-----\n" + std::string(body) + "-----END " + std::string(label) + "-----\n";
}
void PemDecoding() {
    const auto der = Raw("\x30\x03\x02\x01\x05"sv);
    const auto decode = [](const std::string& text, std::uint32_t index = 0, bool requireDer = true) { return b::DecodePem(Raw(text), index, requireDer); };
    const std::string body = "MAMCAQU=\n";
    Gives(b::EncodePem(der, "X509 CRL"), Pem("X509 CRL", body), "der to pem");
    const auto big = Random(1000, 5);
    std::vector<std::byte> wrapped = Raw("\x04\x82\x03\xe8"sv);
    wrapped.insert(wrapped.end(), big.begin(), big.end());
    for (std::size_t size = 0; size < 200; ++size) {
        auto value = Raw(size < 128 ? std::string{'\x04', static_cast<char>(size)} : std::string{'\x04', '\x81', static_cast<char>(size)});
        value.insert(value.end(), big.begin(), big.begin() + static_cast<std::ptrdiff_t>(size));
        const auto pem = b::EncodePem(value);
        Check(bool(pem) && b::DecodePem(pem.bytes).bytes == value, "der round trip");
        Check(bool(b::EncodePem(value, "CERTIFICATE", {value.size(), pem.bytes.size()})), "exact pem limit");
        Rejects(b::EncodePem(value, "CERTIFICATE", {value.size(), pem.bytes.size() - 1}), "output_limit", {}, "pem output limit");
        Rejects(b::DecodePem(pem.bytes, 0, true, {pem.bytes.size(), value.size() - 1}), "output_limit", {}, "pem decode limit");
    }
    Check(b::DecodePem(b::EncodePem(wrapped).bytes).bytes == wrapped, "long der round trip");

    const auto several = "Subject: x\n" + Pem("EC PARAMETERS", "BgUrgQQAIg==\n") + "\n" + Pem("CERTIFICATE", body) + Pem("CERTIFICATE", "BQA=\n");
    const auto first = decode(several), second = decode(several, 1), third = decode(several, 2);
    Gives(first, "\x06\x05\x2b\x81\x04\x00\x22"sv, "first block");
    Gives(second, "\x30\x03\x02\x01\x05", "second block");
    Gives(third, "\x05\x00"sv, "third block");
    std::string labels;
    for (const auto& [name, value] : second.report)
        if (name == "label") labels += value + ";";
    Check(labels == "EC PARAMETERS;CERTIFICATE;CERTIFICATE;" && Entry(second.report, "block_count") == "3" && Entry(second.report, "selected_label") == "CERTIFICATE"
        && Entry(second.report, "text_bytes_dropped") == "10" && Entry(second.report, "blocks_dropped") == "2" && Entry(second.report, "lossy_output") == "true", "pem report");
    Rejects(decode(several, 3), "index_out_of_range", {}, "index past the blocks");
    Rejects(decode(several, 4096), "invalid_options", {}, "index past the maximum");
    Check(Entry(decode(Pem("A", body)).report, "lossy_output") == "<absent>", "a lone block is not lossy");

    Gives(decode("\xef\xbb\xbf\r\n-----BEGIN A-----  \r\nMAMC\r\n\r\n AQU=\r\n-----END A-----"), "\x30\x03\x02\x01\x05", "CRLF and blank lines");
    Gives(decode("-----BEGIN A-----\rMAMCAQU=\r-----END A-----\r"), "\x30\x03\x02\x01\x05", "CR line ends");
    const auto headed = decode(Pem("A", "Comment: one\n two\n\n" + body));
    Gives(headed, "\x30\x03\x02\x01\x05", "headers");
    Check(Entry(headed.report, "headers_dropped") == "2" && Entry(headed.report, "lossy_output") == "true", "header report");
    const auto encrypted = Pem("RSA PRIVATE KEY", "Proc-Type: 4,ENCRYPTED\nDEK-Info: AES-128-CBC,00\n\n" + body);
    Rejects(decode(encrypted), "encrypted_pem", 0, "encrypted block");
    Rejects(decode(encrypted, 0, false), "encrypted_pem", 0, "encrypted block to bin");
    Rejects(decode("x\n" + Pem("A", "dek-info: X\n\n" + body)), "encrypted_pem", 2, "DEK-Info alone");
    Gives(decode(encrypted + Pem("A", body), 1), "\x30\x03\x02\x01\x05", "block after an encrypted one");
    Rejects(decode(Pem("PRIVACY-ENHANCED MESSAGE", "Proc-Type: 4,MIC-ONLY\n\n" + body)), "unsupported_variant", 0, "privacy-enhanced message");
    Rejects(decode(Pem("PGP SIGNATURE", "Version: x\n\nMAMCAQU=\n=abcd\n")), "unsupported_variant", 0, "OpenPGP armor");
    Rejects(decode(Pem("A", "A: b\n" + body)), "malformed_header", 23, "headers without a blank line");
    Rejects(decode(Pem("A", "A: b\n")), "malformed_header", 23, "headers without a body");
    std::string many;
    for (std::uint32_t i = 0; i < b::maximumPemHeaders; ++i) many += "A: b\n";
    Check(bool(decode(Pem("A", many + "\n" + body))), "most headers rejected");
    Rejects(decode(Pem("A", many + "A: b\n\n" + body)), "header_limit", 18 + 5 * b::maximumPemHeaders, "too many headers");

    Rejects(decode("no block\n"), "no_pem_block", {}, "text without pem");
    Rejects(decode("-----BEGIN A----\n" + body), "malformed_boundary", 0, "short boundary");
    Rejects(decode("-----BEGIN \n" + body), "malformed_boundary", 0, "bare BEGIN");
    Rejects(decode("-----BEGIN A-----\n-----END \n"), "malformed_boundary", 18, "bare END");
    Rejects(decode("-----BEGIN -----\n" + body), "malformed_boundary", 0, "empty label");
    Rejects(decode(Pem(std::string(129, 'A'), body)), "malformed_boundary", 0, "long label");
    Check(bool(decode(Pem(std::string(128, 'A'), body))), "longest label rejected");
    Rejects(decode("-----END A-----\n"), "malformed_boundary", 0, "END alone");
    Rejects(decode("-----BEGIN A-----\n" + body + "-----END B-----\n"), "mismatched_end", 27, "mismatched END");
    Rejects(decode("-----BEGIN A-----\n" + body + "-----END A---\n"), "malformed_boundary", 27, "short END");
    Rejects(decode("-----BEGIN A-----\n" + body), "truncated", 27, "missing END");
    Rejects(decode("-----BEGIN A-----\n" + body + Pem("A", body)), "missing_end_line", 27, "nested BEGIN");
    Rejects(decode(Pem("A", body) + "-----BEGIN B-----\n"), "truncated", 61, "truncated later block");
    Rejects(decode(Pem("A", "")), "empty_payload", {}, "empty block");
    Rejects(decode(Pem("A", "MAMC\nAQ_=\n")), "invalid_character", 25, "url alphabet in pem");
    Rejects(decode(Pem("A", "MAMCAQU\n")), "truncated", 26, "unpadded pem");
    std::string blocks;
    for (std::uint32_t i = 0; i < b::maximumPemBlocks; ++i) blocks += Pem("A", body);
    Check(bool(decode(blocks, b::maximumPemBlocks - 1)), "most blocks rejected");
    Rejects(decode(blocks + Pem("A", body)), "block_limit", blocks.size(), "too many blocks");

    const auto notDer = Pem("OPENSSH PRIVATE KEY", "b3BlbnNzaA==\n");
    Check(decode(notDer).failure->code == "not_der", "non-DER block accepted");
    Gives(decode(notDer, 0, false), "openssh", "non-DER block to bin");

    const auto encode = [](std::string_view value) { return b::EncodePem(Raw(value)); };
    Check(Entry(encode("\x30\x80\x02\x01\x05\x24\x80\x04\x01x\0\0\0\0"sv).report, "der_length_form") == "indefinite", "indefinite length");
    Check(Entry(encode("\x05\x00\x05\x00"sv).report, "der_values") == "2", "two values");
    Check(Entry(encode("\x04\x81\x01x"sv).report, "der_length_form") == "definite_non_minimal", "non-minimal length");
    Check(Entry(encode("\x1f\x81\x01\x01x"sv).report, "der_length_form") == "definite", "high tag number");
    Rejects(encode("hello"), "truncated_der", 5, "text as der");
    Rejects(encode("\x30\x03\x02\x01"sv), "truncated_der", 4, "short der");
    Rejects(encode("\x30"sv), "truncated_der", 1, "der without length");
    Rejects(encode("\x30\x82\x01"sv), "truncated_der", 3, "der with half a length");
    Rejects(encode("\x1f\x81"sv), "truncated_der", 2, "der with half a tag");
    Rejects(encode("\x05\x00\x00\x00"sv), "invalid_der", 2, "der followed by zeros");
    Rejects(encode("\x04\x80"sv), "invalid_der", 1, "primitive indefinite");
    Rejects(encode("\x30\x80\x05\x00"sv), "truncated_der", 4, "unterminated indefinite");
    Rejects(encode("\x30\x80\x00\x01x"sv), "invalid_der", 2, "malformed end marker");
    Rejects(encode("\x30\x89\0\0\0\0\0\0\0\0\0"sv), "invalid_der", 1, "nine length bytes");
    Rejects(encode("\x30\x88\xff\xff\xff\xff\xff\xff\xff\xff"sv), "truncated_der", 10, "absurd length");
    Rejects(encode("\x1f\x81\x81\x81\x81\x81\x01\x00"sv), "invalid_der", 0, "huge tag number");
    std::string nested;
    for (std::uint32_t i = 0; i < b::maximumBerDepth; ++i) nested += "\x30\x80"sv;
    const std::string closing(2 * b::maximumBerDepth, '\0');
    Check(bool(encode(nested + closing)), "deepest nesting rejected");
    Rejects(encode(nested + std::string("\x30\x80\0\0"sv) + closing), "nesting_limit", nested.size(), "too deep nesting");
    for (const auto& label : {std::string(), std::string("A\nB"), std::string(" A"), std::string("A-"), std::string("A  B"), std::string("PGP MESSAGE"), std::string(65, 'A')})
        Check(b::EncodePem(der, label).failure->code == "invalid_options", "pem label accepted: " + label);
    Check(bool(b::EncodePem(der, std::string(64, 'A'))), "longest writable label rejected");
}

void Sniffers() {
    const auto pem = Pem("A", "MAMCAQU=\n");
    Check(b::SniffPem(Raw(pem)) && b::SniffPem(Raw("Bag Attributes\n" + pem)), "pem not recognised");
    Check(!b::SniffPem(Raw("see -----BEGIN A-----\n")) && !b::SniffPem(Raw(Pem("PGP MESSAGE", "x\n"))) && !b::SniffPem(Raw("-----BEGIN A\n")), "pem over-recognised");
    Check(b::SniffUue(Raw("begin 644 a\n#86)C\n`\nend\n")) && b::SniffUue(Raw("begin-base64 644 a\nAAAA\n====\n")), "uue not recognised");
    Check(!b::SniffUue(Raw("begin 644 friends\nhello there\n")) && !b::SniffUue(Raw("begin 644 a\n")) && !b::SniffUue(Raw("begin 644 a\n\n")), "uue over-recognised");
    Check(b::SniffAscii85(Raw("<~87cURDZ~>\n")) && !b::SniffAscii85(Raw("<~87c")) && !b::SniffAscii85(Raw("<html>")) && !b::SniffAscii85(Raw("<~v~>")), "ascii85 recognition");
    Check(b::SniffDer(Raw("\x30\x09\x02\x01\x01\x04\x02Hi\x05\x00"sv)) && !b::SniffDer(Raw("\x30\x09\x02\x01\x01\x04\x02Hi\x05\x00\x00"sv))
        && !b::SniffDer(Raw("\x30\x09\x02\x01\x01\x04\x02Hi\x05\x01"sv)) && !b::SniffDer(Raw("01234567")), "der recognition");
    for (const auto text : {""sv, "\x01\x02\x03 no signature"sv, "0"sv, "<~"sv, "\n"sv})
        Check(!b::SniffPem(Raw(text)) && !b::SniffUue(Raw(text)) && !b::SniffAscii85(Raw(text)) && !b::SniffDer(Raw(text)), "unrelated bytes recognised");
}

void Registered() {
    registry::Registry formats;
    arken_fmt_binenc_register(formats);
    struct Expected { std::string_view id, extension, media; };
    for (const auto& [id, extension, media] : {Expected{"bin", "dat", "application/octet-stream"}, {"base64", "base64", "text/plain"}, {"hex", "hex", "text/plain"},
             {"base32", "b32", "text/plain"}, {"ascii85", "a85", "text/plain"}, {"uue", "uu", "text/x-uuencode"},
             {"pem", "pem", "application/x-pem-file"}, {"der", "der", "application/octet-stream"}}) {
        const auto* info = formats.format(id);
        Check(info && formats.formatForFileName("X." + std::string(extension)) == info && info->mediaType == media && info->family == "encoding", "format " + std::string(id));
        bool sampled = false;
        for (const auto& sample : formats.samples()) sampled = sampled || sample.format == id;
        Check(sampled, "no sample of " + std::string(id));
    }
    Check(!formats.format("bin")->sniff, "arbitrary bytes have a sniffer");
    for (const auto& sample : formats.samples()) {
        const auto label = sample.format + "/" + sample.name;
        const auto& info = *formats.format(sample.format);
        Check(!info.sniff || info.sniff(sample.bytes), label + " is not matched by its own sniffer");
        for (const auto& target : formats.formats()) {
            if (!formats.canConvert(sample.format, target.id)) continue;
            const auto there = formats.convert(sample.format, target.id, sample.bytes);
            Check(bool(there) && there.route == "transcode" && there.mediaType == target.mediaType, label + " to " + target.id + ": " + (there.failure ? there.failure->message : ""));
            if (!formats.canConvert(target.id, sample.format)) continue;
            const auto back = formats.convert(target.id, sample.format, there.bytes);
            Check(bool(back), label + " does not come back from " + target.id);
            const auto again = formats.convert(sample.format, target.id, back.bytes);
            Check(bool(again) && again.bytes == there.bytes, label + " changes through " + target.id);
        }
    }
    // Every option, through the registry.
    const auto run = [&](std::string_view from, std::string_view to, std::string_view source, std::initializer_list<std::pair<const char*, const char*>> values) {
        registry::Options options;
        for (const auto& [name, value] : values) options.set(name, value);
        auto result = formats.convert(from, to, Raw(source), options);
        return result ? Text(result.bytes) : "!" + result.failure->code;
    };
    Check(run("bin", "base64", "\xfb\xff", {{"url_safe", "true"}, {"padding", "false"}, {"wrap", "0"}}) == "-_8", "base64 options");
    Check(run("bin", "base64", "\xfb\xff", {}) == "+/8=\n", "base64 defaults");
    Check(run("bin", "hex", "\xfb\xff", {{"uppercase", "true"}, {"wrap", "2"}}) == "FB\nFF\n", "hex options");
    Check(run("bin", "base32", "f", {{"hex_alphabet", "true"}, {"padding", "false"}, {"wrap", "1"}}) == "C\nO\n", "base32 options");
    Check(run("base32", "bin", "CO", {{"hex_alphabet", "true"}}) == "f", "base32hex reading");
    Check(run("bin", "ascii85", "Hello", {{"raw", "true"}, {"wrap", "0"}}) == "87cURDZ" && run("ascii85", "bin", "87cURDZ", {{"raw", "true"}}) == "Hello", "ascii85 options");
    Check(run("bin", "uue", "abc", {{"mode", "0600"}, {"name", "n"}}) == "begin 0600 n\n#86)C\n`\nend\n", "uue options");
    Check(run("uue", "bin", "begin 644 a\n#\n`\nend\n", {{"restore_stripped_spaces", "true"}}) == "\0\0\0"sv, "uue restoring");
    Check(run("pem", "der", Pem("A", "BQA=\n") + Pem("B", "BQA=\n"), {{"index", "1"}}) == "\x05\0"sv, "pem index");
    Check(run("pem", "bin", Pem("A", "BQA=\n") + Pem("B", "eA==\n"), {{"index", "1"}}) == "x", "pem to bin index");
    Check(run("der", "pem", "\x05\0"sv, {{"label", "X"}}) == Pem("X", "BQA=\n"), "pem label");
    for (const auto& [from, to, name, value] : {std::array<const char*, 4>{"bin", "base64", "wrap", "-1"}, {"bin", "base64", "url_safe", "yes"}, {"bin", "hex", "wrap", "3"},
             {"bin", "hex", "wrap", "65537"}, {"bin", "base32", "padding", "1"}, {"bin", "ascii85", "wrap", "1"}, {"base32", "bin", "hex_alphabet", ""}, {"ascii85", "bin", "raw", "x"},
             {"uue", "bin", "restore_stripped_spaces", "x"}, {"pem", "der", "index", "4096"}, {"pem", "bin", "index", "x"}, {"der", "pem", "label", "A\nB"},
             {"bin", "uue", "mode", "9"}, {"bin", "uue", "name", ""}, {"base64", "bin", "wrap", "0"}, {"bin", "hex", "quality", "5"}})
        Check(run(from, to, "x", {{name, value}}) == "!invalid_options", std::string("bad option accepted: ") + from + " " + to + " " + name);
    registry::Limits limits;
    limits.maximumOutputBytes = 7;
    Check(formats.convert("bin", "hex", Raw("abcd"), {}, limits).failure->code == "output_limit", "registry output limit ignored");
}

void Hostile() {
    // Every prefix and thousands of mutations of every encoding: a typed failure or a valid
    // result, twice the same, and never output beyond the limit.
    registry::Registry formats;
    arken_fmt_binenc_register(formats);
    const auto payload = Random(150, 99);
    auto der = Raw("\x30\x81\x99\x04\x81\x96"sv);
    der.insert(der.end(), payload.begin(), payload.end());
    std::vector<std::pair<std::string, std::vector<std::byte>>> sources;
    for (const char* to : {"base64", "hex", "base32", "ascii85", "uue"}) sources.emplace_back(to, formats.convert("bin", to, payload).bytes);
    auto pem = b::EncodePem(der).bytes;
    const auto text = Raw("text\n" + Pem("A", "K: v\n\nBQA=\n"));
    pem.insert(pem.end(), text.begin(), text.end());
    sources.emplace_back("pem", pem);
    sources.emplace_back("der", der);
    sources.emplace_back("der", Raw("\x30\x80\x24\x80\x04\x01x\0\0\x05\0\0\0"sv));
    for (const auto& sample : formats.samples())
        if (sample.format != "bin") sources.emplace_back(sample.format, sample.bytes);
    std::uint32_t seed = 20240607;
    std::size_t accepted = 0, rejected = 0;
    const auto attempt = [&](const std::string& format, const std::vector<std::byte>& bytes) {
        bool any = false;
        for (const auto& target : formats.formats()) {
            if (!formats.canConvert(format, target.id)) continue;
            for (const bool alternate : {false, true}) {
                registry::Options options;
                if (alternate && format == "uue") options.set("restore_stripped_spaces", "true");
                else if (alternate && format == "ascii85") options.set("raw", "true");
                else if (alternate && format == "base32") options.set("hex_alphabet", "true");
                else if (alternate && format == "pem") options.set("index", "1");
                else if (alternate) continue;
                registry::Limits limits;
                limits.maximumOutputBytes = 4096;
                const auto result = formats.convert(format, target.id, bytes, options, limits);
                const auto again = formats.convert(format, target.id, bytes, options, limits);
                Check(bool(result) ? result.bytes == again.bytes && !result.bytes.empty() && result.bytes.size() <= 4096
                    : !result.failure->code.empty() && !result.failure->message.empty() && result.failure->code == again.failure->code
                        && result.failure->code != "internal_failure" && result.bytes.empty(), format + " mutation misbehaves");
                any = any || result;
                ++(result ? accepted : rejected);
            }
            const auto* info = formats.format(format);
            if (info->sniff) (void)info->sniff(bytes);
        }
        return any;
    };
    for (const auto& [format, bytes] : sources) {
        for (std::size_t cut = 0; cut < bytes.size(); ++cut) attempt(format, {bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(cut)});
        for (int round = 0; round < 3000; ++round) {
            auto mutant = bytes;
            for (std::uint32_t edits = 1 + Next(seed) % 4; edits > 0 && !mutant.empty(); --edits) {
                const auto at = Next(seed) % mutant.size();
                const auto position = mutant.begin() + static_cast<std::ptrdiff_t>(at);
                constexpr std::string_view Likely = "\n\r =-:~z<>`0xA/_\0\x80\xff"sv;
                switch (Next(seed) % 5) {
                case 0: mutant[at] = static_cast<std::byte>(Next(seed) & 0xff); break;
                case 1: mutant[at] = static_cast<std::byte>(Likely[Next(seed) % Likely.size()]); break;
                case 2: mutant.insert(position, static_cast<std::byte>(Likely[Next(seed) % Likely.size()])); break;
                case 3: mutant.erase(position, position + static_cast<std::ptrdiff_t>(std::min<std::size_t>(1 + Next(seed) % 8, mutant.size() - at))); break;
                default: mutant[at] ^= static_cast<std::byte>(1u << (Next(seed) % 8)); break;
                }
            }
            attempt(format, mutant);
        }
    }
    // Encodings whose end is marked never accept a proper prefix (whitespace aside).
    for (const auto& [format, bytes] : sources) {
        if (format != "uue" && format != "pem" && format != "ascii85" && format != "der") continue;
        for (std::size_t cut = 0; cut + 1 < bytes.size(); ++cut) {
            const std::string prefix = Text({bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(cut)});
            const auto result = formats.convert(format, format == "der" ? "pem" : "bin", Raw(prefix));
            if (format == "pem" && prefix.find("-----END CERTIFICATE-----") != std::string::npos) continue; // a complete first block
            Check(!result, format + " prefix of " + std::to_string(cut) + " bytes accepted");
        }
    }
    std::printf("mutations and prefixes: %zu accepted, %zu rejected\n", accepted, rejected);
}
} // namespace
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) {
            std::printf("%s\n", std::string(b::revision).c_str());
            return 0;
        }
    try {
        Vectors();
        RoundTrips();
        RadixDecoding();
        Ascii85Decoding();
        UueDecoding();
        PemDecoding();
        Sniffers();
        Registered();
        Hostile();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("Binary-to-text encoding checks passed: %u\n", checks);
    return 0;
}
