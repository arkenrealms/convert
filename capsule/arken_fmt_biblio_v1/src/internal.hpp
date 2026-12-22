#pragma once
#include "arken_fmt_biblio_v1/biblio.hpp"
#include <array>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace arken::fmt::biblio::detail {
namespace models = arken::file_conversion::v1::models;
using Kind = models::ValueKind;

// Private control flow: every public function converts it into a typed failure.
struct Stop {
    std::string code, message;
};
[[noreturn]] void Fail(std::string code, std::string message);

// Report entries in first-use order: counters, texts and capped lists of names.
class Tally {
public:
    void add(std::string_view name, std::uint64_t count = 1);
    void set(std::string_view name, std::string value);
    void name(std::string_view list, std::string_view value); // distinct values, at most 32 shown
    [[nodiscard]] Report report() const;

private:
    struct Entry {
        std::string name;
        std::uint64_t count = 0;
        std::vector<std::string> values;
        bool text = false;
    };
    Entry& entry(std::string_view name, bool text);
    std::vector<Entry> entries_;
};
struct Context {
    explicit Context(const Limits& l) : limits(l) {}
    const Limits& limits;
    std::uint64_t bytes = 0, items = 0, entries = 0;
    Tally tally;
    void text(std::uint64_t size); // charge text before keeping a copy
    void node();                   // charge one model value
    void entry();                  // charge one reference
};

// Text ------------------------------------------------------------------------------------
[[nodiscard]] std::string DecodeSource(Bytes, Context&); // UTF-8 (BOM), UTF-16 with BOM, else Windows-1252; '\n' lines
[[nodiscard]] bool ValidUtf8(std::string_view);
void AppendUtf8(std::string&, char32_t);
[[nodiscard]] char32_t NextCodePoint(std::string_view, std::size_t& at); // valid UTF-8 only
[[nodiscard]] std::string_view Trim(std::string_view);
[[nodiscard]] std::string Lower(std::string_view); // ASCII
[[nodiscard]] std::string Collapse(std::string_view); // whitespace runs become one space, trimmed
[[nodiscard]] bool StartsWithNoCase(std::string_view text, std::string_view prefix);
inline bool IsSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }
inline bool IsDigit(char c) { return c >= '0' && c <= '9'; }
inline bool IsAlpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
[[nodiscard]] std::string PlainDoi(std::string_view); // without https://doi.org/ or doi:
[[nodiscard]] bool LooksLikeUrl(std::string_view);
// Keyword list text: ", " joined, "; " when a keyword holds a comma.
[[nodiscard]] std::string JoinKeywords(const std::vector<std::string>&);
[[nodiscard]] std::vector<std::string> SplitKeywords(std::string_view);
// "ISSN" for eight digits, "ISBN" for nine, ten or thirteen, otherwise empty.
[[nodiscard]] std::string_view SerialVariable(std::string_view);

// Values ----------------------------------------------------------------------------------
[[nodiscard]] const Value* Find(const Value& object, std::string_view name);
[[nodiscard]] std::string_view TextOf(const Value& object, std::string_view name); // empty when absent
void Put(Context&, Value& object, std::string_view name, Value value);
void PutText(Context&, Value& object, std::string_view name, std::string text); // skips empty text
// Foreign fields kept as custom["<format>:<field>"], one text or an array of texts.
// Tagged fields of one record in name order (RIS, MEDLINE); what no variable takes becomes custom.
using Tags = std::map<std::string, std::vector<std::string>, std::less<>>;
[[nodiscard]] std::string TakeTag(Tags&, std::string_view tag); // the first value, removed; empty when absent
// Gives the variable the first value of the first of these tags when it has none yet.
void PutTag(Context&, Value& item, Tags&, std::string_view variable, std::initializer_list<std::string_view> tags);
class Custom;
void KeepTags(Context&, Custom&, Tags&, std::string_view prefix, const Value& item); // repeated known values are merged
class Custom {
public:
    void add(Context&, std::string name, std::string value);
    void store(Context&, Value& item);
private:
    std::map<std::string, std::vector<std::string>> values_;
};
// Gives items without an id a deterministic one (first author or title word, year), unique in the file.
void AssignIds(Context&, Value& items);
[[nodiscard]] std::string AsciiFold(std::string_view, std::size_t maximum); // lowercase letters and digits only

