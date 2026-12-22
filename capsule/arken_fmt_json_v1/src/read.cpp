#include "arken_fmt_json_v1/json.hpp"
#include "arken_format_contract_v1/number_text.hpp"
#include "identifier_ranges.hpp"
#include "unicode.hpp"
#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <new>

namespace arken::fmt::json {
namespace {
using detail::AppendUtf8;
constexpr std::uint32_t kReplacement = 0xfffd;

bool Digit(char c) noexcept { return c >= '0' && c <= '9'; }
int Hex(char c) noexcept {
    if (Digit(c)) return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
template <std::size_t N> bool InRanges(const detail::Range (&ranges)[N], std::uint32_t c) noexcept {
    const auto* found = std::lower_bound(std::begin(ranges), std::end(ranges), c,
        [](const detail::Range& range, std::uint32_t value) { return range.last < value; });
    return found != std::end(ranges) && found->first <= c;
}
bool IdentifierStart(std::uint32_t c) noexcept {
    if (c < 0x80) return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '$' || c == '_';
    return InRanges(detail::identifierStart, c);
}
bool IdentifierPart(std::uint32_t c) noexcept {
    if (c < 0x80) return IdentifierStart(c) || (c >= '0' && c <= '9');
    return c == 0x200c || c == 0x200d || IdentifierStart(c) || InRanges(detail::identifierPartOnly, c);
}
// JSON5 WhiteSpace and LineTerminator above U+007F.
bool WideSpace(std::uint32_t c) noexcept {
    return c == 0xa0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200a) || c == 0x2028 || c == 0x2029
        || c == 0x202f || c == 0x205f || c == 0x3000 || c == 0xfeff;
}

class Reader {
public:
    Reader(const ReadOptions& options, const Limits& limits, ReadStatistics& statistics)
        : options_(options), limits_(limits), statistics_(statistics),
          maximumDepth_(std::min<std::uint32_t>(limits.maximumDepth, arken::file_conversion::v1::models::maximumValueDepth)),
          json5_(options.dialect == Dialect::json5),
          comments_(json5_ || options.dialect == Dialect::jsonc) {}

    Error error = Error::none;
    std::string_view text;    // the whole document as UTF-8, without a byte order mark
    std::size_t position = 0; // of the failure once error is set

    bool run(std::span<const std::byte> source, Value& root) {
        if (!load(source)) return false;
        end_ = text.size();
        if (options_.dialect == Dialect::ndjson) return lines(root);
        if (!skip()) return false;
        if (at_ == end_) return fail(Error::empty_document);
        if (!node() || !value(root, 0) || !skip()) return false;
        if (at_ != end_) return fail(Error::trailing_content);
        return true;
    }

private:
    bool fail(Error e) { return fail(e, at_); }
    bool fail(Error e, std::size_t where) {
        // Nothing is left to read: the source stops inside a value.
        if (where >= end_ && (e == Error::syntax_error || e == Error::invalid_number || e == Error::invalid_escape))
            e = Error::truncated;
        if (e == Error::truncated && end_ < text.size()) e = Error::value_spans_lines;
        error = e;
        position = where;
        return false;
    }
    bool charge(std::uint64_t bytes) {
        if (bytes > limits_.maximumModelBytes - used_) return fail(Error::model_limit);
        used_ += bytes;
        return true;
    }
    bool node() {
        if (statistics_.values >= limits_.maximumNodes) return fail(Error::item_limit);
        ++statistics_.values;
        return true;
    }
    // Appends one element after checking that the grown block fits next to the old one.
    template <class T> T* append(std::vector<T>& items) {
        if (items.size() == items.capacity()) {
            const std::uint64_t held = std::uint64_t(items.capacity()) * sizeof(T);
            const std::uint64_t grown = held ? held * 2 : sizeof(T);
            if (!charge(grown)) return nullptr;
            items.reserve(static_cast<std::size_t>(grown / sizeof(T)));
            used_ -= held;
        }
        items.emplace_back();
        return &items.back();
    }

