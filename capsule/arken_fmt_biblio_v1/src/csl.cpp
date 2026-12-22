#include "internal.hpp"
#include "arken_format_contract_v1/number_text.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>

namespace arken::fmt::biblio::detail {
namespace {
const std::unordered_map<std::string_view, Variable>& Variables() {
    static const auto table = [] {
        std::unordered_map<std::string_view, Variable> t{{"id", Variable::id}, {"type", Variable::type}, {"custom", Variable::custom}, {"categories", Variable::list}};
        for (const std::string_view n : {"author", "chair", "collection-editor", "compiler", "composer", "container-author", "contributor", "curator",
                 "director", "editor", "editorial-director", "executive-producer", "guest", "host", "illustrator", "interviewer", "narrator", "organizer",
                 "original-author", "performer", "producer", "recipient", "reviewed-author", "script-writer", "series-creator", "translator", "editor-translator"})
            t.emplace(n, Variable::names);
        for (const std::string_view n : {"accessed", "available-date", "event-date", "issued", "original-date", "submitted"}) t.emplace(n, Variable::date);
        for (const std::string_view n : {"abstract", "annote", "archive", "archive_collection", "archive_location", "archive-place", "authority", "call-number",
                 "chapter-number", "citation-key", "citation-label", "citation-number", "collection-number", "collection-title", "container-title",
                 "container-title-short", "dimensions", "division", "DOI", "edition", "event-title", "event-place", "first-reference-note-number",
                 "genre", "ISBN", "ISSN", "issue", "journalAbbreviation", "jurisdiction", "keyword", "language", "locator", "medium", "note", "number",
                 "number-of-pages", "number-of-volumes", "original-publisher", "original-publisher-place", "original-title", "page", "page-first", "part", "part-number",
                 "part-title", "PMCID", "PMID", "printing", "publisher", "publisher-place", "references", "reviewed-genre", "reviewed-title", "scale",
                 "section", "source", "status", "supplement", "title", "title-short", "URL", "version", "volume", "volume-title",
                 "volume-title-short", "year-suffix"})
            t.emplace(n, Variable::text);
        return t;
    }();
    return table;
}
std::string RealText(double v) {
    char buffer[40];
    const auto end = arken::number_text::ToChars(buffer, buffer + sizeof buffer, v).ptr;
    return {buffer, end};
}
// Scalars become text; nullopt for null; arrays of scalars are joined; anything else is rejected.
std::optional<std::string> Scalar(const Value& v) {
    switch (v.kind) {
        case Kind::null: return std::nullopt;
        case Kind::boolean: return v.boolean ? "true" : "false";
        case Kind::integer: return std::to_string(v.integer);
        case Kind::unsignedInteger: return std::to_string(v.unsignedInteger);
        case Kind::real:
            if (std::isfinite(v.real)) return RealText(v.real);
            break;
        case Kind::text: return v.text;
        case Kind::timestamp: return v.text;
        case Kind::array: {
            std::string out;
            for (const auto& one : v.array) {
                if (one.kind == Kind::array || one.kind == Kind::object) Fail("invalid_field", "A bibliography field holds nested values where text is expected.");
                const auto text = Scalar(one);
                if (!text) continue;
                if (!out.empty()) out += ", ";
                out += *text;
            }
            return out;
        }
        default: break;
    }
    Fail("invalid_field", "A bibliography field holds a value that is not text or a number.");
}
Value Copy(Context& context, const Value& v, std::uint32_t depth) {
    if (depth > models::maximumValueDepth) Fail("nesting_limit", "The bibliography values are nested too deeply.");
    Value out;
    out.kind = v.kind;
    out.boolean = v.boolean;
    out.integer = v.integer;
    out.unsignedInteger = v.unsignedInteger;
    out.real = v.real;
    context.text(v.text.size() + v.bytes.size());
    out.text = v.text;
    out.bytes = v.bytes;
    for (const auto& one : v.array) {
        context.node();
        out.array.push_back(Copy(context, one, depth + 1));
    }
    for (const auto& member : v.object) Put(context, out, member.name, Copy(context, member.value, depth + 1));
    return out;
}
Value CopyName(Context& context, const Value& source, Tally& tally) {
    if (source.kind == Kind::text) {
        auto name = ParseInvertedName(source.text);
        return NameValue(context, name);
    }
    if (source.kind != Kind::object) Fail("invalid_name", "A bibliography name is neither an object nor text.");
    auto out = Value::Object();
    for (const auto& member : source.object) {
        const bool part = member.name == "family" || member.name == "given" || member.name == "suffix" || member.name == "literal"
            || member.name == "dropping-particle" || member.name == "non-dropping-particle";
        if (part) {
            if (const auto text = Scalar(member.value)) PutText(context, out, member.name, std::string(Trim(*text)));
        } else {
            if (member.name != "comma-suffix" && member.name != "static-ordering" && member.name != "parse-names") tally.add("unknown_name_parts");
            Put(context, out, member.name, Copy(context, member.value, 3));
        }
    }
    return out;
}
std::vector<std::string> SplitNameText(std::string_view s) { // a table cell: "Smith, J.; Doe, K." or "Smith, J. and Doe, K."
    std::vector<std::string> out;
    const std::string_view separator = s.find(';') != std::string_view::npos ? ";" : " and ";
    while (true) {
        const auto at = s.find(separator);
        if (const auto name = Trim(s.substr(0, at)); !name.empty()) out.emplace_back(name);
        if (at == std::string_view::npos) return out;
        s.remove_prefix(at + separator.size());
    }
}
bool WholeNumber(const Value& v, std::int64_t& out) {
    if (v.kind == Kind::integer) {
        out = v.integer;
        return true;
    }
    if (v.kind == Kind::real && std::isfinite(v.real) && std::fabs(v.real) < 1e9 && v.real == std::floor(v.real)) {
        out = static_cast<std::int64_t>(v.real);
        return true;
    }
    if (v.kind != Kind::text) return false;
    const auto s = Trim(v.text);
    const auto result = std::from_chars(s.data(), s.data() + s.size(), out);
    return !s.empty() && result.ec == std::errc{} && result.ptr == s.data() + s.size();
}
Date DateFromText(std::string_view text) {
    if (auto parsed = ParseLooseDate(text); parsed && parsed->parts.front().hasYear) return *parsed;
    if (auto parsed = ParseYear(text)) return *parsed;
    Date date;
    date.literal = Trim(text);
    return date;
}
Date ReadDate(const Value& source, Tally& tally) {
    if (source.kind != Kind::object) {
        const auto text = Scalar(source);
        return text ? DateFromText(*text) : Date{};
    }
    Date date;
    int season = 0;
    bool bad = false;
    for (const auto& member : source.object) {
        const auto& v = member.value;
        if (member.name == "date-parts") {
            if (v.kind != Kind::array || v.array.size() > 2) Fail("invalid_date", "A bibliography date has more than two date-parts.");
            for (const auto& one : v.array) {
                if (one.kind != Kind::array) Fail("invalid_date", "A bibliography date-parts entry is not an array.");
                std::int64_t n[3] = {0, 0, 0};
                std::size_t count = 0;
                for (const auto& piece : one.array) {
                    if (count == 3) Fail("invalid_date", "A bibliography date has more than year, month and day.");
                    if (piece.kind == Kind::null || (piece.kind == Kind::text && Trim(piece.text).empty())) break;
                    if (!WholeNumber(piece, n[count])) {
                        const auto text = Scalar(piece);
                        date.literal += (date.literal.empty() ? "" : "-") + text.value_or("");
                        bad = true;
                    }
                    ++count;
                }
                if (bad || count == 0) continue;
                if (n[1] >= 13 && n[1] <= 16) n[1] += 8;
                const bool month = (n[1] >= 0 && n[1] <= 12) || (n[1] >= 21 && n[1] <= 24);
                if (n[0] == 0 && !date.parts.empty()) n[1] = n[2] = 0; // an open range
                if ((n[0] == 0 && date.parts.empty()) || n[0] < -999999 || n[0] > 999999 || !month || n[2] < 0 || n[2] > 31 || (n[2] && (n[1] > 12 || (n[1] && !ValidDay(static_cast<int>(n[1]), static_cast<int>(n[2])))))) {
                    bad = true; // an impossible date stays readable as text
                    for (std::size_t i = 0; i < count; ++i) date.literal += (date.literal.empty() ? "" : "-") + std::to_string(n[i]);
                    tally.add("impossible_dates_kept_as_text");
                    continue;
                }
                DatePart part{static_cast<int>(n[0]), static_cast<int>(n[1]), n[1] ? static_cast<int>(n[2]) : 0, true};
                date.parts.push_back(part);
            }
        } else if (member.name == "season") {
            std::int64_t n = 0;
            if (WholeNumber(v, n)) season = n >= 1 && n <= 4 ? static_cast<int>(n) : n >= 13 && n <= 16 ? static_cast<int>(n) - 12 : n >= 21 && n <= 24 ? static_cast<int>(n) - 20 : 0;
            else if (v.kind == Kind::text) {
                const auto parsed = ParseLooseDate(v.text);
                if (parsed && parsed->parts.front().month > 20) season = parsed->parts.front().month - 20;
            }
            if (!season && v.kind != Kind::null) tally.add("date_details_dropped");
        } else if (member.name == "circa") {
            const auto text = Scalar(v);
            date.circa = text && *text != "false" && *text != "0" && !text->empty();
        } else if (member.name == "literal" || member.name == "raw") {
            const auto text = Scalar(v);
            if (!text || !date.literal.empty()) continue;
            if (member.name == "raw" && date.parts.empty()) {
                const bool circa = date.circa;
                date = DateFromText(*text);
                date.circa = date.circa || circa;
            } else date.literal = *text;
        } else tally.add("date_details_dropped");
    }
    if (bad) date.parts.clear();
    if (season && date.parts.size() == 1 && !date.parts.front().month) date.parts.front().month = 20 + season;
    else if (season) tally.add("date_details_dropped");
    return date;
}
Value NormaliseItem(Context& context, const Value& source, std::unordered_set<std::string>& unknownNames) {
    if (source.kind != Kind::object) Fail("invalid_item", "A bibliography item is not an object.");
    auto& tally = context.tally;
    auto item = Value::Object();
    std::string id, type;
    std::size_t known = 0;
    std::unordered_set<std::string_view> seen;
    std::vector<std::pair<std::string_view, const Value*>> rest;
    for (const auto& member : source.object) {
        std::string_view name = member.name;
        if (name == "shortTitle") name = "title-short";
        if (name == "journalAbbreviation") name = "container-title-short";
        if (name == "event") name = "event-title";
        if (!seen.insert(name).second) {
            if (name == member.name && !Find(source, "shortTitle") && !Find(source, "journalAbbreviation") && !Find(source, "event"))
                Fail("duplicate_member", "A bibliography item repeats a member name.");
            tally.add("alias_members_dropped");
            continue;
        }
        if (name == "id") {
            if (const auto text = Scalar(member.value)) id = Collapse(*text);
        } else if (name == "type") {
            if (member.value.kind == Kind::text) type = Trim(member.value.text);
            else if (member.value.kind != Kind::null) Fail("invalid_field", "The type of a bibliography item is not text.");
        } else rest.emplace_back(name, &member.value);
    }
    if (!type.empty()) ++known;
    context.text(id.size() + type.size());
    Put(context, item, "id", Value::Text(id)); // AssignIds fills empty ones
    if (type.empty()) {
        type = "document";
        tally.add("missing_types");
    } else if (!KnownType(type)) tally.add("unknown_types");
    Put(context, item, "type", Value::Text(type));
    for (const auto& [name, value] : rest) {
        const auto variable = VariableClass(name);
        if (variable != Variable::unknown) ++known;
        if (value->kind == Kind::null) {
            tally.add("null_members_dropped");
            continue;
        }
        switch (variable) {
            case Variable::names: {
                auto list = Value::Array();
                const auto push = [&](const Value& one) {
                    auto copied = CopyName(context, one, tally);
                    if (NameFrom(copied).empty()) {
                        tally.add("empty_names_dropped");
                        return;
                    }
                    context.node();
                    list.array.push_back(std::move(copied));
                };
                if (value->kind == Kind::array)
                    for (const auto& one : value->array) push(one);
                else if (value->kind == Kind::text)
                    for (auto& one : SplitNameText(value->text)) push(Value::Text(std::move(one)));
                else push(*value);
                if (!list.array.empty()) Put(context, item, name, std::move(list));
                break;
            }
            case Variable::date: {
                const auto date = ReadDate(*value, tally);
                if (date.empty()) tally.add("empty_dates_dropped");
                else Put(context, item, name, DateValue(context, date));
                break;
            }
            case Variable::text: {
                auto text = Scalar(*value);
                if (text && !Trim(*text).empty()) PutText(context, item, name, std::move(*text));
                else tally.add("empty_members_dropped");
                break;
            }
            default:
                if (variable == Variable::unknown) {
                    tally.add("unknown_members");
                    if (unknownNames.size() < 64 && unknownNames.insert(std::string(name)).second) tally.name("unknown_member", name);
                }
                Put(context, item, name, Copy(context, *value, 2));
        }
    }
    if (!known) Fail("not_bibliography", "The data has no bibliographic fields (type, title, author, issued, ...).");
    return item;
}
}

Variable VariableClass(std::string_view name) {
    const auto it = Variables().find(name);
    return it == Variables().end() ? Variable::unknown : it->second;
}
bool KnownType(std::string_view type) {
    static const std::unordered_set<std::string_view> types{"article", "article-journal", "article-magazine", "article-newspaper", "bill", "book",
        "broadcast", "chapter", "classic", "collection", "dataset", "document", "entry", "entry-dictionary", "entry-encyclopedia", "event", "figure",
        "graphic", "hearing", "interview", "legal_case", "legislation", "manuscript", "map", "motion_picture", "musical_score", "pamphlet",
        "paper-conference", "patent", "performance", "periodical", "personal_communication", "post", "post-weblog", "regulation", "report", "review",
        "review-book", "software", "song", "speech", "standard", "thesis", "treaty", "webpage"};
    return types.contains(type);
}
Value NormaliseCsl(Context& context, const Value& root) {
    const Value* list = &root;
    auto items = Value::Array();
    std::unordered_set<std::string> unknownNames;
    if (root.kind == Kind::object) {
        for (const std::string_view name : {"references", "items"})
            if (const auto* inner = Find(root, name); inner && inner->kind == Kind::array) {
                list = inner;
                context.tally.add("wrapper_members_dropped", root.object.size() - 1);
                break;
            }
        if (list == &root) { // one item
            context.entry();
            items.array.push_back(NormaliseItem(context, root, unknownNames));
            AssignIds(context, items);
            return items;
        }
    }
    if (list->kind != Kind::array) Fail("not_bibliography", "The data is not a list of bibliographic references.");
    for (const auto& one : list->array) {
        context.entry();
        context.node();
        items.array.push_back(NormaliseItem(context, one, unknownNames));
    }
    AssignIds(context, items);
    return items;
}
} // namespace arken::fmt::biblio::detail
