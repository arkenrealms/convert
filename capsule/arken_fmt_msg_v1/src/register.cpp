#include "builder.hpp"
#include <algorithm>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace msg = arken::fmt::msg;

msg::Limits Bounded(const registry::Limits& limits) {
    msg::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumModelBytes = limits.maximumModelBytes;
    bounded.maximumItems = limits.maximumItems;
    return bounded;
}
bool ReadBody(const registry::Options& options, msg::BodyChoice& out) {
    std::string name = "auto";
    if (!options.choice("body", {"auto", "plain", "html", "rtf"}, name)) return false;
    out = name == "plain" ? msg::BodyChoice::plain : name == "html" ? msg::BodyChoice::html
        : name == "rtf" ? msg::BodyChoice::rtf : msg::BodyChoice::automatic;
    return true;
}
registry::OptionSpec BodyOption() {
    return {"body", "choice:auto|plain|html|rtf", "auto",
        "Which stored body to use. auto takes the first with visible text of plain, HTML and RTF; naming a body the message does not store is an error."};
}

registry::Decoded Document(registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
    msg::DocumentOptions chosen;
    if (!ReadBody(options, chosen.body)) return registry::DecodeFailure("invalid_options", "Option 'body' must be auto, plain, html or rtf.");
    auto converted = msg::ToDocument(source, chosen, Bounded(limits));
    registry::Decoded result;
    result.failure = std::move(converted.failure);
    if (result.failure) return result;
    result.report = std::move(converted.report);
    result.model = registry::MakeModel(registry::kind::document, std::move(converted.document));
    return result;
}
registry::Decoded Archive(registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
    msg::ArchiveOptions chosen;
    if (!ReadBody(options, chosen.body)) return registry::DecodeFailure("invalid_options", "Option 'body' must be auto, plain, html or rtf.");
    if (!options.boolean("all_bodies", chosen.allBodies)) return registry::DecodeFailure("invalid_options", "Option 'all_bodies' must be true or false.");
    auto converted = msg::ToArchive(source, chosen, Bounded(limits));
    registry::Decoded result;
    result.failure = std::move(converted.failure);
    if (result.failure) return result;
    result.report = std::move(converted.report);
    result.model = registry::MakeModel(registry::kind::archive, std::move(converted.archive));
    return result;
}

constexpr std::uint64_t sampleTime = 128'165'652'000'000'000ull; // 2007-02-21T21:00:00Z

// Every body form is stored, so each value of the "body" option works on it.
std::vector<std::byte> FullSample() {
    msg::detail::Builder out;
    out.fixed(0x3fde0003, 65001).fixed(0x00390040, sampleTime);
    out.unicode(0x001a, u"IPM.Note").unicode(0x0037, u"Quarterly r\u00e9sum\u00e9");
    out.unicode(0x0c1a, u"Ada Example").unicode(0x5d01, u"ada@example.com");
    out.unicode(0x0e04, u"Bo Example").unicode(0x0e03, u"Cy Example");
    out.unicode(0x1000, u"Hello Bo,\r\n\r\nthe report is attached.\r\n");
    out.property(0x10130102, msg::detail::Builder::Raw("<html><body><p>Hello <b>Bo</b>,</p><p>the report is attached.</p></body></html>"));
    // Stored (uncompressed) form of the compressed RTF property.
    const std::string rtf = "{\\rtf1\\ansi\\ansicpg1252 Hello Bo,\\par\\par the report is attached.\\par}";
    std::string packed;
    for (const std::uint32_t value : {static_cast<std::uint32_t>(rtf.size() + 12), static_cast<std::uint32_t>(rtf.size()), 0x414c454du, 0u})
        for (unsigned i = 0; i < 4; ++i) packed.push_back(static_cast<char>(value >> (8 * i) & 0xff));
    out.property(0x10090102, msg::detail::Builder::Raw(packed + rtf));
    out.recipient(0, 1, u"Bo Example", u"bo@example.com");
    out.recipient(1, 2, u"Cy Example", u"cy@example.com");
    const auto file = out.attachment(0, 1, u"report.csv");
    out.unicode(0x370e, u"text/csv", file).property(0x37010102, msg::detail::Builder::Raw("item,count\r\npens,3\r\n"), file);
    const auto inner = out.embedded(out.attachment(1, 5, u"Earlier note"));
    out.unicode(0x001a, u"IPM.Note", inner).unicode(0x0037, u"Earlier note", inner).unicode(0x1000, u"See you on Monday.", inner);
    out.storage("__nameid_version1.0", 0, 0);
    return out.build();
}
// 8-bit strings, code page 1251, sender known only by a directory name.
std::vector<std::byte> AnsiSample() {
    msg::detail::Builder out;
    out.fixed(0x3ffd0003, 1251).fixed(0x0e060040, sampleTime);
    out.ansi(0x001a, "IPM.Note").ansi(0x0037, "\xcf\xf0\xe8\xe2\xe5\xf2");
    out.ansi(0x0c1a, "\xc0\xe4\xe0").ansi(0x0c1e, "EX").ansi(0x0c1f, "/O=EXAMPLE/CN=ADA").ansi(0x0e04, "Bo Example");
    out.ansi(0x1000, "\xc4\xee \xe2\xf1\xf2\xf0\xe5\xf7\xe8.\r\n");
    return out.build();
}
}

void arken_fmt_msg_register(registry::Registry& target) {
    registry::FormatInfo info;
    info.id = "msg";
    info.name = "Outlook message";
    info.family = "email";
    info.extensions = {"msg"};
    info.mediaType = "application/vnd.ms-outlook";
    info.sniff = [](registry::Bytes bytes) { return msg::IsMessage(bytes); };
    target.addFormat(std::move(info));

    registry::Decoder document;
    document.format = "msg";
    document.model = std::string(registry::kind::document);
    document.options = {BodyOption()};
    document.notes = "Subject heading, header table (From, On behalf of, To, Cc, Bcc, Date in UTC), body and attachment table. Unicode "
                     "and 8-bit messages; plain, HTML and compressed RTF bodies. Attachment contents, images and other properties "
                     "are counted, not carried. Damaged files and unknown code pages are rejected.";
    document.run = Document;
    target.addDecoder(std::move(document));

    registry::Decoder archive;
    archive.format = "msg";
    archive.model = std::string(registry::kind::archive);
    archive.options = {BodyOption(),
        {"all_bodies", "boolean", "false", "Also write body.html (as stored) and body.rtf (decompressed) when the message has them."}};
    archive.notes = "body.txt plus every attachment under a safe, unique name; embedded messages become .msg files and OLE objects .ole "
                    "files. Attachments stored by reference are counted. Header fields are not carried.";
    archive.run = Archive;
    target.addDecoder(std::move(archive));

    target.addSample({"msg", "unicode-attachments", FullSample()});
    target.addSample({"msg", "ansi-cp1251", AnsiSample()});
}
