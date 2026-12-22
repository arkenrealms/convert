#include "arken_fmt_textenc_v1/textenc.hpp"
#include <algorithm>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace textenc = arken::fmt::textenc;
using textenc::Encoding;
using textenc::Error;

registry::Encoded Fail(Error error, const std::string& detail = {}) {
    auto message = std::string(textenc::ErrorMessage(error));
    if (!detail.empty()) message += " " + detail;
    return registry::EncodeFailure(std::string(textenc::ErrorCode(error)), std::move(message));
}
std::string Join(const std::vector<Encoding>& list) {
    std::string text;
    for (const auto encoding : list) text += (text.empty() ? "" : ", ") + std::string(textenc::Name(encoding));
    return text;
}
std::string CodePoint(char32_t c) {
    static constexpr char digits[] = "0123456789ABCDEF";
    std::string text = "U+";
    for (int shift = c > 0xffff ? 20 : 12; shift >= 0; shift -= 4) text.push_back(digits[(c >> shift) & 15]);
    return text;
}
std::string Key(std::string_view name) { // separators as in FindEncoding
    std::string key;
    for (char c : name)
        if (c != '-' && c != '_' && c != ' ' && c != '.' && c != ':') key.push_back(c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c);
    return key;
}
// "utf-16", "utf16", "UTF_32", ...: the byte order is not stated.
int UnstatedOrder(std::string_view name) {
    const auto key = Key(name);
    return key == "utf16" ? 16 : key == "utf32" ? 32 : 0;
}

registry::Encoded Convert(registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
    bool lossy = false, bom = false;
    std::string newline = "keep";
    if (!options.boolean("lossy", lossy)) return registry::EncodeFailure("invalid_options", "Option 'lossy' must be true or false.");
    if (!options.boolean("bom", bom)) return registry::EncodeFailure("invalid_options", "Option 'bom' must be true or false.");
    if (!options.choice("newline", {"keep", "lf", "crlf"}, newline))
        return registry::EncodeFailure("invalid_options", "Option 'newline' must be keep, lf or crlf.");
    const auto wantedTarget = options.text("target_encoding").value_or("utf-8");
    const auto wantedSource = options.text("source_encoding").value_or("auto");
    const auto unknown = [](const char* option) {
        return registry::EncodeFailure("unknown_encoding", std::string("Option '") + option
            + "' does not name a supported encoding; use a name such as utf-8, utf-16le, windows-1252, iso-8859-2, koi8-r, shift_jis, euc-jp, gb18030, big5 or euc-kr.");
    };
    Encoding target = Encoding::utf_8, from = Encoding::utf_8;
    const int targetOrder = UnstatedOrder(wantedTarget);
    if (targetOrder) {
        target = targetOrder == 16 ? Encoding::utf_16le : Encoding::utf_32le;
        if (!options.has("bom")) bom = true;
    } else if (!textenc::FindEncoding(wantedTarget, target)) return unknown("target_encoding");
    else if (Key(wantedTarget) == "utf8sig" && !options.has("bom")) bom = true; // the name means UTF-8 with a mark

    registry::Report report;
    const auto note = [&](std::string name, std::string value) { report.emplace_back(std::move(name), std::move(value)); };
    textenc::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    const int sourceOrder = UnstatedOrder(wantedSource);
    if (wantedSource == "auto" || sourceOrder) {
        const auto detected = textenc::Detect(source, bounded);
        const bool family = !sourceOrder || (sourceOrder == 16 && (detected.encoding == Encoding::utf_16le || detected.encoding == Encoding::utf_16be))
            || (sourceOrder == 32 && (detected.encoding == Encoding::utf_32le || detected.encoding == Encoding::utf_32be));
        if (sourceOrder && detected.error != Error::source_limit && detected.error != Error::empty_source && (!detected || !family))
            return Fail(Error::ambiguous_encoding, "No byte order was recognised; set the source_encoding option to "
                + std::string(sourceOrder == 16 ? "utf-16le or utf-16be." : "utf-32le or utf-32be."));
        if (!detected) {
            if (detected.error == Error::ambiguous_encoding) {
                std::vector<Encoding> list{detected.encoding};
                for (const auto& other : detected.alternatives) list.push_back(other.encoding);
                return Fail(detected.error, "Set the source_encoding option; the closest candidates are " + Join(list) + ".");
            }
            if (detected.error == Error::unrecognized_encoding || detected.error == Error::binary_data)
                return Fail(detected.error, "If it is text, set the source_encoding option.");
            return Fail(detected.error);
        }
        from = detected.encoding;
        note("source_encoding", std::string(textenc::Name(from)));
        note("detection_confidence", std::to_string(detected.confidence));
        note("detection_method", std::string(detected.method));
        if (!detected.language.empty()) note("detection_language", std::string(detected.language));
        if (!detected.alternatives.empty()) note("closest_other_encoding", std::string(textenc::Name(detected.alternatives.front().encoding)));
        if (!detected.equivalent.empty()) note("equivalent_encodings", Join(detected.equivalent));
    } else {
        if (!textenc::FindEncoding(wantedSource, from)) return unknown("source_encoding");
        note("source_encoding", std::string(textenc::Name(from)));
    }
    if (bom && textenc::ByteOrderMark(target).empty()) return Fail(Error::bom_unsupported);

    bounded.maximumOutputBytes = limits.maximumModelBytes;
    textenc::DecodeOptions decoding;
    decoding.lossy = lossy;
    auto decoded = textenc::Decode(source, from, decoding, bounded);
    if (!decoded) {
        if (decoded.error == Error::invalid_sequence)
            return Fail(decoded.error, "Reading it as " + std::string(textenc::Name(from)) + " fails at byte " + std::to_string(decoded.offset)
                + "; set another source_encoding, or lossy=true to replace invalid sequences.");
        return Fail(decoded.error);
    }
    if (decoded.text.empty()) return Fail(Error::empty_source);
    bounded.maximumSourceBytes = decoded.text.size();
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    textenc::EncodeOptions encoding;
    encoding.lossy = lossy;
    encoding.bom = bom;
    encoding.newline = newline == "lf" ? textenc::Newline::lf : newline == "crlf" ? textenc::Newline::crlf : textenc::Newline::keep;
    auto encoded = textenc::Encode(decoded.text, target, encoding, bounded);
    if (!encoded) {
        if (encoded.error == Error::unmappable_character)
            return Fail(encoded.error, "Character " + std::to_string(encoded.offset + 1) + " (" + CodePoint(encoded.character) + ") does not exist in "
                + std::string(textenc::Name(target)) + "; choose another target_encoding, or lossy=true to replace such characters.");
        return Fail(encoded.error);
    }
    note("target_encoding", std::string(textenc::Name(target)));
    note("characters", std::to_string(decoded.characters));
    note("source_bom_removed", decoded.bomBytes ? "true" : "false");
    note("bom_written", bom ? "true" : "false");
    note("invalid_sequences_replaced", std::to_string(decoded.replaced));
    note("unmappable_characters_replaced", std::to_string(encoded.replaced));
    if (encoded.bestFit) note("look_alike_characters", std::to_string(encoded.bestFit));
    if (encoded.decomposed) note("letters_decomposed", std::to_string(encoded.decomposed));
    if (encoding.newline != textenc::Newline::keep) note("newlines_changed", std::to_string(encoded.newlinesChanged));
    registry::Encoded result;
    result.bytes = std::move(encoded.bytes);
    result.report = std::move(report);
    return result;
}
} // namespace

