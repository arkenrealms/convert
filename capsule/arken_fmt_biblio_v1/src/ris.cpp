#include "internal.hpp"
#include <algorithm>

namespace arken::fmt::biblio::detail {
namespace {
struct TypeRow {
    std::string_view ris, csl;
};
// The first row for a CSL type is the one that the writer uses.
constexpr TypeRow types[] = {{"JOUR", "article-journal"}, {"EJOUR", "article-journal"}, {"JFULL", "periodical"}, {"SER", "periodical"}, {"INPR", "article"}, {"ABST", "article-journal"},
    {"MGZN", "article-magazine"}, {"NEWS", "article-newspaper"}, {"BOOK", "book"}, {"EBOOK", "book"}, {"EDBOOK", "book"}, {"WHOLE", "book"}, {"CHAP", "chapter"}, {"ECHAP", "chapter"}, {"CPAPER", "paper-conference"},
    {"CONF", "paper-conference"}, {"THES", "thesis"}, {"RPRT", "report"}, {"GOVDOC", "report"}, {"ELEC", "webpage"}, {"WEB", "webpage"}, {"BLOG", "post-weblog"}, {"COMP", "software"}, {"DATA", "dataset"},
    {"AGGR", "dataset"}, {"DBASE", "dataset"}, {"PAT", "patent"}, {"STAT", "legislation"}, {"LEGAL", "legislation"}, {"BILL", "bill"}, {"UNBILL", "bill"}, {"CASE", "legal_case"}, {"HEAR", "hearing"}, {"MAP", "map"},
    {"VIDEO", "motion_picture"}, {"MPCT", "motion_picture"}, {"ADVS", "motion_picture"}, {"SOUND", "song"}, {"MUSIC", "musical_score"}, {"ART", "graphic"}, {"FIGURE", "figure"}, {"CHART", "figure"}, {"EQUA", "figure"},
    {"MANSCPT", "manuscript"}, {"UNPB", "manuscript"}, {"UNPD", "manuscript"}, {"PCOMM", "personal_communication"}, {"ICOMM", "personal_communication"}, {"ENCYC", "entry-encyclopedia"}, {"DICT", "entry-dictionary"},
    {"PAMP", "pamphlet"}, {"SLIDE", "speech"}, {"STAND", "standard"}, {"ANCIENT", "classic"}, {"CLSWK", "classic"}, {"GEN", "document"}, {"CTLG", "document"}, {"GRANT", "document"}, {"MULTI", "document"}};
std::string_view CslType(std::string_view ris) {
    for (const auto& row : types)
        if (row.ris == ris) return row.csl;
    return {};
}
std::string_view RisType(std::string_view csl) {
    for (const auto& row : types)
        if (row.csl == csl) return row.ris;
    return "GEN";
}
bool SeriesInT2(std::string_view type) { return type == "book" || type == "report" || type == "thesis"; }
bool TagCharacter(char c, bool first) { return (c >= 'A' && c <= 'Z') || (!first && IsDigit(c)); }
// "AU  - value", also with one to three spaces before the hyphen and nothing after it.
bool TagLine(std::string_view line, std::string& tag, std::string_view& value) {
    if (line.size() < 4 || !TagCharacter(line[0], true) || !TagCharacter(line[1], false)) return false;
    std::size_t at = 2;
    while (at < line.size() && line[at] == ' ' && at < 5) ++at;
    if (at == 2 || at >= line.size() || line[at] != '-') return false;
    if (at + 1 < line.size() && !IsSpace(line[at + 1])) return false;
    tag = line.substr(0, 2);
    value = Trim(line.substr(at + 1));
    return true;
}
std::optional<Date> RisDate(std::string_view s) { // YYYY/MM/DD/other, every part after the year optional
    s = Trim(s);
    if (s.find('/') == std::string_view::npos) {
        if (auto loose = ParseLooseDate(s); loose && loose->parts.front().hasYear) return loose;
        return ParseYear(s);
    }
    std::string_view fields[4];
    for (std::size_t i = 0; i < 4 && !s.empty(); ++i) {
        const auto slash = i == 3 ? std::string_view::npos : s.find('/');
        fields[i] = Trim(s.substr(0, slash));
        s = slash == std::string_view::npos ? std::string_view() : s.substr(slash + 1);
    }
    const auto year = ParseYear(fields[0]);
    if (!year || year->parts.size() != 1 || year->parts[0].month) return std::nullopt;
    const auto number = [](std::string_view text, int& out) {
        if (text.empty() || text.size() > 2 || !std::all_of(text.begin(), text.end(), IsDigit)) return text.empty();
        out = std::stoi(std::string(text));
        return true;
    };
    auto date = *year;
    auto& part = date.parts[0];
    if (!number(fields[1], part.month)) {
        const auto name = ParseLooseDate(fields[1]);
        if (!name || name->parts.size() != 1 || name->parts[0].hasYear) return std::nullopt;
        part.month = name->parts[0].month;
    }
    if (!number(fields[2], part.day) || part.month > 24 || part.day > 31 || (part.month > 12 && part.month < 21)) return std::nullopt;
    if (part.day && part.month >= 1 && part.month <= 12 && !ValidDay(part.month, part.day)) return std::nullopt; // 31 February stays text
    if (!part.month || part.month > 12) part.day = 0;
    if (!fields[3].empty()) {
        const auto other = ParseLooseDate(fields[3]);
        if (!other || other->parts.size() != 1 || other->parts[0].hasYear || part.month) return std::nullopt;
        part.month = other->parts[0].month;
        part.day = other->parts[0].day;
    }
    return date;
}
int Precision(const Date& date) { return date.parts.empty() ? 0 : 1 + (date.parts[0].month ? 1 : 0) + (date.parts[0].day ? 1 : 0) + (date.parts.size() > 1 ? 1 : 0); }

void Dates(Context& context, Value& item, Tags& tags, std::string_view variable, std::initializer_list<std::string_view> names) {
    if (const auto* set = Find(item, variable)) { // an extension note told more: the plain year repeats it
        const auto known = DateFrom(*set);
        for (const auto tag : names)
            if (const auto it = tags.find(tag); it != tags.end() && !known.parts.empty()) {
                context.tally.add("repeated_values_merged", std::erase_if(it->second, [&](const std::string& value) { return value == std::to_string(known.parts[0].year); }));
                if (it->second.empty()) tags.erase(it);
            }
        return;
    }
    std::optional<Date> best;
    std::string literal;
    for (const auto tag : names) {
        const auto it = tags.find(tag);
        if (it == tags.end()) continue;
        std::vector<std::string> kept;
        for (auto& value : it->second) {
            auto date = RisDate(value);
            if (!date) {
                if (literal.empty() && value.find_first_not_of("/ ") != std::string::npos) literal = value;
                kept.push_back(std::move(value));
            } else if (!best) best = std::move(date);
            else if (date->parts[0].year != best->parts[0].year) kept.push_back(std::move(value));
            else if (Precision(*date) > Precision(*best)) best = std::move(date);
            else if (Precision(*date) == Precision(*best) && FormatIsoDate(*date) != FormatIsoDate(*best)) kept.push_back(std::move(value));
        }
        if (kept.empty()) tags.erase(it);
        else it->second = std::move(kept);
    }
    if (!best && literal.empty()) return;
    if (!best) {
        context.tally.add("unparsed_dates");
        best.emplace();
        best->literal = literal;
        for (auto it = tags.begin(); it != tags.end();) { // shown as the literal date
            if (std::find(names.begin(), names.end(), it->first) != names.end()) std::erase(it->second, literal);
            it = it->second.empty() ? tags.erase(it) : std::next(it);
        }
    }
    Put(context, item, variable, DateValue(context, *best));
}
// "{:variable: value}" in a note: how CSL processors and this writer carry variables that RIS has no tag for.
bool Extension(Context& context, Value& item, Custom& custom, std::string_view note, std::string& type) {
    if (note.size() < 6 || !note.starts_with("{:") || note.back() != '}') return false;
    note = note.substr(2, note.size() - 3);
    const auto colon = note.find(": ");
    if (colon == std::string_view::npos || colon == 0 || colon > 200) return false;
    const auto name = note.substr(0, colon);
    const auto value = Trim(note.substr(colon + 2));
    if (value.empty()) return false;
    const auto kind = VariableClass(name);
    if (kind == Variable::names) {
        const auto bar = value.find(" || ");
        Name one;
        if (bar == std::string_view::npos) one.literal = value;
        else {
            one.family = Trim(value.substr(0, bar));
            one.given = Trim(value.substr(bar + 4));
        }
        AppendName(context, item, name, one);
    } else if (kind == Variable::date) {
        if (Find(item, name)) return false;
        auto date = ParseIsoDate(value);
        if (!date) {
            date.emplace();
            date->literal = value;
        }
        Put(context, item, name, DateValue(context, *date));
    } else if (kind == Variable::text) {
        if (Find(item, name)) return false;
        PutText(context, item, name, std::string(value));
    } else if (kind == Variable::type) {
        if (!KnownType(value)) return false;
        type = value;
    } else if (name.find(':') != std::string_view::npos) custom.add(context, std::string(name), std::string(value));
    else return false;
    return true;
}
void Join(Context& context, Value& item, Tags& tags, std::string_view tag, std::string_view variable) { // repeated notes and abstracts
    const auto it = tags.find(tag);
    if (it == tags.end() || Find(item, variable)) return;
    std::string out;
    for (const auto& value : it->second) {
        if (!out.empty()) out += '\n';
        out += value;
    }
    tags.erase(it);
    PutText(context, item, variable, std::move(out));
}
void People(Context& context, Value& item, Tags& tags, std::string_view variable, std::initializer_list<std::string_view> names) {
    for (const auto tag : names) {
        const auto it = tags.find(tag);
        if (it == tags.end()) continue;
        for (const auto& value : it->second) AppendName(context, item, variable, ParseInvertedName(value));
        tags.erase(it);
    }
}
Value RisItem(Context& context, Tags& tags) {
    auto item = Value::Object();
    Custom custom;
    const auto ty = TakeTag(tags, "TY");
    auto type = std::string(CslType(ty));
    Put(context, item, "id", Value::Text(""));
    PutTag(context, item, tags, "id-tag", {"ID"});
    if (item.object.size() > 1) {
        item.object[0].value = std::move(item.object[1].value);
        item.object.pop_back();
    }
    Put(context, item, "type", Value::Text("document"));
    if (type.empty()) {
        context.tally.add("unknown_entry_types");
        context.tally.name("unknown_entry_type", ty);
    }
    if (const auto it = tags.find("N1"); it != tags.end()) {
        std::erase_if(it->second, [&](const std::string& note) { return Extension(context, item, custom, note, type); });
        if (it->second.empty()) tags.erase(it);
    }
    std::vector<models::Member> dates; // set by an extension note: they keep the usual place in the item
    for (auto it = item.object.begin(); it != item.object.end();) {
        const bool date = it->name == "issued" || it->name == "accessed";
        if (date) dates.push_back(std::move(*it));
        it = date ? item.object.erase(it) : std::next(it);
    }
    const auto restore = [&](std::string_view name) {
        for (auto& date : dates)
            if (date.name == name) item.object.push_back(std::move(date));
    };
    if (type.empty()) type = "document";
    context.text(type.size());
    item.object[1].value.text = type;
    if (RisType(type) != ty && !ty.empty()) custom.add(context, "ris:TY", ty);
    People(context, item, tags, "author", {"AU", "A1"});
    People(context, item, tags, "editor", {"A2", "ED"});
    People(context, item, tags, "collection-editor", {"A3"});
    People(context, item, tags, "translator", {"A4"});
    PutTag(context, item, tags, "title", {"TI", "T1", "CT"});
    PutTag(context, item, tags, "title-short", {"ST"});
    if (SeriesInT2(type)) {
        if (!Find(item, "title")) PutTag(context, item, tags, "title", {"BT"});
        PutTag(context, item, tags, "collection-title", {"T2", "T3"});
        PutTag(context, item, tags, "container-title", {"JF", "BT", "JO"});
    } else {
        PutTag(context, item, tags, "container-title", {"JF", "T2", "BT", "JO", "JA", "J2", "J1"});
        PutTag(context, item, tags, "collection-title", {"T3"});
    }
    PutTag(context, item, tags, "container-title-short", {"JA", "J2", "J1", "JO"});
    restore("issued");
    Dates(context, item, tags, "issued", {"PY", "Y1", "DA"});
    restore("accessed");
    Dates(context, item, tags, "accessed", {"Y2"});
    PutTag(context, item, tags, "volume", {"VL"});
    PutTag(context, item, tags, "number-of-volumes", {"NV"});
    PutTag(context, item, tags, ArticleLike(type) ? "issue" : "number", {"IS", "CP"});
    if (!Find(item, "page")) {
        auto first = TakeTag(tags, "SP");
        const auto last = first.find('-') == std::string::npos || first.empty() ? TakeTag(tags, "EP") : std::string();
        if (!last.empty() && last != first) first += (first.empty() ? "" : "-") + last;
        PutText(context, item, "page", std::move(first));
    }
    PutTag(context, item, tags, "edition", {"ET"});
    PutTag(context, item, tags, "section", {"SE"});
    PutTag(context, item, tags, "publisher", {"PB"});
    PutTag(context, item, tags, "publisher-place", {"CY", "PP"});
    if (Find(item, "DOI")) { // set by an extension note: another DO stays in custom
        if (const auto it = tags.find("DO"); it != tags.end())
            for (auto& value : it->second) value = PlainDoi(value);
    } else if (auto doi = PlainDoi(TakeTag(tags, "DO")); !doi.empty()) PutText(context, item, "DOI", std::move(doi));
    PutTag(context, item, tags, "URL", {"UR"});
    if (const auto it = tags.find("SN"); it != tags.end()) {
        std::vector<std::string> kept;
        for (auto& value : it->second) {
            auto variable = SerialVariable(value);
            if (variable.empty()) variable = ArticleLike(type) ? "ISSN" : "ISBN";
            if (Find(item, variable)) kept.push_back(std::move(value));
            else PutText(context, item, variable, std::move(value));
        }
        if (kept.empty()) tags.erase(it);
        else it->second = std::move(kept);
    }
    PutTag(context, item, tags, "genre", {"M3"});
    PutTag(context, item, tags, "language", {"LA"});
    PutTag(context, item, tags, "call-number", {"CN"});
    PutTag(context, item, tags, "source", {"DB"});
    PutTag(context, item, tags, "original-title", {"OT"});
    if (const auto it = tags.find("KW"); it != tags.end() && !Find(item, "keyword")) {
        auto joined = JoinKeywords(it->second);
        tags.erase(it);
        PutText(context, item, "keyword", std::move(joined));
    }
    Join(context, item, tags, "AB", "abstract");
    Join(context, item, tags, "N2", "abstract");
    Join(context, item, tags, "N1", "note");
    KeepTags(context, custom, tags, "ris:", item);
    custom.store(context, item);
    return item;
}
Value ReadRecords(Context& context, std::string_view source) {
    auto items = Value::Array();
    Tags tags;
    bool open = false;
    std::vector<std::string>* last = nullptr;
    std::string tag, lastTag;
    std::size_t blank = 0, lineNumber = 0;
    std::uint64_t outside = 0, before = 0;
    const auto close = [&] {
        context.items = before; // the tags of one record are temporary: only the model counts
        for (auto it = tags.begin(); it != tags.end();) { // tags without a value carry nothing
            std::erase(it->second, std::string());
            it = it->second.empty() ? tags.erase(it) : std::next(it);
        }
        context.node();
        items.array.push_back(RisItem(context, tags));
        tags.clear();
        open = false;
        last = nullptr;
    };
    while (!source.empty()) {
        const auto end = std::min(source.find('\n'), source.size());
        const auto line = source.substr(0, end);
        source.remove_prefix(std::min(end + 1, source.size()));
        ++lineNumber;
        std::string_view value;
        std::string_view head = line; // zero-width marks before a tag
        while (head.starts_with("\xef\xbb\xbf")) head.remove_prefix(3);
        const bool isTag = TagLine(head, tag, value) && (open || tag == "TY");
        if (isTag && tag == "TY") {
            if (open) {
                context.tally.add("missing_record_ends");
                close();
            }
            open = true;
            before = context.items;
            context.entry();
        }
        if (!open) {
            if (!Trim(line).empty() && line != "\xef\xbb\xbf") ++outside;
            continue;
        }
        if (isTag && tag == "ER") {
            if (!value.empty()) ++outside;
            close();
            continue;
        }
        if (isTag) {
            context.node();
            context.text(value.size());
            auto& values = tags[tag];
            values.emplace_back(value);
            last = &values;
            lastTag = tag;
            blank = 0;
            continue;
        }
        const auto more = Trim(line);
        if (more.empty()) {
            ++blank;
            continue;
        }
        if (!last) Fail("syntax_error", "The RIS file is malformed at line " + std::to_string(lineNumber) + ".");
        auto& text = last->back();
        if (text.size() + more.size() > context.limits.maximumFieldBytes) Fail("field_limit", "A RIS field is longer than this conversion admits.");
        const bool lines = lastTag == "AB" || lastTag == "N1" || lastTag == "N2";
        context.text(more.size() + blank + 1);
        if (!text.empty()) text += lines ? std::string(std::min<std::size_t>(blank, 1) + 1, '\n') : " ";
        text += more;
        blank = 0;
    }
    if (open) Fail("truncated", "The RIS file ends inside a reference (no ER line).");
    if (items.array.empty()) Fail("no_entries", "The file holds no RIS references (no TY line).");
    context.tally.add("lines_outside_records_dropped", outside);
    AssignIds(context, items);
    return items;
}

class RisWriter {
public:
    RisWriter(Context& context, const Value& item, std::string& out) : context_(context), item_(item), out_(out) {}
    void run() {
        const auto type = TextOf(item_, "type");
        const auto* custom = Find(item_, "custom");
        auto ty = RisType(type);
        if (custom && custom->kind == Kind::object)
            if (const auto own = Trim(TextOf(*custom, "ris:TY")); !own.empty() && (CslType(own) == type || (CslType(own).empty() && type == "document" && own.size() <= 40))) ty = own;
        line("TY", ty);
        if (CslType(ty) != type && !(CslType(ty).empty() && type == "document")) extension("type", type);
        names("author", "AU");
        names("editor", "A2");
        names("collection-editor", "A3");
        names("translator", "A4");
        text("title", "TI");
        text("title-short", "ST");
        const bool article = ArticleLike(type);
        if (SeriesInT2(type)) text("collection-title", "T2");
        else {
            text("container-title", article || (custom && Find(*custom, "ris:T2")) ? "JF" : "T2");
            text("collection-title", "T3");
        }
        text("container-title-short", "J2");
        issued();
        text("volume", "VL");
        text("number-of-volumes", "NV");
        text(article ? "issue" : "number", "IS");
        page();
        text("edition", "ET");
        text("section", "SE");
        text("publisher", "PB");
        text("publisher-place", "CY");
        serial("ISSN", article);
        serial("ISBN", article);
        text("DOI", "DO");
        text("URL", "UR");
        accessed();
        text("genre", "M3");
        text("language", "LA");
        text("call-number", "CN");
        text("source", "DB");
        text("original-title", "OT");
        if (const auto keywords = TextOf(item_, "keyword"); !keywords.empty()) {
            done_.insert("keyword");
            for (const auto& word : SplitKeywords(keywords)) line("KW", word);
        }
        text("abstract", "AB");
        text("note", "N1");
        line("ID", Collapse(TextOf(item_, "id")));
        for (const auto& member : item_.object) other(member.name, member.value);
        if (custom && custom->kind == Kind::object)
            for (const auto& member : custom->object) customField(member.name, member.value);
        else if (custom) dropped("custom");
        out_ += "ER  - \r\n";
        CheckOutput(context_, out_.size());
    }

private:
    void dropped(std::string_view name) {
        context_.tally.add("fields_dropped");
        context_.tally.name("dropped_field", name);
    }
    void line(std::string_view tag, std::string_view value) {
        std::string joined; // a lone carriage return also ends a line for readers
        if (value.find('\r') != std::string_view::npos) {
            for (std::size_t i = 0; i < value.size(); ++i)
                if (value[i] != '\r') joined += value[i];
                else if (i + 1 >= value.size() || value[i + 1] != '\n') joined += '\n';
            value = joined;
        }
        value = Trim(value);
        if (value.empty()) return;
        out_.append(tag).append("  - ");
        const bool lines = tag == "AB" || tag == "N1";
        bool first = true;
        std::size_t blank = 0;
        while (!value.empty()) { // text of several lines continues without a tag
            const auto end = std::min(value.find('\n'), value.size());
            const auto one = Trim(value.substr(0, end));
            value.remove_prefix(std::min(end + 1, value.size()));
            if (one.empty()) {
                blank = 1;
                continue;
            }
            if (!first) {
                if (lines) out_ += blank ? "\r\n\r\n" : "\r\n";
                else out_ += ' ';
                std::string tagged;
                std::string_view rest, head = one;
                while (head.starts_with("\xef\xbb\xbf")) head.remove_prefix(3); // the reader skips these marks before a tag
                if (lines && TagLine(head, tagged, rest)) out_ += ' '; // a leading space is not a tag line
            }
            out_ += one;
            first = false;
            blank = 0;
        }
        out_ += "\r\n";
    }
    void extension(std::string_view name, std::string_view value) { line("N1", "{:" + std::string(name) + ": " + std::string(Trim(value)) + "}"); }
    void text(std::string_view variable, std::string_view tag) {
        const auto value = TextOf(item_, variable);
        if (value.empty()) return;
        done_.insert(variable);
        line(tag, value);
    }
    static std::string flat(const Name& name) {
        std::string family = name.family;
        if (!name.nonDropping.empty()) family = name.nonDropping + " " + family;
        if (!name.dropping.empty()) family = name.dropping + " " + family;
        return Collapse(family);
    }
    void names(std::string_view variable, std::string_view tag) {
        const auto* list = Find(item_, variable);
        if (!list) return;
        done_.insert(variable);
        for (const auto& one : list->array) {
            const auto name = NameFrom(one);
            if (!name.dropping.empty() || !name.nonDropping.empty()) context_.tally.add("name_particles_merged");
            if (name.family.empty()) {
                const auto literal = Collapse(name.literal.empty() ? name.given : name.literal);
                line(tag, literal.find(',') != std::string::npos ? literal + "," : literal);
                continue;
            }
            if (name.given.empty()) context_.tally.add("family_names_written_as_literal", name.suffix.empty() ? 1 : 0);
            line(tag, flat(name) + (name.given.empty() && name.suffix.empty() ? "" : ", " + Collapse(name.given)) + (name.suffix.empty() ? "" : ", " + Collapse(name.suffix)));
        }
    }
    void serial(std::string_view variable, bool article) {
        const auto value = TextOf(item_, variable);
        if (value.empty()) return;
        done_.insert(variable);
        auto guess = SerialVariable(value);
        if (guess.empty()) guess = article ? "ISSN" : "ISBN";
        if (guess == variable) line("SN", value);
        else extension(variable, value);
    }
    void page() {
        const auto value = Trim(TextOf(item_, "page"));
        if (value.empty()) return;
        done_.insert("page");
        const auto dash = value.find('-');
        if (dash != std::string_view::npos && dash > 0 && dash + 1 < value.size() && value.rfind('-') == dash && value.find_first_of(", ;") == std::string_view::npos
            && value.substr(0, dash) != value.substr(dash + 1)) {
            line("SP", value.substr(0, dash));
            line("EP", value.substr(dash + 1));
        } else line("SP", value);
    }
    static std::string slashes(const DatePart& part) {
        auto text = FormatIsoDate(Date{{DatePart{part.year, part.month > 12 ? 0 : part.month, part.day, true}}, false, {}});
        std::size_t count = 0;
        for (auto& c : text)
            if (c == '-') {
                c = '/';
                ++count;
            }
        for (; count < 3; ++count) text += '/';
        static constexpr std::string_view seasons[] = {"Spring", "Summer", "Autumn", "Winter"};
        if (part.month > 20) text += seasons[part.month - 21];
        return text;
    }
    static bool simple(const Date& date) { return date.parts.size() == 1 && !date.circa && date.literal.empty() && date.parts[0].year >= 1000 && date.parts[0].year <= 9999; }
    void issued() {
        const auto* value = Find(item_, "issued");
        if (!value) return;
        done_.insert("issued");
        const auto date = DateFrom(*value);
        if (!date.parts.empty() && !date.literal.empty()) dropped("issued.literal");
        if (date.parts.empty()) {
            line("PY", date.literal);
            return;
        }
        if (!simple(date)) extension("issued", FormatIsoDate(date));
        if (date.parts[0].year < 1000 || date.parts[0].year > 9999) return;
        line("PY", std::to_string(date.parts[0].year));
        if (simple(date) && date.parts[0].month) line("DA", slashes(date.parts[0]));
    }
    void accessed() {
        const auto* value = Find(item_, "accessed");
        if (!value) return;
        const auto date = DateFrom(*value);
        if (!simple(date)) return; // written as an extension
        done_.insert("accessed");
        line("Y2", slashes(date.parts[0]));
    }
    void other(std::string_view name, const Value& value) {
        if (name == "id" || name == "type" || name == "custom" || done_.contains(name)) return;
        switch (VariableClass(name)) {
            case Variable::names:
                for (const auto& one : value.array) {
                    const auto person = NameFrom(one);
                    if (!person.suffix.empty()) dropped(std::string(name) + ".suffix");
                    if (person.family.empty() || person.given.empty()) extension(name, person.family.empty() ? (person.literal.empty() ? person.given : person.literal) : flat(person));
                    else extension(name, flat(person) + " || " + Collapse(person.given));
                }
                break;
            case Variable::date: {
                const auto date = DateFrom(value);
                if (!date.parts.empty() && !date.literal.empty()) dropped(std::string(name) + ".literal");
                extension(name, FormatIsoDate(date));
                break;
            }
            case Variable::text: extension(name, value.text); break;
            default: customField("csl:" + std::string(name), value);
        }
    }
    void customField(std::string_view name, const Value& value) {
        if (name == "ris:TY") return;
        const bool own = name.size() == 6 && name.starts_with("ris:") && TagCharacter(name[4], true) && TagCharacter(name[5], false) && name.substr(4) != "ER";
        const bool plain = name.find(": ") == std::string_view::npos && name.find('\n') == std::string_view::npos && name.size() <= 200 && !name.empty();
        const auto put = [&](const Value& one) {
            std::string text;
            if (one.kind == Kind::text || one.kind == Kind::timestamp) text = one.text;
            else if (one.kind == Kind::integer) text = std::to_string(one.integer);
            else if (one.kind == Kind::boolean) text = one.boolean ? "true" : "false";
            else return false;
            if (own) line(name.substr(4), text);
            else if (plain) extension(name, text);
            return own || plain;
        };
        if (value.kind == Kind::array) {
            for (const auto& one : value.array)
                if (!put(one)) dropped(name);
        } else if (!put(value)) dropped(name);
    }
    Context& context_;
    const Value& item_;
    std::string& out_;
    std::set<std::string_view> done_;
};
}
} // namespace arken::fmt::biblio::detail

namespace arken::fmt::biblio {
ReadResult ReadRis(Bytes source, const Limits& limits) {
    return detail::Reading(source, limits, [](detail::Context& context, std::string_view text) { return detail::ReadRecords(context, text); });
}
WriteResult WriteRis(const Value& source, const Limits& limits) {
    return detail::Writing(source, limits, [](detail::Context& context, const Value& items) {
        if (items.array.empty()) detail::Fail("no_entries", "The bibliography is empty: RIS needs at least one reference.");
        std::string out;
        for (const auto& item : items.array) {
            if (!out.empty()) out += "\r\n";
            detail::RisWriter(context, item, out).run();
        }
        return out;
    });
}
} // namespace arken::fmt::biblio
