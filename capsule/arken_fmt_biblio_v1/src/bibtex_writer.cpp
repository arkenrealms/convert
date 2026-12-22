#include "internal.hpp"
#include <algorithm>

namespace arken::fmt::biblio::detail {
std::string_view StandardEntryType(std::string_view type, std::string_view genre, bool biblatex) {
    if (type == "thesis") {
        if (biblatex) return "thesis";
        const auto lower = Lower(genre);
        return lower.find("master") != std::string::npos || lower.find("diplom") != std::string::npos || lower.find("msc") != std::string::npos || lower.find("m.sc") != std::string::npos
            ? "mastersthesis" : "phdthesis";
    }
    if (type == "report") return biblatex ? "report" : "techreport";
    static const std::unordered_map<std::string_view, std::string_view> types{{"article", "article"}, {"article-journal", "article"}, {"article-magazine", "article"}, {"article-newspaper", "article"},
        {"periodical", "periodical"}, {"book", "book"}, {"collection", "book"}, {"pamphlet", "booklet"}, {"chapter", "incollection"}, {"entry-encyclopedia", "inreference"}, {"entry-dictionary", "inreference"},
        {"paper-conference", "inproceedings"}, {"manuscript", "unpublished"}, {"webpage", "online"}, {"post-weblog", "online"}, {"post", "online"}, {"patent", "patent"}, {"dataset", "dataset"},
        {"software", "software"}, {"standard", "standard"}, {"legislation", "legislation"}, {"bill", "legislation"}, {"legal_case", "jurisdiction"}, {"treaty", "legal"}, {"personal_communication", "letter"},
        {"graphic", "image"}, {"motion_picture", "movie"}, {"song", "music"}, {"performance", "performance"}, {"review", "review"}, {"review-book", "review"}};
    const auto it = types.find(type);
    return it == types.end() ? "misc" : it->second;
}
namespace {
class ItemWriter {
public:
    ItemWriter(Context& context, const BibtexWriteOptions& options, const Value& item, std::string& out) : context_(context), options_(options), item_(item), out_(out) {}
    void run(const std::string& key) {
        const auto type = TextOf(item_, "type");
        const auto genre = TextOf(item_, "genre");
        auto entry = StandardEntryType(type, genre, options_.biblatex);
        const auto* custom = Find(item_, "custom");
        if (custom && custom->kind == Kind::object)
            if (const auto own = TextOf(*custom, "bibtex:type"); !own.empty() && own.size() <= 32 && Lower(own) == own && IsAlpha(own.front())
                && std::all_of(own.begin(), own.end(), [](char c) { return IsAlpha(c) || IsDigit(c) || c == '-' || c == '_'; })
                && own != "comment" && own != "string" && own != "preamble" && own != "xdata") {
                const auto mapped = BibtexToCslType(own);
                if (mapped == type || (mapped.empty() && type == "document")) entry = own;
            }
        out_.append("@").append(entry).append("{").append(key).append(",\n");
        const auto mapped = BibtexToCslType(entry);
        if (mapped != type && !(mapped.empty() && type == "document")) put("csl-type", KnownType(type) ? std::string(type) : encoded(type));
        names("author", "author");
        names("editor", "editor");
        names("translator", "translator");
        names("container-author", "bookauthor");
        names("director", "director");
        if (particles_ && !(custom && !TextOf(*custom, "bibtex:options").empty())) put("options", "useprefix=true");
        title("title", "title");
        title("title-short", "shorttitle");
        const bool article = ArticleLike(type);
        const bool volumeTitle = !TextOf(item_, "volume-title").empty();
        title("container-title", article ? (options_.biblatex ? "journaltitle" : "journal") : volumeTitle ? "maintitle" : "booktitle");
        if (volumeTitle && !article && !TextOf(item_, "container-title").empty()) title("volume-title", "booktitle");
        text("container-title-short", "shortjournal");
        text("collection-title", "series");
        issued();
        text("volume", "volume");
        text("number-of-volumes", "volumes");
        const std::string_view number = article ? "issue" : BookLike(type) ? "collection-number" : "number";
        text(number, "number");
        text("issue", "issue");
        page();
        text("number-of-pages", "pagetotal");
        text("chapter-number", "chapter");
        text("edition", "edition");
        text("publisher", type == "thesis" ? (options_.biblatex ? "institution" : "school") : type == "report" ? "institution" : type == "webpage" ? "organization" : entry == "misc" && type == "document" && !(custom && Find(*custom, "bibtex:howpublished")) && !LooksLikeUrl(TextOf(item_, "publisher")) ? "howpublished" : "publisher");
        text("publisher-place", options_.biblatex ? "location" : "address");
        text("event-title", "eventtitle");
        text("event-place", "venue");
        date("event-date", "eventdate");
        date("original-date", "origdate");
        text("original-title", "origtitle");
        text("original-publisher", "origpublisher");
        text("original-publisher-place", "origlocation");
        if ((entry == "phdthesis" && genre == "PhD thesis") || (entry == "mastersthesis" && genre == "Master's thesis")) done_.insert("genre");
        text("genre", "type");
        text("version", "version");
        text("status", "pubstate");
        text("language", custom && Find(*custom, "bibtex:language") ? "langid" : "language");
        verbatim("DOI", "doi");
        verbatim("URL", "url");
        date("accessed", "urldate");
        text("ISBN", "isbn");
        text("ISSN", "issn");
        text("PMID", "pmid");
        text("PMCID", "pmcid");
        if (!TextOf(item_, "archive_location").empty()) {
            verbatim("archive_location", "eprint");
            text("archive", options_.biblatex ? "eprinttype" : "archiveprefix");
        }
        text("call-number", "lccn");
        text("keyword", "keywords");
        text("abstract", "abstract");
        text("note", "note");
        text("annote", "annotation");
        for (const auto& member : item_.object) other(member);
        if (custom) customFields(*custom);
        out_ += "}\n";
        CheckOutput(context_, out_.size());
    }

private:
    bool put(const std::string& field, std::string value, bool braces = true) {
        if (!written_.insert(field).second) return false;
        if (written_.size() > 1) { // the comma of the field before
            out_.insert(out_.size() - 1, ",");
        }
        out_.append("  ").append(field).append(" = ");
        if (braces) out_ += '{';
        out_ += value;
        if (braces) out_ += '}';
        out_ += '\n';
        return true;
    }
    void dropped(std::string_view name) {
        context_.tally.add("fields_dropped");
        context_.tally.name("dropped_field", name);
    }
    [[nodiscard]] std::string encoded(std::string_view text, bool titleText = false) {
        std::string out;
        EncodeTex(context_, out, Trim(text), TexEncoding{options_.ascii, titleText && options_.protectCase});
        return out;
    }
    void text(std::string_view variable, const std::string& field, bool titleText = false) {
        const auto value = TextOf(item_, variable);
        if (value.empty() || done_.contains(variable)) return;
        done_.insert(variable);
        if (!put(field, encoded(value, titleText))) dropped(variable);
    }
    void title(std::string_view variable, const std::string& field) { text(variable, field, true); }
    static std::string safeVerbatim(std::string_view value) {
        const bool balanced = BalancedBraces(value);
        std::string out;
        for (const char c : value) {
            if (c == '\n' || c == '\r' || c == '\t') out += ' ';
            else if (!balanced && c == '{') out += "%7B";
            else if (!balanced && c == '}') out += "%7D";
            else out += c;
        }
        return out;
    }
    void verbatim(std::string_view variable, const std::string& field) {
        const auto value = TextOf(item_, variable);
        if (value.empty()) return;
        done_.insert(variable);
        put(field, safeVerbatim(Trim(value)));
    }
    void page() {
        const auto value = TextOf(item_, "page");
        if (value.empty()) return;
        done_.insert("page");
        std::string out;
        std::string_view rest = value;
        while (true) { // one hyphen is a range
            const auto at = rest.find('-');
            EncodeTex(context_, out, rest.substr(0, at), TexEncoding{options_.ascii, false});
            if (at == std::string_view::npos) break;
            out += "--";
            rest.remove_prefix(at + 1);
        }
        put("pages", std::move(out));
    }
    std::string namePart(std::string_view text, bool wrap) {
        auto out = encoded(text);
        const bool loose = out.find(',') != std::string::npos || (" " + Lower(out) + " ").find(" and ") != std::string::npos || out.find('=') != std::string::npos;
        return (wrap || loose) && !out.empty() ? "{" + out + "}" : out;
    }
    void names(std::string_view variable, const std::string& field) {
        const auto* list = Find(item_, variable);
        if (!list || done_.contains(variable)) return;
        done_.insert(variable);
        std::string out;
        for (std::size_t i = 0; i < list->array.size(); ++i) {
            const auto name = NameFrom(list->array[i]);
            if (!out.empty()) out += " and ";
            if (name.family.empty()) {
                const auto literal = !name.literal.empty() ? name.literal : name.given;
                out += literal == "others" && i + 1 == list->array.size() ? "others" : "{" + encoded(literal) + "}";
                continue;
            }
            auto particle = Collapse(name.nonDropping);
            if (!particle.empty()) particles_ = true;
            if (!name.dropping.empty()) {
                if (!particle.empty()) context_.tally.add("name_particles_merged");
                particle = particle.empty() ? Collapse(name.dropping) : Collapse(name.dropping) + " " + particle;
            }
            auto family = Collapse(name.family);
            bool lower = !particle.empty();
            std::size_t words = 0;
            bool lowerFamily = false;
            for (std::string_view rest = particle; !rest.empty();) {
                const auto at = std::min(rest.find(' '), rest.size());
                lower = lower && StartsLower(rest.substr(0, at));
                rest.remove_prefix(std::min(at + 1, rest.size()));
            }
            if (!particle.empty() && !lower) {
                family = particle + " " + family;
                particle.clear();
                context_.tally.add("name_particles_merged");
            }
            for (std::string_view rest = family; !rest.empty(); ++words) {
                const auto at = std::min(rest.find(' '), rest.size());
                lowerFamily = lowerFamily || StartsLower(rest.substr(0, at));
                rest.remove_prefix(std::min(at + 1, rest.size()));
            }
            if (!particle.empty()) out += encoded(particle) + " ";
            const auto last = namePart(family, words > 1 && lowerFamily);
            out += last;
            if (!name.suffix.empty()) out += ", " + namePart(Collapse(name.suffix), false);
            // "Last," keeps a family name of several words (or in braces) apart from "First Last" and from a literal.
            if (!name.given.empty()) out += ", " + namePart(Collapse(name.given), false);
            else if (!name.suffix.empty() || words > 1 || last.front() == '{' || !particle.empty() || last == "others") out += ",";
        }
        put(field, std::move(out));
    }
    static bool simple(const Date& date) { // year, month and day fields say it all
        return date.parts.size() == 1 && !date.circa && date.literal.empty() && date.parts[0].month <= 12 && date.parts[0].year >= 1000 && date.parts[0].year <= 9999;
    }
    void issued() {
        const auto* value = Find(item_, "issued");
        if (!value) return;
        done_.insert("issued");
        const auto date = DateFrom(*value);
        if (!date.parts.empty() && !date.literal.empty()) dropped("issued.literal");
        if (date.parts.empty()) {
            put("year", encoded(date.literal));
            return;
        }
        if (options_.biblatex || !simple(date)) put("date", FormatIsoDate(date));
        if (options_.biblatex) return;
        static constexpr std::string_view months[] = {"jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec"};
        put("year", FormatIsoDate(Date{{DatePart{date.parts[0].year, 0, 0, true}}, false, {}}));
        const int month = date.parts[0].month;
        if (month >= 1 && month <= 12) put("month", std::string(months[month - 1]), false);
        if (simple(date) && date.parts[0].day) put("day", std::to_string(date.parts[0].day));
    }
    void date(std::string_view variable, const std::string& field) {
        const auto* value = Find(item_, variable);
        if (!value || done_.contains(variable)) return;
        done_.insert(variable);
        const auto date = DateFrom(*value);
        if (!date.parts.empty() && !date.literal.empty()) dropped(std::string(variable) + ".literal");
        if (!put(field, date.parts.empty() ? encoded(date.literal) : FormatIsoDate(date))) dropped(variable);
    }
    static std::string fieldName(std::string_view prefix, std::string_view name) {
        std::string out(prefix);
        for (const char c : Lower(name)) out += IsAlpha(c) || IsDigit(c) || c == '-' || c == '_' || c == ':' || c == '.' || c == '+' ? c : '-';
        return out;
    }
    void other(const models::Member& member) {
        const std::string_view name = member.name;
        if (name == "id" || name == "type" || name == "custom" || done_.contains(name)) return;
        const auto field = fieldName("csl-", name);
        switch (VariableClass(name)) {
            case Variable::names: names(name, field); break;
            case Variable::date: date(name, field); break;
            case Variable::text: text(name, field); break;
            default: {
                const auto text = plain(member.value);
                if (!text || !put(field, encoded(*text))) dropped(name);
            }
        }
    }
    static std::optional<std::string> plain(const Value& value) { // text, numbers and lists of them
        switch (value.kind) {
            case Kind::text: case Kind::timestamp: return value.text;
            case Kind::integer: return std::to_string(value.integer);
            case Kind::boolean: return value.boolean ? "true" : "false";
            case Kind::array: {
                std::string out;
                for (const auto& one : value.array) {
                    if (one.kind == Kind::array) return std::nullopt;
                    const auto text = plain(one);
                    if (!text) return std::nullopt;
                    if (!out.empty()) out += "; ";
                    out += *text;
                }
                return out;
            }
            default: return std::nullopt;
        }
    }
    void customFields(const Value& custom) {
        if (custom.kind != Kind::object) {
            dropped("custom");
            return;
        }
        for (const auto& member : custom.object) {
            const std::string_view name = member.name;
            if (name == "bibtex:type") continue;
            const auto text = plain(member.value);
            const bool own = name.starts_with("bibtex:") && name.size() > 7;
            // A field that this format owns goes back as the TeX source that was read.
            const auto field = own ? fieldName("", name.substr(7)) : fieldName("", name);
            const bool named = !field.empty() && !IsDigit(field.front());
            if (!text || !named || !put(field, own && BalancedBraces(*text) ? *text : encoded(*text))) dropped(name);
        }
    }
    Context& context_;
    const BibtexWriteOptions& options_;
    const Value& item_;
    std::string& out_;
    std::set<std::string, std::less<>> written_;
    std::set<std::string_view> done_;
    bool particles_ = false;
};

std::string CitationKey(std::string_view id) {
    std::string out;
    for (const char c : Trim(id)) {
        const bool bad = IsSpace(c) || c == '{' || c == '}' || c == ',' || c == '"' || c == '#' || c == '%' || c == '=' || c == '~' || c == '\\' || c == '@';
        if (!bad) out += c;
        else if (!out.empty() && out.back() != '_') out += '_';
    }
    return out.empty() ? "ref" : out;
}
}
} // namespace arken::fmt::biblio::detail

namespace arken::fmt::biblio {
WriteResult WriteBibtex(const Value& source, const BibtexWriteOptions& options, const Limits& limits) {
    return detail::Writing(source, limits, [&](detail::Context& context, const Value& items) {
        if (items.array.empty()) detail::Fail("no_entries", "The bibliography is empty: BibTeX needs at least one reference.");
        std::string out;
        std::unordered_set<std::string> used;
        std::unordered_map<std::string, std::uint64_t> next;
        for (const auto& item : items.array) {
            const auto id = detail::TextOf(item, "id");
            const auto base = detail::CitationKey(id);
            auto key = base;
            auto& number = next.try_emplace(detail::Lower(base), 1).first->second;
            while (!used.insert(detail::Lower(key)).second) key = base + "-" + std::to_string(++number);
            if (key != id) context.tally.add("citation_keys_changed");
            if (!out.empty()) out += '\n';
            detail::ItemWriter(context, options, item, out).run(key);
        }
        return out;
    });
}
} // namespace arken::fmt::biblio
