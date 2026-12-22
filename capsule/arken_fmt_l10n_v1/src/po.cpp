#include "internal.hpp"
#include <algorithm>

// GNU gettext PO/POT. Comment column: one line per comment line. Extracted comments (#.) are
// plain; translator comments keep "# ", references "#: " and previous strings "#| ". An
// extracted comment that itself starts with one of those markers is written as "#. text".
namespace arken::fmt::l10n {
using namespace detail;
namespace {
bool Tagged(std::string_view line) {
    if (line.empty() || line[0] != '#') return false;
    if (line == "#" || line[1] == ' ') return true;
    return (line[1] == ':' || line[1] == '|' || line[1] == '.') && (line.size() == 2 || line[2] == ' ');
}
class PoParser {
public:
    PoParser(std::string_view s, Reading& reading, const Limits& limits) : s_(s), r_(reading), limits_(limits) {}
    void run() {
        while (at_ < s_.size()) {
            const char c = s_[at_];
            if (c == '\n') {
                ++line_;
                ++at_;
            } else if (IsSpace(c)) ++at_;
            else if (c == '#') comment();
            else if (c == '"') {
                auto* field = target();
                if (!field) malformed("a string has no keyword");
                string(*field);
                needString_ = false;
            } else if (c >= 'a' && c <= 'z') keyword();
            else malformed("unexpected text");
        }
        flush();
        if (!pending_.comment.empty() || !pending_.flags.empty()) r_.counts.add("trailing_comments_dropped");
        if (entries_.empty() && !obsolete_) Fail("no_entries", "The file holds no gettext message.");
        r_.counts.add("obsolete_entries_dropped", obsolete_);
        emit();
    }

private:
    struct Entry {
        std::string context, id, plural, comment, flags;
        std::vector<std::string> strings;
        bool hasContext = false, hasId = false, hasPlural = false, indexed = false;
    };
    enum class Field { none, context, id, plural, string };
    [[noreturn]] void malformed(const char* what) const {
        Fail("po_malformed", "The gettext file is malformed at line " + std::to_string(line_) + ": " + what + ".");
    }
    std::string* target() {
        switch (field_) {
            case Field::context: return &pending_.context;
            case Field::id: return &pending_.id;
            case Field::plural: return &pending_.plural;
            case Field::string: return &pending_.strings.back();
            case Field::none: break;
        }
        return nullptr;
    }
    void flush() {
        if (needString_) malformed("a keyword has no string");
        if (!pending_.hasId && !pending_.hasContext) return;
        if (!pending_.hasId || pending_.strings.empty()) malformed("a message is incomplete");
        if (pending_.hasPlural != pending_.indexed) malformed("msgid_plural and msgstr[n] do not belong together");
        if (pending_.hasContext && pending_.context.empty()) r_.counts.add("empty_contexts");
        entries_.push_back(std::move(pending_));
        pending_ = Entry{};
        field_ = Field::none;
    }
    void comment() {
        const auto end = std::min(s_.find('\n', at_), s_.size());
        auto text = s_.substr(at_, end - at_);
        at_ = end;
        while (!text.empty() && (text.back() == '\r' || text.back() == ' ' || text.back() == '\t')) text.remove_suffix(1);
        if (!pending_.strings.empty()) flush(); // a comment after msgstr starts the next message
        if (text.starts_with("#~")) {
            auto rest = Trim(text.substr(2));
            if (rest.starts_with("msgid") && !rest.starts_with("msgid_plural")) ++obsolete_;
            if (rest.starts_with("msg") && !pending_.hasId && !pending_.hasContext) {
                if (!pending_.comment.empty()) r_.counts.add("obsolete_comments_dropped");
                pending_ = Entry{};
            }
            return;
        }
        r_.units.budget.text(text.size() + 1);
        if (text.starts_with("#,") || text.starts_with("#=")) {
            for (const auto& flag : SplitFlags(text.substr(2))) AddFlag(pending_.flags, flag);
            return;
        }
        std::string line;
        const char kind = text.size() > 1 ? text[1] : ' ';
        if (kind == '.') {
            auto body = text.substr(2);
            if (body.starts_with(' ')) body.remove_prefix(1);
            line = Tagged(body) ? "#. " + std::string(body) : std::string(body);
        } else if (kind == ':' || kind == '|') {
            auto body = text.substr(2);
            if (body.starts_with(' ')) body.remove_prefix(1);
            line = std::string(text.substr(0, 2));
            if (!body.empty()) line += " " + std::string(body);
        } else {
            auto body = text.substr(1);
            if (body.starts_with(' ')) body.remove_prefix(1);
            line = body.empty() ? "#" : "# " + std::string(body);
        }
        // A blank extracted comment is a blank line; the marker keeps it when it stands first.
        if (pending_.comment.empty() && line.empty()) line = "#.";
        if (!pending_.comment.empty()) pending_.comment += '\n';
        pending_.comment += line;
    }
    void string(std::string& out) {
        const auto from = out.size();
        for (++at_;; ++at_) {
            if (at_ >= s_.size() || s_[at_] == '\n') malformed("a string is not closed");
            char c = s_[at_];
            if (c == '"') break;
            if (c == '\\') {
                if (++at_ >= s_.size()) malformed("a string is not closed");
                c = s_[at_];
                switch (c) {
                    case 'n': c = '\n'; break;
                    case 't': c = '\t'; break;
                    case 'r': c = '\r'; break;
                    case 'a': c = '\a'; break;
                    case 'b': c = '\b'; break;
                    case 'f': c = '\f'; break;
                    case 'v': c = '\v'; break;
                    case '"': case '\\': case '\'': case '?': break;
                    case 'x': {
                        unsigned value = 0, digits = 0;
                        while (digits < 2 && at_ + 1 < s_.size() && HexDigit(s_[at_ + 1]) >= 0) {
                            value = value * 16 + static_cast<unsigned>(HexDigit(s_[++at_]));
                            ++digits;
                        }
                        if (!digits) malformed("an escape sequence is invalid");
                        c = static_cast<char>(static_cast<std::uint8_t>(value));
                        break;
                    }
                    default: {
                        if (c < '0' || c > '7') malformed("an escape sequence is invalid");
                        unsigned value = static_cast<unsigned>(c - '0');
                        for (int i = 0; i < 2 && at_ + 1 < s_.size() && s_[at_ + 1] >= '0' && s_[at_ + 1] <= '7'; ++i)
                            value = value * 8 + static_cast<unsigned>(s_[++at_] - '0');
                        if (value > 255) malformed("an escape sequence is invalid");
                        c = static_cast<char>(static_cast<std::uint8_t>(value));
                    }
                }
                if (!c) malformed("a string holds a NUL character");
            }
            out += c;
        }
        ++at_;
        r_.units.budget.text(out.size() - from);
    }
    void keyword() {
        const auto from = at_;
        while (at_ < s_.size() && ((s_[at_] >= 'a' && s_[at_] <= 'z') || s_[at_] == '_')) ++at_;
        const auto word = s_.substr(from, at_ - from);
        if (needString_) malformed("a keyword has no string");
        if (word == "domain") Fail("unsupported_variant", "The gettext file uses the 'domain' directive; only single-domain files are read.");
        if (word == "msgctxt") {
            if (!pending_.strings.empty()) flush();
            if (pending_.hasContext || pending_.hasId) malformed("msgctxt is out of place");
            pending_.hasContext = true;
            field_ = Field::context;
            r_.units.budget.row();
        } else if (word == "msgid") {
            if (!pending_.strings.empty()) flush();
            if (pending_.hasId) malformed("msgid is out of place");
            if (!pending_.hasContext) r_.units.budget.row();
            pending_.hasId = true;
            field_ = Field::id;
        } else if (word == "msgid_plural") {
            if (!pending_.hasId || pending_.hasPlural || !pending_.strings.empty()) malformed("msgid_plural is out of place");
            pending_.hasPlural = true;
            field_ = Field::plural;
        } else if (word == "msgstr") {
            if (!pending_.hasId) malformed("msgstr is out of place");
            while (at_ < s_.size() && (s_[at_] == ' ' || s_[at_] == '\t')) ++at_;
            const bool indexed = at_ < s_.size() && s_[at_] == '[';
            if (indexed) {
                const auto close = s_.substr(at_, 16).find(']');
                std::size_t index = 0;
                if (close == std::string_view::npos || !ParseIndex(Trim(s_.substr(at_ + 1, close - 1)), 999999, index)) malformed("a plural index is invalid");
                at_ += close + 1;
                if (index != pending_.strings.size()) malformed("plural forms are not numbered 0, 1, 2, ...");
                if (index >= maximumPluralForms) Fail("plural_limit", "A message has more than 64 plural forms.");
                if (index) r_.units.budget.row();
            } else if (!pending_.strings.empty()) malformed("a message has two translations");
            if (!pending_.strings.empty() && indexed != pending_.indexed) malformed("msgstr and msgstr[n] are mixed");
            pending_.indexed = indexed;
            pending_.strings.emplace_back();
            field_ = Field::string;
        } else malformed("an unknown keyword is used");
        needString_ = true;
    }
    void emit() {
        auto charset = Charset::utf8;
        for (const auto& e : entries_)
            if (e.id.empty() && !e.hasContext && !e.hasPlural) {
                charset = HeaderCharset(e.strings.front());
                if (const auto language = LanguageTag(HeaderField(e.strings.front(), "Language")); !language.empty())
                    r_.report.emplace_back("language", language);
                r_.report.emplace_back("header", "true");
                break;
            }
        r_.report.emplace_back("source_charset", charset == Charset::latin1 ? "iso-8859-1" : charset == Charset::latin9 ? "iso-8859-15"
            : charset == Charset::windows1252 ? "windows-1252" : "utf-8");
        const auto text = [&](std::string& raw) { return charset == Charset::utf8 ? checked(std::move(raw)) : ToUtf8(raw, charset); };
        std::set<std::string> seen;
        r_.counts.add("messages", entries_.size());
        Units units(limits_);
        for (auto& e : entries_) {
            Unit base;
            base.context = text(e.context);
            base.key = text(e.id);
            base.comment = text(e.comment);
            base.flags = text(e.flags);
            if (!seen.insert(base.context + '\4' + base.key).second) r_.counts.add("duplicate_messages");
            if (HasFlag(base.flags, "fuzzy")) r_.counts.add("fuzzy_messages");
            if (!e.hasPlural) {
                base.source = base.key;
                base.target = text(e.strings.front());
                units.add(std::move(base));
                continue;
            }
            r_.counts.add("plural_messages");
            base.source = text(e.plural);
            for (std::size_t i = 0; i < e.strings.size(); ++i) {
                auto row = base;
                row.plural = std::to_string(i);
                row.target = text(e.strings[i]);
                units.add(std::move(row));
                base.comment.clear(); // comment and flags stand on the first form only
                base.flags.clear();
            }
        }
        r_.units.items = std::move(units.items);
    }
    static std::string checked(std::string raw) {
        if (!ValidUtf8(raw)) Fail("invalid_encoding", "The file holds bytes that are not valid in its character encoding.");
        return raw;
    }

