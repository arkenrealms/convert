#include "internal.hpp"
#include <algorithm>

namespace arken::fmt::biblio::detail {
namespace {
struct Node {
    std::string name, attribute, text; // attribute: "name" (ref-type, database, source-app) or "app" (key)
    std::vector<Node> children;
};
// Bounded XML reader for the EndNote export: elements, text, CDATA, references, comments and
// processing instructions. Keeps one record at a time; document type subsets are rejected.
class XmlReader {
public:
    XmlReader(Context& context, std::string_view s) : context_(context), s_(s) {}
    template <class OnRecord> void run(OnRecord onRecord) {
        std::vector<std::string> path;
        std::vector<Node*> nodes; // open elements inside a record; the vector owning a child is never resized while the child is open
        Node record;
        bool root = false, records = false;
        std::uint64_t before = 0;
        while (at_ < s_.size()) {
            if (s_[at_] != '<') {
                const auto end = std::min(s_.find('<', at_), s_.size());
                const auto raw = s_.substr(at_, end - at_);
                if (!nodes.empty()) text(*nodes.back(), raw);
                else if (path.empty() && !Trim(raw).empty()) Fail("invalid_xml", "Text stands outside the XML root element.");
                else if (!Trim(raw).empty()) context_.tally.add("text_outside_records_dropped");
                at_ = end;
                continue;
            }
            const auto rest = s_.substr(at_);
            if (rest.starts_with("<!--")) {
                skipTo("-->", 4);
                continue;
            }
            if (rest.starts_with("<?")) {
                skipTo("?>", 2);
                continue;
            }
            if (rest.starts_with("<![CDATA[")) {
                const auto start = at_ + 9;
                skipTo("]]>", 9);
                if (path.empty()) Fail("invalid_xml", "Text stands outside the XML root element.");
                if (!nodes.empty()) {
                    const auto raw = s_.substr(start, at_ - 3 - start);
                    context_.text(raw.size());
                    nodes.back()->text += raw;
                }
                continue;
            }
            if (rest.starts_with("<!")) {
                const auto end = s_.find('>', at_);
                if (end == std::string_view::npos) truncated();
                if (root || !rest.starts_with("<!DOCTYPE") || s_.substr(at_, end - at_).find('[') != std::string_view::npos)
                    Fail("unsupported_doctype", "An XML document type with its own declarations is not supported.");
                at_ = end + 1;
                continue;
            }
            if (rest.starts_with("</")) {
                at_ += 2;
                const auto closing = name();
                space();
                if (at_ >= s_.size()) truncated();
                if (s_[at_++] != '>' || path.empty() || path.back() != closing) Fail("invalid_xml", "An XML end tag does not match its start tag.");
                path.pop_back();
                if (closing == "records") records = false;
                if (nodes.empty()) continue;
                Node* closed = nodes.back();
                nodes.pop_back();
                if (nodes.empty()) {
                    context_.entry();
                    context_.items = before; // the elements of one record are temporary: only the model counts
                    onRecord(record);
                    record = {};
                } else if (closed->name == "style") { // style runs are flattened
                    Node style = std::move(*closed);
                    nodes.back()->children.pop_back();
                    nodes.back()->text += style.text;
                    for (auto& inner : style.children) nodes.back()->children.push_back(std::move(inner)); // unexpected markup is kept as a field
                    ++styles_;
                }
                continue;
            }
            ++at_;
            const auto tag = name();
            if (tag.empty()) Fail("invalid_xml", "An XML tag has no name.");
            const auto local = tag.substr(tag.find(':') == std::string_view::npos ? 0 : tag.find(':') + 1);
            Node node;
            node.name = Lower(local);
            const bool empty = attributes(node);
            if (path.empty()) {
                if (root) Fail("invalid_xml", "The XML document has more than one root element.");
                root = true;
                if (node.name != "xml" && node.name != "records") Fail("not_endnote_xml", "The XML document is not an EndNote export (xml/records/record).");
            }
            if (path.size() >= context_.limits.maximumDepth) Fail("nesting_limit", "The XML elements are nested too deeply.");
            Node* placed = nullptr;
            if (!nodes.empty()) {
                context_.node();
                context_.text(sizeof(Node) + node.name.size() + node.attribute.size());
                if (nodes.back()->children.size() >= 100000) Fail("item_limit", "An EndNote element holds too many children.");
                nodes.back()->children.push_back(std::move(node));
                placed = &nodes.back()->children.back();
            } else if (records && node.name == "record") {
                record = std::move(node);
                before = context_.items;
                placed = &record;
            } else if (node.name == "records") records = !empty;
            else if (!path.empty()) context_.tally.add("elements_outside_records_dropped");
            if (!empty) {
                path.emplace_back(tag);
                if (placed) nodes.push_back(placed);
            } else if (placed == &record) {
                context_.entry();
                onRecord(record);
                record = {};
            }
        }
        if (!path.empty() || !root) truncated();
        context_.tally.add("style_runs_flattened", styles_);
    }

private:
    [[noreturn]] static void truncated() { Fail("truncated", "The XML document ends early."); }
    void skipTo(std::string_view end, std::size_t from) {
        const auto found = s_.find(end, at_ + from);
        if (found == std::string_view::npos) truncated();
        at_ = found + end.size();
    }
    void space() {
        while (at_ < s_.size() && IsSpace(s_[at_])) ++at_;
    }
    std::string_view name() {
        const auto start = at_;
        while (at_ < s_.size() && !IsSpace(s_[at_]) && s_[at_] != '>' && s_[at_] != '/' && s_[at_] != '=' && s_[at_] != '<' && s_[at_] != '"' && s_[at_] != '\'') ++at_;
        if (at_ >= s_.size()) truncated();
        return s_.substr(start, at_ - start);
    }
    bool attributes(Node& node) { // true for an empty element
        while (true) {
            space();
            if (at_ >= s_.size()) truncated();
            if (s_[at_] == '>') {
                ++at_;
                return false;
            }
            if (s_[at_] == '/') {
                if (at_ + 1 >= s_.size()) truncated();
                if (s_[at_ + 1] != '>') Fail("invalid_xml", "An XML tag is malformed.");
                at_ += 2;
                return true;
            }
            const auto key = name();
            space();
            if (at_ >= s_.size()) truncated();
            if (key.empty() || s_[at_] != '=') Fail("invalid_xml", "An XML attribute is malformed.");
            ++at_;
            space();
            if (at_ >= s_.size()) truncated();
            const char quote = s_[at_];
            if (quote != '"' && quote != '\'') Fail("invalid_xml", "An XML attribute value is not quoted.");
            const auto end = s_.find(quote, ++at_);
            if (end == std::string_view::npos) truncated();
            if (key == "name" || key == "app") {
                Node value;
                text(value, s_.substr(at_, end - at_));
                node.attribute = Collapse(value.text);
            }
            at_ = end + 1;
        }
    }
    // Source line breaks and indentation are layout; a line break written as a reference is text.
    void text(Node& node, std::string_view raw) {
        context_.text(raw.size());
        auto& out = node.text;
        for (std::size_t i = 0; i < raw.size(); ++i) {
            if (IsSpace(raw[i])) {
                if (out.empty() || out.back() != ' ') out += ' ';
                continue;
            }
            if (raw[i] != '&') {
                out += raw[i];
                continue;
            }
            const auto end = raw.substr(i, 12).find(';');
            if (end == std::string_view::npos) Fail("invalid_xml", "An XML reference is malformed.");
            const auto entity = raw.substr(i + 1, end - 1);
            if (entity == "amp") out += '&';
            else if (entity == "lt") out += '<';
            else if (entity == "gt") out += '>';
            else if (entity == "quot") out += '"';
            else if (entity == "apos") out += '\'';
            else if (entity.size() > 1 && entity[0] == '#') {
                const bool hex = entity[1] == 'x' || entity[1] == 'X';
                std::uint32_t v = 0;
                const auto digits = entity.substr(hex ? 2 : 1);
                if (digits.empty()) Fail("invalid_xml", "An XML reference is malformed.");
                for (const char c : digits) {
                    const int d = IsDigit(c) ? c - '0' : hex && c >= 'a' && c <= 'f' ? c - 'a' + 10 : hex && c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
                    if (d < 0 || v > 0x10ffff) Fail("invalid_xml", "An XML reference is malformed.");
                    v = v * (hex ? 16 : 10) + static_cast<std::uint32_t>(d);
                }
                if (v == 0 || v > 0x10ffff || (v >= 0xd800 && v <= 0xdfff)) Fail("invalid_xml", "An XML reference names no character.");
                if (v == 13 || v == 10) out += '\n';
                else if (v < 0x20) out += ' ';
                else AppendUtf8(out, v);
            } else Fail("invalid_xml", "The XML document uses an entity that it does not declare.");
            i += end;
        }
    }
    Context& context_;
    std::string_view s_;
    std::size_t at_ = 0;
    std::uint64_t styles_ = 0;
};
std::string Clean(std::string_view s) { // trims, collapses spaces and line breaks around spaces
    std::string out;
    bool line = false, gap = false;
    for (const char c : s) {
        if (c == '\n') line = true;
        else if (IsSpace(c)) gap = true;
        else {
            if (!out.empty() && line) out += '\n';
            else if (!out.empty() && gap) out += ' ';
            line = gap = false;
            out += c;
        }
    }
    return out;
}
std::string_view EndnoteType(std::string_view name, std::string_view number) {
    static const std::unordered_map<std::string_view, std::string_view> names{{"journal article", "article-journal"}, {"electronic article", "article-journal"}, {"magazine article", "article-magazine"},
        {"newspaper article", "article-newspaper"}, {"book", "book"}, {"edited book", "book"}, {"electronic book", "book"}, {"book section", "chapter"}, {"electronic book section", "chapter"},
        {"conference paper", "paper-conference"}, {"conference proceedings", "paper-conference"}, {"thesis", "thesis"}, {"report", "report"}, {"government document", "report"}, {"web page", "webpage"},
        {"blog", "post-weblog"}, {"computer program", "software"}, {"dataset", "dataset"}, {"online database", "dataset"}, {"aggregated database", "dataset"}, {"patent", "patent"}, {"statute", "legislation"},
        {"legal rule or regulation", "regulation"}, {"bill", "bill"}, {"case", "legal_case"}, {"hearing", "hearing"}, {"map", "map"}, {"film or broadcast", "motion_picture"}, {"audiovisual material", "motion_picture"},
        {"music", "musical_score"}, {"artwork", "graphic"}, {"figure", "figure"}, {"chart or table", "figure"}, {"equation", "figure"}, {"manuscript", "manuscript"}, {"unpublished work", "manuscript"},
        {"personal communication", "personal_communication"}, {"encyclopedia", "entry-encyclopedia"}, {"dictionary", "entry-dictionary"}, {"pamphlet", "pamphlet"}, {"standard", "standard"}, {"serial", "periodical"},
        {"ancient text", "classic"}, {"classical work", "classic"}, {"generic", "document"}, {"catalog", "document"}, {"grant", "document"}, {"multimedia application", "document"}, {"press release", "document"},
        {"discussion forum", "post"}, {"social media", "post"}, {"podcast", "song"}, {"television episode", "broadcast"}, {"interview", "interview"}};
    static const std::unordered_map<std::string_view, std::string_view> numbers{{"0", "article-journal"}, {"17", "article-journal"}, {"6", "book"}, {"5", "chapter"}, {"10", "paper-conference"}, {"47", "paper-conference"},
        {"32", "thesis"}, {"27", "report"}, {"46", "report"}, {"12", "webpage"}, {"56", "post-weblog"}, {"9", "software"}, {"59", "dataset"}, {"45", "dataset"}, {"25", "patent"}, {"31", "legislation"}, {"4", "bill"},
        {"7", "legal_case"}, {"14", "hearing"}, {"20", "map"}, {"21", "motion_picture"}, {"3", "motion_picture"}, {"61", "musical_score"}, {"2", "graphic"}, {"37", "figure"}, {"38", "figure"}, {"36", "manuscript"},
        {"34", "manuscript"}, {"26", "personal_communication"}, {"53", "entry-encyclopedia"}, {"52", "entry-dictionary"}, {"24", "pamphlet"}, {"58", "standard"}, {"57", "periodical"}, {"19", "article-magazine"},
        {"23", "article-newspaper"}, {"43", "article-journal"}, {"28", "book"}, {"44", "book"}, {"60", "chapter"}, {"13", "document"}};
    if (const auto it = names.find(name); it != names.end()) return it->second;
    if (const auto it = numbers.find(number); it != numbers.end()) return it->second;
    return {};
}
// Leaves of the record as "titles/title" -> values.
void Flatten(Context& context, const Node& node, const std::string& path, Tags& tags) {
    for (const auto& child : node.children) {
        const auto name = path.empty() ? child.name : path + "/" + child.name;
        auto text = Clean(child.text);
        if (!text.empty()) {
            context.text(text.size() + name.size());
            tags[name].push_back(std::move(text));
        }
        Flatten(context, child, name, tags); // bounded by maximumDepth
    }
}
void People(Context& context, Value& item, Tags& tags, std::string_view tag, std::string_view variable) {
    const auto it = tags.find(tag);
    if (it == tags.end()) return;
    for (const auto& value : it->second) AppendName(context, item, variable, ParseInvertedName(Collapse(value)));
    tags.erase(it);
}
Value EndnoteItem(Context& context, const Node& record) {
    auto item = Value::Object();
    std::string typeName, typeNumber;
    for (const auto& child : record.children)
        if (child.name == "ref-type") {
            typeName = Lower(child.attribute);
            typeNumber = Clean(child.text);
        }
    Tags tags;
    Flatten(context, record, "", tags);
    if (!Clean(record.text).empty()) context.tally.add("text_outside_fields_dropped");
    Custom custom;
    auto type = std::string(EndnoteType(typeName, typeNumber));
    tags.erase("ref-type");
    if (type.empty()) {
        type = "document";
        context.tally.add("unknown_entry_types");
        context.tally.name("unknown_entry_type", typeName.empty() ? std::string_view("none") : std::string_view(typeName));
    }
    if (!typeName.empty() || !typeNumber.empty()) custom.add(context, "endnote:ref-type", typeName.empty() ? typeNumber : typeName);
    Put(context, item, "id", Value::Text(TakeTag(tags, "rec-number")));
    Put(context, item, "type", Value::Text(type));
    const bool chapter = type == "chapter" || type == "paper-conference" || type == "entry-encyclopedia" || type == "entry-dictionary";
    People(context, item, tags, "contributors/authors/author", "author");
    People(context, item, tags, "contributors/secondary-authors/author", type == "book" || type == "report" ? "collection-editor" : "editor");
    People(context, item, tags, "contributors/tertiary-authors/author", chapter ? "collection-editor" : "contributor");
    People(context, item, tags, "contributors/translated-authors/author", "translator");
    People(context, item, tags, "contributors/subsidiary-authors/author", "translator");
    PutTag(context, item, tags, "title", {"titles/title"});
    PutTag(context, item, tags, "title-short", {"titles/short-title"});
    if (type == "book" || type == "report" || type == "thesis") PutTag(context, item, tags, "collection-title", {"titles/secondary-title", "titles/tertiary-title"});
    else {
        PutTag(context, item, tags, "container-title", {"titles/secondary-title", "periodical/full-title", "titles/alt-title"});
        PutTag(context, item, tags, "collection-title", {"titles/tertiary-title"});
    }
    PutTag(context, item, tags, "container-title-short", {"periodical/abbr-1", "alt-periodical/abbr-1", "titles/alt-title"});
    PutTag(context, item, tags, "original-title", {"titles/translated-title"});
    const auto year = TakeTag(tags, "dates/year");
    if (const auto more = tags.find("dates/pub-dates/date"); !year.empty() || more != tags.end()) {
        const auto day = more == tags.end() ? std::string() : more->second.front();
        auto date = year.empty() ? std::nullopt : ParseYear(year);
        if (!date && !year.empty())
            if (auto loose = ParseLooseDate(year); loose && loose->parts.front().hasYear) date = loose;
        auto detail = ParseLooseDate(day);
        const bool merges = detail && ((!detail->parts.front().hasYear && date && date->parts.size() == 1 && !date->parts[0].month)
            || (detail->parts.front().hasYear && (!date || date->parts[0].year == detail->parts[0].year)));
        if (merges) {
            if (!date && !year.empty()) custom.add(context, "endnote:dates/year", year); // "in press" beside a full date
            for (auto& part : detail->parts)
                if (!part.hasYear) {
                    part.year = date->parts[0].year;
                    part.hasYear = true;
                }
            date = detail;
            (void)TakeTag(tags, "dates/pub-dates/date");
        }
        if (!date && !year.empty()) {
            date.emplace();
            date->literal = year;
            context.tally.add("unparsed_dates");
        }
        if (date) Put(context, item, "issued", DateValue(context, *date));
    }
    PutTag(context, item, tags, "volume", {"volume"});
    PutTag(context, item, tags, "number-of-volumes", {"num-vols"});
    PutTag(context, item, tags, ArticleLike(type) ? "issue" : BookLike(type) ? "collection-number" : "number", {"number", "issue"});
    if (auto pages = TakeTag(tags, "pages"); !pages.empty()) {
        std::string plain;
        for (std::size_t at = 0; at < pages.size();) {
            const auto start = at;
            const auto c = NextCodePoint(pages, at);
            if (c >= 0x2010 && c <= 0x2015) plain += '-';
            else plain += pages.substr(start, at - start);
        }
        PutText(context, item, "page", std::move(plain));
    }
    PutTag(context, item, tags, "edition", {"edition"});
    PutTag(context, item, tags, "section", {"section"});
    PutTag(context, item, tags, "publisher", {"publisher"});
    PutTag(context, item, tags, "publisher-place", {"pub-location"});
    if (auto isbn = TakeTag(tags, "isbn"); !isbn.empty()) {
        auto variable = SerialVariable(isbn);
        if (variable.empty()) variable = ArticleLike(type) ? "ISSN" : "ISBN";
        std::replace(isbn.begin(), isbn.end(), '\n', ' ');
        PutText(context, item, variable, std::move(isbn));
    }
    if (auto doi = PlainDoi(TakeTag(tags, "electronic-resource-num")); !doi.empty()) PutText(context, item, "DOI", std::move(doi));
    PutTag(context, item, tags, "URL", {"urls/related-urls/url", "urls/web-urls/url", "urls/url"});
    if (const auto text = TakeTag(tags, "access-date"); !text.empty()) {
        auto date = ParseLooseDate(text);
        if (!date || !date->parts.front().hasYear) {
            date.emplace();
            date->literal = text;
            context.tally.add("unparsed_dates");
        }
        Put(context, item, "accessed", DateValue(context, *date));
    }
    PutTag(context, item, tags, "genre", {"work-type"});
    PutTag(context, item, tags, "language", {"language"});
    PutTag(context, item, tags, "call-number", {"call-num"});
    PutTag(context, item, tags, "source", {"remote-database-name"});
    if (const auto it = tags.find("keywords/keyword"); it != tags.end()) {
        std::vector<std::string> words; // some exports put every keyword on its own line of one element
        for (const auto& value : it->second)
            for (std::string_view rest = value; !rest.empty();) {
                const auto end = std::min(rest.find('\n'), rest.size());
                words.emplace_back(Trim(rest.substr(0, end)));
                rest.remove_prefix(std::min(end + 1, rest.size()));
            }
        tags.erase(it);
        PutText(context, item, "keyword", JoinKeywords(words));
    }
    PutTag(context, item, tags, "abstract", {"abstract"});
    PutTag(context, item, tags, "note", {"notes"});
    PutTag(context, item, tags, "annote", {"research-notes"});
    KeepTags(context, custom, tags, "endnote:", item);
    custom.store(context, item);
    return item;
}
}
} // namespace arken::fmt::biblio::detail

namespace arken::fmt::biblio {
ReadResult ReadEndnoteXml(Bytes source, const Limits& limits) {
    return detail::Reading(source, limits, [](detail::Context& context, std::string_view text) {
        auto items = Value::Array();
        if (detail::Trim(text).empty() || detail::Trim(text).front() != '<') detail::Fail("not_endnote_xml", "The file is not an XML document.");
        detail::XmlReader(context, text).run([&](const detail::Node& record) {
            context.node();
            items.array.push_back(detail::EndnoteItem(context, record));
        });
        if (items.array.empty()) detail::Fail("no_entries", "The EndNote export holds no records.");
        detail::AssignIds(context, items);
        return items;
    });
}
} // namespace arken::fmt::biblio
