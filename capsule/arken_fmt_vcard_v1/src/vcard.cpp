#include "fields.hpp"
#include <algorithm>

namespace arken::fmt::vcard {
namespace {
enum Column : std::size_t {
    Uid, KindOf, FullName, FamilyName, GivenName, AdditionalNames, NamePrefix, NameSuffix, SortName, PhoneticGiven, PhoneticMiddle,
    PhoneticFamily, Nickname, Organization, Title, Role, Phone, Email, Address, Url, Impp, Social, Birthday, Anniversary, Date,
    Gender, Language, Note, Categories, Related, Member, Geo, TimeZone, CalendarUrl, CalendarRequestUrl, FreeBusyUrl, SourceUrl,
    PhotoUrl, LogoUrl, SoundUrl, KeyUrl, Revision, ColumnCount
};
constexpr Def defs[ColumnCount] = {
    {"uid", false, false, {}}, {"kind", false, false, {}}, {"full_name", true, false, {}}, {"family_name", false, false, {}},
    {"given_name", false, false, {}}, {"additional_names", false, false, {}}, {"name_prefix", false, false, {}},
    {"name_suffix", false, false, {}}, {"sort_name", false, false, {}}, {"phonetic_given_name", false, false, {}},
    {"phonetic_middle_name", false, false, {}}, {"phonetic_family_name", false, false, {}}, {"nickname", true, true, {}},
    {"organization", true, false, {"unit"}}, {"title", true, false, {}}, {"role", true, false, {}},
    {"phone", true, false, {"type", "label"}}, {"email", true, false, {"type", "label"}},
    {"address", true, false, {"po_box", "extended", "street", "city", "region", "postal_code", "country", "type", "label", "formatted"}},
    {"url", true, false, {"type", "label"}}, {"impp", true, false, {"type", "label"}}, {"social_profile", true, false, {"type", "label"}},
    {"birthday", false, false, {}}, {"anniversary", false, false, {}}, {"date", true, false, {"label"}},
    {"gender", false, false, {"identity"}}, {"language", true, false, {"type"}}, {"note", true, false, {}}, {"categories", true, true, {}},
    {"related", true, false, {"type", "label"}}, {"member", true, false, {}}, {"geo", true, false, {}}, {"time_zone", false, false, {}},
    {"calendar_url", true, false, {}}, {"calendar_request_url", true, false, {}}, {"free_busy_url", true, false, {}},
    {"source_url", true, false, {}}, {"photo_url", true, false, {}}, {"logo_url", true, false, {}}, {"sound_url", true, false, {}},
    {"key_url", true, false, {}}, {"revision", false, false, {}}};
constexpr Alias aliases[] = {
    {"name", "full_name", "", ""}, {"fullname", "full_name", "", ""}, {"display_name", "full_name", "", ""}, {"formatted_name", "full_name", "", ""},
    {"fn", "full_name", "", ""}, {"first_name", "given_name", "", ""}, {"firstname", "given_name", "", ""}, {"last_name", "family_name", "", ""},
    {"lastname", "family_name", "", ""}, {"surname", "family_name", "", ""}, {"middle_name", "additional_names", "", ""},
    {"company", "organization", "", ""}, {"org", "organization", "", ""}, {"department", "organization", "unit", ""},
    {"job_title", "title", "", ""}, {"telephone", "phone", "", ""}, {"tel", "phone", "", ""}, {"phone_number", "phone", "", ""},
    {"mobile", "phone", "", "cell"}, {"mobile_phone", "phone", "", "cell"}, {"cell", "phone", "", "cell"}, {"cell_phone", "phone", "", "cell"},
    {"home_phone", "phone", "", "home"}, {"work_phone", "phone", "", "work"}, {"business_phone", "phone", "", "work"}, {"fax", "phone", "", "fax"},
    {"e_mail", "email", "", ""}, {"mail", "email", "", ""}, {"email_address", "email", "", ""}, {"home_email", "email", "", "home"},
    {"work_email", "email", "", "work"}, {"street", "address", "street", ""}, {"city", "address", "city", ""},
    {"state", "address", "region", ""}, {"region", "address", "region", ""}, {"zip", "address", "postal_code", ""},
    {"postal_code", "address", "postal_code", ""}, {"postcode", "address", "postal_code", ""}, {"country", "address", "country", ""},
    {"website", "url", "", ""}, {"web_site", "url", "", ""}, {"homepage", "url", "", ""}, {"bday", "birthday", "", ""},
    {"date_of_birth", "birthday", "", ""}, {"notes", "note", "", ""}, {"tags", "categories", "", ""}, {"rev", "revision", "", ""}};

struct Messenger { std::string_view property, scheme; };
constexpr Messenger messengers[] = {{"X-AIM", "aim:"}, {"X-ICQ", "icq:"}, {"X-MSN", "msnim:"}, {"X-YAHOO", "ymsgr:"}, {"X-JABBER", "xmpp:"},
    {"X-SKYPE", "skype:"}, {"X-SKYPE-USERNAME", "skype:"}, {"X-GOOGLE-TALK", "gtalk:"}, {"X-GTALK", "gtalk:"}, {"X-GADUGADU", "gg:"},
    {"X-GROUPWISE", "groupwise:"}, {"X-QQ", "mqq:"}, {"X-TWITTER", "twitter:"}};

// "_$!<HomePage>!$_" is how Apple stores its built-in labels.
std::string AppleLabel(std::string text) {
    if (text.size() > 8 && text.starts_with("_$!<") && text.ends_with(">!$_")) return text.substr(4, text.size() - 8);
    return text;
}

// Partial dates of RFC 6350 (ISO 8601:2000 truncated forms); the result is basic form.
std::optional<std::string> PartialDate(std::string_view text) {
    std::string digits, prefix;
    text = Trim(text);
    while (!text.empty() && text[0] == '-') { prefix.push_back('-'); text.remove_prefix(1); }
    if (prefix.size() > 3) return std::nullopt;
    if (prefix.empty()) { // YYYY, YYYY-MM
        if (text.size() != 4 && !(text.size() == 7 && text[4] == '-')) return std::nullopt;
        for (std::size_t i = 0; i < text.size(); ++i)
            if (i != 4 && (text[i] < '0' || text[i] > '9')) return std::nullopt;
        if (text.size() == 7 && (text.substr(5) < "01" || text.substr(5) > "12")) return std::nullopt;
        return std::string(text);
    }
    for (const char c : text) {
        if (c >= '0' && c <= '9') digits.push_back(c);
        else if (c != '-') return std::nullopt;
    }
    if (prefix.size() == 2 && digits.size() == 4) {
        if (!ParseStamp("2000" + digits)) return std::nullopt; // a leap year: --0229 is a date
        return "--" + digits;
    }
    if (digits.size() != 2) return std::nullopt;
    if (prefix.size() == 2 && digits >= "01" && digits <= "12") return "--" + digits;
    if (prefix.size() == 3 && digits >= "01" && digits <= "31") return "---" + digits;
    return std::nullopt;
}

class CardReader {
public:
    CardReader(ReadContext& context, Value& rows, Budget& budget) : context_(context), rows_(rows), budget_(budget), row_(ColumnCount) {}
    void card(std::vector<Line>& lines) {
        row_.clear();
        nicknames_.clear();
        categories_.clear();
        old_ = false;
        std::string version;
        std::map<std::string, std::string, std::less<>> labels;
        for (const auto& line : lines)
            if (line.name == "VERSION" && version.empty()) version = Trim(line.value);
        if (version.empty()) { context_.counts.add("missing_version_read_as_3_0"); version = "3.0"; }
        if (version != "2.1" && version != "3.0" && version != "4.0") Fail("unsupported_version", "Only vCard versions 2.1, 3.0 and 4.0 are supported.");
        old_ = version == "2.1";
        context_.assumeWindows = old_;
        context_.caret = version == "4.0";
        context_.counts.name("vcard_version", version);
        for (const auto& line : lines)
            if (line.name == "X-ABLABEL" && !line.group.empty()) labels[line.group] = AppleLabel(Unescape(DecodedValue(line, context_)));
        std::set<std::string, std::less<>> usedLabels;
        for (const auto& line : lines) {
            if (line.name == "VERSION" || (line.name == "X-ABLABEL" && !line.group.empty())) continue;
            const auto [column, item] = property(line);
            if (line.group.empty()) continue;
            const auto label = labels.find(line.group);
            const bool accepts = column < ColumnCount && std::find(defs[column].subs.begin(), defs[column].subs.end(), "label") != defs[column].subs.end();
            if (label != labels.end() && accepts && item) { item->text("label", label->second); usedLabels.insert(line.group); }
            else if (label == labels.end()) context_.counts.add("group_names_dropped");
        }
        for (const auto& [group, text] : labels)
            if (!usedLabels.contains(group)) context_.counts.dropped("X-ABLABEL");
        list(Nickname, nicknames_);
        list(Categories, categories_);
        attachLabels();
        AppendRow(rows_, defs, row_, nullptr, {}, context_.options.arrays, budget_, context_.counts);
    }

private:
    using Placed = std::pair<std::size_t, Item*>;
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
    std::vector<std::string> types(const Line& line) {
        std::vector<std::string> out;
        const auto put = [&](std::string type) {
            if (!type.empty() && std::find(out.begin(), out.end(), type) == out.end() && out.size() < maximumParameters) out.push_back(std::move(type));
        };
        for (const auto& parameter : line.parameters) {
            if (parameter.name == "TYPE")
                for (const auto& raw : parameter.values) {
                    const auto text = ParameterText(raw, context_);
                    for (std::size_t start = 0; start <= text.size();) {
                        const auto end = std::min(text.find(',', start), text.size());
                        put(Lower(Trim(std::string_view(text).substr(start, end - start))));
                        start = end + 1;
                    }
                }
            if (parameter.name == "PREF") {
                const auto rank = parameter.values.empty() ? std::nullopt : ParseInteger(parameter.values[0]);
                if (!rank || *rank < 1 || *rank > 100) context_.counts.add("parameters_dropped");
                else put(*rank == 1 ? "pref" : "pref=" + std::to_string(*rank));
            }
        }
        // The preference comes first, wherever the file put it.
        std::stable_partition(out.begin(), out.end(), [](const std::string& type) { return type.starts_with("pref"); });
        return out;
    }
    static std::string join(const std::vector<std::string>& types) {
        std::string out;
        for (const auto& type : types) out += (out.empty() ? "" : ",") + type;
        return out;
    }
    void parameters(const Line& line, bool typed, std::string_view alsoHandled = {}) {
        for (const auto& parameter : line.parameters) {
            const auto& name = parameter.name;
            if (name == "ENCODING" || name == "CHARSET" || name == "VALUE" || name == alsoHandled) continue;
            if (typed && (name == "TYPE" || name == "PREF")) continue;
            context_.counts.add("parameters_dropped");
            context_.counts.name("dropped_parameter", name);
        }
    }
    // Component text; vCard 3.0 and 4.0 components may themselves be comma lists.
    std::string component(std::string_view raw) const {
        if (old_) return std::string(Trim(Unescape(raw)));
        std::string out;
        for (const auto part : SplitEscaped(raw, ',')) {
            const auto text = std::string(Trim(Unescape(part)));
            if (!text.empty()) out += (out.empty() ? "" : ", ") + text;
        }
        return out;
    }
    Placed plain(std::size_t column, const Line& line) {
        parameters(line, false);
        auto& item = add(column);
        item.text("", Unescape(DecodedValue(line, context_)));
        return {column, &item};
    }
    Placed uri(std::size_t column, const Line& line, std::string_view prefix = {}) {
        const bool typed = defs[column].subs.size() != 0;
        parameters(line, typed);
        auto value = UnescapeUri(DecodedValue(line, context_));
        if (!prefix.empty() && StartsNoCase(value, prefix)) value.erase(0, prefix.size());
        auto& item = add(column);
        item.text("", std::move(value));
        if (typed) item.text("type", join(types(line)));
        return {column, &item};
    }
    Placed dropped(const Line& line) {
        context_.counts.dropped(line.name);
        return {ColumnCount, nullptr};
    }
    Placed binary(std::size_t column, const Line& line) {
        if (!IsBase64(line)) {
            auto value = UnescapeUri(DecodedValue(line, context_));
            if (LooksLikeUri(value) && !StartsNoCase(value, "data:")) {
                parameters(line, false);
                auto& item = add(column);
                item.text("", std::move(value));
                return {column, &item};
            }
            if (value.empty()) return {ColumnCount, nullptr};
        }
        context_.counts.add("binary_properties_dropped");
        context_.counts.name("dropped_property", line.name);
        return {ColumnCount, nullptr};
    }
    Placed date(std::size_t column, const Line& line) {
        parameters(line, false, "X-APPLE-OMIT-YEAR");
        const auto text = Unescape(DecodedValue(line, context_));
        const auto* omitted = line.find("X-APPLE-OMIT-YEAR");
        auto& item = add(column);
        if (Trim(text).empty()) return {column, &item};
        const auto stamp = ParseStamp(text);
        if (stamp && omitted && !omitted->values.empty() && ParseInteger(omitted->values[0]) == stamp->year) {
            item.text("", "--" + Rfc3339(*stamp).substr(5, 5));
            return {column, &item};
        }
        if (stamp) item.set("", Value::Timestamp(Rfc3339(*stamp)));
        else {
            if (auto partial = PartialDate(text)) {
                if (partial->size() == 6 && partial->starts_with("--")) partial->insert(4, "-"); // --0203 reads as --02-03
                item.text("", std::move(*partial));
            } else item.text("", std::string(Trim(text)));
            context_.counts.add("dates_kept_as_text");
        }
        return {column, &item};
    }
    Placed name(const Line& line) {
        parameters(line, false, "SORT-AS");
        const auto text = DecodedValue(line, context_);
        const auto parts = SplitEscaped(text, ';');
        constexpr std::size_t columns[] = {FamilyName, GivenName, AdditionalNames, NamePrefix, NameSuffix};
        Item* first = nullptr;
        for (std::size_t i = 0; i < parts.size(); ++i) {
            if (i >= 5) {
                if (!Trim(parts[i]).empty()) context_.counts.add("extra_name_components_dropped");
                continue;
            }
            auto value = component(parts[i]);
            if (value.empty()) continue;
            if (i >= 2 && !old_)
                for (const auto part : SplitEscaped(parts[i], ','))
                    if (part.find("\\,") != std::string_view::npos) context_.counts.add("list_values_containing_commas");
            auto& item = add(columns[i]);
            item.text("", std::move(value));
            if (!first) first = &item;
        }
        if (const auto* sort = line.find("SORT-AS")) {
            std::string joined;
            for (const auto& value : sort->values) joined += (joined.empty() ? "" : ",") + ParameterText(value, context_);
            add(SortName).text("", std::move(joined));
        }
        return {FamilyName, first};
    }
    Placed organization(const Line& line) {
        parameters(line, false);
        const auto text = DecodedValue(line, context_);
        const auto parts = SplitEscaped(text, ';');
        auto& item = add(Organization);
        item.text("", std::string(Trim(Unescape(parts[0]))));
        std::string units;
        for (std::size_t i = 1; i < parts.size(); ++i) {
            const auto unit = std::string(Trim(Unescape(parts[i])));
            if (unit.empty()) continue;
            if (unit.find(';') != std::string::npos) context_.counts.add("list_values_containing_semicolons");
            units += (units.empty() ? "" : ";") + unit;
        }
        item.text("unit", std::move(units));
        return {Organization, &item};
    }
    Placed address(const Line& line) {
        parameters(line, true, "LABEL");
        const auto text = DecodedValue(line, context_);
        const auto parts = SplitEscaped(text, ';');
        auto& item = add(Address);
        for (std::size_t i = 0; i < parts.size(); ++i) {
            if (i < 7) item.text(defs[Address].subs.begin()[i], component(parts[i]));
            else if (!Trim(parts[i]).empty()) context_.counts.add("extra_address_components_dropped");
        }
        item.text("type", join(types(line)));
        if (const auto* label = line.find("LABEL"); label && !label->values.empty()) {
            std::string formatted; // an unquoted comma splits parameter values; it is text here
            for (const auto& value : label->values) formatted += (formatted.empty() ? "" : ",") + ParameterText(value, context_);
            item.text("formatted", Unescape(formatted));
        }
        return {Address, &item};
    }
    // vCard 2.1/3.0 LABEL properties belong to the address with the same types.
    void attachLabels() {
        auto& addresses = row_.items[Address];
        for (auto& label : labelLines_) {
            const auto end = addresses.size() < 256 ? addresses.end() : addresses.begin() + 256;
            auto at = std::find_if(addresses.begin(), end, [&](const Item& item) {
                return !item.get("formatted") && item.str("type") == label.str("type"); });
            if (at != end) at->text("formatted", std::string(label.str("formatted")));
            else addresses.push_back(std::move(label));
        }
        labelLines_.clear();
    }
    Placed typed(std::size_t column, const Line& line, bool drop, std::string_view prefix = {}) {
        parameters(line, true);
        auto& item = add(column);
        auto value = std::string(Trim(Unescape(DecodedValue(line, context_))));
        if (!prefix.empty() && StartsNoCase(value, prefix)) value.erase(0, prefix.size());
        if (value.empty()) return {column, &item};
        auto list = types(line);
        if (drop) std::erase(list, "internet"); // the default vCard 2.1/3.0 address type
        item.text("", std::move(value));
        item.text("type", join(list));
        return {column, &item};
    }
    Placed property(const Line& line) {
        const std::string_view n = line.name;
        if (n == "FN") return plain(FullName, line);
        if (n == "N") return name(line);
        if (n == "TEL") return typed(Phone, line, false, "tel:");
        if (n == "EMAIL") return typed(Email, line, true, "mailto:");
        if (n == "ADR") return address(line);
        if (n == "ORG") return organization(line);
        if (n == "TITLE") return plain(Title, line);
        if (n == "ROLE") return plain(Role, line);
        if (n == "URL" || n == "X-URL") return uri(Url, line);
        if (n == "NOTE") return plain(Note, line);
        if (n == "BDAY") return date(Birthday, line);
        if (n == "ANNIVERSARY" || n == "X-ANNIVERSARY" || n == "X-EVOLUTION-ANNIVERSARY" || n == "X-MS-ANNIVERSARY") return date(Anniversary, line);
        if (n == "X-ABDATE") return date(Date, line);
        if (n == "UID") return plain(Uid, line);
        if (n == "REV") return date(Revision, line);
        if (n == "PHOTO") return binary(PhotoUrl, line);
        if (n == "LOGO") return binary(LogoUrl, line);
        if (n == "SOUND") return binary(SoundUrl, line);
        if (n == "KEY") return binary(KeyUrl, line);
        if (n == "NICKNAME" || n == "X-NICKNAME" || n == "CATEGORIES") {
            parameters(line, false);
            auto& into = n == "CATEGORIES" ? categories_ : nicknames_;
            const auto text = DecodedValue(line, context_);
            for (const auto part : SplitEscaped(text, ',')) {
                auto value = std::string(Trim(Unescape(part)));
                if (value.empty()) continue;
                if (into.size() == maximumPropertiesPerEntry) Fail("value_limit", "A contact has more list values than this conversion admits.");
                into.push_back(std::move(value));
            }
            return {ColumnCount, nullptr};
        }
        if (n == "LABEL") {
            parameters(line, true);
            Item item;
            item.text("type", join(types(line)));
            item.text("formatted", Unescape(DecodedValue(line, context_)));
            if (item.get("formatted")) labelLines_.push_back(std::move(item));
            return {ColumnCount, nullptr};
        }
        if (n == "IMPP") return uri(Impp, line);
        for (const auto& messenger : messengers)
            if (n == messenger.property) {
                auto placed = typed(Impp, line, true, messenger.scheme);
                if (placed.second->get("")) {
                    placed.second->text("", std::string(messenger.scheme) + std::string(placed.second->str("")));
                    context_.counts.add("messaging_properties_mapped");
                }
                return placed;
            }
        if (n == "X-SOCIALPROFILE") return uri(Social, line);
        if (n == "RELATED") return typed(Related, line, false);
        if (n == "X-ABRELATEDNAMES") return typed(Related, line, false);
        if (n == "MEMBER" || n == "X-ADDRESSBOOKSERVER-MEMBER") return uri(Member, line);
        if (n == "KIND" || n == "X-ADDRESSBOOKSERVER-KIND") {
            parameters(line, false);
            auto& item = add(KindOf);
            item.text("", Lower(Trim(DecodedValue(line, context_))));
            return {KindOf, &item};
        }
        if (n == "X-ABSHOWAS") {
            if (!EqualsNoCase(Trim(line.value), "COMPANY")) return dropped(line);
            if (row_.items[KindOf].empty()) add(KindOf).text("", "org");
            return {ColumnCount, nullptr};
        }
        if (n == "GENDER" || n == "X-GENDER") {
            parameters(line, false);
            const auto text = DecodedValue(line, context_);
            const auto parts = SplitEscaped(text, ';');
            auto& item = add(Gender);
            item.text("", std::string(Trim(Unescape(parts[0]))));
            if (parts.size() > 1) item.text("identity", Unescape(parts[1]));
            return {Gender, &item};
        }
        if (n == "LANG") return typed(Language, line, false);
        if (n == "TZ") return plain(TimeZone, line);
        if (n == "GEO") {
            parameters(line, false);
            const auto text = UnescapeUri(DecodedValue(line, context_));
            auto& item = add(Geo);
            const auto pair = GeoPair(text, ',');
            if (!pair && !text.empty()) context_.counts.add("geo_kept_as_text");
            item.text("", pair ? *pair : text);
            return {Geo, &item};
        }
        if (n == "SORT-STRING") return plain(SortName, line);
        if (n == "X-PHONETIC-FIRST-NAME") return plain(PhoneticGiven, line);
        if (n == "X-PHONETIC-MIDDLE-NAME") return plain(PhoneticMiddle, line);
        if (n == "X-PHONETIC-LAST-NAME") return plain(PhoneticFamily, line);
        if (n == "CALURI") return uri(CalendarUrl, line);
        if (n == "CALADRURI") return uri(CalendarRequestUrl, line);
        if (n == "FBURL") return uri(FreeBusyUrl, line);
        if (n == "SOURCE") return uri(SourceUrl, line);
        if (IsBase64(line)) {
            context_.counts.add("binary_properties_dropped");
            context_.counts.name("dropped_property", line.name);
            return {ColumnCount, nullptr};
        }
        if (context_.options.keepOther && n.starts_with("X-") && n.find('_') == std::string_view::npos) {
            parameters(line, false);
            auto text = Unescape(DecodedValue(line, context_));
            if (!text.empty()) row_.other[line.name].push_back(std::move(text));
            return {ColumnCount, nullptr};
        }
        return dropped(line);
    }
    ReadContext& context_;
    Value& rows_;
    Budget& budget_;
    Row row_;
    std::vector<std::string> nicknames_, categories_;
    std::vector<Item> labelLines_;
    bool old_ = false;
};

// ---- writing ------------------------------------------------------------------------
std::vector<std::string> SplitTypes(const std::string& text) {
    std::vector<std::string> out;
    for (std::size_t start = 0; start <= text.size();) {
        const auto end = std::min(text.find_first_of(",;", start), text.size());
        auto type = Lower(Trim(std::string_view(text).substr(start, end - start)));
        if (!type.empty() && std::find(out.begin(), out.end(), type) == out.end()) out.push_back(std::move(type));
        if (out.size() > maximumParameters) Fail("parameter_limit", "A value has more types than this conversion admits.");
        start = end + 1;
    }
    return out;
}
class CardWriter {
public:
    CardWriter(LineWriter& out, bool version3, Counts& counts) : out_(out), v3_(version3), counts_(counts) {}
    void card(const WriteRow& row) {
        row_ = &row;
        group_ = 0;
        out_.line("BEGIN", "VCARD");
        out_.line("VERSION", v3_ ? "3.0" : "4.0");
        names();
        const auto list = [&](Column column, std::string_view name) {
            std::string joined;
            for (const auto& item : items(column))
                for (const auto& value : ListItems(item)) joined += (joined.empty() ? "" : ",") + Escape(value);
            if (!joined.empty()) out_.line(name, joined);
        };
        if (const auto* item = single(KindOf)) out_.line(v3_ ? "X-ADDRESSBOOKSERVER-KIND" : "KIND", Escape(Lower(item->str(""))));
        list(Nickname, "NICKNAME");
        for (const auto& item : items(Organization)) {
            auto value = Escape(item.str(""));
            const auto units = item.str("unit");
            for (std::size_t start = 0; start < units.size();) {
                const auto end = std::min(units.find(';', start), units.size());
                value += ";" + Escape(Trim(std::string_view(units).substr(start, end - start)));
                start = end + 1;
            }
            out_.line("ORG", value);
        }
        texts(Title, "TITLE");
        texts(Role, "ROLE");
        for (const auto& item : items(Phone)) valued(item, "TEL", Escape(item.str("")));
        for (const auto& item : items(Email)) valued(item, "EMAIL", Escape(item.str("")), v3_ ? "internet" : "");
        for (const auto& item : items(Address)) address(item);
        for (const auto& item : items(Url)) valued(item, "URL", uri(item));
        for (const auto& item : items(Impp)) {
            auto value = uri(item);
            if (!LooksLikeUri(value)) {
                std::string encoded = "im:";
                for (const char c : value) {
                    if (c == ' ') encoded += "%20";
                    else encoded.push_back(c);
                }
                value = std::move(encoded);
                counts_.add("im_scheme_assumed");
            }
            valued(item, "IMPP", value);
        }
        for (const auto& item : items(Social)) valued(item, "X-SOCIALPROFILE", uri(item));
        dates(Birthday, "BDAY");
        dates(Anniversary, v3_ ? "X-ANNIVERSARY" : "ANNIVERSARY");
        dates(Date, "X-ABDATE");
        if (const auto* item = single(Gender)) gender(*item);
        for (const auto& item : items(Language)) {
            if (v3_) counts_.add("fields_without_vcard_3_property");
            else valued(item, "LANG", Escape(item.str("")));
        }
        texts(Note, "NOTE");
        list(Categories, "CATEGORIES");
        for (const auto& item : items(Related)) {
            if (v3_) valued(item, "X-ABRELATEDNAMES", Escape(item.str("")));
            else if (LooksLikeUri(item.str(""))) valued(item, "RELATED", item.str(""));
            else valued(item, "RELATED", Escape(item.str("")), "", true);
        }
        for (const auto& item : items(Member)) out_.line(v3_ ? "X-ADDRESSBOOKSERVER-MEMBER" : "MEMBER", uri(item));
        for (const auto& item : items(Geo)) {
            const auto pair = GeoPair(item.str(""), v3_ ? ';' : ',');
            if (!pair) invalid("geo");
            else out_.line("GEO", (v3_ ? "" : "geo:") + *pair);
        }
        if (const auto* item = single(TimeZone)) out_.line("TZ", Escape(item->str("")));
        links(CalendarUrl, "CALURI", !v3_);
        links(CalendarRequestUrl, "CALADRURI", !v3_);
        links(FreeBusyUrl, "FBURL", !v3_);
        links(SourceUrl, "SOURCE", true);
        media(PhotoUrl, "PHOTO");
        media(LogoUrl, "LOGO");
        media(SoundUrl, "SOUND");
        media(KeyUrl, "KEY");
        phonetic(PhoneticGiven, "X-PHONETIC-FIRST-NAME");
        phonetic(PhoneticMiddle, "X-PHONETIC-MIDDLE-NAME");
        phonetic(PhoneticFamily, "X-PHONETIC-LAST-NAME");
        for (const auto& [name, value] : row.other) out_.line(name, Escape(value));
        if (const auto* item = single(Uid)) {
            const auto value = item->str("");
            if (v3_ || LooksLikeUri(value)) out_.line("UID", v3_ ? Escape(value) : value);
            else {
                out_.begin("UID");
                out_.parameter("VALUE", {"text"}, true, counts_);
                out_.end(Escape(value));
            }
        }
        if (const auto* item = single(Revision)) {
            auto stamp = ParseStamp(item->str(""));
            if (!stamp) invalid("revision");
            else {
                if (stamp->time && !ToUtc(*stamp)) invalid("revision");
                else if (v3_) out_.line("REV", Rfc3339(*stamp));
                else {
                    stamp->time = true; // vCard 4.0 REV is a timestamp
                    stamp->zone = Stamp::Zone::utc;
                    if (!stamp->fraction.empty()) counts_.add("fractional_seconds_dropped");
                    out_.line("REV", Basic(*stamp));
                }
            }
        }
        out_.line("END", "VCARD");
    }

private:
    const std::vector<WriteItem>& items(Column column) const { return row_->items[column]; }
    const WriteItem* single(Column column) {
        const auto& list = items(column);
        if (list.size() > 1) counts_.add("repeated_values_dropped", list.size() - 1);
        return list.empty() || list[0].str("").empty() ? nullptr : &list[0];
    }
    std::string text(Column column) {
        const auto* item = single(column);
        return item ? item->str("") : std::string{};
    }
    void invalid(std::string_view field) {
        counts_.add("invalid_values_dropped");
        counts_.name("invalid_value_field", field);
    }
    static std::string uri(const WriteItem& item) { return std::string(Trim(item.str(""))); }
    static std::string escapedList(const std::string& text) {
        WriteItem item;
        item.cells.emplace("", text);
        std::string out;
        for (const auto& value : ListItems(item)) out += (out.empty() ? "" : ",") + Escape(value);
        return out;
    }
    void names() {
        const auto family = text(FamilyName), given = text(GivenName), additional = text(AdditionalNames), prefix = text(NamePrefix),
                   suffix = text(NameSuffix), sort = text(SortName);
        bool named = false;
        for (const auto& item : items(FullName)) {
            if (v3_ && named) { counts_.add("repeated_values_dropped"); continue; }
            out_.line("FN", Escape(item.str("")));
            named = true;
        }
        if (!named) {
            std::string derived;
            for (const auto* part : {&prefix, &given, &additional, &family, &suffix})
                if (!part->empty()) derived += (derived.empty() ? "" : " ") + *part;
            for (const auto column : {Organization, Nickname, Email, Phone, Impp, Url}) {
                if (!derived.empty()) break;
                for (const auto& item : items(column)) {
                    derived = item.list.empty() ? item.str("") : item.list[0];
                    if (!derived.empty()) break;
                }
            }
            if (derived.empty()) derived = text(Uid);
            if (derived.empty()) Fail("missing_name", "A contact has no name, organization, e-mail address or phone number to use as its formatted name.");
            counts_.add("formatted_names_derived");
            out_.line("FN", Escape(derived));
        }
        const bool any = !family.empty() || !given.empty() || !additional.empty() || !prefix.empty() || !suffix.empty();
        if (any || v3_ || !sort.empty()) {
            out_.begin("N");
            if (!v3_ && !sort.empty()) {
                std::vector<std::string> keys;
                for (std::size_t start = 0; start <= sort.size();) {
                    const auto end = std::min(sort.find(',', start), sort.size());
                    keys.emplace_back(Trim(std::string_view(sort).substr(start, end - start)));
                    if (keys.size() > maximumParameterValues) Fail("parameter_limit", "A sort name has more parts than this conversion admits.");
                    start = end + 1;
                }
                out_.parameter("SORT-AS", keys, true, counts_);
            }
            out_.end(Escape(family) + ";" + Escape(given) + ";" + escapedList(additional) + ";" + escapedList(prefix) + ";" + escapedList(suffix));
        }
        if (v3_ && !sort.empty()) out_.line("SORT-STRING", Escape(sort));
    }
    // TYPE and PREF parameters; an Apple label needs a property group.
    void start(const WriteItem& item, std::string_view name, std::string_view addType, bool textValue) {
        const auto label = item.str("label");
        if (!label.empty()) {
            const auto group = "item" + std::to_string(++group_);
            out_.line(group + ".X-ABLabel", Escape(label));
            out_.begin(group + "." + std::string(name));
        } else out_.begin(name);
        if (textValue) out_.parameter("VALUE", {"text"}, !v3_, counts_);
        auto types = SplitTypes(item.str("type"));
        if (!addType.empty() && std::find(types.begin(), types.end(), addType) == types.end()) types.insert(types.begin(), std::string(addType));
        std::string preference;
        std::erase_if(types, [&](const std::string& type) {
            const bool ranked = type.starts_with("pref=");
            if (type == "pref" && !v3_) { preference = "1"; return true; }
            if (!ranked) return false;
            const auto rank = ParseInteger(std::string_view(type).substr(5));
            if (!v3_ && rank && *rank >= 1 && *rank <= 100) {
                if (preference.empty()) preference = std::to_string(*rank);
            } else counts_.add("preference_ranks_dropped");
            return true;
        });
        if (!preference.empty()) out_.parameter("PREF", {preference}, true, counts_);
        if (!types.empty()) out_.parameter("TYPE", types, !v3_, counts_);
    }
    void valued(const WriteItem& item, std::string_view name, const std::string& value, std::string_view addType = {}, bool textValue = false) {
        if (Trim(value).empty()) { invalid(name == "TEL" ? "phone" : "value"); return; } // a type or label without its value
        start(item, name, addType, textValue);
        out_.end(value);
    }
    void address(const WriteItem& item) {
        std::string value;
        bool any = false;
        for (std::size_t i = 0; i < 7; ++i) {
            auto part = item.str(defs[Address].subs.begin()[i]);
            if (i == 2) { // a plain "address" column is street text
                if (const auto whole = item.str(""); !whole.empty()) part = part.empty() ? whole : whole + ", " + part;
            }
            any = any || !part.empty();
            value += (i ? ";" : "") + Escape(part);
        }
        const auto formatted = item.str("formatted");
        if (!any && formatted.empty()) { invalid("address"); return; }
        if (any || !v3_) {
            start(item, "ADR", {}, false);
            if (!v3_ && !formatted.empty()) out_.parameter("LABEL", {formatted}, true, counts_);
            out_.end(value);
        }
        if (v3_ && !formatted.empty()) {
            WriteItem unlabelled;
            if (const auto type = item.str("type"); !type.empty()) unlabelled.cells.emplace("type", type);
            start(unlabelled, "LABEL", {}, false);
            out_.end(Escape(formatted));
        }
    }
    void texts(Column column, std::string_view name) {
        for (const auto& item : items(column)) out_.line(name, Escape(item.str("")));
    }
    void phonetic(Column column, std::string_view name) {
        if (const auto* item = single(column)) out_.line(name, Escape(item->str("")));
    }
    void links(Column column, std::string_view name, bool available) {
        for (const auto& item : items(column)) {
            if (available) out_.line(name, uri(item));
            else counts_.add("fields_without_vcard_3_property");
        }
    }
    void media(Column column, std::string_view name) {
        for (const auto& item : items(column)) {
            out_.begin(name);
            if (v3_) out_.parameter("VALUE", {"uri"}, false, counts_);
            out_.end(uri(item));
        }
    }
    void gender(const WriteItem& item) {
        auto value = std::string(Trim(item.str("")));
        const auto identity = item.str("identity");
        const auto lowered = Lower(value);
        if (lowered == "male" || lowered == "m") value = "M";
        else if (lowered == "female" || lowered == "f") value = "F";
        else if (lowered == "other" || lowered == "o") value = "O";
        else if (lowered == "none" || lowered == "n") value = "N";
        else if (lowered == "unknown" || lowered == "u") value = "U";
        else { // free text belongs in the identity component
            out_.line(v3_ ? "X-GENDER" : "GENDER", ";" + Escape(value + (identity.empty() ? "" : " " + identity)));
            return;
        }
        out_.line(v3_ ? "X-GENDER" : "GENDER", value + (identity.empty() ? "" : ";" + Escape(identity)));
    }
    void dates(Column column, std::string_view name) {
        const auto& list = items(column);
        for (std::size_t i = 0; i < list.size(); ++i) {
            if (i && column != Date) { counts_.add("repeated_values_dropped"); continue; }
            const auto& item = list[i];
            const auto value = std::string(Trim(item.str("")));
            if (value.empty()) { invalid("date"); continue; }
            if (const auto label = item.str("label"); !label.empty()) {
                const auto group = "item" + std::to_string(++group_);
                out_.line(group + ".X-ABLabel", Escape(label));
                out_.begin(group + "." + std::string(name));
            } else out_.begin(name);
            if (const auto stamp = ParseStamp(value)) {
                if (v3_) {
                    if (stamp->time) out_.parameter("VALUE", {"date-time"}, false, counts_);
                    out_.end(Rfc3339(*stamp));
                } else {
                    if (!stamp->fraction.empty()) counts_.add("fractional_seconds_dropped");
                    out_.end(Basic(*stamp));
                }
            } else if (const auto partial = PartialDate(value); partial && !v3_) out_.end(*partial);
            else if (partial && partial->size() == 6 && partial->starts_with("--")) { // Apple's convention for a missing year
                out_.parameter("X-APPLE-OMIT-YEAR", {"1604"}, false, counts_);
                out_.end("1604-" + partial->substr(2, 2) + "-" + partial->substr(4));
            } else {
                out_.parameter("VALUE", {"text"}, !v3_, counts_);
                out_.end(Escape(value));
                counts_.add("dates_written_as_text");
            }
        }
    }
    LineWriter& out_;
    bool v3_;
    Counts& counts_;
    const WriteRow* row_ = nullptr;
    std::uint32_t group_ = 0;
};
}

ReadResult ReadContacts(registry::Bytes source, const ReadOptions& options, const registry::Limits& limits) noexcept {
    ReadResult result;
    try {
        ReadContext context;
        context.options = options;
        LineReader reader(source, context, limits);
        Budget budget(limits);
        auto rows = Value::Array();
        CardReader cards(context, rows, budget);
        std::vector<Line> lines;
        std::string logical;
        Line line;
        std::size_t depth = 0;
        bool any = false;
        while (reader.next(logical)) {
            if (!ParseLine(logical, line)) {
                if (!any) Fail("wrong_format", "The file is not a vCard file.");
                if (!options.lenient) Fail("malformed_line", "The vCard file contains a line that is not a property; set lenient to skip such lines.");
                context.counts.add("malformed_lines_skipped");
                continue;
            }
            const bool begin = line.name == "BEGIN" && EqualsNoCase(Trim(line.value), "VCARD");
            const bool end = line.name == "END" && EqualsNoCase(Trim(line.value), "VCARD");
            if (begin) {
                if (++depth > maximumNesting) Fail("nesting_limit", "vCards are nested more deeply than this conversion admits.");
                if (depth == 1) lines.clear();
                else context.counts.add("nested_cards_dropped");
                any = true;
            } else if (!any) Fail("wrong_format", "The file is not a vCard file.");
            else if (depth == 0) {
                if (!options.lenient) Fail("unexpected_content", "The vCard file contains content outside its cards; set lenient to skip it.");
                context.counts.add("malformed_lines_skipped");
            } else if (end) {
                if (--depth == 0) cards.card(lines);
            } else if (depth == 1) {
                if (line.name == "AGENT" && Trim(line.value).empty()) continue; // the nested card follows and is counted
                if (lines.size() == maximumPropertiesPerEntry) Fail("item_limit", "A contact has more properties than this conversion admits.");
                lines.push_back(std::move(line));
                line = Line{};
            }
        }
        if (depth) Fail("truncated", "The vCard file ends before the end of a card.");
        if (!any) Fail("wrong_format", "The file is not a vCard file.");
        result.report.emplace_back("contacts", std::to_string(rows.array.size()));
        context.counts.append(result.report);
        result.rows = std::move(rows);
    } catch (const Stop& stop) { result.failure = stop.failure; }
    catch (...) { result.failure = registry::Failure{"allocation_failed", "The conversion ran out of memory."}; }
    if (result.failure) result.report.clear();
    return result;
}
WriteResult WriteContacts(const Value& model, const ContactWriteOptions& options, const registry::Limits& limits) noexcept {
    WriteResult result;
    try {
        Counts counts;
        RowReader reader(defs, aliases, {}, limits, counts);
        LineWriter out(limits.maximumOutputBytes);
        CardWriter cards(out, options.version3, counts);
        WriteRow row;
        std::uint64_t written = 0;
        for (const auto& value : reader.rows(model)) {
            reader.read(value, row);
            if (row.empty) { counts.add("rows_without_contact_fields"); continue; }
            cards.card(row);
            ++written;
        }
        if (!written) Fail("no_contact_fields", "No row has a column this format knows, such as full_name, email or phone.");
        result.text = out.take();
        result.report.emplace_back("contacts_written", std::to_string(written));
        counts.append(result.report);
    } catch (const Stop& stop) { result.failure = stop.failure; }
    catch (...) { result.failure = registry::Failure{"allocation_failed", "The conversion ran out of memory."}; }
    return result;
}
} // namespace arken::fmt::vcard
