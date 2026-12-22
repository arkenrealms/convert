#pragma once
#include "arken_fmt_odfw_v1/odfw.hpp"
#include <new>
#include <stdexcept>

namespace arken::fmt::odfw::detail {
struct Failed {
    Error error;
};
[[noreturn]] inline void Fail(Error error) { throw Failed{error}; }

template <class F> [[nodiscard]] Error Guard(F&& body) noexcept {
    try {
        body();
        return Error::none;
    } catch (const Failed& failed) {
        return failed.error;
    } catch (const std::bad_alloc&) {
        return Error::allocation_failed;
    } catch (const std::length_error&) {
        return Error::allocation_failed;
    } catch (...) {
        return Error::internal;
    }
}

// The XML text under construction, bounded before every append.
class Sink {
public:
    explicit Sink(std::uint64_t maximum) : maximum_(maximum) {}
    void raw(std::string_view markup) {
        if (markup.size() > maximum_ - text_.size()) Fail(Error::content_limit);
        text_.append(markup);
    }
    void number(std::uint64_t value) { raw(std::to_string(value)); }
    void escapedText(std::string_view text) { escaped(text, false); }
    void escapedAttribute(std::string_view text) { escaped(text, true); }
    [[nodiscard]] const std::string& text() const noexcept { return text_; }
    [[nodiscard]] std::uint64_t replaced() const noexcept { return replaced_; }

private:
    void escaped(std::string_view text, bool attribute);
    std::string text_;
    std::uint64_t maximum_;
    std::uint64_t replaced_ = 0;
};

// Character content of paragraphs under the ODF white-space rules: a space that a
// consumer would collapse becomes text:s, a tab text:tab, and a line break (LF, CR LF
// or CR) text:line-break, or the start of the next text:p in a spreadsheet cell.
class Inline {
public:
    enum class Breaks { element, paragraph };
    Inline(Sink& sink, Breaks breaks) : sink_(sink), breaks_(breaks) {}
    void begin() { previous_ = '\0'; carriageReturn_ = false; }
    // `next` is the first character that follows `text` in the same paragraph, or NUL.
    void text(std::string_view text, char next);

private:
    void lineBreak();
    void spaces(std::uint64_t count);
    Sink& sink_;
    Breaks breaks_;
    char previous_ = '\0'; // NUL at a paragraph start, 'x' for any other visible character.
    bool carriageReturn_ = false;
};

[[nodiscard]] bool ValidLabel(std::string_view text) noexcept; // UTF-8 without control characters.
[[nodiscard]] bool ValidTitle(std::string_view title) noexcept; // At most 1024 bytes.

inline constexpr std::string_view xmlDeclaration = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
// mimetype, manifest, content, styles and meta members in that order.
[[nodiscard]] std::vector<std::byte> Package(std::string_view mediaType, std::string_view content, std::string_view styles,
                                             std::string_view title, const Limits& limits);
} // namespace arken::fmt::odfw::detail
