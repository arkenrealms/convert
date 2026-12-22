#include "internal.hpp"
#include <algorithm>

namespace arken::fmt::biblio::detail {
std::string_view BibtexToCslType(std::string_view entryType) {
    static const std::unordered_map<std::string_view, std::string_view> types{{"article", "article-journal"}, {"suppperiodical", "article-journal"},
        {"periodical", "periodical"}, {"book", "book"}, {"mvbook", "book"}, {"collection", "book"}, {"mvcollection", "book"}, {"reference", "book"}, {"mvreference", "book"},
        {"proceedings", "book"}, {"mvproceedings", "book"}, {"manual", "book"}, {"booklet", "pamphlet"}, {"inbook", "chapter"}, {"incollection", "chapter"},
        {"bookinbook", "chapter"}, {"suppbook", "chapter"}, {"suppcollection", "chapter"}, {"inreference", "entry-encyclopedia"}, {"inproceedings", "paper-conference"},
        {"conference", "paper-conference"}, {"phdthesis", "thesis"}, {"mastersthesis", "thesis"}, {"thesis", "thesis"}, {"techreport", "report"}, {"report", "report"},
        {"unpublished", "manuscript"}, {"online", "webpage"}, {"electronic", "webpage"}, {"www", "webpage"}, {"webpage", "webpage"}, {"patent", "patent"}, {"dataset", "dataset"},
        {"software", "software"}, {"misc", "document"}, {"standard", "standard"}, {"legislation", "legislation"}, {"jurisdiction", "legal_case"}, {"legal", "treaty"},
        {"letter", "personal_communication"}, {"image", "graphic"}, {"artwork", "graphic"}, {"movie", "motion_picture"}, {"video", "motion_picture"}, {"music", "song"},
        {"audio", "song"}, {"performance", "performance"}, {"review", "review"}};
    const auto it = types.find(entryType);
    return it == types.end() ? std::string_view() : it->second;
}
bool BookLike(std::string_view type) {
    return type == "book" || type == "chapter" || type == "paper-conference" || type == "pamphlet" || type == "entry-encyclopedia" || type == "collection" || type == "entry-dictionary";
}
bool ArticleLike(std::string_view type) { return type.starts_with("article") || type == "periodical" || type.starts_with("review"); }
namespace {
struct Field {
    std::string name, raw; // lowercase name; TeX source with macros expanded
};
struct Entry {
    std::string type, key;
    std::vector<Field> fields;
};
using Fields = std::map<std::string_view, const std::string*>;

class Parser {
public:
    Parser(Context& context, std::string_view s) : context_(context), s_(s) {
        static constexpr std::string_view months[] = {"jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec"};
        for (const auto month : months) macros_.emplace(month, month);
    }
    std::vector<Entry> run() {
        std::vector<Entry> entries;
        while (true) {
            const auto start = s_.find('@', at_);
            if (start == std::string_view::npos) break;
            at_ = start + 1;
            const auto near = s_.substr(start > 256 ? start - 256 : 0, std::min<std::size_t>(start, 256));
            const auto before = Trim(near.substr(near.rfind('\n') == std::string_view::npos ? 0 : near.rfind('\n') + 1));
            if (!before.empty() && before.front() == '%') { // a commented-out entry
                context_.tally.add("commented_entries_skipped");
                at_ = std::min(s_.find('\n', at_), s_.size());
                continue;
            }
            skip();
            const auto name = at_;
            while (at_ < s_.size() && (IsAlpha(s_[at_]) || IsDigit(s_[at_]) || s_[at_] == '_' || s_[at_] == '-')) ++at_;
            const auto type = Lower(s_.substr(name, at_ - name));
            skip();
            if (type.empty() || IsDigit(type.front())) continue; // text outside entries is a comment
            // "name@host" in free text is not an entry.
            if (start > 0 && !IsSpace(s_[start - 1]) && s_[start - 1] != '}' && s_[start - 1] != ')' && s_[start - 1] != ',' && s_[start - 1] != '%' && s_[start - 1] != ';') continue;
            if (type == "comment") {
                context_.tally.add("comments_skipped");
                if (at_ < s_.size() && s_[at_] == '{') skipBalanced();
                continue;
            }
            entryStart_ = start;
            if (at_ >= s_.size()) {
                if (BibtexToCslType(type).empty() && type != "string" && type != "preamble") break;
                error("");
            }
            if (s_[at_] != '{' && s_[at_] != '(') continue;
            const char close = s_[at_++] == '{' ? '}' : ')';
            if (type == "preamble") {
                (void)value();
                expect(close);
                context_.tally.add("preambles_skipped");
            } else if (type == "string") macro(close);
            else {
                context_.entry();
                entries.push_back(entry(type, close));
            }
        }
        return entries;
    }

private:
    [[noreturn]] void error(const std::string& what) {
        if (at_ >= s_.size()) Fail("truncated", "The BibTeX file ends inside the entry that starts at line " + std::to_string(1 + std::count(s_.begin(), s_.begin() + static_cast<std::ptrdiff_t>(entryStart_), '\n')) + ": it is cut off, or its braces or quotes do not balance.");
        const auto line = 1 + std::count(s_.begin(), s_.begin() + static_cast<std::ptrdiff_t>(at_), '\n');
        Fail("syntax_error", "The BibTeX file is malformed at line " + std::to_string(line) + ": " + what + ".");
    }
    void skip() { // whitespace and % comment lines
        while (at_ < s_.size()) {
            if (IsSpace(s_[at_])) ++at_;
            else if (s_[at_] == '%') {
                while (at_ < s_.size() && s_[at_] != '\n') ++at_;
            } else return;
        }
    }
    void expect(char c) {
        skip();
        if (at_ >= s_.size() || s_[at_] != c) error(std::string("'") + c + "' is expected");
        ++at_;
    }
    void skipBalanced() { // an unbalanced comment only hides its own first line
        const auto start = at_;
        std::size_t open = 0;
        if (!unbalancedComment_)
            for (; at_ < s_.size(); ++at_) {
                if (s_[at_] == '{') ++open;
                else if (s_[at_] == '}' && --open == 0) {
                    ++at_;
                    return;
                }
            }
        unbalancedComment_ = true; // the scan reached the end once: do not repeat it
        at_ = std::min(s_.find('\n', start), s_.size());
    }
    static bool nameChar(char c) {
        return !IsSpace(c) && c != '"' && c != '#' && c != '%' && c != '\'' && c != '(' && c != ')' && c != ',' && c != '=' && c != '{' && c != '}' && c != '@' && c != '\\';
    }
    std::string name() {
        skip();
        const auto start = at_;
        while (at_ < s_.size() && nameChar(s_[at_])) ++at_;
        if (at_ == start) error("a field name is expected");
        return Lower(s_.substr(start, at_ - start));
    }
    void append(std::string& out, std::string_view piece) {
        if (piece.size() > context_.limits.maximumFieldBytes - std::min<std::uint64_t>(out.size(), context_.limits.maximumFieldBytes))
            Fail("field_limit", "A BibTeX field is longer than this conversion admits.");
        context_.text(piece.size());
        out += piece;
    }
    std::string value() {
        std::string out;
        while (true) {
            skip();
            if (at_ >= s_.size()) error("");
            const char c = s_[at_];
            if (c == '{' || c == '"') {
                const auto start = ++at_;
                std::size_t open = 0;
                for (;; ++at_) {
                    if (at_ >= s_.size()) error("");
                    const char d = s_[at_];
                    if (d == '{') ++open;
                    else if (d == '}') {
                        if (open == 0 && c == '{') break;
                        if (open == 0) error("a quoted value closes a brace that it did not open");
                        --open;
                    } else if (d == '"' && c == '"' && open == 0) break;
                }
                append(out, s_.substr(start, at_ - start));
                ++at_;
            } else if (IsDigit(c)) {
                const auto start = at_;
                while (at_ < s_.size() && nameChar(s_[at_])) ++at_;
                append(out, s_.substr(start, at_ - start));
            } else {
                if (!nameChar(c)) error("a field value is expected");
                const auto macro = name();
                const auto it = macros_.find(macro);
                if (it != macros_.end()) append(out, it->second);
                else {
                    context_.tally.add("undefined_macros");
                    context_.tally.name("undefined_macro", macro);
                    append(out, macro);
                }
            }
            skip();
            if (at_ >= s_.size() || s_[at_] != '#') return out;
            ++at_;
        }
    }
    void macro(char close) {
        skip();
        if (at_ < s_.size() && s_[at_] == close) {
            ++at_;
            return;
        }
        auto id = name();
        expect('=');
        auto text = value();
        skip();
        if (at_ < s_.size() && s_[at_] == ',') ++at_;
        expect(close);
        context_.node();
        context_.tally.add("macros");
        macros_.insert_or_assign(std::move(id), std::move(text));
    }
    Entry entry(const std::string& type, char close) {
        Entry out;
        out.type = type;
        skip();
        const auto start = at_;
        while (at_ < s_.size() && s_[at_] != ',' && s_[at_] != '}' && s_[at_] != '=' && s_[at_] != '{' && s_[at_] != '"' && s_[at_] != '\n' && (s_[at_] != ')' || close != ')')) ++at_;
        auto after = at_;
        while (after < s_.size() && IsSpace(s_[after])) ++after;
        if (after >= s_.size()) {
            at_ = s_.size();
            error("");
        }
        const auto key = Trim(s_.substr(start, at_ - start));
        bool field = s_[after] == '=';
        if (field) { // "@article{title = {...}": an entry without a key
            auto next = after + 1;
            while (next < s_.size() && IsSpace(s_[next])) ++next;
            field = key.find_first_of(" \t/:") == std::string_view::npos && next < s_.size() && (s_[next] == '{' || s_[next] == '"' || IsDigit(s_[next]) || IsAlpha(s_[next]));
            if (!field) error("the citation key holds an equals sign");
            at_ = start;
        } else {
            at_ = after;
            if (s_[at_] != ',' && s_[at_] != close) {
                if (!nameChar(s_[at_]) || s_.substr(start, after - start).find('\n') == std::string_view::npos) error("a comma is expected after the citation key");
                context_.tally.add("missing_commas");
            }
            out.key = Collapse(key);
            context_.text(out.key.size());
        }
        std::unordered_set<std::string> names;
        while (true) {
            skip();
            if (at_ >= s_.size()) error("");
            if (s_[at_] == ',') {
                ++at_;
                continue;
            }
            if (s_[at_] == close) {
                ++at_;
                return out;
            }
            auto id = name();
            expect('=');
            auto text = value();
            skip();
            if (at_ < s_.size() && s_[at_] != ',' && s_[at_] != close) {
                if (!nameChar(s_[at_])) error("a comma or the end of the entry is expected");
                context_.tally.add("missing_commas");
            }
            if (!names.insert(id).second) {
                auto& first = *std::find_if(out.fields.begin(), out.fields.end(), [&](const Field& f) { return f.name == id; });
                if (first.raw == text) continue;
                if (id == "keywords" || id == "keyword") {
                    append(first.raw, ", ");
                    append(first.raw, text);
                } else context_.tally.add("duplicate_fields_dropped"); // BibTeX keeps the first one
                continue;
            }
            if (names.size() > context_.limits.maximumFieldsPerEntry) Fail("field_limit", "A BibTeX entry has more fields than this conversion admits.");
            context_.node();
            out.fields.push_back(Field{std::move(id), std::move(text)});
        }
    }
    Context& context_;
    std::string_view s_;
    std::size_t at_ = 0;
    std::size_t entryStart_ = 0;
    bool unbalancedComment_ = false;
    std::unordered_map<std::string, std::string> macros_;
};

// Names -------------------------------------------------------------------------------------
std::vector<std::string_view> SplitAtDepthZero(std::string_view s, bool comma) { // at commas, or at the word "and"
    std::vector<std::string_view> out;
    std::size_t open = 0, start = 0;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '{') ++open;
        else if (s[i] == '}') open -= open ? 1 : 0;
        else if (open) continue;
        else if (comma && s[i] == ',') {
            out.push_back(Trim(s.substr(start, i - start)));
            start = i + 1;
        } else if (!comma && IsSpace(s[i]) && i + 4 < s.size() && IsSpace(s[i + 4]) && Lower(s.substr(i + 1, 3)) == "and") {
            out.push_back(start < i ? Trim(s.substr(start, i - start)) : std::string_view());
            start = i + 5;
            i += 3; // the space after "and" may open the next one
        }
    }
    out.push_back(Trim(s.substr(start)));
    return out;
}
std::vector<std::string_view> Words(std::string_view s) {
    std::vector<std::string_view> out;
    std::size_t open = 0, start = 0;
    bool word = false;
    for (std::size_t i = 0; i <= s.size(); ++i) {
        const bool gap = i == s.size() || (open == 0 && (IsSpace(s[i]) || (s[i] == '~' && (i == 0 || s[i - 1] != '\\'))));
        if (gap) {
            if (word) out.push_back(s.substr(start, i - start));
            word = false;
            continue;
        }
        if (!word) start = i;
        word = true;
        if (s[i] == '{') ++open;
        else if (s[i] == '}') open -= open ? 1 : 0;
    }
    return out;
}
class NameReader {
public:
    explicit NameReader(Context& context) : context_(context) {}
    std::string text(std::string_view raw) { return DecodeTex(context_, raw, false, true); }
    std::string text(const std::vector<std::string_view>& words, std::size_t from, std::size_t to) {
        if (from >= to) return {};
        const auto* first = words[from].data();
        const auto* last = words[to - 1].data() + words[to - 1].size();
        return text(std::string_view(first, static_cast<std::size_t>(last - first)));
    }
    bool particle(std::string_view word) { // BibTeX: the first letter at brace depth zero, or of a special character
        if (word.front() == '{' && (word.size() < 2 || word[1] != '\\')) return false;
        return StartsLower(DecodeTex(context_, word, false, true));
    }
    Name one(std::string_view raw) {
        Name name;
        raw = Trim(raw);
        if (raw.size() >= 2 && raw.front() == '{' && raw.back() == '}' && BalancedBraces(raw.substr(1, raw.size() - 2)) && raw[1] != '\\') {
            name.literal = text(raw);
            return name;
        }
        const auto parts = SplitAtDepthZero(raw, true);
        if (extended(parts, name)) return name;
        if (parts.size() == 1) {
            const auto words = Words(parts[0]);
            if (words.empty()) return name;
            std::size_t from = words.size() - 1, to = from; // the particles run from the first to the last lowercase word
            for (std::size_t i = 0; i + 1 < words.size(); ++i)
                if (particle(words[i])) {
                    from = std::min(from, i);
                    to = i + 1;
                }
            if (from == words.size() - 1) to = from;
            name.given = text(words, 0, from);
            name.dropping = text(words, from, to);
            name.family = text(words, to, words.size());
            return name;
        }
        const auto words = Words(parts[0]);
        std::size_t family = 0;
        while (family + 1 < words.size() && particle(words[family])) ++family; // particles only lead: "Garcia y Vega, X" is one family name
        name.dropping = text(words, 0, family);
        name.family = text(words, family, words.size());
        if (parts.size() == 2) name.given = text(parts[1]);
        else {
            name.suffix = text(parts[1]);
            for (std::size_t i = 2; i < parts.size(); ++i) {
                if (i > 2) name.given += ", ";
                name.given += text(parts[i]);
            }
        }
        if (name.family.empty() && !name.dropping.empty()) std::swap(name.family, name.dropping);
        if (name.family.empty() && !name.given.empty()) std::swap(name.literal, name.given);
        return name;
    }

private:
    bool extended(const std::vector<std::string_view>& parts, Name& name) { // BibLaTeX "family=Berg, given=Hans, prefix=von"
        const auto key = [](std::string_view part) { return part.find('=') == std::string_view::npos ? std::string() : Lower(Trim(part.substr(0, part.find('=')))); };
        const auto first = key(parts[0]);
        if (first != "family" && first != "given" && first != "prefix" && first != "suffix") return false;
        for (const auto part : parts) {
            const auto id = key(part);
            const auto value = text(part.substr(std::min(part.find('=') + 1, part.size())));
            if (id == "family") name.family = value;
            else if (id == "given") name.given = value;
            else if (id == "prefix") name.dropping = value;
            else if (id == "suffix") name.suffix = value;
            else if (id == "useprefix") prefix = Lower(value) == "true";
            else context_.tally.add("name_parts_dropped");
        }
        if (prefix) std::swap(name.dropping, name.nonDropping);
        prefix = false;
        return true;
    }
    bool prefix = false;
    Context& context_;
};