    // ---- Encoding -------------------------------------------------------------------------
    bool load(std::span<const std::byte> source) {
        const auto unit = [&](std::size_t i) { return i < source.size() ? std::to_integer<unsigned>(source[i]) : 0x100u; };
        if (unit(0) == 0xff && unit(1) == 0xfe && unit(2) == 0 && unit(3) == 0) return convert(source, 4, false, "utf-32le");
        if (unit(0) == 0 && unit(1) == 0 && unit(2) == 0xfe && unit(3) == 0xff) return convert(source, 4, true, "utf-32be");
        if (unit(0) == 0xff && unit(1) == 0xfe) return convert(source, 2, false, "utf-16le");
        if (unit(0) == 0xfe && unit(1) == 0xff) return convert(source, 2, true, "utf-16be");
        text = std::string_view(reinterpret_cast<const char*>(source.data()), source.size());
        if (text.starts_with("\xef\xbb\xbf")) {
            statistics_.byteOrderMark = true;
            text.remove_prefix(3);
        }
        end_ = text.size();
        // No JSON text starts with or has a NUL as its second byte unless it is UTF-16/32.
        if ((text.size() >= 2 && (text[0] == '\0') != (text[1] == '\0')) || text.starts_with(std::string_view("\0\0\0", 3)))
            return fail(Error::unsupported_encoding, 0);
        const auto valid = detail::ValidPrefix(text);
        return valid == text.size() || fail(Error::invalid_utf8, valid);
    }
    bool convert(std::span<const std::byte> source, std::size_t width, bool big, std::string_view name) {
        statistics_.byteOrderMark = true;
        statistics_.encoding = name;
        const auto unit = [&](std::size_t at) {
            std::uint32_t c = 0;
            for (std::size_t i = 0; i < width; ++i)
                c |= std::to_integer<std::uint32_t>(source[at + i]) << (8 * (big ? width - 1 - i : i));
            return c;
        };
        // UTF-16 grows by at most 3 bytes per 2, UTF-32 never grows.
        const std::uint64_t bound = width == 2 ? source.size() / 2 * 3 : source.size();
        if (!charge(bound)) return false;
        converted_.reserve(static_cast<std::size_t>(bound));
        const auto bad = [&] {
            text = converted_;
            end_ = text.size();
            return fail(Error::invalid_utf8, end_);
        };
        if (source.size() % width) return bad();
        for (std::size_t at = width; at < source.size(); at += width) {
            std::uint32_t c = unit(at);
            if (width == 2 && c >= 0xd800 && c < 0xdc00 && at + 4 <= source.size()) {
                const std::uint32_t low = unit(at + 2);
                if (low >= 0xdc00 && low < 0xe000) {
                    c = 0x10000 + ((c - 0xd800) << 10) + (low - 0xdc00);
                    at += 2;
                }
            }
            if (c > 0x10ffff || (c >= 0xd800 && c < 0xe000)) return bad();
            AppendUtf8(converted_, c);
        }
        text = converted_;
        return true;
    }

    // ---- NDJSON ---------------------------------------------------------------------------
    bool lines(Value& root) {
        if (!node()) return false;
        if (maximumDepth_ == 0) return fail(Error::depth_limit);
        root = Value::Array();
        statistics_.depth = 1;
        std::size_t start = 0;
        while (start < text.size()) {
            const auto newline = text.find('\n', start);
            end_ = newline == std::string_view::npos ? text.size() : newline;
            at_ = start;
            if (!skip()) return false;
            if (at_ == end_) {
                ++statistics_.blankLines;
            } else {
                if (!node()) return false;
                auto* item = append(root.array);
                if (!item || !value(*item, 1) || !skip()) return false;
                if (at_ != end_) return fail(Error::trailing_content);
            }
            start = newline == std::string_view::npos ? text.size() : newline + 1;
        }
        return true;
    }

