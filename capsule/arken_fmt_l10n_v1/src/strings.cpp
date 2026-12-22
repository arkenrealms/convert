#include "internal.hpp"

// Apple .strings (old-style property list of string pairs).
namespace arken::fmt::l10n {
using namespace detail;
namespace {
class StringsParser {
public:
    StringsParser(std::string_view s, Reading& r) : s_(s), r_(r) {}
    // Stops after `maximum` entries (for sniffing).
    std::size_t run(std::size_t maximum) {
        std::set<std::string> seen;
        std::size_t entries = 0;
        while (entries < maximum) {
            Unit unit;
            gap(&unit.comment);
            if (at_ >= s_.size()) {
                if (!unit.comment.empty()) r_.counts.add("trailing_comments_dropped");
                break;
            }
            unit.key = token(true);
            gap(nullptr);
            if (peek() == '=') {
                ++at_;
                gap(nullptr);
                const char c = peek();
                if (c == '{' || c == '(' || c == '<') Fail("unsupported_value", "The file holds a value that is not a string; only string pairs are read.");
                unit.target = token(false);
                gap(nullptr);
            } else if (peek() == ';') {
                unit.target = unit.key; // "key"; stands for "key" = "key";
                r_.counts.add("shorthand_entries");
            } else malformed("'=' is missing after a key");
            if (peek() != ';') malformed("';' is missing after a value");
            ++at_;
            ++entries;
            if (!seen.insert(unit.key).second) r_.counts.add("duplicate_keys");
            r_.units.add(std::move(unit));
        }
        return entries;
    }

private:
    [[noreturn]] void malformed(const char* what) const {
        std::size_t line = 1;
        for (std::size_t i = 0; i < at_ && i < s_.size(); ++i) line += s_[i] == '\n';
        Fail("strings_malformed", "The strings file is malformed at line " + std::to_string(line) + ": " + what + ".");
    }
    [[nodiscard]] char peek() const { return at_ < s_.size() ? s_[at_] : '\0'; }
    // White space and comments. Comments before a key belong to it; others are counted.
    void gap(std::string* comments) {
        while (at_ < s_.size()) {
            const auto rest = s_.substr(at_);
            if (IsSpace(rest[0])) ++at_;
            else if (rest.starts_with("\xE2\x80\xA8") || rest.starts_with("\xE2\x80\xA9")) at_ += 3; // U+2028, U+2029
            else if (rest.starts_with("/*") || rest.starts_with("//")) {
                const bool block = rest[1] == '*';
                auto end = block ? s_.find("*/", at_ + 2) : s_.find_first_of("\r\n", at_ + 2);
                if (block && end == std::string_view::npos) malformed("a comment is not closed");
                end = std::min(end, s_.size());
                if (comments) {
                    std::string text;
                    for (const char c : Trim(s_.substr(at_ + 2, end - at_ - 2)))
                        if (c != '\r') text += c;
                    r_.units.budget.text(text.size() + 1);
                    Join(*comments, text, "\n");
                } else r_.counts.add("inner_comments_dropped");
                at_ = block ? end + 2 : end;
            } else return;
        }
    }
    std::string token(bool key) {
        const char open = peek();
        if (open == '"' || open == '\'') return quoted(open);
        const auto from = at_;
        const auto plain = [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-' || c == '$' || c == '/' || c == ':';
        };
        while (at_ < s_.size() && plain(s_[at_])) ++at_;
        if (from == at_) malformed(key ? "a key is missing" : "a value is missing");
        r_.counts.add("unquoted_tokens");
        return std::string(s_.substr(from, at_ - from));
    }
    std::string quoted(char quote) {
        std::string out;
        for (++at_;; ++at_) {
            if (at_ >= s_.size()) malformed("a string is not closed");
            const char c = s_[at_];
            if (c == quote) break;
            if (c == '\0') malformed("a string holds a NUL character");
            if (c != '\\') {
                out += c;
                continue;
            }
            if (++at_ >= s_.size()) malformed("a string is not closed");
            const char e = s_[at_];
            switch (e) {
                case 'n': out += '\n'; break;
                case 't': out += '\t'; break;
                case 'r': out += '\r'; break;
                case 'a': out += '\a'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'v': out += '\v'; break;
                case 'U': case 'u': unicode(out); break;
                default:
                    if (e >= '0' && e <= '7') {
                        unsigned value = static_cast<unsigned>(e - '0');
                        for (int i = 0; i < 2 && at_ + 1 < s_.size() && s_[at_ + 1] >= '0' && s_[at_ + 1] <= '7'; ++i)
                            value = value * 8 + static_cast<unsigned>(s_[++at_] - '0');
                        // Octal escapes above ASCII use the NeXTSTEP character set.
                        if (value == 0 || value > 127) Fail("unsupported_escape", "The strings file uses an octal escape outside ASCII.");
                        out += static_cast<char>(value);
                    } else out += e; // \" \\ \' and any other character stand for themselves
            }
        }
        ++at_;
        return out;
    }
    std::uint32_t four() {
        std::uint32_t value = 0;
        for (int i = 0; i < 4; ++i) {
            const int digit = at_ + 1 < s_.size() ? HexDigit(s_[at_ + 1]) : -1;
            if (digit < 0) malformed("a \\U escape needs four hexadecimal digits");
            value = value * 16 + static_cast<std::uint32_t>(digit);
            ++at_;
        }
        return value;
    }
    void unicode(std::string& out) {
        auto c = four();
        if (c >= 0xD800 && c < 0xDC00 && at_ + 2 < s_.size() && s_[at_ + 1] == '\\' && (s_[at_ + 2] == 'U' || s_[at_ + 2] == 'u')) {
            at_ += 2;
            const auto low = four();
            if (low < 0xDC00 || low >= 0xE000) malformed("a surrogate pair is broken");
            c = 0x10000 + ((c - 0xD800) << 10) + (low - 0xDC00);
        } else if (c >= 0xD800 && c < 0xE000) malformed("a surrogate pair is broken");
        if (!c) malformed("a string holds a NUL character");
        AppendUtf8(out, c);
    }
    std::string_view s_;
    Reading& r_;
    std::size_t at_ = 0;
};
void Quote(Out& out, std::string_view text) {
    std::string line = "\"";
    for (const char c : text) {
        const auto u = static_cast<std::uint8_t>(c);
        if (c == '"') line += "\\\"";
        else if (c == '\\') line += "\\\\";
        else if (c == '\n') line += "\\n";
        else if (c == '\r') line += "\\r";
        else if (c == '\t') line += "\\t";
        else if (u < 0x20 || u == 0x7F) {
            constexpr std::string_view digits = "0123456789ABCDEF";
            line += "\\U00";
            line += digits[u >> 4];
            line += digits[u & 15];
        } else line += c;
    }
    out << line << "\"";
}
}
Decoded ReadStrings(Bytes source, const Limits& limits) noexcept {
    return GuardRead(source, limits, [&](Reading& r) {
        const auto raw = Chars(source);
        if (raw.starts_with("bplist")) Fail("unsupported_variant", "The strings file is a compiled binary property list; only the text form is read.");
        auto charset = Charset::utf8;
        const bool marked = raw.starts_with("\xFF\xFE") || raw.starts_with("\xFE\xFF");
        if (raw.starts_with("\xFF\xFE") || (!marked && raw.size() >= 2 && raw[0] && !raw[1])) charset = Charset::utf16le;
        else if (raw.starts_with("\xFE\xFF") || (!marked && raw.size() >= 2 && !raw[0] && raw[1])) charset = Charset::utf16be;
        const auto text = ToUtf8(raw, charset);
        const auto body = Trim(text);
        if (body.starts_with("<?xml") || body.starts_with("<!DOCTYPE") || body.starts_with("<plist"))
            Fail("unsupported_variant", "The strings file is an XML property list; only the \"key\" = \"value\"; form is read.");
        if (body.starts_with("{")) Fail("unsupported_variant", "The strings file is a braced property list; only the \"key\" = \"value\"; form is read.");
        r.report.emplace_back("source_charset", charset == Charset::utf8 ? "utf-8" : charset == Charset::utf16le ? "utf-16le" : "utf-16be");
        StringsParser(text, r).run(static_cast<std::size_t>(-1));
    });
}
Encoded WriteStrings(const Table& table, const WriteOptions& options, const Limits& limits) noexcept {
    return GuardWrite([&] {
        auto w = FromTable(table, {"key", "target"}, limits);
        DropHeaders(w);
        Out out(limits);
        std::set<std::string> seen;
        bool first = true;
        for (const auto& u : w.units) {
            const auto key = SingleKey(u, true, w.counts);
            if (!seen.insert(key).second) w.counts.add("duplicate_keys");
            if (!u.flags.empty()) w.counts.add("flags_dropped");
            if (!first) out << "\n";
            first = false;
            if (!u.comment.empty()) {
                std::string safe;
                for (const char c : u.comment) {
                    if (c == '/' && !safe.empty() && safe.back() == '*') safe += ' ';
                    if (c != '\0' && c != '\r') safe += c;
                }
                if (safe != u.comment) w.counts.add("comments_adjusted");
                out << "/* " << safe << " */\n";
            }
            Quote(out, key);
            out << " = ";
            Quote(out, SingleValue(u, w.counts));
            out << ";\n";
        }
        if (first) out << "\n"; // a file without entries is one blank line
        w.report.emplace_back("entries", std::to_string(w.units.size()));
        return FinishWrite(std::move(w), options.utf16 ? Utf8ToUtf16Le(out.text(), limits) : out.text());
    });
}
bool LooksLikeStrings(Bytes bytes) {
    // The first pair must parse completely: C, JavaScript and CSV sources do not.
    try {
        const auto text = SniffText(bytes, 65536);
        Limits limits;
        Reading reading(limits);
        const auto body = Trim(text);
        if (body.empty() || (body[0] != '"' && body[0] != '/')) return false;
        return StringsParser(text, reading).run(1) == 1 && reading.counts.none("unquoted_tokens");
    } catch (const Error&) { return false; }
}
} // namespace arken::fmt::l10n
