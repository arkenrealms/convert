#include "detail.hpp"

namespace arken::fmt::docbridge {
namespace detail {
Error FromMarkup(markup::Error error) noexcept {
    switch (error) {
        case markup::Error::none: return Error::none;
        case markup::Error::source_limit: return Error::source_limit;
        case markup::Error::output_limit: return Error::model_limit;
        case markup::Error::invalid_utf8: return Error::invalid_utf8;
        case markup::Error::unsupported_charset: return Error::unsupported_charset;
        case markup::Error::depth_limit: return Error::depth_limit;
        case markup::Error::node_limit: return Error::item_limit;
        case markup::Error::link_limit: return Error::link_limit;
        case markup::Error::invalid_options: return Error::invalid_options;
        default: return Error::allocation_failed;
    }
}
bool Valid(const Limits& limits) noexcept {
    return limits.maximumSourceBytes && limits.maximumTextBytes && limits.maximumOutputBytes && limits.maximumModelBytes
        && limits.maximumItems && limits.maximumItems <= 0xffff'fff0u && limits.maximumDepth && limits.maximumDepth <= 256;
}
bool HasText(std::string_view text) noexcept {
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (Space(text[i])) continue;
        if (text[i] == '\xC2' && i + 1 < text.size() && text[i + 1] == '\xA0') { ++i; continue; }
        return true;
    }
    return false;
}
bool HasText(const std::vector<doc::Run>& runs) noexcept {
    for (const auto& run : runs)
        if (HasText(run.text)) return true;
    return false;
}
std::string Windows1252ToUtf8(Bytes bytes, std::uint64_t limit) {
    std::uint64_t size = 0;
    for (const auto b : bytes) size += std::to_integer<unsigned>(b) < 0x80 ? 1 : 3;
    if (size > limit) Fail(Error::source_limit);
    std::string out;
    out.reserve(static_cast<std::size_t>(size));
    for (const auto b : bytes) {
        const auto c = std::to_integer<unsigned>(b);
        // NumericReference holds the windows-1252 table for 0x80-0x9F.
        if (c < 0x80) out.push_back(static_cast<char>(c));
        else mk::AppendUtf8(out, c < 0xa0 ? mk::NumericReference(c) : static_cast<char32_t>(c));
    }
    return out;
}
std::string Utf16ToUtf8(Bytes bytes, bool littleEndian, std::uint64_t limit) {
    if (bytes.size() % 2) Fail(Error::invalid_utf8);
    if (bytes.size() / 2 * 3 > limit) Fail(Error::source_limit);
    const auto unit = [&](std::size_t p) {
        const auto a = std::to_integer<char32_t>(bytes[p]), b = std::to_integer<char32_t>(bytes[p + 1]);
        return littleEndian ? (b << 8 | a) : (a << 8 | b);
    };
    std::string out;
    out.reserve(bytes.size());
    for (std::size_t p = 0; p < bytes.size(); p += 2) {
        auto c = unit(p);
        if (c >= 0xdc00 && c < 0xe000) Fail(Error::invalid_utf8);
        if (c >= 0xd800 && c < 0xdc00) {
            if (p + 2 >= bytes.size()) Fail(Error::invalid_utf8);
            const auto low = unit(p + 2);
            if (low < 0xdc00 || low >= 0xe000) Fail(Error::invalid_utf8);
            c = 0x10000 + ((c - 0xd800) << 10) + (low - 0xdc00);
            p += 2;
        }
        mk::AppendUtf8(out, c);
    }
    return out;
}
std::string EscapeHtml(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char c : text) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&#39;"; break;
            default: out.push_back(c);
        }
    }
    return out;
}

void Builder::Append(std::vector<doc::Run>& runs, std::string_view text, bool bold, bool italic, const std::string* link) {
    if (text.empty()) return;
    Charge(1, text.size());
    std::string clean;
    std::size_t copied = 0; // Bytes of text already moved to `clean`.
    char32_t c = 0;
    for (std::size_t p = 0; p < text.size();) {
        const auto n = mk::DecodeUtf8(text, p, c);
        if (!n) Fail(Error::invalid_utf8);
        if (Forbidden(c)) {
            Charge(1, 3);
            clean.append(text.substr(copied, p - copied)).append("\xEF\xBF\xBD");
            copied = p + n;
            ++report_.controlsReplaced;
        }
        p += n;
    }
    if (copied) {
        clean.append(text.substr(copied));
        text = clean;
    }
    const std::string_view target = link ? std::string_view(*link) : std::string_view();
    if (!target.empty() && (runs.empty() || runs.back().link != target)) ++report_.links;
    if (!runs.empty()) {
        auto& last = runs.back();
        if (last.bold == bold && last.italic == italic && last.link == target) {
            last.text.append(text);
            return;
        }
    }
    Items(1);
    Charge(1, sizeof(doc::Run) + target.size());
    runs.push_back(doc::Run{std::string(text), std::string(target), bold, italic});
}
void Builder::Push(doc::Block&& block) {
    Items(1);
    Charge(1, sizeof(doc::Block) + block.language.size());
    ++report_.blocks;
    switch (block.kind) {
        case doc::BlockKind::heading: ++report_.headings; break;
        case doc::BlockKind::list_item: ++report_.listItems; break;
        case doc::BlockKind::table: ++report_.tables; break;
        case doc::BlockKind::code_block: ++report_.codeBlocks; break;
        default: break;
    }
    document_.blocks.push_back(std::move(block));
}
} // namespace detail

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::invalid_options: return "invalid_options";
        case Error::source_limit: return "source_limit";
        case Error::output_limit: return "output_limit";
        case Error::model_limit: return "model_limit";
        case Error::item_limit: return "item_limit";
        case Error::depth_limit: return "depth_limit";
        case Error::link_limit: return "link_limit";
        case Error::work_limit: return "work_limit";
        case Error::invalid_utf8: return "invalid_utf8";
        case Error::unsupported_charset: return "unsupported_charset";
        case Error::binary_content: return "binary_content";
        case Error::empty_document: return "empty_document";
        case Error::invalid_model: return "invalid_model";
        case Error::allocation_failed: return "allocation_failed";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "The document was converted.";
        case Error::invalid_options: return "A conversion option or limit is invalid.";
        case Error::source_limit: return "The source file is larger than this conversion admits.";
        case Error::output_limit: return "The HTML output is larger than this conversion admits.";
        case Error::model_limit: return "The document text is larger than this conversion admits.";
        case Error::item_limit: return "The document has more elements, runs or table cells than this conversion admits.";
        case Error::depth_limit: return "The markup is nested more deeply than this conversion admits.";
        case Error::link_limit: return "The Markdown file has more links than this conversion admits.";
        case Error::work_limit: return "The markup is too repetitive to be read within this conversion's work budget.";
        case Error::invalid_utf8: return "The file is not valid UTF-8 text; if it is Western European text, set charset to windows-1252.";
        case Error::unsupported_charset: return "The page declares a character set other than UTF-8, UTF-16 or windows-1252 (Latin-1); save it as UTF-8 first.";
        case Error::binary_content: return "The file contains NUL bytes, so it is not plain text.";
        case Error::empty_document: return "The file has no text to put into a document.";
        case Error::invalid_model: return "The document holds text that is not valid UTF-8.";
        case Error::allocation_failed: return "The conversion ran out of memory.";
    }
    return "The conversion failed.";
}
} // namespace arken::fmt::docbridge
