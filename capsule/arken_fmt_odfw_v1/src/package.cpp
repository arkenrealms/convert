#include "detail.hpp"
#include "arken_document_extraction_v1/kit.hpp"
#include <algorithm>

namespace arken::fmt::odfw {
namespace {
namespace kit = arken::document::v1::kit;
using KitError = arken::document::v1::Error;

void Require(KitError error) {
    if (error == KitError::none) return;
    if (error == KitError::allocation_failed) detail::Fail(Error::allocation_failed);
    detail::Fail(error == KitError::output_limit ? Error::output_limit : Error::internal);
}
struct ErrorText {
    Error error;
    std::string_view code, message;
};
constexpr ErrorText errorTexts[] = {
    {Error::none, "none", "No error."},
    {Error::invalid_options, "invalid_options", "The title or sheet name is empty where one is required, longer than 1024 bytes, not UTF-8 or holds control characters."},
    {Error::invalid_model, "invalid_model", "The content holds a block or cell kind this writer does not know."},
    {Error::item_limit, "item_limit", "The document holds more blocks than this conversion admits."},
    {Error::row_limit, "row_limit", "The table holds more rows than an OpenDocument spreadsheet admits here."},
    {Error::column_limit, "column_limit", "A table holds more columns than this conversion admits."},
    {Error::cell_limit, "cell_limit", "The tables hold more cells than this conversion admits."},
    {Error::content_limit, "content_limit", "The document content is larger than this conversion admits."},
    {Error::output_limit, "output_limit", "The OpenDocument package would be larger than this conversion admits."},
    {Error::allocation_failed, "allocation_failed", "The conversion ran out of memory."},
    {Error::internal, "internal_failure", "The conversion failed unexpectedly."},
};
const ErrorText& Lookup(Error error) noexcept {
    for (const auto& entry : errorTexts)
        if (entry.error == error) return entry;
    return errorTexts[std::size(errorTexts) - 1];
}
} // namespace

std::string_view ErrorCode(Error error) noexcept { return Lookup(error).code; }
std::string_view ErrorMessage(Error error) noexcept { return Lookup(error).message; }

namespace detail {
void Sink::escaped(std::string_view text, bool attribute) {
    // Pieces keep the overshoot past the bound small: escaping grows a byte at most sixfold.
    constexpr std::size_t piece = 64 * 1024;
    while (!text.empty()) {
        auto size = std::min(piece, text.size());
        if (size < text.size()) // Never split a UTF-8 sequence.
            for (int back = 0; back < 3 && (static_cast<unsigned char>(text[size]) & 0xC0) == 0x80; ++back) --size;
        const auto part = text.substr(0, size);
        if (part.size() > maximum_ - text_.size()) Fail(Error::content_limit);
        replaced_ += attribute ? kit::AppendXmlAttribute(text_, part) : kit::AppendXmlText(text_, part);
        if (text_.size() > maximum_) Fail(Error::content_limit);
        text.remove_prefix(size);
    }
}

void Inline::lineBreak() {
    sink_.raw(breaks_ == Breaks::element ? "<text:line-break/>" : "</text:p><text:p>");
    previous_ = breaks_ == Breaks::element ? '\n' : '\0';
}
void Inline::spaces(std::uint64_t count) {
    // Readers commonly cap text:c, so long runs are written in pieces.
    constexpr std::uint64_t most = 1000;
    while (count) {
        const auto now = std::min(count, most);
        if (now == 1) {
            sink_.raw("<text:s/>");
        } else {
            sink_.raw("<text:s text:c=\"");
            sink_.number(now);
            sink_.raw("\"/>");
        }
        count -= now;
    }
}
void Inline::text(std::string_view text, char next) {
    constexpr std::string_view special = " \t\n\r";
    for (std::size_t at = 0; at < text.size();) {
        const char c = text[at];
        if (c == '\n' && carriageReturn_) { // The second half of CR LF.
            carriageReturn_ = false;
            ++at;
            continue;
        }
        carriageReturn_ = c == '\r';
        if (c == '\n' || c == '\r') {
            lineBreak();
            ++at;
        } else if (c == '\t') {
            sink_.raw("<text:tab/>");
            previous_ = '\t';
            ++at;
        } else if (c == ' ') {
            const auto end = std::min(text.find_first_not_of(' ', at), text.size());
            const char after = end < text.size() ? text[end] : next;
            std::uint64_t count = end - at;
            // Only a space between two visible characters (or before more spaces) survives as itself.
            if (previous_ == 'x' && after != '\0' && after != '\n' && after != '\r' && after != '\t') {
                sink_.raw(" ");
                --count;
            }
            spaces(count);
            previous_ = ' ';
            at = end;
        } else {
            const auto end = std::min(text.find_first_of(special, at), text.size());
            sink_.escapedText(text.substr(at, end - at));
            previous_ = 'x';
            at = end;
        }
    }
}

bool ValidLabel(std::string_view text) noexcept {
    for (const char c : text)
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7F) return false;
    return bool(kit::EscapeXmlAttribute(text));
}
bool ValidTitle(std::string_view title) noexcept { return title.size() <= 1024 && ValidLabel(title); }

std::vector<std::byte> Package(std::string_view mediaType, std::string_view content, std::string_view styles,
                               std::string_view title, const Limits& limits) {
    std::string manifest(xmlDeclaration);
    manifest += "<manifest:manifest xmlns:manifest=\"urn:oasis:names:tc:opendocument:xmlns:manifest:1.0\" manifest:version=\"1.3\">"
                "<manifest:file-entry manifest:full-path=\"/\" manifest:version=\"1.3\" manifest:media-type=\"";
    manifest += mediaType;
    manifest += "\"/>";
    for (const std::string_view part : {"content.xml", "styles.xml", "meta.xml"}) {
        manifest += "<manifest:file-entry manifest:full-path=\"";
        manifest += part;
        manifest += "\" manifest:media-type=\"text/xml\"/>";
    }
    manifest += "</manifest:manifest>\n";

    std::string meta(xmlDeclaration);
    meta += "<office:document-meta xmlns:office=\"urn:oasis:names:tc:opendocument:xmlns:office:1.0\""
            " xmlns:meta=\"urn:oasis:names:tc:opendocument:xmlns:meta:1.0\" xmlns:dc=\"http://purl.org/dc/elements/1.1/\""
            " office:version=\"1.3\"><office:meta><meta:generator>arken-convert/1</meta:generator>";
    if (!title.empty()) {
        meta += "<dc:title>";
        kit::AppendXmlText(meta, title);
        meta += "</dc:title>";
    }
    meta += "</office:meta></office:document-meta>\n";

    kit::ZipWriteOptions options;
    options.maximumOutputBytes = limits.maximumOutputBytes;
    if (!options.maximumOutputBytes) Fail(Error::output_limit);
    kit::ZipWriter zip(options);
    Require(zip.AddMimetype(mediaType));
    Require(zip.Add("META-INF/manifest.xml", manifest));
    Require(zip.Add("content.xml", content));
    Require(zip.Add("styles.xml", styles));
    Require(zip.Add("meta.xml", meta));
    auto finished = zip.Finish();
    Require(finished.error);
    return std::move(finished.bytes);
}
} // namespace detail
} // namespace arken::fmt::odfw
