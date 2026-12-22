#pragma once
#include "arken_fmt_docbridge_v1/docbridge.hpp"
#include "arken_markup_conversion_v1/api.hpp"
#include "arken_markup_conversion_v1/src/html_tree.hpp"

namespace arken::fmt::docbridge::detail {
namespace doc = arken::document::v1;
namespace markup = arken::markup::v1;
namespace mk = arken::markup::v1::detail; // Shared inline text and URL helpers.
using Bytes = std::span<const std::byte>;

struct Failure { Error error; };
[[noreturn]] inline void Fail(Error error) { throw Failure{error}; }
[[nodiscard]] Error FromMarkup(markup::Error error) noexcept;

inline constexpr std::size_t maximumLinkBytes = 8192;

inline bool Space(char c) noexcept { return c == ' ' || c == '\t' || c == '\n' || c == '\f' || c == '\r'; }
template <class... Names> bool In(std::string_view name, Names... names) noexcept {
    return ((name == std::string_view(names)) || ...);
}
// Characters that XML and HTML text cannot carry: C0 controls except TAB and LF, DEL,
// and the noncharacters U+FFFE and U+FFFF.
inline bool Forbidden(char32_t c) noexcept {
    return (c < 0x20 && c != '\t' && c != '\n') || c == 0x7f || c == 0xfffe || c == 0xffff;
}
// True when any character is neither white space nor a no-break space.
[[nodiscard]] bool HasText(std::string_view text) noexcept;
[[nodiscard]] bool HasText(const std::vector<doc::Run>& runs) noexcept;
[[nodiscard]] std::string Windows1252ToUtf8(Bytes bytes, std::uint64_t limit);
[[nodiscard]] std::string Utf16ToUtf8(Bytes bytes, bool littleEndian, std::uint64_t limit);
[[nodiscard]] std::string EscapeHtml(std::string_view text);

// Charges every run, cell, block and text byte against the budgets before it is stored.
class Builder {
public:
    Builder(doc::Document& document, ReadReport& report, const Limits& limits)
        : document_(document), report_(report), limits_(limits) {}
    void Append(std::vector<doc::Run>& runs, std::string_view text, bool bold, bool italic, const std::string* link);
    void Cells(std::uint64_t count) { Items(count); Charge(count, sizeof(doc::Cell)); }
    void Push(doc::Block&& block);

private:
    void Items(std::uint64_t count) {
        if (count > limits_.maximumItems - items_) Fail(Error::item_limit);
        items_ += count;
    }
    void Charge(std::uint64_t count, std::uint64_t each) {
        if (count && each > (limits_.maximumModelBytes - bytes_) / count) Fail(Error::model_limit);
        bytes_ += count * each;
    }
    doc::Document& document_;
    ReadReport& report_;
    const Limits& limits_;
    std::uint64_t items_ = 0, bytes_ = 0;
};

// Parses HTML bytes (UTF-8) and appends its content to the document. `autolink` turns bare
// http(s) and www. addresses in text into links, as GitHub-flavoured Markdown does.
void MapHtml(Bytes html, const HtmlOptions& options, const Limits& limits, bool autolink,
             doc::Document& document, ReadReport& report);

template <class Result, class Body> Result Guarded(Body&& body) noexcept {
    Result result;
    Error error = Error::none;
    try {
        body(result);
        return result;
    } catch (const Failure& failure) { error = failure.error; }
    catch (const mk::Failure& failure) { error = FromMarkup(failure.error); }
    catch (...) { error = Error::allocation_failed; }
    Result failed;
    failed.error = error;
    return failed;
}
[[nodiscard]] bool Valid(const Limits& limits) noexcept;
} // namespace arken::fmt::docbridge::detail
