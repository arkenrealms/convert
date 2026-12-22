#include "common.hpp"
#include "arken_format_contract_v1/number_text.hpp"
#include <algorithm>
#include <array>
#include <limits>

namespace arken::fmt::plist::detail {
namespace {
bool Blank(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
bool SameText(std::string_view a, std::string_view lowered) {
    if (a.size() != lowered.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (Lower(a[i]) != lowered[i]) return false;
    return true;
}
std::string_view Trim(std::string_view text) {
    while (!text.empty() && Blank(text.front())) text.remove_prefix(1);
    while (!text.empty() && Blank(text.back())) text.remove_suffix(1);
    return text;
}

// The value of encoding="..." in an XML declaration, or empty.
std::string_view DeclaredEncoding(std::string_view text) {
    while (!text.empty() && Blank(text.front())) text.remove_prefix(1);
    if (!text.starts_with("<?xml") || text.size() < 6 || !Blank(text[5])) return {};
    const auto end = text.find("?>");
    if (end == std::string_view::npos) return {};
    const auto declaration = text.substr(0, end);
    auto at = declaration.find("encoding");
    if (at == std::string_view::npos) return {};
    at += 8;
    while (at < declaration.size() && Blank(declaration[at])) ++at;
    if (at >= declaration.size() || declaration[at] != '=') return {};
    ++at;
    while (at < declaration.size() && Blank(declaration[at])) ++at;
    if (at >= declaration.size() || (declaration[at] != '"' && declaration[at] != '\'')) return {};
    const auto close = declaration.find(declaration[at], at + 1);
    if (close == std::string_view::npos) return {};
    return declaration.substr(at + 1, close - at - 1);
}

void FromUtf16(std::string_view source, bool bigEndian, Budget& budget, std::string& out) {
    if (source.size() % 2) throw Stop{Error::truncated};
    budget.charge(std::uint64_t(source.size()) / 2 * 3, 0);
    out.reserve(source.size() / 2 * 3);
    const auto unit = [&](std::size_t i) {
        const auto a = static_cast<std::uint32_t>(static_cast<unsigned char>(source[i]));
        const auto b = static_cast<std::uint32_t>(static_cast<unsigned char>(source[i + 1]));
        return bigEndian ? (a << 8) | b : (b << 8) | a;
    };
    for (std::size_t i = 0; i < source.size(); i += 2) {
        std::uint32_t c = unit(i);
        if (c >= 0xd800 && c < 0xe000) {
            if (c >= 0xdc00 || i + 2 >= source.size()) throw Stop{Error::invalid_text};
            const auto low = unit(i + 2);
            if (low < 0xdc00 || low > 0xdfff) throw Stop{Error::invalid_text};
            c = 0x10000 + ((c - 0xd800) << 10) + (low - 0xdc00);
            i += 2;
        }
        AppendUtf8(out, c);
    }
}

void FromUtf32(std::string_view source, bool bigEndian, Budget& budget, std::string& out) {
    if (source.size() % 4) throw Stop{Error::truncated};
    budget.charge(source.size(), 0);
    out.reserve(source.size());
    for (std::size_t i = 0; i < source.size(); i += 4) {
        std::uint32_t c = 0;
        for (std::size_t j = 0; j < 4; ++j) c = (c << 8) | static_cast<unsigned char>(source[i + (bigEndian ? j : 3 - j)]);
        if (c > 0x10ffff || (c >= 0xd800 && c < 0xe000)) throw Stop{Error::invalid_text};
        AppendUtf8(out, c);
    }
}

// Sets text to the document as UTF-8 without a byte order mark.
void Transcode(std::string_view source, Budget& budget, ReadStatistics& statistics, std::string& storage, std::string_view& text) {
    const auto wide = [&](bool bigEndian) {
        FromUtf16(source, bigEndian, budget, storage);
        text = storage;
        statistics.encoding = bigEndian ? "utf-16be" : "utf-16le";
    };
    using namespace std::string_view_literals;
    const bool wideMark = source.starts_with("\xff\xfe\0\0"sv) || source.starts_with("\0\0\xfe\xff"sv);
    if (wideMark || source.starts_with("<\0\0\0"sv) || source.starts_with("\0\0\0<"sv)) {
        const bool bigEndian = source[0] == '\0';
        if (wideMark) source.remove_prefix(4);
        FromUtf32(source, bigEndian, budget, storage);
        text = storage;
        statistics.encoding = bigEndian ? "utf-32be" : "utf-32le";
        return;
    }
    if (source.starts_with("\xff\xfe") || source.starts_with("\xfe\xff")) {
        const bool bigEndian = source[0] == '\xfe';
        source.remove_prefix(2);
        wide(bigEndian);
        return;
    }
    if (source.starts_with("<\0"sv) || source.starts_with("\0<"sv)) {
        wide(source[0] == '\0');
        return;
    }
    statistics.encoding = "utf-8";
    const bool mark = source.starts_with("\xef\xbb\xbf");
    if (mark) source.remove_prefix(3);
    const auto declared = DeclaredEncoding(source);
    if (mark || declared.empty() || SameText(declared, "utf-8") || SameText(declared, "utf8")) {
        text = source;
        return;
    }
    if (SameText(declared, "us-ascii") || SameText(declared, "ascii")) {
        statistics.encoding = "us-ascii";
        text = source;
        for (std::size_t i = 0; i < source.size(); ++i)
            if (static_cast<unsigned char>(source[i]) >= 0x80) throw Stop{Error::invalid_text, i};
        return;
    }
    if (SameText(declared, "iso-8859-1") || SameText(declared, "latin1")) {
        statistics.encoding = "iso-8859-1";
        budget.charge(std::uint64_t(source.size()) * 2, 0);
        storage.reserve(source.size() * 2);
        for (const char c : source) AppendUtf8(storage, static_cast<unsigned char>(c));
        text = storage;
        return;
    }
    // "UTF-16" on a byte stream that plainly is not UTF-16: written by tools that re-encoded the
    // file but kept its declaration. Accepting it would be a guess.
    throw Stop{Error::unsupported_encoding};
}

enum class Tag : std::uint8_t { dict, array, key, string, integer, real, yes, no, date, data, plist, unknown };
Tag Lookup(std::string_view name) {
    static constexpr std::array<std::pair<std::string_view, Tag>, 11> tags = {{{"dict", Tag::dict}, {"array", Tag::array},
        {"key", Tag::key}, {"string", Tag::string}, {"integer", Tag::integer}, {"real", Tag::real}, {"true", Tag::yes},
        {"false", Tag::no}, {"date", Tag::date}, {"data", Tag::data}, {"plist", Tag::plist}}};
    for (const auto& [text, tag] : tags)
        if (text == name) return tag;
    return Tag::unknown;
}

class Reader {
public:
    Reader(std::string_view text, const ReadOptions& options, Budget& budget, ReadStatistics& statistics)
        : text_(text), options_(options), budget_(budget), statistics_(statistics) {}

    Value document() {
        checkCharacters();
        blanks(); // white space before the declaration is not XML, but Apple's reader skips it too
        if (starts("<?xml") && at_ + 5 < text_.size() && Blank(text_[at_ + 5])) skipPast("?>");
        miscellaneous();
        if (at_ == text_.size()) throw Stop{text_.empty() || !sawMarkup_ ? Error::not_a_property_list : Error::truncated, at_};
        if (text_[at_] != '<') {
            const char c = text_[at_];
            throw Stop{!sawMarkup_ && (c == '{' || c == '(' || c == '[' || c == '"' || c == '/') ? Error::unsupported_variant
                       : sawMarkup_ ? Error::unexpected_text : Error::not_a_property_list, at_};
        }
        if (starts("<!DOCTYPE")) {
            doctype();
            miscellaneous();
        }
        const auto start = at_;
        auto root = open();
        if (root.tag == Tag::unknown) throw Stop{Error::not_a_property_list, start};
        Value value;
        if (root.tag != Tag::plist) value = content(root, 1);
        else {
            if (root.empty) throw Stop{Error::empty_document, start};
            miscellaneous();
            if (starts("</")) throw Stop{Error::empty_document, at_};
            value = this->value(1);
            miscellaneous();
            if (!starts("</")) {
                need();
                throw Stop{text_[at_] == '<' ? Error::multiple_roots : Error::unexpected_text, at_};
            }
            close("plist");
        }
        miscellaneous();
        if (at_ != text_.size()) throw Stop{Error::trailing_content, at_};
        return value;
    }

private:
    struct Element {
        Tag tag = Tag::unknown;
        std::string_view name;
        bool empty = false; // <name/>
        std::size_t at = 0;
    };

    [[nodiscard]] bool starts(std::string_view what) const { return text_.substr(at_).starts_with(what); }
    void need() const {
        if (at_ >= text_.size()) throw Stop{Error::truncated, text_.size()};
    }
    void blanks() {
        while (at_ < text_.size() && Blank(text_[at_])) ++at_;
    }
    void skipPast(std::string_view end) {
        const auto found = text_.find(end, at_);
        if (found == std::string_view::npos) throw Stop{Error::truncated, text_.size()};
        at_ = found + end.size();
        sawMarkup_ = true;
    }
    // Well-formed UTF-8 and no NUL. Other control characters are outside XML 1.0, but Apple's
    // writer emits them unescaped and its reader accepts them, so they are kept and counted.
    void checkCharacters() {
        for (std::size_t i = 0; i < text_.size();) {
            const auto c = static_cast<unsigned char>(text_[i]);
            if (c < 0x80) {
                if (c < 0x20 && !Blank(text_[i])) {
                    if (!c) throw Stop{Error::invalid_text, i};
                    ++statistics_.controlCharacters;
                }
                ++i;
                continue;
            }
            const auto length = SequenceLength(text_, i);
            if (!length) throw Stop{Error::invalid_text, i};
            if (length == 3 && CodePoint(text_, i, 3) >= 0xfffe) ++statistics_.controlCharacters;
            i += length;
        }
    }
    bool commentOrInstruction() {
        if (starts("<!--")) {
            at_ += 4;
            skipPast("-->");
            ++statistics_.comments;
            return true;
        }
        if (starts("<?")) {
            if (starts("<?xml") && at_ + 5 < text_.size() && Blank(text_[at_ + 5])) throw Stop{Error::syntax_error, at_};
            skipPast("?>");
            ++statistics_.instructions;
            return true;
        }
        return false;
    }
    void miscellaneous() {
        do blanks();
        while (commentOrInstruction());
    }
    // Skips <!DOCTYPE ... [ ... ]> without interpreting anything in it.
    void doctype() {
        at_ += 9;
        bool inside = false;
        for (;;) {
            need();
            const char c = text_[at_];
            if (c == '"' || c == '\'') {
                const auto end = text_.find(c, at_ + 1);
                if (end == std::string_view::npos) throw Stop{Error::truncated, text_.size()};
                at_ = end + 1;
            } else if (inside && starts("<!--")) {
                at_ += 4;
                skipPast("-->");
            } else if (inside && starts("<?")) {
                skipPast("?>");
            } else if (c == '[') {
                if (inside) throw Stop{Error::syntax_error, at_};
                inside = statistics_.internalSubset = true;
                ++at_;
            } else if (c == ']') {
                if (!inside) throw Stop{Error::syntax_error, at_};
                inside = false;
                ++at_;
            } else {
                if (!inside && c == '<') throw Stop{Error::syntax_error, at_};
                ++at_;
                if (c == '>' && !inside) return;
            }
        }
    }
    // Reads a start tag at '<'.
    Element open() {
        Element element;
        need();
        element.at = at_;
        if (text_[at_] != '<') throw Stop{Error::unexpected_text, at_};
        ++at_;
        const auto start = at_;
        while (at_ < text_.size() && !Blank(text_[at_]) && text_[at_] != '>' && text_[at_] != '/' && text_[at_] != '<') ++at_;
        need();
        element.name = text_.substr(start, at_ - start);
        element.tag = Lookup(element.name);
        if (element.name.empty() || element.name.front() == '!') throw Stop{Error::syntax_error, element.at};
        for (;;) {
            const auto before = at_;
            blanks();
            need();
            if (text_[at_] == '>') {
                ++at_;
                return element;
            }
            if (text_[at_] == '/') {
                ++at_;
                need();
                if (text_[at_] != '>') throw Stop{Error::syntax_error, at_};
                ++at_;
                element.empty = true;
                return element;
            }
            if (before == at_) throw Stop{Error::syntax_error, at_};
            attribute(element.tag);
        }
    }
    void attribute(Tag tag) {
        const auto start = at_;
        while (at_ < text_.size() && !Blank(text_[at_]) && std::string_view("=/><\"'").find(text_[at_]) == std::string_view::npos) ++at_;
        const auto name = text_.substr(start, at_ - start);
        blanks();
        need();
        if (name.empty() || text_[at_] != '=') throw Stop{Error::syntax_error, at_};
        ++at_;
        blanks();
        need();
        const char quote = text_[at_];
        if (quote != '"' && quote != '\'') throw Stop{Error::syntax_error, at_};
        const auto end = text_.find(quote, at_ + 1);
        if (end == std::string_view::npos) throw Stop{Error::truncated, text_.size()};
        const auto bad = text_.substr(at_ + 1, end - at_ - 1).find('<');
        if (bad != std::string_view::npos) throw Stop{Error::syntax_error, at_ + 1 + bad};
        at_ = end + 1;
        if (tag != Tag::plist || name != "version") ++statistics_.attributes;
    }
    // Reads </name> at "</".
    void close(std::string_view name) {
        const auto start = at_;
        at_ += 2;
        const auto found = text_.substr(at_);
        if (!found.starts_with(name)) throw Stop{name.starts_with(found) ? Error::truncated : Error::syntax_error, start};
        at_ += name.size();
        blanks();
        need();
        if (text_[at_] != '>') throw Stop{Error::syntax_error, start};
        ++at_;
    }
    void append(std::string& out, std::string_view run) {
        budget_.charge(run.size(), at_);
        out.append(run);
    }
    void reference(std::string& out) {
        const auto start = at_;
        const auto end = text_.substr(at_, 16).find(';');
        if (end == std::string_view::npos) throw Stop{text_.size() - at_ < 16 ? Error::truncated : Error::syntax_error, start};
        const auto name = text_.substr(at_ + 1, end - 1);
        at_ += end + 1;
        if (!name.empty() && name.front() == '#') {
            const bool hexadecimal = name.size() > 1 && name[1] == 'x';
            const auto digits = name.substr(hexadecimal ? 2 : 1);
            std::uint32_t c = 0;
            const auto parsed = std::from_chars(digits.data(), digits.data() + digits.size(), c, hexadecimal ? 16 : 10);
            if (digits.empty() || parsed.ec != std::errc{} || parsed.ptr != digits.data() + digits.size())
                throw Stop{Error::syntax_error, start};
            if (!c || c > 0x10ffff || (c >= 0xd800 && c < 0xe000)) throw Stop{Error::invalid_text, start};
            if (c < 0x20 && c != '\t' && c != '\n' && c != '\r') ++statistics_.controlCharacters;
            budget_.charge(4, start);
            AppendUtf8(out, c);
            return;
        }
        static constexpr std::array<std::pair<std::string_view, std::string_view>, 5> entities = {
            {{"lt", "<"}, {"gt", ">"}, {"amp", "&"}, {"quot", "\""}, {"apos", "'"}}};
        for (const auto& [entity, value] : entities)
            if (entity == name) {
                append(out, value);
                return;
            }
        throw Stop{Error::unsupported_entity, start};
    }
    // XML line end normalisation: CR LF and CR become LF.
    void appendLines(std::string& out, std::string_view run) {
        for (;;) {
            const auto at = run.find('\r');
            append(out, run.substr(0, at));
            if (at == std::string_view::npos) return;
            append(out, "\n");
            run.remove_prefix(at + (at + 1 < run.size() && run[at + 1] == '\n' ? 2 : 1));
        }
    }
    // Character data up to and including the end tag of element.
    std::string characters(const Element& element) {
        std::string out;
        if (element.empty) return out;
        for (;;) {
            const auto start = at_;
            at_ = std::min(text_.find_first_of("<&", at_), text_.size());
            appendLines(out, text_.substr(start, at_ - start));
            need();
            if (text_[at_] == '&') {
                reference(out);
            } else if (starts("</")) {
                close(element.name);
                return out;
            } else if (starts("<![CDATA[")) {
                const auto end = text_.find("]]>", at_ + 9);
                if (end == std::string_view::npos) throw Stop{Error::truncated, text_.size()};
                appendLines(out, text_.substr(at_ + 9, end - at_ - 9));
                at_ = end + 3;
            } else if (!commentOrInstruction()) {
                const auto at = at_;
                const auto inner = open();
                throw Stop{inner.tag == Tag::unknown ? Error::unknown_element : Error::unexpected_element, at};
            }
        }
    }

    Value value(std::uint32_t depth) {
        const auto element = open();
        return content(element, depth);
    }
    Value content(const Element& element, std::uint32_t depth) {
        budget_.node(element.at);
        switch (element.tag) {
            case Tag::dict: return dictionary(element, depth);
            case Tag::array: return array(element, depth);
            case Tag::string: return Value::Text(characters(element));
            case Tag::yes:
            case Tag::no:
                if (!element.empty) {
                    miscellaneous();
                    need();
                    if (!starts("</")) throw Stop{text_[at_] == '<' ? Error::unexpected_element : Error::unexpected_text, at_};
                    close(element.name);
                }
                return Value::Boolean(element.tag == Tag::yes);
            case Tag::integer: return integer(characters(element), element.at);
            case Tag::real: return real(characters(element), element.at);
            case Tag::date: return date(characters(element), element.at);
            case Tag::data: return data(characters(element), element.at);
            case Tag::key:
            case Tag::plist: throw Stop{Error::unexpected_element, element.at};
            case Tag::unknown: break;
        }
        throw Stop{Error::unknown_element, element.at};
    }
    Value array(const Element& element, std::uint32_t depth) {
        budget_.enter(depth, element.at);
        auto out = Value::Array();
        if (element.empty) return out;
        for (;;) {
            miscellaneous();
            if (starts("</")) {
                close(element.name);
                return out;
            }
            budget_.grow(out.array, at_);
            out.array.push_back(value(depth + 1));
        }
    }
    Value dictionary(const Element& element, std::uint32_t depth) {
        budget_.enter(depth, element.at);
        auto out = Value::Object();
        if (element.empty) return out;
        for (;;) {
            miscellaneous();
            if (starts("</")) {
                close(element.name);
                ResolveDuplicates(out.object, options_.duplicateNames, statistics_.duplicateNames, element.at);
                return out;
            }
            const auto key = open();
            if (key.tag != Tag::key) throw Stop{key.tag == Tag::unknown ? Error::unknown_element : Error::missing_key, key.at};
            budget_.grow(out.object, at_);
            Member member;
            member.name = characters(key);
            miscellaneous();
            if (starts("</")) throw Stop{Error::missing_value, key.at};
            const auto next = open();
            if (next.tag == Tag::key) throw Stop{Error::missing_value, key.at};
            member.value = content(next, depth + 1);
            out.object.push_back(std::move(member));
        }
    }

    static Value integer(const std::string& literal, std::size_t at) {
        auto text = Trim(literal);
        const bool negative = text.starts_with('-');
        if (negative || text.starts_with('+')) text.remove_prefix(1);
        int base = 10;
        if (text.starts_with("0x") || text.starts_with("0X")) {
            base = 16;
            text.remove_prefix(2);
        }
        std::uint64_t value = 0;
        const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value, base);
        if (parsed.ec == std::errc::invalid_argument || parsed.ptr != text.data() + text.size()) throw Stop{Error::invalid_integer, at};
        constexpr std::uint64_t lowest = std::uint64_t(1) << 63;
        if (parsed.ec != std::errc{} || (negative && value > lowest)) throw Stop{Error::integer_range, at};
        if (!negative) return Value::Unsigned(value);
        return Value::Integer(value == lowest ? INT64_MIN : -static_cast<std::int64_t>(value));
    }
    Value real(const std::string& literal, std::size_t at) {
        auto text = Trim(literal);
        bool negative = false;
        if (text.starts_with('-') || text.starts_with('+')) {
            negative = text.front() == '-';
            text.remove_prefix(1);
        }
        constexpr double infinity = std::numeric_limits<double>::infinity();
        if (SameText(text, "infinity") || SameText(text, "inf")) return Value::Real(negative ? -infinity : infinity);
        if (SameText(text, "nan")) return Value::Real(std::numeric_limits<double>::quiet_NaN());
        if (text.empty() || !((text.front() >= '0' && text.front() <= '9') || text.front() == '.')) throw Stop{Error::invalid_real, at};
        double value = 0;
        const auto parsed = arken::number_text::FromChars(text.data(), text.data() + text.size(), value);
        if (parsed.ec == std::errc::invalid_argument || parsed.ptr != text.data() + text.size()) throw Stop{Error::invalid_real, at};
        // Position of the first significant digit relative to the decimal point, and the digit count.
        const auto mantissa = text.substr(0, text.find_first_of("eE"));
        const auto point = std::min(mantissa.find('.'), mantissa.size());
        const auto first = mantissa.find_first_of("123456789"), last = mantissa.find_last_of("123456789");
        if (first != std::string_view::npos) {
            const auto digits = last - first + 1 - (first < point && point < last ? 1 : 0);
            if (digits > 17) ++statistics_.realsRounded;
        }
        if (parsed.ec == std::errc::result_out_of_range) {
            // Too large or too small: decided by the decimal exponent of the leading digit. The
            // exponent text may itself be out of range; then its sign decides.
            bool small = point <= first;
            if (mantissa.size() < text.size()) {
                auto exponent = text.substr(mantissa.size() + 1);
                const bool down = exponent.starts_with('-');
                if (down || exponent.starts_with('+')) exponent.remove_prefix(1);
                std::int64_t power = 0;
                if (std::from_chars(exponent.data(), exponent.data() + exponent.size(), power).ec != std::errc{}
                    || power > std::int64_t(1) << 40) power = std::int64_t(1) << 40;
                const auto leading = first < point ? static_cast<std::int64_t>(point - first) : -static_cast<std::int64_t>(first - point);
                small = leading + (down ? -power : power) < 0;
            }
            if (!small) throw Stop{Error::real_range, at};
            ++statistics_.realsUnderflowed;
            value = 0;
        }
        return Value::Real(negative ? -value : value);
    }
    Value date(const std::string& literal, std::size_t at) {
        Instant instant;
        DateTraits traits;
        const auto parsed = ParseDate(Trim(literal), instant, traits);
        if (parsed == DateParse::outOfRange) throw Stop{Error::date_range, at};
        if (parsed != DateParse::ok || traits.noOffset) throw Stop{Error::invalid_date, at};
        statistics_.datesCompleted += traits.completed;
        statistics_.datesRounded += traits.rounded;
        auto text = FormatDate(instant);
        budget_.charge(text.size(), at);
        return Value::Timestamp(std::move(text));
    }
    Value data(const std::string& literal, std::size_t at) {
        std::vector<std::byte> out;
        budget_.charge(literal.size() / 4 * 3 + 3, at);
        out.reserve(literal.size() / 4 * 3 + 3);
        std::uint32_t group = 0;
        unsigned count = 0, padding = 0;
        for (const char c : literal) {
            if (Blank(c)) continue;
            unsigned digit = 0;
            if (c >= 'A' && c <= 'Z') digit = static_cast<unsigned>(c - 'A');
            else if (c >= 'a' && c <= 'z') digit = static_cast<unsigned>(c - 'a') + 26;
            else if (c >= '0' && c <= '9') digit = static_cast<unsigned>(c - '0') + 52;
            else if (c == '+') digit = 62;
            else if (c == '/') digit = 63;
            else if (c == '=') {
                if (++padding > 2) throw Stop{Error::invalid_base64, at};
                continue;
            } else throw Stop{Error::invalid_base64, at};
            if (padding) throw Stop{Error::invalid_base64, at};
            group = (group << 6) | digit;
            if (++count == 4) {
                for (int shift = 16; shift >= 0; shift -= 8) out.push_back(std::byte((group >> shift) & 0xff));
                group = 0;
                count = 0;
            }
        }
        // Padding only marks the end, so a missing or excess '=' loses nothing. Real files have both.
        if (count == 1) throw Stop{Error::invalid_base64, at};
        if ((count + padding) % 4) ++statistics_.paddingRepaired;
        if (count >= 2) out.push_back(std::byte((group >> (count * 6 - 8)) & 0xff));
        if (count == 3) out.push_back(std::byte((group >> 2) & 0xff));
        return Value::Bytes(std::move(out));
    }

    std::string_view text_;
    const ReadOptions& options_;
    Budget& budget_;
    ReadStatistics& statistics_;
    std::size_t at_ = 0;
    bool sawMarkup_ = false;
};
}

Value ReadXml(std::string_view source, const ReadOptions& options, Budget& budget, ReadStatistics& statistics,
              std::string& storage, std::string_view& text) {
    Transcode(source, budget, statistics, storage, text);
    return Reader(text, options, budget, statistics).document();
}
} // namespace arken::fmt::plist::detail
