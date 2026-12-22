#include "internal.hpp"
#include <algorithm>

// Flutter Application Resource Bundle: one JSON object. "id": "text", "@id": {metadata},
// "@@name": global attribute.
namespace arken::fmt::l10n {
using namespace detail;
namespace {
constexpr std::size_t maximumJsonDepth = 64;
class Json {
public:
    explicit Json(std::string_view s) : s_(s) {}
    [[noreturn]] void malformed(const char* what) const {
        std::size_t line = 1;
        for (std::size_t i = 0; i < at_ && i < s_.size(); ++i) line += s_[i] == '\n';
        Fail("json_malformed", "The JSON is malformed at line " + std::to_string(line) + ": " + what + ".");
    }
    void spaces() {
        while (at_ < s_.size() && (s_[at_] == ' ' || s_[at_] == '\t' || s_[at_] == '\n' || s_[at_] == '\r')) ++at_;
    }
    char peek() {
        spaces();
        return at_ < s_.size() ? s_[at_] : '\0';
    }
    bool take(char c) {
        if (peek() != c) return false;
        ++at_;
        return true;
    }
    void need(char c, const char* what) {
        if (!take(c)) malformed(what);
    }
    [[nodiscard]] bool done() { return peek() == '\0' && at_ >= s_.size(); }
    std::string string() {
        need('"', "a string is missing");
        std::string out;
        for (;; ++at_) {
            if (at_ >= s_.size()) malformed("a string is not closed");
            const char c = s_[at_];
            if (c == '"') break;
            if (static_cast<std::uint8_t>(c) < 0x20) malformed("a string holds a control character");
            if (c != '\\') {
                out += c;
                continue;
            }
            if (++at_ >= s_.size()) malformed("a string is not closed");
            switch (s_[at_]) {
                case 'n': out += '\n'; break;
                case 't': out += '\t'; break;
                case 'r': out += '\r'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case '"': case '\\': case '/': out += s_[at_]; break;
                case 'u': {
                    auto value = four();
                    if (value >= 0xD800 && value < 0xDC00) {
                        if (!s_.substr(at_ + 1).starts_with("\\u")) malformed("a surrogate pair is broken");
                        at_ += 2;
                        const auto low = four();
                        if (low < 0xDC00 || low >= 0xE000) malformed("a surrogate pair is broken");
                        value = 0x10000 + ((value - 0xD800) << 10) + (low - 0xDC00);
                    } else if (value >= 0xDC00 && value < 0xE000) malformed("a surrogate pair is broken");
                    if (!value) malformed("a string holds a NUL character");
                    AppendUtf8(out, value);
                    break;
                }
                default: malformed("an escape sequence is invalid");
            }
        }
        ++at_;
        return out;
    }
    // Validates and discards one value of any kind.
    void skip() {
        std::string open; // the unclosed brackets
        for (;;) {
            const char c = peek();
            if (c == '{' || c == '[') {
                if (open.size() >= maximumJsonDepth) Fail("json_limit", "The JSON is nested deeper than this conversion admits.");
                ++at_;
                open += c;
                if (!take(c == '{' ? '}' : ']')) {
                    if (c == '{') name();
                    continue;
                }
                open.pop_back();
            } else if (c == '"') (void)string();
            else scalar();
            for (;;) {
                if (open.empty()) return;
                const char kind = open.back();
                if (take(',')) {
                    if (kind == '{') name();
                    break;
                }
                need(kind == '{' ? '}' : ']', "a comma or closing bracket is missing");
                open.pop_back();
            }
        }
    }

private:
    void name() {
        (void)string();
        need(':', "a colon is missing");
    }
    std::uint32_t four() {
        std::uint32_t value = 0;
        for (int i = 0; i < 4; ++i) {
            const int digit = at_ + 1 < s_.size() ? HexDigit(s_[at_ + 1]) : -1;
            if (digit < 0) malformed("a \\u escape needs four hexadecimal digits");
            value = value * 16 + static_cast<std::uint32_t>(digit);
            ++at_;
        }
        return value;
    }
    void scalar() {
        const auto rest = s_.substr(at_);
        for (const std::string_view word : {"true", "false", "null"})
            if (rest.starts_with(word)) {
                at_ += word.size();
                return;
            }
        const auto digits = [&] {
            const auto from = at_;
            while (at_ < s_.size() && s_[at_] >= '0' && s_[at_] <= '9') ++at_;
            if (from == at_) malformed("a value is invalid");
            return at_ - from;
        };
        if (at_ < s_.size() && s_[at_] == '-') ++at_;
        const bool zero = at_ < s_.size() && s_[at_] == '0';
        if (digits() > 1 && zero) malformed("a number has a leading zero");
        if (at_ < s_.size() && s_[at_] == '.') {
            ++at_;
            digits();
        }
        if (at_ < s_.size() && (s_[at_] == 'e' || s_[at_] == 'E')) {
            ++at_;
            if (at_ < s_.size() && (s_[at_] == '+' || s_[at_] == '-')) ++at_;
            digits();
        }
    }
    std::string_view s_;
    std::size_t at_ = 0;
};
void WriteJson(Out& out, std::string_view text) {
    std::string line = "\"";
    for (const char c : text) {
        const auto u = static_cast<std::uint8_t>(c);
        switch (c) {
            case '"': line += "\\\""; break;
            case '\\': line += "\\\\"; break;
            case '\n': line += "\\n"; break;
            case '\r': line += "\\r"; break;
            case '\t': line += "\\t"; break;
            default:
                if (u < 0x20) {
                    constexpr std::string_view digits = "0123456789abcdef";
                    line += "\\u00";
                    line += digits[u >> 4];
                    line += digits[u & 15];
                } else line += c;
        }
    }
    out << line << "\"";
}
}
Decoded ReadArb(Bytes source, const Limits& limits) noexcept {
    return GuardRead(source, limits, [&](Reading& r) {
        const auto text = ToUtf8(Chars(source), Charset::utf8);
        Json json(text);
        if (!json.take('{')) Fail("not_arb", "An ARB file is one JSON object.");
        struct Meta {
            std::string comment, context;
        };
        std::map<std::string, Meta> metadata;
        std::map<std::string, std::size_t> rows;
        std::vector<Unit> units;
        if (!json.take('}')) {
            do {
                auto key = json.string();
                json.need(':', "a colon is missing");
                r.units.budget.text(key.size() + 128);
                if (key.starts_with('@') && !key.starts_with("@@")) {
                    key.erase(0, 1);
                    // As in any JSON reader (Flutter's included), the last of two equal names wins.
                    if (metadata.contains(key)) r.counts.add("duplicate_keys_replaced");
                    auto& meta = metadata[key] = Meta{};
                    if (json.peek() != '{') {
                        r.counts.add("metadata_attributes_dropped");
                        json.skip();
                        continue;
                    }
                    json.need('{', "a value is missing");
                    if (json.take('}')) continue;
                    do {
                        const auto name = json.string();
                        json.need(':', "a colon is missing");
                        if ((name == "description" || name == "context") && json.peek() == '"') {
                            auto value = json.string();
                            r.units.budget.text(value.size());
                            (name == "description" ? meta.comment : meta.context) = std::move(value);
                        } else {
                            r.counts.add(name == "placeholders" ? "placeholder_metadata_dropped" : "metadata_attributes_dropped");
                            json.skip();
                        }
                    } while (json.take(','));
                    json.need('}', "a comma or closing bracket is missing");
                    continue;
                }
                if (json.peek() != '"') {
                    if (rows.contains(key)) Fail("duplicate_key", "The ARB file holds one key both as a text and as another value.");
                    r.counts.add("non_string_entries_dropped");
                    json.skip();
                    continue;
                }
                Unit unit;
                unit.key = key;
                unit.target = json.string();
                if (key.empty()) Fail("arb_malformed", "The ARB file has an empty key.");
                if (key == "@@locale")
                    if (const auto tag = LanguageTag(unit.target); !tag.empty()) r.report.emplace_back("language", tag);
                if (const auto [row, fresh] = rows.emplace(std::move(key), units.size()); !fresh) {
                    r.counts.add("duplicate_keys_replaced");
                    units[row->second].target = std::move(unit.target);
                    continue;
                }
                r.units.budget.row();
                units.push_back(std::move(unit));
            } while (json.take(','));
            json.need('}', "a comma or closing bracket is missing");
        }
        if (!json.done()) json.malformed("there is text after the object");
        for (auto& [key, meta] : metadata) {
            const auto found = rows.find(key);
            if (found == rows.end()) {
                r.counts.add("orphan_metadata_dropped");
                continue;
            }
            units[found->second].comment = std::move(meta.comment);
            units[found->second].context = std::move(meta.context);
        }
        Units checked(limits);
        for (auto& unit : units) checked.add(std::move(unit));
        r.units.items = std::move(checked.items);
    });
}
Encoded WriteArb(const Table& table, const WriteOptions& options, const Limits& limits) noexcept {
    return GuardWrite([&] {
        auto w = FromTable(table, {"key", "target"}, limits);
        const auto locale = LanguageTag(options.language);
        if (!options.language.empty() && locale.empty()) Fail("invalid_options", "language must be a language tag.");
        std::string language = locale;
        for (const auto& u : w.units)
            if (language.empty() && IsHeader(u)) language = LanguageTag(HeaderField(u.target, "Language"));
        DropHeaders(w);
        Out out(limits);
        out << "{";
        bool first = true;
        const auto member = [&](std::string_view key) {
            out << (first ? "\n  " : ",\n  ");
            first = false;
            WriteJson(out, key);
            out << ": ";
        };
        const bool present = std::any_of(w.units.begin(), w.units.end(), [](const Unit& u) { return u.key == "@@locale"; });
        if (!language.empty() && (!locale.empty() || !present)) {
            member("@@locale");
            WriteJson(out, language);
        }
        std::set<std::string> seen;
        for (const auto& u : w.units) {
            if (u.key == "@@locale" && !locale.empty()) continue;
            // A context is metadata here unless it is needed to tell two messages apart.
            auto plain = u;
            plain.context.clear();
            auto key = SingleKey(plain, true, w.counts);
            const bool global = key.starts_with("@@");
            if (key.starts_with('@') && !global) Fail("invalid_key", "An ARB key cannot start with '@'.");
            bool joined = false;
            if (!global && seen.contains(key) && !u.context.empty()) {
                key = SingleKey(u, true, w.counts);
                joined = true;
            }
            if (!seen.insert(key).second) Fail("duplicate_key", "Two rows have the same key, which an ARB file cannot hold.");
            if (!u.flags.empty()) w.counts.add("flags_dropped");
            member(key);
            WriteJson(out, SingleValue(u, w.counts));
            const bool context = !u.context.empty() && !joined;
            if (u.comment.empty() && !context) continue;
            if (global) {
                w.counts.add("comments_dropped");
                continue;
            }
            member("@" + key);
            out << "{";
            if (!u.comment.empty()) {
                out << "\n    \"description\": ";
                WriteJson(out, u.comment);
            }
            if (context) {
                out << (u.comment.empty() ? "\n    \"context\": " : ",\n    \"context\": ");
                WriteJson(out, u.context);
            }
            out << "\n  }";
        }
        out << "\n}\n";
        w.report.emplace_back("entries", std::to_string(w.units.size()));
        return FinishWrite(std::move(w), out.text());
    });
}
bool LooksLikeArb(Bytes bytes) {
    const auto text = SniffText(bytes, 65536);
    if (!Trim(text).starts_with('{')) return false;
    if (text.find("\"@@locale\"") != std::string::npos) return true;
    // "id": "text", ... "@id": {
    int tries = 32;
    for (auto at = text.find("\"@"); at != std::string::npos && tries-- > 0; at = text.find("\"@", at + 2)) {
        const auto end = text.find('"', at + 2);
        if (end == std::string::npos) return false;
        const auto id = text.substr(at + 2, end - at - 2);
        const auto rest = Trim(std::string_view(text).substr(end + 1, 16));
        if (!id.empty() && id.size() < 256 && rest.starts_with(':') && Trim(rest.substr(1)).starts_with('{') && text.find("\"" + id + "\"") != std::string::npos) return true;
    }
    return false;
}
} // namespace arken::fmt::l10n