// Fields ------------------------------------------------------------------------------------
bool Inheritable(std::string_view name) { // BibLaTeX's list of fields that a cross-reference never passes on
    static const std::unordered_set<std::string_view> no{"crossref", "xref", "xdata", "ids", "key", "label", "options", "entryset", "entrysubtype", "execute", "presort", "related",
        "relatedoptions", "relatedstring", "relatedtype", "shorthand", "shorthandintro", "sortkey", "sorttitle", "shorttitle", "indextitle", "indexsorttitle", "file", "timestamp",
        "owner", "groups", "abstract", "keywords", "keyword", "pages", "date-added", "date-modified", "creationdate", "modificationdate"};
    return !no.contains(name) && !name.starts_with("bdsk-") && !name.starts_with("csl-") && !name.starts_with("__");
}
std::string Language(std::string_view name) {
    static const std::unordered_map<std::string_view, std::string_view> tags{{"english", "en-US"}, {"american", "en-US"}, {"usenglish", "en-US"}, {"british", "en-GB"}, {"ukenglish", "en-GB"},
        {"german", "de-DE"}, {"ngerman", "de-DE"}, {"austrian", "de-AT"}, {"naustrian", "de-AT"}, {"french", "fr-FR"}, {"francais", "fr-FR"}, {"spanish", "es-ES"}, {"italian", "it-IT"},
        {"portuguese", "pt-PT"}, {"brazilian", "pt-BR"}, {"brazil", "pt-BR"}, {"dutch", "nl-NL"}, {"russian", "ru-RU"}, {"polish", "pl-PL"}, {"czech", "cs-CZ"}, {"danish", "da-DK"},
        {"swedish", "sv-SE"}, {"norwegian", "nb-NO"}, {"finnish", "fi-FI"}, {"greek", "el-GR"}, {"turkish", "tr-TR"}, {"japanese", "ja-JP"}, {"chinese", "zh-CN"}, {"latin", "la"}, {"norsk", "nb-NO"}, {"nynorsk", "nn-NO"},
        {"magyar", "hu-HU"}, {"hungarian", "hu-HU"}, {"slovak", "sk-SK"}, {"slovene", "sl-SI"}, {"slovenian", "sl-SI"}, {"croatian", "hr-HR"}, {"ukrainian", "uk-UA"}, {"romanian", "ro-RO"}, {"bulgarian", "bg-BG"},
        {"catalan", "ca-AD"}, {"estonian", "et-EE"}, {"latvian", "lv-LV"}, {"lithuanian", "lt-LT"}, {"icelandic", "is-IS"}, {"hebrew", "he-IL"}, {"arabic", "ar"}, {"korean", "ko-KR"}};
    const auto it = tags.find(Lower(name.starts_with("lang") ? name.substr(4) : name)); // also BibLaTeX's "langfrench"
    return std::string(it == tags.end() ? name : it->second);
}