    // ---- White space and comments -----------------------------------------------------------
    bool skip() {
        while (at_ < end_) {
            const char c = text[at_];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                ++at_;
            } else if (json5_ && (c == '\v' || c == '\f')) {
                ++at_;
            } else if (json5_ && static_cast<unsigned char>(c) >= 0x80) {
                const auto length = detail::SequenceLength(text, at_);
                if (!WideSpace(detail::CodePoint(text, at_, length))) return true;
                at_ += length;
            } else if (comments_ && c == '/') {
                if (!comment()) return false;
            } else {
                return true;
            }
        }
        return true;
    }
    bool comment() {
        const std::size_t start = at_;
        if (at_ + 1 >= end_) return fail(Error::truncated, end_);
        if (text[at_ + 1] == '*') {
            const auto close = text.find("*/", at_ + 2);
            if (close == std::string_view::npos) return fail(Error::unterminated_comment, start);
            at_ = close + 2;
        } else if (text[at_ + 1] == '/') {
            at_ += 2;
            while (at_ < end_ && text[at_] != '\n' && text[at_] != '\r' && !(json5_ && lineSeparator(at_))) ++at_;
        } else {
            return fail(Error::syntax_error, at_ + 1);
        }
        ++statistics_.comments;
        return true;
    }
    // U+2028 or U+2029
    bool lineSeparator(std::size_t at) const noexcept {
        return at + 2 < end_ && text[at] == '\xe2' && text[at + 1] == '\x80' && (text[at + 2] == '\xa8' || text[at + 2] == '\xa9');
    }