    std::string_view s_;
    Reading& r_;
    const Limits& limits_;
    std::size_t at_ = 0;
    std::uint64_t line_ = 1, obsolete_ = 0;
    std::vector<Entry> entries_;
    Entry pending_;
    Field field_ = Field::none;
    bool needString_ = false;
};

void PoString(Out& out, std::string_view keyword, std::string_view text) {
    out << keyword << " ";
    const auto newline = text.find('\n');
    const bool lines = newline != std::string_view::npos && newline + 1 < text.size();
    if (lines) out << "\"\"\n";
    std::string line;
    const auto flush = [&] {
        out << "\"" << line << "\"\n";
        line.clear();
    };
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        switch (c) {
            case '\n':
                line += "\\n";
                if (i + 1 < text.size()) flush();
                break;
            case '\t': line += "\\t"; break;
            case '\r': line += "\\r"; break;
            case '\a': line += "\\a"; break;
            case '\b': line += "\\b"; break;
            case '\f': line += "\\f"; break;
            case '\v': line += "\\v"; break;
            case '"': line += "\\\""; break;
            case '\\': line += "\\\\"; break;
            default:
                if (const auto u = static_cast<std::uint8_t>(c); u < 0x20 || u == 0x7F) {
                    line += '\\';
                    for (int shift = 6; shift >= 0; shift -= 3) line += static_cast<char>('0' + ((u >> shift) & 7));
                } else line += c;
        }
    }
    flush();
}
struct Message {
    std::string context, id, plural;
    std::string comment, flags;
    std::vector<const Unit*> forms; // one for a plain message
    bool isPlural = false;
};
void WriteComments(Out& out, const Message& m, Counts& counts) {
    std::string previous;
    const auto lines = [&](auto&& each) {
        for (std::size_t at = 0; at <= m.comment.size() && !m.comment.empty();) {
            const auto end = std::min(m.comment.find('\n', at), m.comment.size());
            std::string line;
            for (const char c : std::string_view(m.comment).substr(at, end - at))
                if (c != '\r') line += c;
            while (!line.empty() && (line.back() == ' ' || line.back() == '\t')) line.pop_back();
            if (line.size() != end - at) counts.add("comments_adjusted"); // carriage returns, trailing blanks
            each(line);
            at = end + 1;
        }
    };
    lines([&](const std::string& line) {
        if (line.starts_with("#|") && Tagged(line)) previous += line + "\n";
        else if (Tagged(line)) out << line << "\n";
        else out << (line.empty() ? "#." : "#. ") << line << "\n";
    });
    if (!m.flags.empty()) out << "#, " << m.flags << "\n";
    out << previous;
}
std::string Utf8Header(const std::string& header, const std::string& language, Counts& counts) {
    std::string out;
    bool content = false, tongue = false;
    for (std::size_t at = 0; at < header.size();) {
        const auto end = std::min(header.find('\n', at), header.size());
        auto line = header.substr(at, end - at);
        const auto low = Lower(line);
        if (low.starts_with("content-type:")) {
            content = true;
            if (const auto charset = low.find("charset="); charset == std::string::npos) line += "; charset=UTF-8";
            else {
                const auto stop = std::min(low.find_first_of("; \t", charset + 8), low.size());
                if (const auto name = low.substr(charset + 8, stop - charset - 8); name != "utf-8") {
                    if (name != "charset") counts.add("header_charset_replaced");
                    line.replace(charset + 8, stop - charset - 8, "UTF-8");
                }
            }
        } else if (low.starts_with("language:")) {
            tongue = true;
            if (!language.empty()) line = "Language: " + language;
        }
        out += line;
        if (end < header.size()) out += '\n';
        at = end + 1;
    }
    if (!content || (!tongue && !language.empty())) {
        if (!out.empty() && out.back() != '\n') out += '\n';
        if (!tongue && !language.empty()) out += "Language: " + language + "\n";
        if (!content) out += "Content-Type: text/plain; charset=UTF-8\n";
    }
    return out;
}
}