class ItemReader {
public:
    ItemReader(Context& context, const BibtexReadOptions& options, Fields fields) : context_(context), options_(options), names_(context), fields_(std::move(fields)) {}
    Value run(const Entry& entry) {
        auto item = Value::Object();
        context_.text(entry.key.size());
        Put(context_, item, "id", Value::Text(entry.key));
        std::string type(BibtexToCslType(entry.type));
        if (const auto* own = take("csl-type")) {
            if (KnownType(Trim(*own))) type = Trim(*own);
            else used_.erase("csl-type"); // stays in custom
        }
        if (type.empty()) {
            type = "document";
            context_.tally.add("unknown_entry_types");
            context_.tally.name("unknown_entry_type", entry.type);
        }
        type_ = type;
        Put(context_, item, "type", Value::Text(type));
        prefixes_ = optionSet("useprefix=true");

        title(item);
        names(item, "author", "author");
        std::string_view role = "editor"; // BibLaTeX editors in another role
        if (const auto it = fields_.find("editortype"); it != fields_.end() && has("editor"))
            for (const std::string_view known : {"director", "compiler", "organizer", "producer", "narrator", "performer"})
                if (known == Lower(Trim(*it->second))) role = known;
        if (role != "editor") (void)take("editortype");
        names(item, "editor", role);
        names(item, "translator", "translator");
        names(item, "bookauthor", "container-author");
        names(item, "director", "director");
        containers(item);
        issued(item);
        dates(item, "urldate", "accessed");
        dates(item, "lastchecked", "accessed");
        dates(item, "lastaccessed", "accessed");
        dates(item, "eventdate", "event-date");
        dates(item, "origdate", "original-date");
        text(item, "origtitle", "original-title");
        text(item, "origpublisher", "original-publisher");
        text(item, "origlocation", "original-publisher-place");
        text(item, "volume", "volume");
        text(item, "volumes", "number-of-volumes");
        const std::string_view number = ArticleLike(type) ? "issue" : BookLike(type) ? "collection-number" : "number";
        text(item, "number", number);
        text(item, "issue", "issue");
        pages(item);
        text(item, "pagetotal", "number-of-pages");
        text(item, "chapter", "chapter-number");
        text(item, "edition", "edition");
        publisher(item);
        text(item, "address", "publisher-place"); // with both, ACM style: location is the place of the conference
        text(item, "location", "publisher-place");
        text(item, "venue", "event-place");
        text(item, "location", "event-place");
        text(item, "eventtitle", "event-title");
        text(item, "type", "genre");
        genre(item);
        if (type == "thesis" && !Find(item, "genre")) {
            if (entry.type == "phdthesis") PutText(context_, item, "genre", "PhD thesis");
            if (entry.type == "mastersthesis") PutText(context_, item, "genre", "Master's thesis");
        }
        text(item, "version", "version");
        text(item, "pubstate", "status");
        if (const auto* raw = take("langid")) PutText(context_, item, "language", Language(DecodeTex(context_, *raw)));
        if (const auto* raw = Find(item, "language") ? nullptr : take("language")) PutText(context_, item, "language", Language(DecodeTex(context_, *raw)));
        if (const auto* raw = take("doi")) PutText(context_, item, "DOI", PlainDoi(DecodeTexVerbatim(*raw)));
        if (const auto* raw = take("url")) PutText(context_, item, "URL", DecodeTexVerbatim(*raw));
        howpublished(item);
        text(item, "isbn", "ISBN");
        text(item, "issn", "ISSN");
        text(item, "pmid", "PMID");
        text(item, "pmcid", "PMCID");
        eprint(item);
        text(item, "lccn", "call-number");
        text(item, "abstract", "abstract");
        text(item, "keywords", "keyword");
        text(item, "keyword", "keyword");
        text(item, "note", "note");
        text(item, "annotation", "annote");
        text(item, "annote", "annote");
        extensions(item);
        Custom custom;
        for (const auto& [name, raw] : fields_)
            if (!used_.contains(name)) custom.add(context_, "bibtex:" + std::string(name), *raw);
        if (StandardEntryType(type, TextOf(item, "genre"), false) != entry.type) custom.add(context_, "bibtex:type", entry.type);
        custom.store(context_, item);
        return item;
    }

private:
    const std::string* take(std::string_view name) {
        const auto it = fields_.find(name);
        if (it == fields_.end() || used_.contains(name)) return nullptr;
        used_.insert(it->first);
        return it->second;
    }
    [[nodiscard]] bool has(std::string_view name) const { return fields_.contains(name) && !used_.contains(name); }
    bool optionSet(std::string_view option) const {
        const auto it = fields_.find("options");
        if (it == fields_.end()) return false;
        std::string plain;
        for (const char c : *it->second)
            if (!IsSpace(c)) plain += c;
        return Lower(plain).find(option) != std::string::npos;
    }
    void text(Value& item, std::string_view field, std::string_view variable) {
        if (Find(item, variable)) return; // the other field stays in custom
        if (const auto* raw = take(field)) PutText(context_, item, variable, DecodeTex(context_, *raw));
    }
    void names(Value& item, std::string_view field, std::string_view variable) {
        const auto* raw = take(field);
        if (!raw) return;
        std::vector<Name> list;
        for (const auto one : SplitAtDepthZero(*raw, false)) {
            if (one.empty()) continue;
            auto name = names_.one(one);
            if (one == "others") { // "and others": an incomplete list
                name = {};
                name.literal = one;
            }
            if (prefixes_ && name.nonDropping.empty()) std::swap(name.dropping, name.nonDropping);
            context_.node();
            context_.text(sizeof(Name));
            list.push_back(std::move(name));
        }
        PutNames(context_, item, variable, list);
    }
    std::string joined(std::string_view main, std::string_view sub, std::string_view addon) {
        std::string out;
        const auto* a = take(main);
        const auto* b = take(sub);
        const auto* c = take(addon);
        const auto decode = [&](const std::string& raw) { return DecodeTex(context_, raw, options_.keepCaseProtection); };
        if (a) out = decode(*a);
        if (b) {
            if (!out.empty()) out += out.back() == '?' || out.back() == '!' || out.back() == ':' ? " " : ": ";
            out += decode(*b);
        }
        if (c) {
            if (!out.empty()) out += out.back() == '.' || out.back() == '?' || out.back() == '!' ? " " : ". ";
            out += decode(*c);
        }
        return out;
    }
    void title(Value& item) {
        if (has("title") || !has("maintitle")) PutText(context_, item, "title", joined("title", "subtitle", "titleaddon"));
        else PutText(context_, item, "title", joined("maintitle", "mainsubtitle", "maintitleaddon"));
        if (const auto* raw = take("shorttitle")) PutText(context_, item, "title-short", DecodeTex(context_, *raw, options_.keepCaseProtection));
    }
    void containers(Value& item) {
        if (ArticleLike(type_) && (has("journaltitle") || has("journal"))) { // a booktitle beside it stays in custom
            if (has("journaltitle")) PutText(context_, item, "container-title", joined("journaltitle", "journalsubtitle", ""));
            else text(item, "journal", "container-title");
        } else book(item);
        text(item, "journal", "container-title-short"); // a journal beside journaltitle is its short form
        text(item, "shortjournal", "container-title-short");
        text(item, "series", "collection-title");
    }
    void book(Value& item) {
        auto book = joined("booktitle", "booksubtitle", "booktitleaddon");
        if (has("maintitle")) {
            auto main = joined("maintitle", "mainsubtitle", "maintitleaddon");
            PutText(context_, item, "container-title", std::move(main));
            PutText(context_, item, "volume-title", std::move(book));
        } else if (!book.empty()) PutText(context_, item, "container-title", std::move(book));
        else if (has("journaltitle")) PutText(context_, item, "container-title", joined("journaltitle", "journalsubtitle", ""));
        else text(item, "journal", "container-title");
    }
    void issued(Value& item) {
        if (const auto* raw = has("date") ? take("date") : nullptr) {
            const auto plain = DecodeTex(context_, *raw);
            auto date = ParseIsoDate(DecodeTexVerbatim(*raw));
            if (!date) date = ParseLooseDate(plain);
            if (date && !date->parts.front().hasYear) date.reset();
            if (!date) date = ParseYear(plain);
            if (!date) {
                date.emplace();
                date->literal = plain;
                if (has("year")) { // keep the readable year, and the odd text beside it
                    used_.erase("date");
                    date.reset();
                } else context_.tally.add("unparsed_dates");
            }
            if (date) {
                if (date->parts.size() == 1 && !date->parts[0].month && date->parts[0].year > 0 && has("month")) month(*date);
                if (!date->empty()) Put(context_, item, "issued", DateValue(context_, *date));
                repeated(*date);
                return;
            }
        }
        const auto* raw = take("year");
        if (!raw) return;
        const auto plain = DecodeTex(context_, *raw);
        if (plain.empty()) return;
        auto date = ParseYear(plain);
        if (!date) {
            if (auto loose = ParseLooseDate(plain); loose && loose->parts.front().hasYear) date = loose;
        }
        if (!date) {
            date.emplace();
            date->literal = plain;
            context_.tally.add("unparsed_dates");
        } else if (date->parts.size() == 1 && !date->parts[0].month && has("month")) month(*date);
        Put(context_, item, "issued", DateValue(context_, *date));
    }
    // year, month and day beside a date: dropped when they repeat it, otherwise they stay in custom.
    void repeated(const Date& date) {
        const auto plain = [&](std::string_view name) { return DecodeTex(context_, *fields_.find(name)->second); };
        const auto number = [](const std::string& text) { return !text.empty() && text.size() <= 2 && std::all_of(text.begin(), text.end(), IsDigit) ? std::stoi(text) : 0; };
        const auto within = [&](auto test) { return std::any_of(date.parts.begin(), date.parts.end(), test); };
        if (has("year")) {
            const auto text = plain("year");
            const auto year = ParseYear(text);
            if (text.empty() || text == date.literal || (year && within([&](const DatePart& part) { return part.year == year->parts[0].year; }))) (void)take("year");
        }
        if (has("month")) {
            const auto text = plain("month");
            int month = number(text);
            if (!month)
                if (const auto loose = ParseLooseDate(text)) month = loose->parts[0].month;
            if (text.empty() || (month && within([&](const DatePart& part) { return part.month == month; }))) (void)take("month");
        }
        if (has("day")) {
            const auto text = plain("day");
            const int day = number(text);
            if (text.empty() || (day && within([&](const DatePart& part) { return part.day == day; }))) (void)take("day");
        }
    }
    void month(Date& date) {
        const auto plain = DecodeTex(context_, *fields_.find("month")->second);
        const int year = date.parts[0].year;
        std::optional<Date> found;
        if (!plain.empty() && plain.size() <= 2 && std::all_of(plain.begin(), plain.end(), IsDigit)) {
            const int number = std::stoi(plain);
            if ((number >= 1 && number <= 12) || (number >= 21 && number <= 24)) {
                found.emplace();
                found->parts.push_back(DatePart{0, number, 0, false});
            }
        } else found = ParseLooseDate(plain);
        if (!found || found->parts.front().hasYear) {
            context_.tally.add("unparsed_dates");
            return; // stays in custom
        }
        (void)take("month");
        for (auto& part : found->parts) {
            part.year = year;
            part.hasYear = true;
        }
        if (found->parts.size() == 1 && !found->parts[0].day && has("day")) {
            const auto day = DecodeTex(context_, *fields_.find("day")->second);
            if (!day.empty() && day.size() <= 2 && std::all_of(day.begin(), day.end(), IsDigit) && std::stoi(day) >= 1 && std::stoi(day) <= 31 && found->parts[0].month <= 12) {
                found->parts[0].day = std::stoi(day);
                (void)take("day");
            }
        }
        date.parts = std::move(found->parts);
    }
    void dates(Value& item, std::string_view field, std::string_view variable) {
        if (Find(item, variable)) return;
        const auto* raw = take(field);
        if (!raw) return;
        const auto plain = DecodeTex(context_, *raw);
        if (plain.empty()) return;
        auto date = ParseIsoDate(DecodeTexVerbatim(*raw)); // "~" is EDTF's mark for an approximate date
        if (!date) date = ParseLooseDate(plain);
        if (date && !date->parts.front().hasYear) date.reset();
        if (!date) date = ParseYear(plain);
        if (!date) {
            date.emplace();
            date->literal = plain;
            context_.tally.add("unparsed_dates");
        }
        Put(context_, item, variable, DateValue(context_, *date));
    }
    void pages(Value& item) {
        const auto* raw = take("pages");
        if (!raw) return;
        const auto plain = DecodeTex(context_, *raw);
        std::string out;
        for (std::size_t at = 0; at < plain.size();) {
            const auto start = at;
            const auto c = NextCodePoint(plain, at);
            if (c == '-' || (c >= 0x2010 && c <= 0x2015) || c == 0x2212) {
                while (!out.empty() && out.back() == ' ') out.pop_back();
                if (out.empty() || out.back() != '-') out += '-';
                while (at < plain.size() && plain[at] == ' ') ++at;
            } else out += plain.substr(start, at - start);
        }
        PutText(context_, item, "page", std::move(out));
    }
    void publisher(Value& item) {
        static constexpr std::string_view general[] = {"publisher", "institution", "school", "organization"};
        static constexpr std::string_view thesis[] = {"school", "institution", "publisher", "organization"};
        static constexpr std::string_view report[] = {"institution", "school", "publisher", "organization"};
        static constexpr std::string_view online[] = {"organization", "publisher", "institution", "school"};
        if (type_ == "document" && has("howpublished") && !address(*fields_.find("howpublished")->second)) text(item, "howpublished", "publisher");
        for (const auto field : type_ == "thesis" ? thesis : type_ == "report" ? report : type_ == "webpage" ? online : general) text(item, field, "publisher");
    }
    std::optional<std::string> address(const std::string& raw) { // \url{...}, \href{...}{the same} or a bare address
        auto plain = DecodeTexVerbatim(raw);
        if (LooksLikeUrl(plain)) return plain;
        plain = DecodeTex(context_, raw);
        if (LooksLikeUrl(plain)) return plain;
        return std::nullopt;
    }
    static void genre(Value& item) { // BibLaTeX localisation keys
        static const std::unordered_map<std::string_view, std::string_view> keys{{"mathesis", "Master's thesis"}, {"phdthesis", "PhD thesis"}, {"candthesis", "Candidate thesis"}, {"bathesis", "Bachelor's thesis"},
            {"techreport", "technical report"}, {"resreport", "research report"}, {"patent", "patent"}, {"patentde", "German patent"}, {"patenteu", "European patent"}, {"patentfr", "French patent"}, {"patentuk", "British patent"},
            {"patentus", "U.S. patent"}, {"patreq", "patent request"}, {"patreqde", "German patent request"}, {"patreqeu", "European patent request"}, {"patreqfr", "French patent request"}, {"patrequk", "British patent request"},
            {"patrequs", "U.S. patent request"}, {"software", "computer software"}, {"datacd", "data CD"}, {"audiocd", "audio CD"}};
        for (auto& member : item.object)
            if (member.name == "genre")
                if (const auto it = keys.find(member.value.text); it != keys.end()) member.value.text = it->second;
    }
    void howpublished(Value& item) {
        if (!has("howpublished") || Find(item, "URL")) return;
        if (auto plain = address(*fields_.find("howpublished")->second)) {
            (void)take("howpublished");
            PutText(context_, item, "URL", std::move(*plain));
        }
    }
    void eprint(Value& item) {
        const auto* id = has("eprint") ? take("eprint") : nullptr;
        if (!id) return;
        const auto* kind = take("eprinttype");
        if (!kind) kind = take("archiveprefix");
        const auto archive = kind ? DecodeTex(context_, *kind) : std::string();
        if (has("archiveprefix") && Lower(DecodeTex(context_, *fields_.find("archiveprefix")->second)) == Lower(archive)) (void)take("archiveprefix");
        auto plain = DecodeTexVerbatim(*id);
        if (Lower(archive) == "pubmed" && !Find(item, "PMID")) PutText(context_, item, "PMID", std::move(plain));
        else {
            if (!archive.empty()) PutText(context_, item, "archive", Lower(archive) == "arxiv" ? "arXiv" : archive);
            PutText(context_, item, "archive_location", std::move(plain));
        }
    }
    void extensions(Value& item) { // csl-<variable>: written by this capsule for variables without a BibTeX field
        for (const auto& [name, raw] : fields_) {
            if (!name.starts_with("csl-") || used_.contains(name)) continue;
            const auto variable = canonical(name.substr(4));
            if (variable.empty() || Find(item, variable)) continue;
            switch (VariableClass(variable)) {
                case Variable::names: names(item, name, variable); break;
                case Variable::date: dates(item, name, variable); break;
                case Variable::text: text(item, name, variable); break;
                default: break;
            }
        }
    }
    static std::string_view canonical(std::string_view lower) {
        for (const std::string_view upper : {"DOI", "ISBN", "ISSN", "PMCID", "PMID", "URL"})
            if (Lower(upper) == lower) return upper;
        return lower;
    }
    Context& context_;
    const BibtexReadOptions& options_;
    NameReader names_;
    Fields fields_;
    std::set<std::string_view> used_;
    std::string type_;
    bool prefixes_ = false;
};