    // ---- Values ---------------------------------------------------------------------------
    // Recursion is bounded by maximumDepth_ (at most 256): only containers recurse.
    bool value(Value& out, std::uint32_t depth) {
        if (at_ >= end_) return fail(Error::truncated);
        const char c = text[at_];
        switch (c) {
            case '{': return enter(depth) && object(out, depth + 1);
            case '[': return enter(depth) && array(out, depth + 1);
            case '"': out.kind = ValueKind::text; return string(out.text);
            case '\'':
                if (!json5_) return fail(Error::syntax_error);
                out.kind = ValueKind::text;
                return string(out.text);
            case 't': out = Value::Boolean(true); return word("true");
            case 'f': out = Value::Boolean(false); return word("false");
            case 'n': return word("null");
            default: break;
        }
        if (c == '-' || Digit(c)) return json5_ ? number5(out) : number(out);
        if (json5_ && (c == '+' || c == '.' || c == 'I' || c == 'N')) return number5(out);
        return fail(Error::syntax_error);
    }
    bool enter(std::uint32_t depth) {
        if (depth >= maximumDepth_) return fail(Error::depth_limit);
        statistics_.depth = std::max(statistics_.depth, depth + 1);
        return true;
    }
    bool word(std::string_view expected) {
        for (const char c : expected) {
            if (at_ >= end_ || text[at_] != c) return fail(Error::syntax_error);
            ++at_;
        }
        return true;
    }
    // After an element: consumes "," or the closing bracket. done reports the closing bracket.
    bool next(char close, bool& done) {
        if (!skip()) return false;
        if (at_ >= end_) return fail(Error::truncated);
        if (text[at_] == close) {
            ++at_;
            done = true;
            return true;
        }
        if (text[at_] != ',') return fail(Error::syntax_error);
        ++at_;
        if (!skip()) return false;
        if (at_ >= end_) return fail(Error::truncated);
        if (text[at_] == close) {
            if (!comments_) return fail(Error::syntax_error); // no trailing comma in JSON
            ++at_;
            done = true;
        }
        return true;
    }
    bool open(char close, bool& done) {
        ++at_;
        if (!skip()) return false;
        if (at_ >= end_) return fail(Error::truncated);
        if (text[at_] == close) {
            ++at_;
            done = true;
        }
        return true;
    }
    bool array(Value& out, std::uint32_t depth) {
        out.kind = ValueKind::array;
        bool done = false;
        if (!open(']', done)) return false;
        while (!done) {
            if (!node()) return false;
            auto* item = append(out.array);
            if (!item || !value(*item, depth) || !next(']', done)) return false;
        }
        return true;
    }
    bool object(Value& out, std::uint32_t depth) {
        out.kind = ValueKind::object;
        const std::size_t start = at_;
        bool done = false;
        if (!open('}', done)) return false;
        while (!done) {
            if (!node()) return false;
            auto* member = append(out.object);
            if (!member) return false;
            const char c = text[at_];
            if (c == '"' || (json5_ && c == '\'')) {
                if (!string(member->name)) return false;
            } else if (!json5_) {
                return fail(Error::syntax_error);
            } else if (!identifier(member->name)) {
                return false;
            }
            if (!skip()) return false;
            if (at_ >= end_) return fail(Error::truncated);
            if (text[at_] != ':') return fail(Error::syntax_error);
            ++at_;
            if (!skip() || !value(member->value, depth) || !next('}', done)) return false;
        }
        return unique(out.object, start);
    }
    // Sorting keeps the check O(n log n) whatever names a hostile source picks.
    bool unique(std::vector<Member>& members, std::size_t where) {
        const std::size_t count = members.size();
        if (count < 2) return true;
        if (count <= 8) {
            bool repeated = false;
            for (std::size_t i = 1; i < count && !repeated; ++i)
                for (std::size_t j = 0; j < i && !repeated; ++j) repeated = members[i].name == members[j].name;
            if (!repeated) return true;
        }
        const std::uint64_t scratch = std::uint64_t(count) * (sizeof(std::size_t) + 1);
        if (!charge(scratch)) return false;
        std::vector<std::size_t> order(count);
        for (std::size_t i = 0; i < count; ++i) order[i] = i;
        std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
            const int compared = members[a].name.compare(members[b].name);
            return compared != 0 ? compared < 0 : a < b;
        });
        std::vector<unsigned char> dropped;
        for (std::size_t i = 0; i < count;) {
            std::size_t last = i;
            while (last + 1 < count && members[order[last + 1]].name == members[order[i]].name) ++last;
            if (last != i) {
                if (options_.duplicateNames == DuplicateNames::reject) return fail(Error::duplicate_name, where);
                if (dropped.empty()) dropped.resize(count);
                for (std::size_t j = i + 1; j <= last; ++j) dropped[order[j]] = 1;
                statistics_.duplicateNames += last - i;
                if (options_.duplicateNames == DuplicateNames::keepLast)
                    std::swap(members[order[i]].value, members[order[last]].value);
            }
            i = last + 1;
        }
        if (!dropped.empty()) {
            std::size_t kept = 0;
            for (std::size_t i = 0; i < count; ++i) {
                if (dropped[i]) continue;
                if (kept != i) members[kept] = std::move(members[i]);
                ++kept;
            }
            members.erase(members.begin() + static_cast<std::ptrdiff_t>(kept), members.end());
        }
        used_ -= scratch;
        return true;
    }

    // ---- Strings and names ------------------------------------------------------------------
    bool hexUnits(std::size_t count, std::uint32_t& out) {
        out = 0;
        for (std::size_t i = 0; i < count; ++i, ++at_) {
            const int digit = at_ < end_ ? Hex(text[at_]) : -1;
            if (digit < 0) return fail(Error::invalid_escape);
            out = (out << 4) | static_cast<std::uint32_t>(digit);
        }
        return true;
    }
    // at_ is just after "\u". Joins an escaped surrogate pair.
    bool unicodeEscape(std::string& out) {
        const std::size_t start = at_ - 2;
        std::uint32_t c = 0;
        if (!hexUnits(4, c)) return false;
        if (c >= 0xd800 && c < 0xdc00 && at_ + 1 < end_ && text[at_] == '\\' && text[at_ + 1] == 'u') {
            const std::size_t resume = at_;
            at_ += 2;
            std::uint32_t low = 0;
            if (!hexUnits(4, low)) return false;
            if (low >= 0xdc00 && low < 0xe000) c = 0x10000 + ((c - 0xd800) << 10) + (low - 0xdc00);
            else at_ = resume; // not a pair: the second escape is read on its own
        }
        if (c >= 0xd800 && c < 0xe000) {
            if (!options_.replaceLoneSurrogates) return fail(Error::lone_surrogate, start);
            ++statistics_.loneSurrogates;
            c = kReplacement;
        }
        AppendUtf8(out, c);
        return true;
    }
    bool string(std::string& out) {
        const char quote = text[at_++];
        // Find the closing quote first, so the text is charged before it is allocated.
        // Unescaping never makes a string longer.
        std::size_t close = at_;
        bool escaped = false;
        while (close < end_ && text[close] != quote) {
            if (text[close] == '\\') {
                escaped = true;
                ++close;
                // JSON5 line continuation over CR LF
                if (json5_ && close + 1 < end_ && text[close] == '\r' && text[close + 1] == '\n') ++close;
            } else if (json5_ ? (text[close] == '\n' || text[close] == '\r') : static_cast<unsigned char>(text[close]) < 0x20) {
                return fail(Error::invalid_string, close);
            }
            ++close;
        }
        if (close >= end_) return fail(Error::truncated, end_);
        const std::size_t length = close - at_;
        if (length > 15 && !charge(length)) return false; // shorter text lives inside the string object
        if (!escaped) {
            out.assign(text.substr(at_, length));
            at_ = close + 1;
            return true;
        }
        out.reserve(length);
        while (at_ < close) {
            const auto stop = std::min(text.find('\\', at_), close);
            out.append(text.substr(at_, stop - at_));
            at_ = stop;
            if (at_ < close && !escape(out)) return false;
        }
        at_ = close + 1;
        return true;
    }
    bool escape(std::string& out) {
        const std::size_t start = at_++;
        const char c = text[at_++];
        switch (c) {
            case '"': case '\\': case '/': out.push_back(c); return true;
            case 'b': out.push_back('\b'); return true;
            case 'f': out.push_back('\f'); return true;
            case 'n': out.push_back('\n'); return true;
            case 'r': out.push_back('\r'); return true;
            case 't': out.push_back('\t'); return true;
            case 'u': return unicodeEscape(out);
            default: break;
        }
        if (!json5_) return fail(Error::invalid_escape, start);
        switch (c) {
            case 'v': out.push_back('\v'); return true;
            case 'x': {
                std::uint32_t code = 0;
                if (!hexUnits(2, code)) return false;
                AppendUtf8(out, code);
                return true;
            }
            case '0':
                if (at_ < end_ && Digit(text[at_])) return fail(Error::invalid_escape, start);
                out.push_back('\0');
                return true;
            case '\n': return true; // line continuations
            case '\r':
                if (at_ < end_ && text[at_] == '\n') ++at_;
                return true;
            default: break;
        }
        if (Digit(c)) return fail(Error::invalid_escape, start);
        if (lineSeparator(at_ - 1)) {
            at_ += 2;
            return true;
        }
        out.push_back(c); // any other character stands for itself (continuation bytes follow as text)
        return true;
    }
    bool identifier(std::string& out) {
        const std::size_t start = at_;
        while (at_ < end_) {
            std::uint32_t c = 0;
            std::size_t length = 0;
            const std::size_t from = at_;
            if (text[at_] == '\\') {
                ++at_;
                if (at_ >= end_ || text[at_] != 'u') return fail(Error::invalid_escape);
                ++at_;
                if (!hexUnits(4, c)) return false;
                if (from == start ? !IdentifierStart(c) : !IdentifierPart(c)) return fail(Error::invalid_escape, from);
            } else {
                length = detail::SequenceLength(text, at_);
                c = detail::CodePoint(text, at_, length);
                if (from == start ? !IdentifierStart(c) : !IdentifierPart(c)) break;
                at_ += length;
            }
            if (out.size() >= 12 && out.size() + 4 > out.capacity()) {
                const std::uint64_t held = out.capacity() > 15 ? out.capacity() : 0;
                const std::uint64_t grown = std::uint64_t(out.capacity()) * 2 + 4;
                if (!charge(grown)) return false;
                out.reserve(static_cast<std::size_t>(grown));
                used_ -= held;
            }
            AppendUtf8(out, c);
        }
        return at_ != start || fail(Error::syntax_error);
    }

    // ---- Numbers ----------------------------------------------------------------------------
    // Advances over [int] [frac] [exp]. JSON5 lets the integer or the fraction digits be missing.
    bool decimal(bool& integral) {
        integral = true;
        const std::size_t first = at_;
        while (at_ < end_ && Digit(text[at_])) ++at_;
        const std::size_t whole = at_ - first;
        if (!whole && !json5_) return fail(Error::invalid_number);
        if (whole > 1 && text[first] == '0') return fail(Error::invalid_number, first);
        if (at_ < end_ && text[at_] == '.') {
            integral = false;
            ++at_;
            const std::size_t fraction = at_;
            while (at_ < end_ && Digit(text[at_])) ++at_;
            if (at_ == fraction && (!json5_ || !whole)) return fail(Error::invalid_number);
        } else if (!whole) {
            return fail(Error::invalid_number);
        }
        if (at_ < end_ && (text[at_] == 'e' || text[at_] == 'E')) {
            integral = false;
            ++at_;
            if (at_ < end_ && (text[at_] == '+' || text[at_] == '-')) ++at_;
            const std::size_t exponent = at_;
            while (at_ < end_ && Digit(text[at_])) ++at_;
            if (at_ == exponent) return fail(Error::invalid_number);
        }
        return true;
    }
    bool number(Value& out) {
        const std::size_t start = at_;
        const bool negative = text[at_] == '-';
        if (negative) ++at_;
        bool integral = false;
        return decimal(integral) && store(out, start, negative, start + (negative ? 1 : 0), integral);
    }
    bool number5(Value& out) {
        const std::size_t start = at_;
        const bool negative = text[at_] == '-';
        if (negative || text[at_] == '+') ++at_;
        if (at_ >= end_) return fail(Error::truncated);
        if (text[at_] == 'I') {
            out = Value::Real(negative ? -HUGE_VAL : HUGE_VAL);
            return word("Infinity");
        }
        if (text[at_] == 'N') {
            out = Value::Real(std::nan(""));
            return word("NaN");
        }
        if (text[at_] == '0' && at_ + 1 < end_ && (text[at_ + 1] == 'x' || text[at_ + 1] == 'X')) return hexadecimal(out, start, negative);
        const std::size_t digits = at_;
        bool integral = false;
        return decimal(integral) && store(out, start, negative, digits, integral);
    }
    bool hexadecimal(Value& out, std::size_t start, bool negative) {
        at_ += 2;
        const std::size_t first = at_;
        while (at_ < end_ && Hex(text[at_]) >= 0) ++at_;
        if (at_ == first) return fail(Error::invalid_number);
        std::size_t significant = first;
        while (significant < at_ && text[significant] == '0') ++significant;
        if (at_ - significant <= 16) {
            std::uint64_t magnitude = 0;
            for (std::size_t i = significant; i < at_; ++i) magnitude = (magnitude << 4) | static_cast<std::uint64_t>(Hex(text[i]));
            if (exact(out, magnitude, negative)) return true;
        }
        if (at_ - significant > 256) { // 16^256 = 2^1024 is already out of range
            if (options_.largeIntegers == LargeIntegers::real) return fail(Error::number_range, start);
        }
        return large(out, start, [&] {
            double magnitude = 0;
            const auto parsed = number_text::FromChars(text.data() + significant, text.data() + at_, magnitude, std::chars_format::hex);
            if (parsed.ec != std::errc{}) magnitude = HUGE_VAL;
            return negative ? -magnitude : magnitude;
        });
    }
    // Integers that int64 or uint64 hold exactly. Negative zero is not one: it stays a double.
    static bool exact(Value& out, std::uint64_t magnitude, bool negative) {
        if (!negative) {
            out = Value::Unsigned(magnitude);
            return true;
        }
        if (magnitude > (std::uint64_t(1) << 63)) return false;
        out = magnitude ? Value::Integer(-static_cast<std::int64_t>(magnitude - 1) - 1) : Value::Real(-0.0);
        return true;
    }
    template <class Convert> bool large(Value& out, std::size_t start, Convert&& convert) {
        if (options_.largeIntegers == LargeIntegers::reject) return fail(Error::integer_range, start);
        if (options_.largeIntegers == LargeIntegers::text) {
            ++statistics_.integersAsText;
            out.kind = ValueKind::text;
            return literal(out.text, start);
        }
        const double real = convert();
        if (!std::isfinite(real)) return fail(Error::number_range, start);
        ++statistics_.integersAsReal;
        out = Value::Real(real);
        return true;
    }
    bool literal(std::string& out, std::size_t start) {
        const std::size_t length = at_ - start;
        if (length > 15 && !charge(length)) return false;
        out.assign(text.substr(start, length));
        return true;
    }
    // The magnitude literal is text[digits, at_); start includes the sign.
    bool store(Value& out, std::size_t start, bool negative, std::size_t digits, bool integral) {
        if (integral) {
            std::uint64_t magnitude = 0;
            const auto parsed = std::from_chars(text.data() + digits, text.data() + at_, magnitude);
            const bool keepSign = options_.literalNumbers && negative && magnitude == 0;
            if (parsed.ec == std::errc{} && !keepSign && exact(out, magnitude, negative)) return true;
        }
        if (options_.literalNumbers) {
            out.kind = ValueKind::real;
            return literal(out.text, start);
        }
        if (integral) return large(out, start, [&] { return real(digits, negative); });
        const double converted = real(digits, negative);
        if (!std::isfinite(converted)) return fail(Error::number_range, start);
        std::size_t significant = 0, zeros = 0;
        for (std::size_t i = digits; i < at_ && text[i] != 'e' && text[i] != 'E'; ++i) {
            if (text[i] == '.') continue;
            if (text[i] == '0') {
                if (significant) ++zeros;
            } else {
                significant += zeros + 1;
                zeros = 0;
            }
        }
        if (significant && converted == 0) ++statistics_.numbersUnderflowed;
        else if (significant > 17 || (significant && !keeps(converted, digits, significant))) ++statistics_.numbersRounded;
        out = Value::Real(converted);
        return true;
    }
    // Whether the double still yields the literal's significant digits (at most 17) at the literal's
    // own precision. 15 digits always survive in the normal range; 16, 17 and subnormals may not.
    bool keeps(double converted, std::size_t digits, std::size_t significant) const noexcept {
        const double magnitude = std::fabs(converted);
        if (significant <= 15 && magnitude >= std::numeric_limits<double>::min()) return true;
        char buffer[32]; // d.dddddddddddddddde-ddd
        const auto written = number_text::ToChars(buffer, buffer + sizeof buffer, magnitude, std::chars_format::scientific, static_cast<int>(significant) - 1);
        if (written.ec != std::errc{}) return false;
        std::size_t i = digits;
        while (text[i] == '0' || text[i] == '.') ++i;
        for (const char* digit = buffer; digit != written.ptr && *digit != 'e'; ++digit) {
            if (*digit == '.') continue;
            if (text[i] == '.') ++i;
            if (text[i++] != *digit) return false;
        }
        return true;
    }
    // Correctly rounded, locale independent. Infinity when out of range.
    double real(std::size_t digits, bool negative) const {
        double magnitude = 0;
        const auto parsed = number_text::FromChars(text.data() + digits, text.data() + at_, magnitude);
        if (parsed.ec == std::errc::result_out_of_range) magnitude = overflows(digits) ? HUGE_VAL : 0.0;
        return negative ? -magnitude : magnitude;
    }
    // Tells overflow from underflow once from_chars has said "out of range": the sign of the
    // decimal exponent of the leading significant digit decides.
    bool overflows(std::size_t digits) const noexcept {
        std::int64_t leading = 0, position = 0, exponent = 0;
        bool seen = false, fraction = false;
        std::size_t i = digits;
        for (; i < at_ && text[i] != 'e' && text[i] != 'E'; ++i) {
            if (text[i] == '.') {
                fraction = true;
                continue;
            }
            if (fraction) --position;
            if (!seen && text[i] != '0') {
                seen = true;
                leading = position;
            }
            if (seen && !fraction) ++leading;
        }
        if (i < at_) {
            ++i;
            const bool minus = text[i] == '-';
            if (minus || text[i] == '+') ++i;
            for (; i < at_; ++i)
                if (exponent < (std::int64_t(1) << 40)) exponent = exponent * 10 + (text[i] - '0');
            if (minus) exponent = -exponent;
        }
        return seen && leading + exponent > 0;
    }

    const ReadOptions& options_;
    const Limits& limits_;
    ReadStatistics& statistics_;
    const std::uint32_t maximumDepth_;
    const bool json5_, comments_;
    std::string converted_;
    std::size_t at_ = 0, end_ = 0;
    std::uint64_t used_ = 0;
};

