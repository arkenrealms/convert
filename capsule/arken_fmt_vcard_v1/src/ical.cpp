#include "fields.hpp"
#include <algorithm>

namespace arken::fmt::vcard {
namespace {
constexpr unsigned E = 1, T = 2, J = 4, All = 7;
enum Column : std::size_t {
    Uid, Summary, Start, End, Due, Duration, Location, Description, Status, Organizer, Attendee, Categories, Priority, ClassOf,
    Transparency, Url, Geo, RecurrenceRule, RecurrenceDates, ExceptionRule, ExceptionDates, RecurrenceId, Completed, PercentComplete,
    Comment, Contact, Resources, RelatedTo, Attachment, ImageUrl, Conference, Color, Sequence, Created, LastModified, Timestamp, ColumnCount
};
constexpr Def defs[ColumnCount] = {
    {"uid", false, false, {}, All}, {"summary", false, false, {}, All}, {"start", false, false, {"time_zone"}, All},
    {"end", false, false, {"time_zone"}, E}, {"due", false, false, {"time_zone"}, T}, {"duration", false, false, {}, E | T},
    {"location", false, false, {}, E | T}, {"description", true, false, {}, All}, {"status", false, false, {}, All},
    {"organizer", false, false, {"name"}, All}, {"attendee", true, false, {"name", "role", "status", "type", "rsvp"}, All},
    {"categories", true, true, {}, All}, {"priority", false, false, {}, E | T}, {"class", false, false, {}, All},
    {"transparency", false, false, {}, E}, {"url", false, false, {}, All}, {"geo", false, false, {}, E | T},
    {"recurrence_rule", true, false, {}, All}, {"recurrence_dates", true, false, {"time_zone"}, All}, {"exception_rule", true, false, {}, All},
    {"exception_dates", true, false, {"time_zone"}, All}, {"recurrence_id", false, false, {"time_zone", "range"}, All},
    {"completed", false, false, {}, T}, {"percent_complete", false, false, {}, T}, {"comment", true, false, {}, All},
    {"contact", true, false, {}, All}, {"resources", true, true, {}, E | T}, {"related_to", true, false, {"type"}, All},
    {"attachment", true, false, {"type"}, All}, {"image_url", true, false, {}, All}, {"conference", true, false, {}, E | T},
    {"color", false, false, {}, All}, {"sequence", false, false, {}, All}, {"created", false, false, {}, All},
    {"last_modified", false, false, {}, All}, {"timestamp", false, false, {}, All}};
constexpr Alias aliases[] = {
    {"title", "summary", "", ""}, {"subject", "summary", "", ""}, {"name", "summary", "", ""}, {"event", "summary", "", ""}, {"dtstart", "start", "", ""},
    {"start_date", "start", "", ""}, {"start_time", "start", "", ""}, {"starts", "start", "", ""}, {"begin", "start", "", ""}, {"date", "start", "", ""},
    {"dtend", "end", "", ""}, {"end_date", "end", "", ""}, {"end_time", "end", "", ""}, {"ends", "end", "", ""}, {"time_zone", "start", "time_zone", ""},
    {"timezone", "start", "time_zone", ""}, {"tzid", "start", "time_zone", ""}, {"due_date", "due", "", ""}, {"place", "location", "", ""},
    {"notes", "description", "", ""}, {"note", "description", "", ""}, {"rrule", "recurrence_rule", "", ""}, {"rdate", "recurrence_dates", "", ""},
    {"exdate", "exception_dates", "", ""}, {"exrule", "exception_rule", "", ""}, {"tags", "categories", "", ""}, {"dtstamp", "timestamp", "", ""},
    {"percent", "percent_complete", "", ""}, {"transp", "transparency", "", ""}, {"organiser", "organizer", "", ""}};

std::string_view ComponentName(std::string_view property) {
    return property == "VEVENT" ? "event" : property == "VTODO" ? "todo" : property == "VJOURNAL" ? "journal" : "";
}
// The property values that hold a period: "start/end" or "start/duration".
std::optional<std::string> PeriodText(std::string_view text, bool basic) {
    const auto slash = text.find('/');
    if (slash == std::string_view::npos) return std::nullopt;
    const auto start = ParseStamp(text.substr(0, slash));
    if (!start || !start->time || start->zone == Stamp::Zone::offset) return std::nullopt;
    const auto rest = Trim(text.substr(slash + 1));
    const auto first = (basic ? Basic(*start) : Rfc3339(*start)) + "/";
    if (ValidDuration(rest)) return first + std::string(rest);
    const auto end = ParseStamp(rest);
    if (!end || !end->time || end->zone != start->zone) return std::nullopt;
    return first + (basic ? Basic(*end) : Rfc3339(*end));
}

class EntryReader {
public:
    EntryReader(ReadContext& context, Value& rows, Budget& budget) : context_(context), rows_(rows), budget_(budget), row_(ColumnCount) {}
    void entry(std::string_view component, const std::vector<Line>& lines) {
        row_.clear();
        categories_.clear();
        resources_.clear();
        for (const auto& line : lines) property(line);
        list(Categories, categories_);
        list(Resources, resources_);
        const auto leading = Value::Text(std::string(component));
        AppendRow(rows_, defs, row_, &leading, "component", context_.options.arrays, budget_, context_.counts);
    }

private:
    Item& add(std::size_t column) { return row_.items[column].emplace_back(); }
    void list(std::size_t column, const std::vector<std::string>& values) {
        if (values.empty()) return;
        std::string joined;
        for (const auto& value : values) {
            if (context_.options.arrays) { add(column).text("", value); continue; }
            if (value.find(',') != std::string::npos) context_.counts.add("list_values_containing_commas");
            joined += (joined.empty() ? "" : ", ") + value;
        }
        add(column).text("", std::move(joined));
    }
    void parameters(const Line& line, std::initializer_list<std::string_view> handled) {
        for (const auto& parameter : line.parameters) {
            const auto& name = parameter.name;
            if (name == "ENCODING" || name == "CHARSET" || name == "VALUE" || std::find(handled.begin(), handled.end(), name) != handled.end()) continue;
            context_.counts.add("parameters_dropped");
            context_.counts.name("dropped_parameter", name);
        }
    }
    std::string parameter(const Line& line, std::string_view name) {
        const auto* found = line.find(name);
        std::string out;
        if (found)
            for (const auto& value : found->values) out += (out.empty() ? "" : ",") + ParameterText(value, context_);
        return std::string(Trim(out));
    }
    void text(std::size_t column, const Line& line) {
        parameters(line, {});
        add(column).text("", Unescape(DecodedValue(line, context_)));
    }
    void uri(std::size_t column, const Line& line) {
        parameters(line, {});
        add(column).text("", UnescapeUri(DecodedValue(line, context_)));
    }
    void invalidDate() {
        if (!context_.options.lenient) Fail("invalid_date_time", "A calendar entry contains an invalid date, date-time or period; set lenient to keep it as text.");
        context_.counts.add("dates_kept_as_text");
    }
    void stamp(std::size_t column, const Line& line, bool zoned) {
        if (zoned) parameters(line, {"TZID", "RANGE"});
        else parameters(line, {"TZID"});
        const auto value = std::string(Trim(DecodedValue(line, context_)));
        if (value.empty()) return;
        auto& item = add(column);
        const auto parsed = ParseStamp(value);
        if (!parsed || parsed->zone == Stamp::Zone::offset) {
            invalidDate();
            item.text("", value);
        } else item.set("", Value::Timestamp(Rfc3339(*parsed)));
        auto zone = parameter(line, "TZID");
        if (!zone.empty() && (!zoned || (parsed && (!parsed->time || parsed->zone == Stamp::Zone::utc)))) {
            context_.counts.add("meaningless_time_zones_dropped"); // on a date or a UTC time
            zone.clear();
        }
        if (parsed && parsed->time && parsed->zone == Stamp::Zone::none) context_.counts.add(zone.empty() ? "floating_times" : "local_times_with_time_zone");
        if (zoned) item.text("time_zone", std::move(zone));
        if (column == RecurrenceId) item.text("range", parameter(line, "RANGE"));
    }
    void dates(std::size_t column, const Line& line) {
        parameters(line, {"TZID"});
        const auto value = DecodedValue(line, context_);
        const auto zone = parameter(line, "TZID");
        std::string joined;
        for (std::size_t start = 0; start <= value.size();) {
            const auto end = std::min(value.find(',', start), value.size());
            const auto part = Trim(std::string_view(value).substr(start, end - start));
            start = end + 1;
            if (part.empty()) continue;
            std::string text(part);
            if (const auto stamp = ParseStamp(part); stamp && stamp->zone != Stamp::Zone::offset) text = Rfc3339(*stamp);
            else if (const auto period = PeriodText(part, false)) text = *period;
            else invalidDate();
            joined += (joined.empty() ? "" : ", ") + text;
        }
        if (joined.empty()) return;
        // Calendars write one line per date: lines with the same time zone share a column.
        auto& items = row_.items[column];
        const std::size_t first = items.size() > 16 ? items.size() - 16 : 0;
        for (std::size_t i = first; i < items.size(); ++i)
            if (items[i].str("time_zone") == zone) { items[i].cells[0].second.text += ", " + joined; return; }
        auto& item = add(column);
        item.text("", std::move(joined));
        item.text("time_zone", zone);
    }
    void address(std::size_t column, const Line& line) {
        auto value = UnescapeUri(DecodedValue(line, context_));
        if (StartsNoCase(value, "mailto:")) value = std::string(Trim(std::string_view(value).substr(7)));
        auto& item = add(column);
        if (!EqualsNoCase(value, "invalid:nomail")) item.text("", std::move(value));
        item.text("name", parameter(line, "CN"));
        if (column == Organizer) { parameters(line, {"CN"}); return; }
        parameters(line, {"CN", "ROLE", "PARTSTAT", "CUTYPE", "RSVP"});
        item.text("role", Lower(parameter(line, "ROLE")));
        item.text("status", Lower(parameter(line, "PARTSTAT")));
        item.text("type", Lower(parameter(line, "CUTYPE")));
        if (const auto rsvp = Upper(parameter(line, "RSVP")); rsvp == "TRUE" || rsvp == "FALSE") item.set("rsvp", Value::Boolean(rsvp == "TRUE"));
        else if (!rsvp.empty()) context_.counts.add("parameters_dropped");
    }
    void integer(std::size_t column, const Line& line) {
        parameters(line, {});
        const auto value = std::string(Trim(DecodedValue(line, context_)));
        const auto number = ParseInteger(value);
        if (number) add(column).set("", Value::Integer(*number));
        else if (!value.empty()) {
            context_.counts.add("numbers_kept_as_text");
            add(column).text("", value);
        }
    }
    void token(std::size_t column, const Line& line) {
        parameters(line, {});
        add(column).text("", Lower(Trim(Unescape(DecodedValue(line, context_)))));
    }
    void binary(const Line& line) {
        context_.counts.add("binary_properties_dropped");
        context_.counts.name("dropped_property", line.name);
    }
    void property(const Line& line) {
        const std::string_view n = line.name;
        if (!line.group.empty()) context_.counts.add("group_names_dropped");
        if (n == "UID") return text(Uid, line);
        if (n == "SUMMARY") return text(Summary, line);
        if (n == "DTSTART") return stamp(Start, line, true);
        if (n == "DTEND") return stamp(End, line, true);
        if (n == "DUE") return stamp(Due, line, true);
        if (n == "DURATION") {
            parameters(line, {});
            const auto value = std::string(Trim(DecodedValue(line, context_)));
            if (value.empty()) return;
            if (!ValidDuration(value)) {
                if (!context_.options.lenient) Fail("invalid_duration", "A calendar entry contains an invalid duration; set lenient to keep it as text.");
                context_.counts.add("malformed_values_kept");
            }
            add(Duration).text("", value);
            return;
        }
        if (n == "LOCATION") return text(Location, line);
        if (n == "DESCRIPTION") return text(Description, line);
        if (n == "STATUS") return token(Status, line);
        if (n == "ORGANIZER") return address(Organizer, line);
        if (n == "ATTENDEE") return address(Attendee, line);
        if (n == "CATEGORIES" || n == "RESOURCES") {
            parameters(line, {});
            auto& into = n == "CATEGORIES" ? categories_ : resources_;
            const auto value = DecodedValue(line, context_);
            for (const auto part : SplitEscaped(value, ',')) {
                auto entry = std::string(Trim(Unescape(part)));
                if (entry.empty()) continue;
                if (into.size() == maximumPropertiesPerEntry) Fail("value_limit", "A calendar entry has more list values than this conversion admits.");
                into.push_back(std::move(entry));
            }
            return;
        }
        if (n == "PRIORITY") return integer(Priority, line);
        if (n == "CLASS") return token(ClassOf, line);
        if (n == "TRANSP") return token(Transparency, line);
        if (n == "URL") return uri(Url, line);
        if (n == "GEO") {
            parameters(line, {});
            const auto value = UnescapeUri(DecodedValue(line, context_));
            const auto pair = GeoPair(value, ',');
            if (!pair && !value.empty()) context_.counts.add("geo_kept_as_text");
            add(Geo).text("", pair ? *pair : value);
            return;
        }
        if (n == "RRULE" || n == "EXRULE") {
            context_.counts.add("recurrence_rules_not_expanded");
            parameters(line, {});
            add(n == "RRULE" ? RecurrenceRule : ExceptionRule).text("", UnescapeUri(DecodedValue(line, context_)));
            return;
        }
        if (n == "RDATE") return dates(RecurrenceDates, line);
        if (n == "EXDATE") return dates(ExceptionDates, line);
        if (n == "RECURRENCE-ID") return stamp(RecurrenceId, line, true);
        if (n == "COMPLETED") return stamp(Completed, line, false);
        if (n == "PERCENT-COMPLETE") return integer(PercentComplete, line);
        if (n == "COMMENT") return text(Comment, line);
        if (n == "CONTACT") return text(Contact, line);
        if (n == "RELATED-TO") {
            parameters(line, {"RELTYPE"});
            auto& item = add(RelatedTo);
            item.text("", Unescape(DecodedValue(line, context_)));
            if (item.get("")) item.text("type", Lower(parameter(line, "RELTYPE")));
            return;
        }
        if (n == "ATTACH" || n == "IMAGE") {
            const auto* kind = line.find("VALUE");
            if (IsBase64(line) || (kind && !kind->values.empty() && EqualsNoCase(kind->values[0], "BINARY"))) return binary(line);
            auto value = UnescapeUri(DecodedValue(line, context_));
            if (StartsNoCase(value, "data:")) return binary(line);
            if (n == "IMAGE") {
                parameters(line, {});
                add(ImageUrl).text("", std::move(value));
                return;
            }
            parameters(line, {"FMTTYPE"});
            auto& item = add(Attachment);
            item.text("", std::move(value));
            if (item.get("")) item.text("type", parameter(line, "FMTTYPE"));
            return;
        }
        if (n == "CONFERENCE") return uri(Conference, line);
        if (n == "COLOR") return text(Color, line);
        if (n == "SEQUENCE") return integer(Sequence, line);
        if (n == "CREATED") return stamp(Created, line, false);
        if (n == "LAST-MODIFIED") return stamp(LastModified, line, false);
        if (n == "DTSTAMP") return stamp(Timestamp, line, false);
        if (IsBase64(line)) return binary(line);
        if (context_.options.keepOther && n.starts_with("X-") && n.find('_') == std::string_view::npos) {
            parameters(line, {});
            auto value = Unescape(DecodedValue(line, context_));
            if (!value.empty()) row_.other[line.name].push_back(std::move(value));
            return;
        }
        context_.counts.dropped(line.name);
    }
    ReadContext& context_;
    Value& rows_;
    Budget& budget_;
    Row row_;
    std::vector<std::string> categories_, resources_;
};

// ---- writing ------------------------------------------------------------------------
bool Token(std::string_view s) {
    return !s.empty() && s.size() <= 128 && std::all_of(s.begin(), s.end(), [](char c) {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'; });
}
bool ValidRule(std::string_view rule) {
    bool frequency = false;
    for (std::size_t start = 0; start <= rule.size();) {
        const auto end = std::min(rule.find(';', start), rule.size());
        const auto part = rule.substr(start, end - start);
        const auto equals = part.find('=');
        if (equals == std::string_view::npos || equals == 0 || equals + 1 == part.size() || !Token(part.substr(0, equals))) return false;
        if (EqualsNoCase(part.substr(0, equals), "FREQ")) {
            const auto value = part.substr(equals + 1);
            for (const std::string_view name : {"SECONDLY", "MINUTELY", "HOURLY", "DAILY", "WEEKLY", "MONTHLY", "YEARLY"})
                frequency = frequency || EqualsNoCase(value, name);
        }
        for (const char c : part.substr(equals + 1))
            if (!Token(std::string_view(&c, 1)) && c != ',' && c != '+') return false;
        start = end + 1;
    }
    return frequency;
}
bool UtcName(std::string_view zone) {
    for (const std::string_view name : {"UTC", "Etc/UTC", "Z", "GMT", "Etc/GMT", "Universal", "Zulu"})
        if (EqualsNoCase(zone, name)) return true;
    return false;
}

class EntryWriter {
public:
    EntryWriter(LineWriter& out, const CalendarWriteOptions& options, Counts& counts) : out_(out), counts_(counts) {
        if (options.stamp.empty()) return;
        auto stamp = ParseStamp(options.stamp);
        if (!stamp || !stamp->time || stamp->zone == Stamp::Zone::none || !ToUtc(*stamp))
            Fail("invalid_options", "The dtstamp option must be a date-time with a time zone, for example 2026-01-31T12:00:00Z.");
        stamp_ = Basic(*stamp);
    }
    void entry(const WriteRow& row) {
        row_ = &row;
        const auto kind = Lower(Trim(row.leading));
        const char* component = nullptr;
        if (kind.empty() || kind == "event" || kind == "vevent") { component = "VEVENT"; mask_ = E; }
        else if (kind == "todo" || kind == "vtodo" || kind == "task") { component = "VTODO"; mask_ = T; }
        else if (kind == "journal" || kind == "vjournal") { component = "VJOURNAL"; mask_ = J; }
        else Fail("unknown_component", "A row's component column must be event, todo or journal.");
        for (std::size_t d = 0; d < ColumnCount; ++d)
            if (!row.items[d].empty() && !(defs[d].components & mask_)) {
                counts_.add("fields_not_applicable_to_component", row.items[d].size());
                counts_.name("ignored_field", defs[d].base);
            }
        const auto start = when(Start), end = when(End), due = when(Due), recurrence = when(RecurrenceId);
        if (mask_ == E && !start) Fail("missing_start", "A calendar event has no start column.");
        out_.line("BEGIN", component);
        out_.line("UID", uid(row, component));
        out_.line("DTSTAMP", timestamp(start, due));
        if (start) dateLine("DTSTART", *start);
        const auto duration = text(Duration);
        const auto& finish = mask_ == E ? end : due;
        if (finish) {
            if (start && finish->stamp.time != start->stamp.time)
                Fail("mixed_date_types", "An entry mixes a date and a date-time in its start and its end or due columns.");
            if (start && finish->zone == start->zone && finish->stamp.zone == start->stamp.zone && finish->stamp.key() < start->stamp.key())
                counts_.add("entries_ending_before_their_start");
            dateLine(mask_ == E ? "DTEND" : "DUE", *finish);
            if (!duration.empty()) counts_.add("durations_dropped_for_an_explicit_end");
        } else if (!duration.empty()) {
            const auto value = Upper(Trim(duration));
            if (!start || !ValidDuration(value) || value[0] == '-') invalid("duration");
            else out_.line("DURATION", value);
        }
        if (recurrence) {
            std::vector<std::string> range;
            if (Upper(items(RecurrenceId)[0].str("range")) == "THISANDFUTURE") range.push_back("THISANDFUTURE");
            else if (!items(RecurrenceId)[0].str("range").empty()) invalid("recurrence_id");
            dateLine("RECURRENCE-ID", *recurrence, range);
        }
        rules(RecurrenceRule, "RRULE");
        rules(ExceptionRule, "EXRULE");
        dateLists(RecurrenceDates, "RDATE", true);
        dateLists(ExceptionDates, "EXDATE", false);
        plain(Summary, "SUMMARY");
        plain(Location, "LOCATION");
        if (mask_ == J) repeated(Description, "DESCRIPTION");
        else plain(Description, "DESCRIPTION");
        if (const auto status = Upper(Trim(text(Status))); !status.empty()) {
            const std::string_view allowed = mask_ == E ? " TENTATIVE CONFIRMED CANCELLED " : mask_ == T ? " NEEDS-ACTION COMPLETED IN-PROCESS CANCELLED " : " DRAFT FINAL CANCELLED ";
            const auto wanted = status == "CANCELED" ? std::string("CANCELLED") : status;
            if (Token(wanted) && allowed.find(" " + wanted + " ") != std::string_view::npos) out_.line("STATUS", wanted);
            else invalid("status");
        }
        address(Organizer, "ORGANIZER");
        address(Attendee, "ATTENDEE");
        list(Categories, "CATEGORIES");
        list(Resources, "RESOURCES");
        number(Priority, "PRIORITY", 0, 9);
        number(PercentComplete, "PERCENT-COMPLETE", 0, 100);
        number(Sequence, "SEQUENCE", 0, INT32_MAX);
        if (const auto value = Upper(Trim(text(ClassOf))); !value.empty()) {
            if (Token(value)) out_.line("CLASS", value);
            else invalid("class");
        }
        if (const auto value = Upper(Trim(text(Transparency))); !value.empty()) {
            if (value == "OPAQUE" || value == "TRANSPARENT") out_.line("TRANSP", value);
            else invalid("transparency");
        }
        if (const auto value = std::string(Trim(text(Url))); !value.empty()) out_.line("URL", value);
        if (const auto value = text(Geo); !value.empty()) {
            if (const auto pair = GeoPair(value, ';')) out_.line("GEO", *pair);
            else invalid("geo");
        }
        repeated(Comment, "COMMENT");
        repeated(Contact, "CONTACT");
        for (const auto& item : applicable(RelatedTo)) {
            if (item.str("").empty()) { invalid("related_to"); continue; }
            out_.begin("RELATED-TO");
            tokenParameter("RELTYPE", item.str("type"), "related_to");
            out_.end(Escape(item.str("")));
        }
        for (const auto& item : applicable(Attachment)) {
            const auto value = std::string(Trim(item.str("")));
            if (value.empty()) { invalid("attachment"); continue; }
            out_.begin("ATTACH");
            if (const auto type = item.str("type"); !type.empty()) out_.parameter("FMTTYPE", {type}, true, counts_);
            out_.end(value);
        }
        links(ImageUrl, "IMAGE");
        links(Conference, "CONFERENCE");
        plain(Color, "COLOR");
        utcLine(Completed, "COMPLETED");
        utcLine(Created, "CREATED");
        utcLine(LastModified, "LAST-MODIFIED");
        for (const auto& [name, value] : row.other) out_.line(name, Escape(value));
        out_.line("END", component);
    }

private:
    struct When { Stamp stamp; std::string zone; };
    const std::vector<WriteItem>& items(Column column) const { return row_->items[column]; }
    const std::vector<WriteItem>& applicable(Column column) const {
        static const std::vector<WriteItem> none;
        return defs[column].components & mask_ ? items(column) : none;
    }
    std::string text(Column column) {
        const auto& list = applicable(column);
        if (list.size() > 1) counts_.add("repeated_values_dropped", list.size() - 1);
        return list.empty() ? std::string{} : list[0].str("");
    }
    void invalid(std::string_view field) {
        counts_.add("invalid_values_dropped");
        counts_.name("invalid_value_field", field);
    }
    // An offset has no iCalendar form: such times are written in UTC. A zone named UTC too.
    void settle(Stamp& stamp, std::string& zone) {
        if (!stamp.fraction.empty()) {
            counts_.add("fractional_seconds_dropped");
            stamp.fraction.clear();
        }
        if (!stamp.time) {
            if (!zone.empty()) counts_.add("meaningless_time_zones_dropped");
            zone.clear();
            return;
        }
        if (stamp.zone == Stamp::Zone::offset) {
            if (!ToUtc(stamp)) Fail("invalid_date_time", "A date-time is outside the years a calendar file can hold.");
            counts_.add("offsets_converted_to_utc");
        }
        if (stamp.zone == Stamp::Zone::none && UtcName(zone)) {
            stamp.zone = Stamp::Zone::utc;
            zone.clear();
        }
        if (stamp.zone == Stamp::Zone::utc && !zone.empty()) {
            counts_.add("meaningless_time_zones_dropped");
            zone.clear();
        }
    }
    std::optional<When> when(Column column) {
        const auto value = text(column);
        if (Trim(value).empty()) return std::nullopt;
        const auto stamp = ParseStamp(value);
        if (!stamp) Fail("invalid_date_time", "A date column holds a value that is not an ISO 8601 date or date-time, for example 2026-01-31 or 2026-01-31T12:00:00Z.");
        When out{*stamp, std::string(Trim(items(column)[0].str("time_zone")))};
        if (out.zone.empty() && column != Start && !applicable(Start).empty() && stamp->time && stamp->zone == Stamp::Zone::none) {
            // An end without its own zone is in the zone of the start.
            const auto& start = applicable(Start)[0];
            const auto begin = ParseStamp(start.str(""));
            if (begin && begin->time && begin->zone == Stamp::Zone::none && !start.str("time_zone").empty()) {
                out.zone = Trim(start.str("time_zone"));
                counts_.add("times_placed_in_the_zone_of_the_start");
            }
        }
        settle(out.stamp, out.zone);
        return out;
    }
    void zoneParameter(const std::string& zone) {
        out_.parameter("TZID", {zone}, true, counts_);
        counts_.add("times_naming_a_zone_without_a_definition");
    }
    void dateLine(std::string_view name, const When& at, const std::vector<std::string>& range = {}) {
        out_.begin(name);
        if (!range.empty()) out_.parameter("RANGE", range, true, counts_);
        if (!at.stamp.time) out_.parameter("VALUE", {"DATE"}, true, counts_);
        if (!at.zone.empty()) zoneParameter(at.zone);
        out_.end(Basic(at.stamp));
    }
    std::string uid(const WriteRow& row, std::string_view component) {
        if (const auto value = std::string(Trim(text(Uid))); !value.empty()) return Escape(value);
        // A hash of every value of the row, lengths included, plus an ordinal for identical rows.
        std::string content(component);
        const auto put = [&](std::string_view part) { content += "|" + std::to_string(part.size()) + ":" + std::string(part); };
        for (std::size_t d = 0; d < ColumnCount; ++d)
            for (const auto& item : row.items[d]) {
                put(defs[d].base);
                for (const auto& [sub, value] : item.cells) { put(sub); put(value); }
                for (const auto& value : item.list) put(value);
            }
        for (const auto& [name, value] : row.other) { put(name); put(value); }
        const auto first = ContentUuid(content);
        const auto seen = ++generated_[first];
        counts_.add("uids_generated");
        return seen == 1 ? first : ContentUuid(content + "#" + std::to_string(seen));
    }
    std::string timestamp(const std::optional<When>& start, const std::optional<When>& due) {
        if (const auto value = text(Timestamp); !Trim(value).empty()) {
            if (const auto out = utc(value, "timestamp")) return *out;
        }
        if (!stamp_.empty()) return stamp_;
        counts_.add("timestamps_derived");
        for (const auto* source : {&start, &due})
            if (*source) {
                auto stamp = (*source)->stamp;
                stamp.time = true;
                stamp.zone = Stamp::Zone::utc;
                return Basic(stamp);
            }
        for (const auto column : {LastModified, Created, Completed})
            if (const auto value = text(column); !value.empty())
                if (auto stamp = ParseStamp(value); stamp && ToUtc(*stamp)) {
                    stamp->time = true;
                    return Basic(*stamp);
                }
        return "19700101T000000Z";
    }
    std::optional<std::string> utc(const std::string& value, std::string_view field) {
        auto stamp = ParseStamp(value);
        if (!stamp) { invalid(field); return std::nullopt; }
        if (!stamp->time || stamp->zone == Stamp::Zone::none) counts_.add("local_times_taken_as_utc");
        if (!stamp->fraction.empty()) counts_.add("fractional_seconds_dropped");
        if (!ToUtc(*stamp)) { invalid(field); return std::nullopt; }
        stamp->time = true;
        return Basic(*stamp);
    }
    void utcLine(Column column, std::string_view name) {
        const auto value = text(column);
        if (Trim(value).empty()) return;
        if (const auto out = utc(value, defs[column].base)) out_.line(name, *out);
    }
    void rules(Column column, std::string_view name) {
        for (const auto& item : applicable(column)) {
            auto rule = Upper(Trim(item.str("")));
            if (rule.starts_with("RRULE:")) rule.erase(0, 6);
            std::erase(rule, ' ');
            while (!rule.empty() && rule.back() == ';') rule.pop_back();
            if (!ValidRule(rule)) Fail("invalid_recurrence_rule", "A recurrence rule is not an iCalendar rule such as FREQ=WEEKLY;COUNT=4.");
            out_.line(name, rule);
        }
    }
    void dateLists(Column column, std::string_view name, bool periods) {
        for (const auto& item : applicable(column)) {
            const auto zone = std::string(Trim(item.str("time_zone")));
            std::string joined, joinedZone;
            int joinedKind = -1;
            const auto flush = [&] {
                if (joined.empty()) return;
                out_.begin(name);
                if (joinedKind == 0) out_.parameter("VALUE", {"DATE"}, true, counts_);
                if (joinedKind == 3 || joinedKind == 4) out_.parameter("VALUE", {"PERIOD"}, true, counts_);
                if (!joinedZone.empty()) zoneParameter(joinedZone);
                out_.end(joined);
                joined.clear();
            };
            for (const auto& value : ListItems(item)) {
                std::string text, ownZone = zone;
                int kind = 0;
                if (auto stamp = ParseStamp(value)) {
                    if (!stamp->time) ownZone.clear();
                    settle(*stamp, ownZone);
                    kind = !stamp->time ? 0 : stamp->zone == Stamp::Zone::utc ? 1 : 2;
                    text = Basic(*stamp);
                } else if (const auto period = periods ? PeriodText(value, true) : std::nullopt) {
                    kind = period->find("Z/") != std::string::npos ? 3 : 4;
                    if (kind == 3) ownZone.clear();
                    text = *period;
                } else Fail("invalid_date_time", "A list of recurrence or exception dates holds a value that is not an ISO 8601 date or date-time.");
                if (kind != joinedKind || ownZone != joinedZone) flush();
                joinedKind = kind;
                joinedZone = ownZone;
                joined += (joined.empty() ? "" : ",") + text;
            }
            flush();
        }
    }
    void plain(Column column, std::string_view name) {
        if (const auto value = text(column); !value.empty()) out_.line(name, Escape(value));
    }
    void repeated(Column column, std::string_view name) {
        for (const auto& item : applicable(column)) out_.line(name, Escape(item.str("")));
    }
    void links(Column column, std::string_view name) {
        for (const auto& item : applicable(column)) {
            out_.begin(name);
            out_.parameter("VALUE", {"URI"}, true, counts_);
            out_.end(Trim(item.str("")));
        }
    }
    void list(Column column, std::string_view name) {
        std::string joined;
        for (const auto& item : applicable(column))
            for (const auto& value : ListItems(item)) joined += (joined.empty() ? "" : ",") + Escape(value);
        if (!joined.empty()) out_.line(name, joined);
    }
    void number(Column column, std::string_view name, std::int64_t low, std::int64_t high) {
        const auto value = text(column);
        if (Trim(value).empty()) return;
        const auto parsed = ParseInteger(value);
        if (!parsed || *parsed < low || *parsed > high) invalid(defs[column].base);
        else out_.line(name, std::to_string(*parsed));
    }
    void tokenParameter(std::string_view name, const std::string& value, std::string_view field) {
        if (value.empty()) return;
        const auto upper = Upper(Trim(value));
        if (Token(upper)) out_.parameter(name, {upper}, true, counts_);
        else invalid(field);
    }
    void address(Column column, std::string_view name) {
        const auto& list = applicable(column);
        for (std::size_t i = 0; i < list.size(); ++i) {
            if (i && column == Organizer) { counts_.add("repeated_values_dropped"); continue; }
            const auto& item = list[i];
            auto value = std::string(Trim(item.str("")));
            auto common = item.str("name");
            if (value.find('@') != std::string::npos && !LooksLikeUri(value)) value = "mailto:" + value;
            else if (!LooksLikeUri(value)) {
                if (common.empty()) common = value;
                else if (!value.empty()) counts_.add("invalid_values_dropped");
                value = "invalid:nomail";
                counts_.add("calendar_addresses_missing");
            }
            out_.begin(name);
            if (!common.empty()) out_.parameter("CN", {common}, true, counts_);
            tokenParameter("CUTYPE", item.str("type"), "attendee");
            tokenParameter("ROLE", item.str("role"), "attendee");
            tokenParameter("PARTSTAT", item.str("status"), "attendee");
            if (const auto rsvp = Upper(Trim(item.str("rsvp"))); !rsvp.empty()) {
                if (rsvp == "TRUE" || rsvp == "FALSE") out_.parameter("RSVP", {rsvp}, true, counts_);
                else invalid("attendee");
            }
            out_.end(value);
        }
    }
    LineWriter& out_;
    Counts& counts_;
    std::string stamp_;
    std::map<std::string, std::uint64_t> generated_;
    const WriteRow* row_ = nullptr;
    unsigned mask_ = E;
};
}

ReadResult ReadCalendar(registry::Bytes source, const ReadOptions& options, const registry::Limits& limits) noexcept {
    ReadResult result;
    try {
        ReadContext context;
        context.options = options;
        context.caret = true;
        LineReader reader(source, context, limits);
        Budget budget(limits);
        auto rows = Value::Array();
        EntryReader entries(context, rows, budget);
        std::vector<Line> lines;
        std::vector<std::string> stack;
        std::string logical;
        std::map<std::string, std::uint64_t, std::less<>> found;
        Line line;
        std::uint64_t calendars = 0;
        bool versioned = false, implied = false;
        while (reader.next(logical)) {
            if (!ParseLine(logical, line)) {
                if (!calendars) Fail("wrong_format", "The file is not an iCalendar file.");
                if (!options.lenient) Fail("malformed_line", "The calendar contains a line that is not a property; set lenient to skip such lines.");
                context.counts.add("malformed_lines_skipped");
                continue;
            }
            if (line.name == "BEGIN") {
                const auto name = Upper(Trim(line.value));
                if (stack.empty() && options.lenient && (!ComponentName(name).empty() || name == "VTIMEZONE")) {
                    // A bare component, as calendar servers store them: supply the calendar around it.
                    stack.emplace_back("VCALENDAR");
                    implied = true;
                    ++calendars;
                    context.counts.add("components_outside_a_calendar");
                }
                if (stack.empty()) {
                    if (name != "VCALENDAR") Fail(calendars ? "unexpected_content" : "wrong_format", "The file is not an iCalendar file: a component stands outside VCALENDAR.");
                    ++calendars;
                    versioned = false;
                } else if (stack.size() == 1) {
                    if (!ComponentName(name).empty()) lines.clear();
                    else if (name == "VTIMEZONE") context.counts.add("time_zone_definitions_not_evaluated");
                    else {
                        context.counts.add("components_dropped");
                        context.counts.name("dropped_component", name);
                    }
                } else if (stack.size() == 2 && !ComponentName(stack[1]).empty()) {
                    if (name == "VALARM") context.counts.add("alarms_dropped");
                    else {
                        context.counts.add("components_dropped");
                        context.counts.name("dropped_component", name);
                    }
                }
                if (stack.size() == maximumNesting) Fail("nesting_limit", "Calendar components are nested more deeply than this conversion admits.");
                stack.push_back(name);
                continue;
            }
            if (stack.empty()) {
                if (!calendars) Fail("wrong_format", "The file is not an iCalendar file.");
                if (!options.lenient) Fail("unexpected_content", "The file contains content outside its calendars; set lenient to skip it.");
                context.counts.add("malformed_lines_skipped");
                continue;
            }
            if (line.name == "END") {
                if (Upper(Trim(line.value)) != stack.back()) Fail("mismatched_component", "A calendar component is closed by the wrong END line.");
                if (stack.size() == 2)
                    if (const auto component = ComponentName(stack[1]); !component.empty()) {
                        entries.entry(component, lines);
                        ++found[std::string(component)];
                    }
                if (stack.size() == 1 && !versioned) context.counts.add("calendars_without_a_version");
                stack.pop_back();
                if (implied && stack.size() == 1) {
                    stack.clear();
                    implied = false;
                }
                continue;
            }
            if (stack.size() == 1) {
                if (line.name == "VERSION") {
                    versioned = true;
                    const auto version = Trim(line.value);
                    if (version == "1.0") Fail("unsupported_version", "vCalendar 1.0 is not supported; only iCalendar 2.0 is.");
                    if (version != "2.0" && !version.ends_with(";2.0")) Fail("unsupported_version", "Only iCalendar version 2.0 is supported.");
                } else if (line.name == "CALSCALE" && !EqualsNoCase(Trim(line.value), "GREGORIAN"))
                    Fail("unsupported_calendar_scale", "Only the Gregorian calendar scale is supported.");
                else if (line.name != "CALSCALE") {
                    context.counts.add("calendar_properties_dropped");
                    context.counts.name("dropped_calendar_property", line.name);
                }
            } else if (stack.size() == 2 && !ComponentName(stack[1]).empty()) {
                if (lines.size() == maximumPropertiesPerEntry) Fail("item_limit", "A calendar entry has more properties than this conversion admits.");
                lines.push_back(std::move(line));
                line = Line{};
            }
        }
        if (!stack.empty()) Fail("truncated", "The calendar ends before the end of a component.");
        if (!calendars) Fail("wrong_format", "The file is not an iCalendar file.");
        if (rows.array.empty()) Fail("no_entries", "The calendar contains no events, to-dos or journal entries.");
        for (const auto component : {"event", "todo", "journal"}) result.report.emplace_back(std::string(component) + "s", std::to_string(found[component]));
        if (calendars > 1) result.report.emplace_back("calendars_merged", std::to_string(calendars));
        context.counts.append(result.report);
        result.rows = std::move(rows);
    } catch (const Stop& stop) { result.failure = stop.failure; }
    catch (...) { result.failure = registry::Failure{"allocation_failed", "The conversion ran out of memory."}; }
    if (result.failure) result.report.clear();
    return result;
}
WriteResult WriteCalendar(const Value& model, const CalendarWriteOptions& options, const registry::Limits& limits) noexcept {
    WriteResult result;
    try {
        Counts counts;
        RowReader reader(defs, aliases, "component", limits, counts);
        LineWriter out(limits.maximumOutputBytes);
        EntryWriter entries(out, options, counts);
        out.line("BEGIN", "VCALENDAR");
        out.line("VERSION", "2.0");
        out.line("PRODID", "-//Arken//Convert//EN");
        out.line("CALSCALE", "GREGORIAN");
        if (!options.calendarName.empty()) {
            out.line("NAME", Escape(options.calendarName));
            out.line("X-WR-CALNAME", Escape(options.calendarName));
        }
        WriteRow row;
        std::uint64_t written = 0;
        for (const auto& value : reader.rows(model)) {
            reader.read(value, row);
            if (row.empty) { counts.add("rows_without_calendar_fields"); continue; }
            entries.entry(row);
            ++written;
        }
        if (!written) Fail("no_calendar_fields", "No row has a column this format knows, such as summary or start.");
        out.line("END", "VCALENDAR");
        result.text = out.take();
        result.report.emplace_back("entries_written", std::to_string(written));
        counts.append(result.report);
    } catch (const Stop& stop) { result.failure = stop.failure; }
    catch (...) { result.failure = registry::Failure{"allocation_failed", "The conversion ran out of memory."}; }
    return result;
}
} // namespace arken::fmt::vcard
