#include "internal.hpp"
#include <algorithm>

namespace arken::fmt::biblio::detail {
namespace {
// "PMID- 123", "TI  - text", "PMC -123": up to four characters, padded, then a hyphen.
bool TagLine(std::string_view line, std::string& tag, std::string_view& value) {
    if (line.size() < 3 || line[0] < 'A' || line[0] > 'Z') return false;
    std::size_t end = 0;
    while (end < line.size() && end < 4 && ((line[end] >= 'A' && line[end] <= 'Z') || IsDigit(line[end]))) ++end;
    std::size_t at = end;
    while (at < line.size() && line[at] == ' ' && at < 5) ++at;
    if (end < 2 || at >= line.size() || line[at] != '-' || (at != 4 && at != end)) return false;
    tag = line.substr(0, end);
    value = Trim(line.substr(at + 1));
    return true;
}
Name ShortName(std::string_view text) { // "Smith JA Jr": family name, initials, suffix
    Name name;
    text = Trim(text);
    if (text.find(',') != std::string_view::npos) return ParseInvertedName(text);
    auto space = text.rfind(' ');
    if (space != std::string_view::npos) {
        const auto last = text.substr(space + 1);
        if (last == "Jr" || last == "Sr" || last == "2nd" || last == "3rd" || last == "4th" || last == "II" || last == "III" || last == "IV") {
            const auto before = Trim(text.substr(0, space));
            if (before.find(' ') != std::string_view::npos) {
                name.suffix = last;
                text = before;
                space = text.rfind(' ');
            }
        }
    }
    if (space == std::string_view::npos) {
        name.family = text;
        return name;
    }
    const auto initials = text.substr(space + 1);
    if (initials.size() > 4 || !std::all_of(initials.begin(), initials.end(), [](char c) { return c >= 'A' && c <= 'Z'; })) {
        name.family = text;
        return name;
    }
    name.family = Trim(text.substr(0, space));
    for (const char c : initials) {
        if (!name.given.empty()) name.given += ' ';
        name.given += c;
    }
    return name;
}
Name FullName(std::string_view text) { // "Long, Vicky", "Smith, John A Jr", "Selvamani"
    if (text.find(',') != std::string_view::npos) return ParseInvertedName(text);
    Name name;
    name.family = Trim(text);
    return name;
}
struct Record {
    Tags tags;
    std::vector<std::pair<std::string, std::string>> people; // authors and editors in order
};
std::string_view TypeOf(const Record& record) {
    const auto it = record.tags.find("PT");
    const bool book = record.tags.contains("BTI") || record.tags.contains("ISBN");
    std::string_view type = book && record.tags.contains("TI") ? "chapter" : book ? "book" : "article-journal";
    if (it == record.tags.end()) return type;
    for (const auto& value : it->second) {
        const auto name = Lower(value);
        if (name == "dataset") return "dataset";
        if (name == "preprint") return "article";
        if (name == "book chapter") return "chapter";
        if (name == "news" || name == "newspaper article") return "article-newspaper";
        if (name == "academic dissertation" || name == "academic dissertations") return "thesis";
        if (name == "technical report") return "report";
        if (name == "book" || name == "books") type = "book";
        if (name == "congress" || name == "congresses") type = record.tags.contains("JT") ? type : "paper-conference";
    }
    return type;
}
Value MedlineItem(Context& context, Record& record) {
    auto& tags = record.tags;
    auto item = Value::Object();
    const auto type = TypeOf(record);
    auto pmid = TakeTag(tags, "PMID");
    context.text(pmid.size() + type.size());
    Put(context, item, "id", Value::Text(pmid));
    Put(context, item, "type", Value::Text(std::string(type)));
    // Each full name (FAU) is followed by its short form (AU), which adds nothing.
    for (std::size_t i = 0; i < record.people.size(); ++i) {
        const auto& [tag, value] = record.people[i];
        if (tag == "CN") {
            Name name;
            name.literal = value;
            AppendName(context, item, "author", name);
            continue;
        }
        const bool editor = tag == "FED" || tag == "ED";
        const bool full = tag == "FAU" || tag == "FED";
        AppendName(context, item, editor ? "editor" : "author", full ? FullName(value) : ShortName(value));
        if (full && i + 1 < record.people.size() && record.people[i + 1].first == (editor ? "ED" : "AU")) {
            ++i;
            context.tally.add("short_author_names_dropped");
        }
    }
    PutTag(context, item, tags, "title", {"TI"});
    if (!Find(item, "title")) PutTag(context, item, tags, "title", {"BTI"});
    PutTag(context, item, tags, "original-title", {"TT"});
    PutTag(context, item, tags, "container-title", {"JT", "BTI", "TA"});
    PutTag(context, item, tags, "container-title-short", {"TA"});
    PutTag(context, item, tags, "collection-title", {"CTI"});
    PutTag(context, item, tags, "volume-title", {"VTI"});
    if (const auto dp = TakeTag(tags, "DP"); !dp.empty()) {
        auto date = ParseLooseDate(dp);
        if (!date || !date->parts.front().hasYear) {
            date.emplace();
            date->literal = dp;
            context.tally.add("unparsed_dates");
        }
        Put(context, item, "issued", DateValue(context, *date));
    }
    PutTag(context, item, tags, "volume", {"VI"});
    PutTag(context, item, tags, "issue", {"IP"});
    PutTag(context, item, tags, "page", {"PG"});
    PutTag(context, item, tags, "edition", {"EN"});
    PutTag(context, item, tags, "publisher", {"PB"});
    PutTag(context, item, tags, "publisher-place", {"PL"});
    PutTag(context, item, tags, "language", {"LA"});
    for (const std::string_view tag : {"LID", "AID"}) { // "10.1000/x [doi]", "S0000 [pii]"
        const auto it = tags.find(tag);
        if (it == tags.end()) continue;
        std::vector<std::string> kept;
        for (auto& value : it->second) {
            if (!value.ends_with("[doi]")) {
                kept.push_back(std::move(value));
                continue;
            }
            auto doi = PlainDoi(value.substr(0, value.size() - 5));
            if (!Find(item, "DOI")) PutText(context, item, "DOI", std::move(doi));
            else if (TextOf(item, "DOI") != doi) kept.push_back(std::move(value));
        }
        if (kept.empty()) tags.erase(it);
        else it->second = std::move(kept);
    }
    if (const auto it = tags.find("IS"); it != tags.end()) { // the first ISSN; the others stay in custom
        auto value = TakeTag(tags, "IS");
        const auto space = value.find(' ');
        PutText(context, item, "ISSN", value.substr(0, space));
        if (space != std::string::npos) context.tally.add("issn_qualifiers_dropped");
    }
    if (auto isbn = TakeTag(tags, "ISBN"); !isbn.empty()) PutText(context, item, "ISBN", StartsWithNoCase(isbn, "ISBN") ? std::string(Trim(std::string_view(isbn).substr(4))) : isbn);
    PutText(context, item, "PMID", std::move(pmid));
    PutTag(context, item, tags, "PMCID", {"PMC"});
    if (const auto it = tags.find("OT"); it != tags.end()) {
        auto joined = JoinKeywords(it->second);
        tags.erase(it);
        PutText(context, item, "keyword", std::move(joined));
    }
    PutTag(context, item, tags, "abstract", {"AB"});
    PutTag(context, item, tags, "note", {"GN"});
    Custom custom;
    KeepTags(context, custom, tags, "medline:", item);
    custom.store(context, item);
    return item;
}
Value ReadRecords(Context& context, std::string_view source) {
    auto items = Value::Array();
    Record record;
    std::string* last = nullptr;
    std::string tag;
    bool open = false, blank = false;
    std::uint64_t outside = 0, before = 0;
    const auto close = [&] {
        if (!open) return;
        context.items = before; // the tags of one record are temporary: only the model counts
        for (auto it = record.tags.begin(); it != record.tags.end();) {
            std::erase(it->second, std::string());
            it = it->second.empty() ? record.tags.erase(it) : std::next(it);
        }
        std::erase_if(record.people, [](const auto& person) { return person.second.empty(); });
        if (!record.tags.contains("PMID") && !record.tags.contains("TI") && !record.tags.contains("BTI") && !record.tags.contains("PMC"))
            Fail("invalid_record", "A MEDLINE record has neither a PMID nor a title.");
        context.entry();
        context.node();
        items.array.push_back(MedlineItem(context, record));
        record = {};
        last = nullptr;
        open = false;
    };
    while (!source.empty()) {
        const auto end = std::min(source.find('\n'), source.size());
        const auto line = source.substr(0, end);
        source.remove_prefix(std::min(end + 1, source.size()));
        if (Trim(line).empty()) {
            blank = true;
            continue;
        }
        std::string_view value;
        if (TagLine(line, tag, value)) {
            if ((tag == "PMID" && record.tags.contains("PMID")) || (blank && open)) close(); // "OWN" may stand before PMID
            if (!open && items.array.empty() && tag != "PMID" && tag != "PMC" && tag != "TI" && tag != "BTI" && tag != "OWN")
                Fail("not_medline", "The file does not start with a MEDLINE record (PMID- line).");
            if (!open) before = context.items;
            open = true;
            blank = false;
            context.node();
            context.text(value.size() + tag.size());
            const bool person = tag == "AU" || tag == "FAU" || tag == "ED" || tag == "FED" || tag == "CN";
            if (person) {
                record.people.emplace_back(tag, value);
                last = &record.people.back().second;
            } else {
                auto& values = record.tags[tag];
                values.emplace_back(value);
                last = &values.back();
            }
        } else if (open && !blank && last && IsSpace(line.front())) { // continuation
            const auto more = Trim(line);
            if (last->size() + more.size() > context.limits.maximumFieldBytes) Fail("field_limit", "A MEDLINE field is longer than this conversion admits.");
            context.text(more.size() + 1);
            if (!last->empty()) *last += ' ';
            *last += more;
        } else {
            ++outside;
            last = nullptr;
        }
    }
    close();
    if (items.array.empty()) Fail("no_entries", "The file holds no MEDLINE records (no PMID line).");
    context.tally.add("lines_outside_fields_dropped", outside);
    AssignIds(context, items);
    return items;
}
}
} // namespace arken::fmt::biblio::detail

namespace arken::fmt::biblio {
ReadResult ReadMedline(Bytes source, const Limits& limits) {
    return detail::Reading(source, limits, [](detail::Context& context, std::string_view text) { return detail::ReadRecords(context, text); });
}
} // namespace arken::fmt::biblio