Value ReadEntries(Context& context, std::string_view source, const BibtexReadOptions& options) {
    const auto entries = Parser(context, source).run();
    if (entries.empty()) Fail("no_entries", "The file holds no BibTeX entries.");
    context.items = 0; // the parsed fields and the model each have the full value budget
    std::unordered_map<std::string, const Entry*> byKey;
    for (const auto& entry : entries)
        if (!entry.key.empty()) byKey.try_emplace(Lower(entry.key), &entry);
    auto items = Value::Array();
    for (const auto& entry : entries) {
        if (entry.type == "xdata") {
            context.tally.add("xdata_entries_merged");
            continue;
        }
        Fields fields;
        for (const auto& field : entry.fields) fields.emplace(field.name, &field.raw);
        std::unordered_set<const Entry*> visited{&entry};
        // xdata first, then the crossref chain (at most eight parents).
        const auto inherit = [&](const Entry& parent, bool cross) {
            const bool titled = !fields.contains("booktitle") && cross && BookLike(BibtexToCslType(entry.type)) && BibtexToCslType(entry.type) != "book";
            const bool parentBook = std::any_of(parent.fields.begin(), parent.fields.end(), [](const Field& f) { return f.name == "booktitle"; });
            const bool issue = cross && parent.type == "periodical" && ArticleLike(BibtexToCslType(entry.type));
            const bool untitled = !fields.contains("journal") && !fields.contains("journaltitle");
            for (const auto& field : parent.fields) {
                if (!Inheritable(field.name)) continue;
                context.node();
                if (issue && field.name.ends_with("title") && !field.name.starts_with("short")) {
                    if (untitled && field.name == "title") fields.emplace("journaltitle", &field.raw);
                    if (untitled && field.name == "subtitle") fields.emplace("journalsubtitle", &field.raw);
                    continue;
                }
                if (cross && (field.name == "title" || field.name == "subtitle" || field.name == "titleaddon")) {
                    if (titled && !parentBook) fields.emplace(field.name == "title" ? "booktitle" : field.name == "subtitle" ? "booksubtitle" : "booktitleaddon", &field.raw);
                    if (field.name != "title") continue;
                }
                fields.emplace(field.name, &field.raw);
            }
        };
        if (const auto it = fields.find("xdata"); it != fields.end())
            for (const auto key : SplitAtDepthZero(*it->second, true)) {
                const auto parent = byKey.find(Lower(key));
                if (parent == byKey.end()) context.tally.add("unresolved_crossrefs");
                else if (visited.insert(parent->second).second) inherit(*parent->second, false);
            }
        const Entry* child = &entry;
        for (int i = 0; i < 8; ++i) {
            const auto link = std::find_if(child->fields.begin(), child->fields.end(), [](const Field& f) { return f.name == "crossref"; });
            if (link == child->fields.end()) break;
            const auto parent = byKey.find(Lower(Collapse(link->raw)));
            if (parent == byKey.end()) {
                context.tally.add("unresolved_crossrefs");
                break;
            }
            if (!visited.insert(parent->second).second) break;
            inherit(*parent->second, true);
            if (i == 0) context.tally.add("crossrefs_resolved");
            child = parent->second;
        }
        context.node();
        items.array.push_back(ItemReader(context, options, std::move(fields)).run(entry));
    }
    if (items.array.empty()) Fail("no_entries", "The file holds no BibTeX entries.");
    AssignIds(context, items);
    return items;
}
}
} // namespace arken::fmt::biblio::detail

namespace arken::fmt::biblio {
ReadResult ReadBibtex(Bytes source, const BibtexReadOptions& options, const Limits& limits) {
    return detail::Reading(source, limits, [&](detail::Context& context, std::string_view text) { return detail::ReadEntries(context, text, options); });
}
} // namespace arken::fmt::biblio
