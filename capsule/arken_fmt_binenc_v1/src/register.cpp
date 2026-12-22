#include "arken_fmt_binenc_v1/binenc.hpp"

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace binenc = arken::fmt::binenc;
using registry::OptionSpec;
using registry::Options;

binenc::Limits Bounded(const registry::Limits& limits) { return {limits.maximumSourceBytes, limits.maximumOutputBytes}; }
registry::Encoded Convert(binenc::Result result) {
    registry::Encoded converted;
    if (result.failure) return registry::EncodeFailure(std::move(result.failure->code), std::move(result.failure->message));
    converted.bytes = std::move(result.bytes);
    converted.report = std::move(result.report);
    return converted;
}
registry::Encoded Malformed() { return registry::EncodeFailure("invalid_options", "An option value is malformed or out of range."); }
bool Wrap(const Options& options, std::uint32_t& wrap) {
    std::int64_t value = wrap;
    if (!options.integer("wrap", 0, binenc::maximumWrap, value)) return false;
    wrap = static_cast<std::uint32_t>(value);
    return true;
}
std::string Text(const Options& options, std::string_view name, std::string fallback) {
    const auto value = options.text(name);
    return value ? std::string(*value) : std::move(fallback);
}

void Format(registry::Registry& target, std::string id, std::string name, std::vector<std::string> extensions, std::string mediaType,
            bool (*sniff)(binenc::Bytes) noexcept = nullptr) {
    registry::FormatInfo info;
    info.id = std::move(id);
    info.name = std::move(name);
    info.family = "encoding";
    info.extensions = std::move(extensions);
    info.mediaType = std::move(mediaType);
    if (sniff) info.sniff = sniff;
    target.addFormat(std::move(info));
}
using Run = registry::Encoded (*)(registry::Bytes, const Options&, const binenc::Limits&);
void Step(registry::Registry& target, std::string from, std::string to, std::vector<OptionSpec> options, std::string notes, Run run) {
    registry::Transcoder transcoder;
    transcoder.from = std::move(from);
    transcoder.to = std::move(to);
    transcoder.options = std::move(options);
    transcoder.notes = std::move(notes);
    transcoder.run = [run](registry::Bytes source, const Options& values, const registry::Limits& limits) { return run(source, values, Bounded(limits)); };
    target.addTranscoder(std::move(transcoder));
}
void Sample(registry::Registry& target, std::string format, std::string name, std::string_view text) {
    registry::Sample sample;
    sample.format = std::move(format);
    sample.name = std::move(name);
    for (const char c : text) sample.bytes.push_back(static_cast<std::byte>(c));
    target.addSample(std::move(sample));
}
OptionSpec WrapSpec(std::string fallback, std::string extra = {}) {
    return {"wrap", "integer:0..65536", std::move(fallback), "Characters per line; 0 writes a single line without a final newline." + extra};
}
const std::string Strict = " Any other byte is rejected with its offset.";
} // namespace