void Locate(std::string_view text, std::size_t position, ReadResult& result) noexcept {
    result.line = 1;
    result.column = 1;
    for (std::size_t i = 0; i < position && i < text.size(); ++i) {
        const char c = text[i];
        if (c == '\n' || (c == '\r' && !(i + 1 < text.size() && text[i + 1] == '\n'))) {
            ++result.line;
            result.column = 1;
        } else if ((static_cast<unsigned char>(c) & 0xc0u) != 0x80u) {
            ++result.column;
        }
    }
}
}

ReadResult Read(std::span<const std::byte> source, const ReadOptions& options, const Limits& limits) noexcept {
    ReadResult result;
    if (source.size() > limits.maximumSourceBytes) {
        result.error = Error::source_limit;
        return result;
    }
    try {
        ReadOptions effective = options;
        if (effective.dialect != Dialect::json) effective.literalNumbers = false;
        Reader reader(effective, limits, result.statistics);
        if (!reader.run(source, result.value)) {
            result.error = reader.error;
            result.value = Value::Null();
            Locate(reader.text, reader.position, result);
        }
    } catch (const std::bad_alloc&) {
        result.error = Error::allocation_failed;
        result.value = Value::Null();
    }
    return result;
}

bool IsNumber(std::string_view text) noexcept {
    std::size_t at = 0;
    const auto digits = [&] {
        const std::size_t first = at;
        while (at < text.size() && Digit(text[at])) ++at;
        return at - first;
    };
    if (at < text.size() && text[at] == '-') ++at;
    const std::size_t first = at, whole = digits();
    if (!whole || (whole > 1 && text[first] == '0')) return false;
    if (at < text.size() && text[at] == '.') {
        ++at;
        if (!digits()) return false;
    }
    if (at < text.size() && (text[at] == 'e' || text[at] == 'E')) {
        ++at;
        if (at < text.size() && (text[at] == '+' || text[at] == '-')) ++at;
        if (!digits()) return false;
    }
    return at == text.size();
}
} // namespace arken::fmt::json