// Dates -----------------------------------------------------------------------------------
struct DatePart {
    int year = 0, month = 0, day = 0; // 0: absent (hasYear for the year); months 21..24 are seasons
    bool hasYear = false;
};
struct Date {
    std::vector<DatePart> parts; // one date or a range of two; a second year 0 leaves the range open
    bool circa = false;
    std::string literal; // when it could not be parsed
    [[nodiscard]] bool empty() const { return parts.empty() && literal.empty(); }
};
[[nodiscard]] bool ValidDay(int month, int day);
[[nodiscard]] std::optional<Date> ParseIsoDate(std::string_view);   // EDTF level 0/1 subset, ranges
[[nodiscard]] std::optional<Date> ParseLooseDate(std::string_view); // ISO or "2004 Nov-Dec", "19 April 2016", "Mar 3" (no year)
[[nodiscard]] std::optional<Date> ParseYear(std::string_view);      // "1999", "1999/2000", "c. 1999", "[1999]"
[[nodiscard]] Value DateValue(Context&, const Date&);
[[nodiscard]] Date DateFrom(const Value&);
[[nodiscard]] std::string FormatIsoDate(const Date&); // literal text when there are no parts

// Names -----------------------------------------------------------------------------------
struct Name {
    std::string family, given, suffix, dropping, nonDropping, literal;
    [[nodiscard]] bool empty() const { return family.empty() && given.empty() && literal.empty(); }
};
[[nodiscard]] Value NameValue(Context&, const Name&);
[[nodiscard]] Name NameFrom(const Value&);
[[nodiscard]] Name ParseInvertedName(std::string_view); // "Family, Given, Suffix"; no comma: literal
void PutNames(Context&, Value& item, std::string_view variable, const std::vector<Name>&);
void AppendName(Context&, Value& item, std::string_view variable, const Name&);

// CSL ---------------------------------------------------------------------------------------
enum class Variable : std::uint8_t { unknown, id, type, names, date, text, custom, list };
[[nodiscard]] Variable VariableClass(std::string_view);
[[nodiscard]] bool KnownType(std::string_view);
[[nodiscard]] Value NormaliseCsl(Context&, const Value&); // always an array of valid items

// JSON --------------------------------------------------------------------------------------
[[nodiscard]] Value ParseJson(Context&, std::string_view);
[[nodiscard]] std::string WriteJson(Context&, const Value&);

// TeX ---------------------------------------------------------------------------------------
[[nodiscard]] std::string DecodeTex(Context&, std::string_view, bool keepCase = false, bool plainSpaces = false);
[[nodiscard]] std::string DecodeTexVerbatim(std::string_view); // URLs, DOIs, file names
struct TexEncoding {
    bool ascii = true, protectCase = false;
};
void EncodeTex(Context&, std::string& out, std::string_view text, const TexEncoding&);
[[nodiscard]] bool BalancedBraces(std::string_view);
[[nodiscard]] char32_t BaseLetter(char32_t); // without diacritics
[[nodiscard]] std::string_view BibtexToCslType(std::string_view entryType); // empty when unknown
// The entry type that the writer chooses for a CSL type; "misc" when BibTeX has none.
[[nodiscard]] std::string_view StandardEntryType(std::string_view cslType, std::string_view genre, bool biblatex);
[[nodiscard]] bool BookLike(std::string_view cslType);    // "number" is a series number
[[nodiscard]] bool ArticleLike(std::string_view cslType); // "number" is an issue
[[nodiscard]] bool StartsLower(std::string_view text); // first letter is lowercase

// Boundary ------------------------------------------------------------------------------------
[[nodiscard]] std::vector<std::byte> ToBytes(const Context&, std::string_view);
void CheckOutput(const Context&, std::size_t size);
template <class Work> [[nodiscard]] ReadResult Reading(Bytes source, const Limits& limits, Work work) {
    ReadResult result;
    try {
        Context context(limits);
        if (source.size() > limits.maximumSourceBytes) Fail("source_limit", "The bibliography is larger than this conversion admits.");
        if (source.empty()) Fail("empty_source", "The bibliography is empty.");
        const auto text = DecodeSource(source, context);
        result.items = work(context, text);
        result.report.emplace_back("references", std::to_string(result.items.array.size()));
        const auto rest = context.tally.report();
        result.report.insert(result.report.end(), rest.begin(), rest.end());
    } catch (const Stop& stop) {
        result = {};
        result.failure = Failure{stop.code, stop.message};
    } catch (const std::bad_alloc&) {
        result = {};
        result.failure = Failure{"allocation_failed", "The bibliography needs more memory than is available."};
    }
    return result;
}
template <class Work> [[nodiscard]] WriteResult Writing(const Value& source, const Limits& limits, Work work) {
    WriteResult result;
    try {
        Context context(limits);
        const auto items = NormaliseCsl(context, source);
        result.bytes = ToBytes(context, work(context, items));
        result.report.emplace_back("references_written", std::to_string(items.array.size()));
        const auto rest = context.tally.report();
        result.report.insert(result.report.end(), rest.begin(), rest.end());
    } catch (const Stop& stop) {
        result = {};
        result.failure = Failure{stop.code, stop.message};
    } catch (const std::bad_alloc&) {
        result = {};
        result.failure = Failure{"allocation_failed", "The bibliography needs more memory than is available."};
    }
    return result;
}
} // namespace arken::fmt::biblio::detail