void arken_fmt_textenc_register(registry::Registry& target) {
    registry::Transcoder transcoder;
    transcoder.from = transcoder.to = "txt";
    transcoder.options = {
        {"source_encoding", "text", "auto", "auto detects it; otherwise a name such as windows-1252, shift_jis or utf-16le."},
        {"target_encoding", "text", "utf-8", "Encoding of the output; utf-16 and utf-32 mean little-endian with a byte order mark."},
        {"bom", "boolean", "false", "Write a byte order mark (Unicode encodings and gb18030; default true for utf-16, utf-32 and utf-8-sig)."},
        {"newline", "choice:keep|lf|crlf", "keep", "Line ending conversion of CRLF, CR and LF."},
        {"lossy", "boolean", "false", "Replace invalid source sequences and characters the target lacks, and count them."}};
    transcoder.notes = "Reads and writes UTF-8, UTF-16, UTF-32, ISO-8859-1..16, Windows-874/1250..1258, KOI8-R/U, Mac, IBM (DOS and EBCDIC), "
        "Shift_JIS, EUC-JP, ISO-2022-JP, GB2312, GBK, GB18030, Big5, EUC-KR and Windows-949. Detection that is not clear, invalid source "
        "bytes and characters the target lacks are failures. UTF-7, HZ, Johab, Big5-HKSCS, ISO-2022-KR and ISO-2022-CN are not supported.";
    transcoder.run = Convert;
    target.addTranscoder(std::move(transcoder));

    const auto sample = [&](const char* name, std::string_view bytes) {
        registry::Sample entry;
        entry.format = "txt";
        entry.name = name;
        const auto view = std::as_bytes(std::span(bytes.data(), bytes.size()));
        entry.bytes.assign(view.begin(), view.end());
        target.addSample(std::move(entry));
    };
    using namespace std::string_view_literals;
    sample("textenc-windows-1252", "Les \xe9l\xe8ves fran\xe7" "ais ont \xe9t\xe9 re\xe7us \xe0 l\x92\xe9" "cole apr\xe8s No\xebl.\r\n"sv);
    sample("textenc-shift-jis", "\x93\xfa\x96\x7b\x8c\xea\x82\xcc\x83\x65\x83\x4c\x83\x58\x83\x67\x82\xc5\x82\xb7\x81\x42\n"sv);
    sample("textenc-utf-16le-bom", "\xff\xfeT\0e\0x\0t\0 \0\xac\x20\n\0"sv);
}