Decoded ReadPo(Bytes source, const Limits& limits) noexcept {
    return GuardRead(source, limits, [&](Reading& reading) {
        auto text = Chars(source);
        if (text.starts_with("\xFF\xFE") || text.starts_with("\xFE\xFF"))
            Fail("unsupported_charset", "UTF-16 gettext files are not defined; save the file as UTF-8.");
        if (text.starts_with("\xEF\xBB\xBF")) {
            text.remove_prefix(3);
            reading.counts.add("byte_order_mark_dropped");
        }
        if (text.find('\0') != std::string_view::npos) Fail("po_malformed", "The gettext file holds a NUL byte.");
        // Classic Mac line ends: without this, the first comment would swallow the rest of the file.
        std::string lines;
        if (text.find('\n') == std::string_view::npos && text.find('\r') != std::string_view::npos) {
            lines = std::string(text);
            std::replace(lines.begin(), lines.end(), '\r', '\n');
            text = lines;
        }
        PoParser(text, reading, limits).run();
    });
}

Encoded WritePo(const Table& table, const WriteOptions& options, const Limits& limits) noexcept {
    return GuardWrite([&] {
        auto w = FromTable(table, {"key", "target"}, limits);
        std::vector<Message> messages;
        std::map<std::string, std::size_t> plurals; // context EOT id -> message
        std::map<std::string, bool> seen; // context EOT id -> is a plural
        const Unit* header = nullptr;
        std::size_t headerAt = 0;
        for (const auto& u : w.units) {
            if (IsHeader(u) && u.plural.empty()) {
                if (header) Fail("duplicate_key", "The table holds two header rows (empty key and source).");
                header = &u;
                headerAt = messages.size();
                messages.push_back({{}, {}, {}, u.comment, u.flags, {&u}, false});
                continue;
            }
            Message m;
            m.isPlural = !u.plural.empty();
            m.context = u.context;
            m.id = u.key;
            if (m.isPlural) m.plural = u.source.empty() ? u.key : u.source;
            else if (!u.source.empty() && u.source != u.key) {
                // A file with symbolic identifiers: the source text is the msgid, the key its context.
                m.id = u.source;
                if (u.key.empty()) {}
                else if (m.context.empty()) {
                    m.context = u.key;
                    w.counts.add("keys_written_as_context");
                } else {
                    m.context += "|" + u.key;
                    w.counts.add("keys_joined_to_context");
                }
            }
            if (m.id.empty()) Fail("missing_key", "A table row has neither a key nor a source text.");
            const auto identity = m.context + '\4' + m.id;
            if (m.isPlural) {
                const auto [found, fresh] = plurals.emplace(identity, messages.size());
                if (!fresh) {
                    auto& group = messages[found->second];
                    if (group.plural != m.plural) Fail("plural_invalid", "The plural forms of one key have different source texts.");
                    if (group.forms.size() >= maximumPluralForms) Fail("plural_limit", "A message has more than 64 plural forms.");
                    group.forms.push_back(&u);
                    if (u.comment != group.comment) Join(group.comment, u.comment, "\n");
                    if (!u.flags.empty() && u.flags != group.flags) {
                        const auto held = SplitFlags(group.flags);
                        std::set<std::string> known(held.begin(), held.end());
                        for (const auto& flag : SplitFlags(u.flags))
                            if (known.insert(flag).second) AddFlag(group.flags, flag);
                    }
                    continue;
                }
            }
            if (const auto [held, fresh] = seen.emplace(identity, m.isPlural); !fresh) {
                // gettext has one name space for plain and plural messages; Android has two.
                m.context += std::string(m.context.empty() ? "" : "|") + (m.isPlural ? "plural" : "single");
                if (held->second == m.isPlural || !seen.emplace(m.context + '\4' + m.id, m.isPlural).second)
                    Fail("duplicate_key", "Two rows describe the same message (same context and msgid).");
                w.counts.add("contexts_added");
            }
            m.comment = u.comment;
            m.flags = u.flags;
            m.forms.push_back(&u);
            messages.push_back(std::move(m));
        }
        std::size_t forms = 0;
        for (auto& m : messages) {
            if (!m.isPlural) continue;
            std::vector<const Unit*> ordered(m.forms.size(), nullptr);
            const bool named = CategoryRank(m.forms.front()->plural) >= 0;
            if (named) {
                std::sort(m.forms.begin(), m.forms.end(), [](const Unit* a, const Unit* b) { return CategoryRank(a->plural) < CategoryRank(b->plural); });
                w.counts.add("plural_categories_numbered");
            }
            for (std::size_t i = 0; i < m.forms.size(); ++i) {
                std::size_t index = i;
                const auto& name = m.forms[i]->plural;
                const bool ok = named ? CategoryRank(name) >= 0 && (i == 0 || m.forms[i - 1]->plural != name)
                                      : ParseIndex(name, m.forms.size() - 1, index) && !ordered[index];
                if (!ok) Fail("plural_invalid", "The plural_index values of one key must be 0, 1, 2, ... or distinct CLDR categories.");
                ordered[index] = m.forms[i];
            }
            m.forms = std::move(ordered);
            forms = std::max(forms, m.forms.size());
        }
        const auto language = LanguageTag(options.language);
        if (!options.language.empty() && language.empty()) Fail("invalid_options", "language must be a language tag.");
        Out out(limits);
        std::string headerText;
        if (header) {
            WriteComments(out, messages[headerAt], w.counts);
            headerText = Utf8Header(header->target, language, w.counts);
        } else {
            headerText = "MIME-Version: 1.0\nContent-Type: text/plain; charset=UTF-8\nContent-Transfer-Encoding: 8bit\n";
            if (!language.empty()) headerText = "Language: " + language + "\n" + headerText;
            if (forms == 1) headerText += "Plural-Forms: nplurals=1; plural=0;\n";
            if (forms == 2) headerText += "Plural-Forms: nplurals=2; plural=(n != 1);\n";
            w.report.emplace_back("header_synthesized", "true");
        }
        PoString(out, "msgid", "");
        PoString(out, "msgstr", headerText);
        for (std::size_t i = 0; i < messages.size(); ++i) {
            if (header && i == headerAt) continue;
            auto& m = messages[i];
            // A state that asks for review must not reach a compiled catalogue as final.
            const auto flags = SplitFlags(m.flags);
            if (std::any_of(flags.begin(), flags.end(), [](const std::string& f) { return f.starts_with("state=needs-"); }) && !HasFlag(m.flags, "fuzzy")) {
                m.flags = "fuzzy, " + m.flags;
                w.counts.add("marked_fuzzy");
            }
            out << "\n";
            WriteComments(out, m, w.counts);
            if (!m.context.empty()) PoString(out, "msgctxt", m.context);
            PoString(out, "msgid", m.id);
            if (!m.isPlural) {
                PoString(out, "msgstr", m.forms.front()->target);
                continue;
            }
            PoString(out, "msgid_plural", m.plural);
            for (std::size_t n = 0; n < m.forms.size(); ++n) PoString(out, "msgstr[" + std::to_string(n) + "]", m.forms[n]->target);
        }
        w.report.emplace_back("messages", std::to_string(messages.size() - (header ? 1 : 0)));
        return FinishWrite(std::move(w), out.text());
    });
}

bool LooksLikePo(Bytes bytes) {
    const auto text = SniffText(bytes, 65536);
    bool id = false;
    for (std::size_t at = 0; at < text.size();) {
        const auto end = std::min(text.find('\n', at), text.size());
        auto line = Trim(std::string_view(text).substr(at, end - at));
        at = end + 1;
        if (line.empty() || line[0] == '#') continue;
        if (!id) {
            if (line.starts_with("msgctxt") || line[0] == '"') continue;
            if (!line.starts_with("msgid")) return false;
            id = true;
        } else if (line.starts_with("msgstr")) return true;
        else if (line[0] != '"' && !line.starts_with("msgid_plural")) return false;
    }
    return false;
}
} // namespace arken::fmt::l10n
