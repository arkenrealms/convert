#pragma once
#include "arken_fmt_l10n_v1/l10n.hpp"
#include <map>
#include <set>

namespace arken::fmt::l10n::detail {
using registry::Limits;
// Thrown inside the capsule only; Guard* turns it into a registry failure.
struct Error {
    std::string code, message;
};
[[noreturn]] void Fail(std::string code, std::string message);

struct Unit {
    std::string key, source, target, context, comment, plural, flags;
};
// Named counts for the report. Only counts above zero are reported.
class Counts {
public:
    void add(std::string_view name, std::uint64_t n = 1) {
        if (n) values_[std::string(name)] += n;
    }
    [[nodiscard]] bool none(const std::string& name) const { return !values_.contains(name); }
    void into(registry::Report& report) const {
        for (const auto& [name, n] : values_) report.emplace_back(name, std::to_string(n));
    }
private:
    std::map<std::string, std::uint64_t> values_;
};
// Rows and text held by the model, checked while a source is parsed.
class Budget {
public:
    explicit Budget(const Limits& limits) : rows_(limits.maximumItems), bytes_(limits.maximumModelBytes) {}
    void row() {
        if (!rows_) Fail("item_limit", "The file holds more entries than this conversion admits.");
        --rows_;
        text(rowBytes);
    }
    void text(std::uint64_t n) {
        if (n > bytes_) Fail("model_limit", "The decoded text is larger than this conversion admits.");
        bytes_ -= n;
    }
private:
    static constexpr std::uint64_t rowBytes = 800; // one Unit plus one table row of seven cells
    std::uint64_t rows_, bytes_;
};
class Units {
public:
    explicit Units(const Limits& limits) : budget(limits) {}
    void add(Unit unit) {
        budget.row();
        budget.text(unit.key.size() + unit.source.size() + unit.target.size() + unit.context.size() + unit.comment.size()
            + unit.plural.size() + unit.flags.size());
        items.push_back(std::move(unit));
    }
    Budget budget;
    std::vector<Unit> items;
};

struct Reading {
    explicit Reading(const Limits& limits) : units(limits) {}
    Units units;
    Counts counts;
    registry::Report report; // text facts, before the counts
};
[[nodiscard]] Decoded Finish(Reading&& reading);
template <class F> [[nodiscard]] Decoded GuardRead(Bytes source, const Limits& limits, F&& read) noexcept {
    try {
        if (source.size() > limits.maximumSourceBytes)
            return registry::DecodeFailure("source_limit", "The source file is larger than this conversion admits.");
        if (source.empty()) return registry::DecodeFailure("empty_source", "The source file is empty.");
        Reading reading(limits);
        read(reading);
        return Finish(std::move(reading));
    } catch (Error& e) {
        return registry::DecodeFailure(std::move(e.code), std::move(e.message));
    } catch (...) {
        return registry::DecodeFailure("allocation_failed", "The conversion ran out of memory.");
    }
}

// Output text with the byte budget checked on every append.
class Out {
public:
    explicit Out(const Limits& limits) : maximum_(limits.maximumOutputBytes) {}
    Out& operator<<(std::string_view text) {
        if (text.size() > maximum_ - text_.size()) Fail("output_limit", "The converted file is larger than this conversion admits.");
        text_ += text;
        return *this;
    }
    [[nodiscard]] const std::string& text() const noexcept { return text_; }
private:
    std::uint64_t maximum_;
    std::string text_;
};
struct Writing {
    std::vector<Unit> units;
    Counts counts;
    registry::Report report;
};
// Reads the table's rows; `required` names columns that must be present.
[[nodiscard]] Writing FromTable(const Table&, std::initializer_list<std::string_view> required, const Limits&);
[[nodiscard]] Encoded FinishWrite(Writing&&, const std::string& bytes);
template <class F> [[nodiscard]] Encoded GuardWrite(F&& write) noexcept {
    try {
        return write();
    } catch (Error& e) {
        return registry::EncodeFailure(std::move(e.code), std::move(e.message));
    } catch (...) {
        return registry::EncodeFailure("allocation_failed", "The conversion ran out of memory.");
    }
}

// ---- Text ----
enum class Charset { utf8, latin1, latin9, windows1252, utf16le, utf16be };
[[nodiscard]] std::optional<Charset> CharsetByName(std::string_view name);
[[nodiscard]] bool ValidUtf8(std::string_view) noexcept;
// Strict: throws "invalid_encoding". The result is valid UTF-8 without a byte order mark.
[[nodiscard]] std::string ToUtf8(std::string_view bytes, Charset);
[[nodiscard]] std::string Utf8ToUtf16Le(std::string_view, const Limits&); // with BOM
void AppendUtf8(std::string&, std::uint32_t codePoint);
[[nodiscard]] std::string_view Chars(Bytes) noexcept;
[[nodiscard]] std::string_view Trim(std::string_view) noexcept; // ASCII white space
[[nodiscard]] bool IsSpace(char) noexcept;
[[nodiscard]] int HexDigit(char) noexcept; // -1 when it is not one
[[nodiscard]] std::string Lower(std::string_view);
void Join(std::string& to, std::string_view text, std::string_view separator); // no-op for empty text
// Source prefix as text for sniffing: BOM removed, UTF-16 decoded, ends cut leniently.
[[nodiscard]] std::string SniffText(Bytes, std::size_t maximumBytes);

[[nodiscard]] std::vector<std::string> SplitFlags(std::string_view);
void AddFlag(std::string& flags, std::string_view flag);
[[nodiscard]] bool HasFlag(std::string_view flags, std::string_view flag);
[[nodiscard]] std::string LanguageTag(std::string_view text); // "" unless it is a plausible tag
[[nodiscard]] std::string HeaderField(std::string_view header, std::string_view name); // PO header line value

[[nodiscard]] inline bool IsHeader(const Unit& u) { return u.key.empty() && u.source.empty() && u.context.empty(); }
// Key and value of a row for formats that hold one value per key. `suffixPlurals` appends
// "[plural_index]"; a context is joined as "context|key".
[[nodiscard]] std::string SingleKey(const Unit&, bool suffixPlurals, Counts&);
[[nodiscard]] const std::string& SingleValue(const Unit&, Counts&);
// Removes header rows and rejects other rows without a key.
void DropHeaders(Writing&);
// CLDR category for form n of `count` numbered forms.
[[nodiscard]] std::string_view PluralCategory(std::size_t n, std::size_t count);
[[nodiscard]] int CategoryRank(std::string_view name) noexcept; // -1 when it is not a category
[[nodiscard]] bool ParseIndex(std::string_view text, std::size_t maximum, std::size_t& out);

inline constexpr std::size_t maximumPluralForms = 64;

// gettext pieces shared by PO and MO.
[[nodiscard]] Charset HeaderCharset(std::string_view header);
} // namespace arken::fmt::l10n::detail
