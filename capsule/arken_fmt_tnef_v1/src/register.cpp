#include "sample_builder.hpp"

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace tnef = arken::fmt::tnef;
tnef::Limits Bounded(const registry::Limits& limits) {
    tnef::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumModelBytes = limits.maximumModelBytes;
    bounded.maximumItems = limits.maximumItems;
    return bounded;
}
bool Read(const registry::Options& source, tnef::Options& target) {
    return source.boolean("lossy", target.lossy) && source.boolean("verify_checksums", target.verifyChecksums)
        && source.boolean("expand_embedded", target.expandEmbedded);
}
template <class R> registry::Decoded Finish(R result, std::string_view kind) {
    if (!result) return registry::DecodeFailure(std::move(result.failure->code), std::move(result.failure->message));
    registry::Decoded decoded;
    decoded.report = std::move(result.report);
    decoded.model = registry::MakeModel(kind, std::move(result.value));
    return decoded;
}
registry::Decoded InvalidOptions() {
    return registry::DecodeFailure("invalid_options", "The options lossy, verify_checksums and expand_embedded are true or false.");
}
const registry::OptionSpec lossy{"lossy", "boolean", "false",
    "Replace text that cannot be decoded (unsupported code page or invalid bytes) with U+FFFD instead of rejecting the message."};
const registry::OptionSpec verifyChecksums{"verify_checksums", "boolean", "true",
    "false reads a message whose attribute checksums are wrong or cut off and reports how many."};
const registry::OptionSpec expandEmbedded{"expand_embedded", "boolean", "false",
    "true opens embedded messages (up to 8 levels) into directories instead of keeping each as a .tnef file."};

void AddSamples(registry::Registry& target) {
    using namespace tnef::build;
    // The compressed-RTF example of MS-OXRTFCP 3.1: {\rtf1\ansi\ansicpg1252\pard hello world}
    constexpr unsigned char rtf[] = {0x2d, 0, 0, 0, 0x2b, 0, 0, 0, 0x4c, 0x5a, 0x46, 0x75, 0xf1, 0xc5, 0xc7, 0xa7, 0x03, 0x00,
        0x0a, 0x00, 0x72, 0x63, 0x70, 0x67, 0x31, 0x32, 0x35, 0x42, 0x32, 0x0a, 0xf3, 0x20, 0x68, 0x65, 0x6c, 0x09, 0x00, 0x20,
        0x62, 0x77, 0x05, 0xb0, 0x6c, 0x64, 0x7d, 0x0a, 0x80, 0x0f, 0xa0};
    Buffer compressed;
    for (const auto byte : rtf) compressed.push_back(std::byte{byte});
    const auto embedded = Stream().subject("Inner").attachment().title("inner.txt").data("inside\n").bytes();
    Buffer object;
    for (const unsigned char byte : {7, 3, 2, 0, 0, 0, 0, 0, 0xc0, 0, 0, 0, 0, 0, 0, 0x46}) object.push_back(std::byte{byte});
    object.insert(object.end(), embedded.begin(), embedded.end());

    registry::Sample message;
    message.format = "tnef";
    message.name = "message-with-attachments";
    message.bytes = Stream().subject("Family photos")
        .properties(Properties().variable(0x1f, 0x0037, Wide(u"Family photos \u2013 June"))
            .variable(0x1e, 0x1000, Text("Hello,\r\n\r\nThe photos are attached.\r\n"))
            .variable(0x102, 0x1009, compressed))
        .attachment().title("GRANDM~1.TXT").data("Hello from Grandma\n")
        .attachmentProperties(Properties().variable(0x1e, 0x3707, Text("Grandma's note.txt")).variable(0x1e, 0x370e, Text("text/plain")))
        .attachment().title("Untitled Attachment")
        .attachmentProperties(Properties().fixed(3, 0x3705, 5, 4).variable(0x1e, 0x3001, Text("Inner message")).variable(0x0d, 0x3701, object))
        .bytes();
    target.addSample(std::move(message));

    registry::Sample rich;
    rich.format = "tnef";
    rich.name = "rtf-body";
    rich.bytes = Stream(1250).properties(Properties().variable(0x102, 0x1009, compressed)).bytes();
    target.addSample(std::move(rich));

    const std::string mail = "From: Anna <anna@example.org>\nTo: Ben <ben@example.org>\nSubject: Sunday\n\nSee you at lunch.\n";
    registry::Sample apple;
    apple.format = "emlx";
    apple.name = "plain-message";
    apple.bytes = Raw(std::to_string(mail.size()) + "       \n" + mail +
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
        "<plist version=\"1.0\">\n<dict>\n\t<key>date-received</key>\n\t<integer>1581000000</integer>\n"
        "\t<key>flags</key>\n\t<integer>8590195713</integer>\n\t<key>remote-id</key>\n\t<string>789</string>\n</dict>\n</plist>\n");
    target.addSample(std::move(apple));
}
}