void arken_fmt_binenc_register(registry::Registry& target) {
    const std::string text = "text/plain", binary = "application/octet-stream";
    Format(target, "bin", "Binary data", {"bin", "dat"}, binary);
    Format(target, "base64", "Base64", {"b64", "base64"}, text);
    Format(target, "hex", "Hexadecimal text", {"hex"}, text);
    Format(target, "base32", "Base32", {"b32"}, text);
    Format(target, "ascii85", "Ascii85", {"a85"}, text, binenc::SniffAscii85);
    Format(target, "uue", "uuencoded file", {"uu", "uue"}, "text/x-uuencode", binenc::SniffUue);
    Format(target, "pem", "PEM", {"pem"}, "application/x-pem-file", binenc::SniffPem);
    Format(target, "der", "DER (ASN.1)", {"der"}, binary, binenc::SniffDer);

    Step(target, "bin", "base64",
        {{"url_safe", "boolean", "false", "Use the URL and file name safe alphabet (- and _)."}, WrapSpec("76"),
         {"padding", "boolean", "true", "Write the final = characters."}},
        "RFC 4648 Base64.", [](registry::Bytes source, const Options& values, const binenc::Limits& limits) {
            binenc::Base64Options options;
            if (!values.boolean("url_safe", options.urlSafe) || !values.boolean("padding", options.padding) || !Wrap(values, options.wrap)) return Malformed();
            return Convert(binenc::EncodeBase64(source, options, limits));
        });
    Step(target, "base64", "bin", {},
        "RFC 4648 Base64 in either alphabet, whitespace ignored, padding complete or absent. Data after the padding and nonzero leftover bits are rejected." + Strict,
        [](registry::Bytes source, const Options&, const binenc::Limits& limits) { return Convert(binenc::DecodeBase64(source, limits)); });
    Step(target, "bin", "hex", {{"uppercase", "boolean", "false", "Write A-F instead of a-f."}, WrapSpec("64", " Must be even.")},
        "Two hex digits per byte.", [](registry::Bytes source, const Options& values, const binenc::Limits& limits) {
            binenc::HexOptions options;
            if (!values.boolean("uppercase", options.uppercase) || !Wrap(values, options.wrap)) return Malformed();
            return Convert(binenc::EncodeHex(source, options, limits));
        });
    Step(target, "hex", "bin", {},
        "Digit pairs in either case, with whitespace, 0x prefixes and single ':' or '-' separators between bytes. Intel HEX records, dumps with addresses (xxd, od -Ax, tcpdump, openssl) and groups with an odd digit count are rejected." + Strict,
        [](registry::Bytes source, const Options&, const binenc::Limits& limits) { return Convert(binenc::DecodeHex(source, limits)); });
    const OptionSpec hexAlphabet{"hex_alphabet", "boolean", "false", "Use the extended hex alphabet (0-9, A-V) instead of A-Z, 2-7."};
    Step(target, "bin", "base32", {hexAlphabet, WrapSpec("76"), {"padding", "boolean", "true", "Write the final = characters."}},
        "RFC 4648 Base32, uppercase.", [](registry::Bytes source, const Options& values, const binenc::Limits& limits) {
            binenc::Base32Options options;
            if (!values.boolean("hex_alphabet", options.hexAlphabet) || !values.boolean("padding", options.padding) || !Wrap(values, options.wrap)) return Malformed();
            return Convert(binenc::EncodeBase32(source, options, limits));
        });
    Step(target, "base32", "bin", {hexAlphabet},
        "RFC 4648 Base32 in either case, whitespace ignored, padding complete or absent. Data after the padding and nonzero leftover bits are rejected." + Strict,
        [](registry::Bytes source, const Options& values, const binenc::Limits& limits) {
            bool hex = false;
            if (!values.boolean("hex_alphabet", hex)) return Malformed();
            return Convert(binenc::DecodeBase32(source, hex, limits));
        });
    Step(target, "bin", "ascii85", {{"raw", "boolean", "false", "Leave out the <~ and ~> frame."}, WrapSpec("76", " Framed output needs at least 2.")},
        "Adobe Ascii85 with the z shortcut.", [](registry::Bytes source, const Options& values, const binenc::Limits& limits) {
            binenc::Ascii85Options options;
            if (!values.boolean("raw", options.raw) || !Wrap(values, options.wrap)) return Malformed();
            return Convert(binenc::EncodeAscii85(source, options, limits));
        });
    Step(target, "ascii85", "bin", {{"raw", "boolean", "false", "The source has no <~ and ~> frame."}},
        "Adobe Ascii85 with the z shortcut, whitespace ignored; the leading <~ may be missing (PDF streams), the closing ~> may not unless raw=true. Groups above four bytes and data after ~> are rejected; the btoa and Z85 variants are not read." + Strict,
        [](registry::Bytes source, const Options& values, const binenc::Limits& limits) {
            bool raw = false;
            if (!values.boolean("raw", raw)) return Malformed();
            return Convert(binenc::DecodeAscii85(source, raw, limits));
        });
    Step(target, "bin", "uue",
        {{"mode", "text", "644", "Octal file mode of the begin line, three or four digits."}, {"name", "text", "data.bin", "File name of the begin line."}},
        "Classic uuencode, 45 bytes per line, ` for zero.", [](registry::Bytes source, const Options& values, const binenc::Limits& limits) {
            binenc::UueOptions options;
            options.mode = Text(values, "mode", options.mode);
            options.name = Text(values, "name", options.name);
            return Convert(binenc::EncodeUue(source, options, limits));
        });
    Step(target, "uue", "bin",
        {{"restore_stripped_spaces", "boolean", "false", "Complete lines that lost their trailing spaces in transit instead of rejecting them."}},
        "The first file of a uuencode or begin-base64 text. Text around it and further files are dropped and counted; a missing end line, a line shorter or longer than its length character and invalid characters are rejected.",
        [](registry::Bytes source, const Options& values, const binenc::Limits& limits) {
            bool restore = false;
            if (!values.boolean("restore_stripped_spaces", restore)) return Malformed();
            return Convert(binenc::DecodeUue(source, restore, limits));
        });
    const OptionSpec index{"index", "integer:0..4095", "0", "Zero-based PEM block to decode; the report lists every label."};
    const std::string pemNotes = "One block of a PEM file with up to 4096 blocks; text outside the blocks, other blocks and headers are dropped and counted. Blocks encrypted with Proc-Type/DEK-Info headers, other RFC 1421 messages, OpenPGP armor and malformed or mismatched boundary lines are rejected. ";
    Step(target, "pem", "der", {index}, pemNotes + "The block must hold complete BER/DER values. An ENCRYPTED PRIVATE KEY block is ordinary DER and stays encrypted.",
        [](registry::Bytes source, const Options& values, const binenc::Limits& limits) {
            std::int64_t selected = 0;
            if (!values.integer("index", 0, binenc::maximumPemBlocks - 1, selected)) return Malformed();
            return Convert(binenc::DecodePem(source, static_cast<std::uint32_t>(selected), true, limits));
        });
    Step(target, "pem", "bin", {index}, pemNotes + "The content is not examined, so blocks that are not DER (OPENSSH PRIVATE KEY) can be read.",
        [](registry::Bytes source, const Options& values, const binenc::Limits& limits) {
            std::int64_t selected = 0;
            if (!values.integer("index", 0, binenc::maximumPemBlocks - 1, selected)) return Malformed();
            return Convert(binenc::DecodePem(source, static_cast<std::uint32_t>(selected), false, limits));
        });
    Step(target, "der", "pem", {{"label", "text", "CERTIFICATE", "Label of the BEGIN and END lines; it is not checked against the content."}},
        "One PEM block at 64 columns. The source must be complete BER/DER values (definite or indefinite length).",
        [](registry::Bytes source, const Options& values, const binenc::Limits& limits) {
            return Convert(binenc::EncodePem(source, Text(values, "label", "CERTIFICATE"), limits));
        });

    using namespace std::string_view_literals;
    Sample(target, "bin", "every-width", "\x00\x00\x00\x00Hello, world\xff\xfe\xfd\xfb\xef\xbe\x00"sv);
    Sample(target, "base64", "wrapped", "SGVs\nbG8=\n");
    Sample(target, "base64", "url-safe-unpadded", "-_-_AQ");
    Sample(target, "hex", "pairs", "48656c6c6f\n");
    Sample(target, "hex", "separated", "0x48 0x65 6C:6C-6F");
    Sample(target, "base32", "padded", "JBSWY3DP\nEE======\n");
    Sample(target, "ascii85", "adobe", "<~z87cURDZ~>\n");
    Sample(target, "uue", "classic", "begin 644 hello.txt\n%2&5L;&\\`\n`\nend\n");
    Sample(target, "uue", "base64", "begin-base64 644 hello.txt\nSGVsbG8=\n====\n");
    // SEQUENCE { INTEGER 1, OCTET STRING "Hi", NULL }
    Sample(target, "pem", "sequence", "A tiny ASN.1 value\n-----BEGIN CERTIFICATE-----\nMAkCAQEEAkhpBQA=\n-----END CERTIFICATE-----\n");
    Sample(target, "der", "sequence", "\x30\x09\x02\x01\x01\x04\x02Hi\x05\x00"sv);
}
