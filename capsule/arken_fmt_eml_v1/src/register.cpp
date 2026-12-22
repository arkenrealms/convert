#include "arken_fmt_eml_v1/eml.hpp"
#include <algorithm>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace eml = arken::fmt::eml;
eml::Limits Bounded(const registry::Limits& limits) {
    eml::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumModelBytes = limits.maximumModelBytes;
    bounded.maximumParts = std::min(bounded.maximumParts, limits.maximumItems);
    bounded.maximumMessages = limits.maximumItems;
    bounded.maximumBlocks = limits.maximumItems;
    return bounded;
}
constexpr std::string_view attachmentSample =
    "Content-Type: multipart/mixed; boundary=\"outer\"\r\n"
    "MIME-Version: 1.0\r\n"
    "From: =?UTF-8?Q?Zo=C3=AB_Example?= <zoe@example.com>\r\n"
    "To: Team <team@example.com>\r\n"
    "Date: Tue, 03 Feb 2026 10:20:30 +0000\r\n"
    "Subject: =?ISO-8859-1?B?UmVwb3J0IGZvciBKYW52aWVyIOk=?=\r\n"
    "\r\n"
    "--outer\r\n"
    "Content-Type: multipart/alternative; boundary=\"inner\"\r\n"
    "\r\n"
    "--inner\r\n"
    "Content-Type: text/plain; charset=utf-8\r\n"
    "Content-Transfer-Encoding: quoted-printable\r\n"
    "\r\n"
    "Hello team,\r\n"
    "\r\n"
    "the caf=C3=A9 report is attached.\r\n"
    "--inner\r\n"
    "Content-Type: text/html; charset=utf-8\r\n"
    "\r\n"
    "<p>Hello team,</p><p>the <b>report</b> is attached.</p>\r\n"
    "--inner--\r\n"
    "--outer\r\n"
    "Content-Type: text/csv; name=\"report.csv\"\r\n"
    "Content-Disposition: attachment; filename*=UTF-8''r%C3%A9port.csv\r\n"
    "Content-Transfer-Encoding: base64\r\n"
    "\r\n"
    "YSxiCjEsMgo=\r\n"
    "--outer--\r\n";
constexpr std::string_view htmlSample =
    "From: a@example.com\nTo: b@example.com\nSubject: HTML only\nMIME-Version: 1.0\nContent-Type: text/html; charset=utf-8\n\n"
    "<html><body><h2>News</h2><p>See <a href=\"https://example.com/\">the site</a>.</p><ul><li>One<li>Two</ul></body></html>\n";
constexpr std::string_view mboxSample =
    "From a@example.com Tue Feb  3 10:20:30 2026\nFrom: a@example.com\nSubject: First\n\nHello\n>From here on it is quoted.\n\n"
    "From b@example.com Wed Feb  4 11:00:00 2026\nFrom: b@example.com\nSubject: Second\n\nBye\n\n";
void AddSample(registry::Registry& target, std::string format, std::string name, std::string_view text) {
    registry::Sample sample;
    sample.format = std::move(format);
    sample.name = std::move(name);
    const auto bytes = std::as_bytes(std::span(text.data(), text.size()));
    sample.bytes.assign(bytes.begin(), bytes.end());
    target.addSample(std::move(sample));
}
const registry::OptionSpec lossyOption{"lossy", "boolean", "false",
    "Accept unsupported charsets, damaged encodings and a missing closing boundary; replaced characters and repairs are counted."};
}

void arken_fmt_eml_register(registry::Registry& target) {
    registry::FormatInfo info;
    info.id = "eml"; info.name = "Internet email message"; info.family = "email";
    info.extensions = {"eml"}; info.mediaType = "message/rfc822"; info.sniff = eml::LooksLikeMessage;
    target.addFormat(std::move(info));
    info = {};
    info.id = "mbox"; info.name = "mbox mailbox"; info.family = "email";
    info.extensions = {"mbox"}; info.mediaType = "application/mbox"; info.sniff = eml::LooksLikeMbox;
    target.addFormat(std::move(info));

    registry::Decoder decoder;
    decoder.format = "eml"; decoder.model = std::string(registry::kind::document);
    decoder.options = {lossyOption, {"body", "choice:text|html", "text", "Which alternative to show when the message has both."}};
    decoder.notes = "Subject, header table, text body (or reduced HTML) and an attachment table. MIME with base64, quoted-printable and uuencode; "
        "UTF-8, UTF-16, US-ASCII, ISO-8859-1/-15 and Windows-1252. Encrypted parts are reported, never decrypted.";
    decoder.run = [](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        eml::Options selected;
        std::string body = "text";
        if (!options.boolean("lossy", selected.lossy)) return registry::DecodeFailure("invalid_options", "Option 'lossy' must be true or false.");
        if (!options.choice("body", {"text", "html"}, body)) return registry::DecodeFailure("invalid_options", "Option 'body' must be text or html.");
        selected.preferHtml = body == "html";
        auto read = eml::ReadDocument(source, selected, Bounded(limits));
        registry::Decoded result;
        result.failure = std::move(read.failure);
        if (result.failure) return result;
        result.report = std::move(read.report);
        result.model = registry::MakeModel(registry::kind::document, std::move(read.document));
        return result;
    };
    target.addDecoder(std::move(decoder));

    decoder = {};
    decoder.format = "eml"; decoder.model = std::string(registry::kind::archive);
    decoder.options = {lossyOption};
    decoder.notes = "headers.txt, body.txt and/or body.html as UTF-8, and every attachment and inline part under a sanitised unique name. "
        "Attached messages stay .eml files; encrypted parts are kept as they are.";
    decoder.run = [](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        eml::Options selected;
        if (!options.boolean("lossy", selected.lossy)) return registry::DecodeFailure("invalid_options", "Option 'lossy' must be true or false.");
        auto read = eml::ReadArchive(source, selected, Bounded(limits));
        registry::Decoded result;
        result.failure = std::move(read.failure);
        if (result.failure) return result;
        result.report = std::move(read.report);
        result.model = registry::MakeModel(registry::kind::archive, std::move(read.archive));
        return result;
    };
    target.addDecoder(std::move(decoder));

    decoder = {};
    decoder.format = "mbox"; decoder.model = std::string(registry::kind::archive);
    decoder.options = {{"unescape_from", "boolean", "true", "Remove one '>' from quoted '>From ' lines (mboxrd and mboxo)."}};
    decoder.notes = "One numbered .eml entry per message, split on 'From ' lines (mboxo, mboxrd, mboxcl, mboxcl2; Content-Length is not used).";
    decoder.run = [](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        bool unescape = true;
        if (!options.boolean("unescape_from", unescape)) return registry::DecodeFailure("invalid_options", "Option 'unescape_from' must be true or false.");
        auto read = eml::ReadMbox(source, unescape, Bounded(limits));
        registry::Decoded result;
        result.failure = std::move(read.failure);
        if (result.failure) return result;
        result.report = std::move(read.report);
        result.model = registry::MakeModel(registry::kind::archive, std::move(read.archive));
        return result;
    };
    target.addDecoder(std::move(decoder));

    AddSample(target, "eml", "attachment", attachmentSample);
    AddSample(target, "eml", "html-only", htmlSample);
    AddSample(target, "mbox", "two-messages", mboxSample);
}