void arken_fmt_tnef_register(registry::Registry& target) {
    registry::FormatInfo message;
    message.id = "tnef"; message.name = "Outlook TNEF message (winmail.dat)"; message.family = "email";
    message.extensions = {"tnef"}; message.mediaType = "application/vnd.ms-tnef";
    message.sniff = tnef::LooksLikeTnef;
    target.addFormat(std::move(message));

    registry::FormatInfo apple;
    apple.id = "emlx"; apple.name = "Apple Mail message"; apple.family = "email";
    apple.extensions = {"emlx"}; apple.mediaType = "message/x-emlx";
    apple.sniff = tnef::LooksLikeEmlx;
    target.addFormat(std::move(apple));

    registry::Decoder files;
    files.format = "tnef"; files.model = std::string(registry::kind::archive);
    files.options = {lossy, verifyChecksums, expandEmbedded};
    files.notes = "Every attachment as a file (long name, sanitised and made unique), embedded messages as .tnef files or directories, OLE "
        "objects as stored, and body.txt, body.html and body.rtf (decompressed, CRC checked) for each body present. Attribute checksums are "
        "verified. Text uses the declared code page: UTF-8 and the single-byte Windows, DOS, ISO 8859, KOI8 and Mac Roman pages; others "
        "need lossy=true. Message properties, recipients and attachment icons are counted, not carried.";
    files.run = [](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        tnef::Options selected;
        if (!Read(options, selected)) return InvalidOptions();
        return Finish(tnef::ReadTnefArchive(source, selected, Bounded(limits)), registry::kind::archive);
    };
    target.addDecoder(std::move(files));

    registry::Decoder text;
    text.format = "tnef"; text.model = std::string(registry::kind::document);
    text.options = {lossy, verifyChecksums};
    text.notes = "The subject as a heading, a table of attachments (name, bytes, type) and the body text: the plain body, else the HTML body "
        "flattened to headings, list items and paragraphs with links, else the RTF body. Attachment contents are not carried; convert to an "
        "archive format to extract them.";
    text.run = [](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        tnef::Options selected;
        if (!Read(options, selected)) return InvalidOptions();
        return Finish(tnef::ReadTnefDocument(source, selected, Bounded(limits)), registry::kind::document);
    };
    target.addDecoder(std::move(text));

    registry::Decoder mail;
    mail.format = "emlx"; mail.model = std::string(registry::kind::archive);
    mail.notes = "message.eml holds exactly the counted RFC 822 message and metadata.plist the XML property list that follows it; flags and "
        "dates are reported. A .partial.emlx keeps its large parts in separate files: they are counted, not carried.";
    mail.run = [](registry::Bytes source, const registry::Options&, const registry::Limits& limits) {
        return Finish(tnef::ReadEmlx(source, Bounded(limits)), registry::kind::archive);
    };
    target.addDecoder(std::move(mail));
    AddSamples(target);
}
