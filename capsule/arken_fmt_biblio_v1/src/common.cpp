#include "internal.hpp"
#include <algorithm>

namespace arken::fmt::biblio::detail {
void Fail(std::string code, std::string message) { throw Stop{std::move(code), std::move(message)}; }

Tally::Entry& Tally::entry(std::string_view name, bool text) {
    for (auto& e : entries_)
        if (e.name == name) return e;
    entries_.push_back(Entry{std::string(name), 0, {}, text});
    return entries_.back();
}
void Tally::add(std::string_view name, std::uint64_t count) {
    if (count) entry(name, false).count += count;
}
void Tally::set(std::string_view name, std::string value) { entry(name, true).values = {std::move(value)}; }
void Tally::name(std::string_view list, std::string_view value) {
    auto& e = entry(list, true);
    if (e.values.size() >= 32) return;
    // Names come from the source: shown shortened to a safe ASCII form.
    std::string shown;
    for (const char c : value.substr(0, 64)) shown += (IsAlpha(c) || IsDigit(c) || c == '-' || c == '_' || c == ':' || c == '.') ? c : '?';
    if (std::find(e.values.begin(), e.values.end(), shown) == e.values.end()) e.values.push_back(std::move(shown));
}
Report Tally::report() const {
    Report out;
    for (const auto& e : entries_) {
        if (!e.text) out.emplace_back(e.name, std::to_string(e.count));
        for (const auto& value : e.values) out.emplace_back(e.name, value);
    }
    return out;
}
void Context::text(std::uint64_t size) {
    if (size > limits.maximumModelBytes || bytes > limits.maximumModelBytes - size)
        Fail("model_limit", "The bibliography needs more memory than this conversion admits.");
    bytes += size;
}
void Context::node() {
    if (++items > limits.maximumItems) Fail("item_limit", "The bibliography holds more values than this conversion admits.");
    text(sizeof(models::Member));
}
void Context::entry() {
    if (++entries > limits.maximumEntries) Fail("entry_limit", "The bibliography holds more references than this conversion admits.");
}

// Text ------------------------------------------------------------------------------------
bool ValidUtf8(std::string_view s) {
    for (std::size_t i = 0; i < s.size();) {
        const auto c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) {
            ++i;
            continue;
        }
        const std::size_t n = c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : 2;
        if (c < 0xc2 || c > 0xf4 || s.size() - i < n) return false;
        char32_t v = c & (0xffu >> (n + 1));
        for (std::size_t k = 1; k < n; ++k) {
            const auto t = static_cast<unsigned char>(s[i + k]);
            if ((t & 0xc0) != 0x80) return false;
            v = (v << 6) | (t & 0x3fu);
        }
        if ((n == 3 && v < 0x800) || (n == 4 && (v < 0x10000 || v > 0x10ffff)) || (v >= 0xd800 && v <= 0xdfff)) return false;
        i += n;
    }
    return true;
}
void AppendUtf8(std::string& out, char32_t v) {
    if (v < 0x80) out += static_cast<char>(v);
    else if (v < 0x800) {
        out += static_cast<char>(0xc0 | (v >> 6));
        out += static_cast<char>(0x80 | (v & 0x3f));
    } else if (v < 0x10000) {
        out += static_cast<char>(0xe0 | (v >> 12));
        out += static_cast<char>(0x80 | ((v >> 6) & 0x3f));
        out += static_cast<char>(0x80 | (v & 0x3f));
    } else {
        out += static_cast<char>(0xf0 | (v >> 18));
        out += static_cast<char>(0x80 | ((v >> 12) & 0x3f));
        out += static_cast<char>(0x80 | ((v >> 6) & 0x3f));
        out += static_cast<char>(0x80 | (v & 0x3f));
    }
}
char32_t NextCodePoint(std::string_view s, std::size_t& at) {
    const auto c = static_cast<unsigned char>(s[at]);
    std::size_t n = c < 0x80 ? 1 : c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : 2;
    n = std::min(n, s.size() - at);
    char32_t v = n == 1 ? c : c & (0xffu >> (n + 1));
    for (std::size_t k = 1; k < n; ++k) v = (v << 6) | (static_cast<unsigned char>(s[at + k]) & 0x3fu);
    at += n;
    return v;
}
std::string DecodeSource(Bytes source, Context& context) {
    std::string raw;
    const auto at = [&](std::size_t i) { return std::to_integer<unsigned>(source[i]); };
    if (source.size() >= 2 && ((at(0) == 0xff && at(1) == 0xfe) || (at(0) == 0xfe && at(1) == 0xff))) {
        const bool big = at(0) == 0xfe;
        if (source.size() % 2) Fail("invalid_encoding", "The UTF-16 text has an odd number of bytes.");
        context.text(source.size() * 2);
        const auto unit = [&](std::size_t i) -> char32_t { return big ? (at(i) << 8 | at(i + 1)) : (at(i + 1) << 8 | at(i)); };
        for (std::size_t i = 2; i < source.size(); i += 2) {
            char32_t v = unit(i);
            if (v >= 0xd800 && v <= 0xdfff) {
                if (v >= 0xdc00 || i + 3 >= source.size()) Fail("invalid_encoding", "The UTF-16 text has an unpaired surrogate.");
                const char32_t low = unit(i + 2);
                if (low < 0xdc00 || low > 0xdfff) Fail("invalid_encoding", "The UTF-16 text has an unpaired surrogate.");
                v = 0x10000 + ((v - 0xd800) << 10) + (low - 0xdc00);
                i += 2;
            }
            AppendUtf8(raw, v);
        }
        context.tally.set("source_encoding", "utf-16");
    } else {
        std::string_view view(reinterpret_cast<const char*>(source.data()), source.size());
        if (view.substr(0, 3) == "\xef\xbb\xbf") view.remove_prefix(3);
        if (ValidUtf8(view)) {
            context.text(view.size());
            raw = view;
        } else {
            static constexpr char16_t high[32] = {0x20ac, 0, 0x201a, 0x0192, 0x201e, 0x2026, 0x2020, 0x2021, 0x02c6, 0x2030, 0x0160,
                0x2039, 0x0152, 0, 0x017d, 0, 0, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014, 0x02dc, 0x2122, 0x0161,
                0x203a, 0x0153, 0, 0x017e, 0x0178};
            context.text(view.size() * 3);
            for (const char c : view) {
                const auto b = static_cast<unsigned char>(c);
                char32_t v = b;
                if (b >= 0x80 && b < 0xa0) v = high[b - 0x80];
                if (v == 0 && b != 0) Fail("invalid_encoding", "The text is neither UTF-8, UTF-16 nor Windows-1252.");
                AppendUtf8(raw, v);
            }
            context.tally.set("source_encoding", "windows-1252");
        }
    }
    std::string out;
    out.reserve(raw.size());
    std::uint64_t controls = 0;
    for (std::size_t i = 0; i < raw.size(); ++i) {
        const char c = raw[i];
        if (c == '\0') Fail("binary_content", "The file holds binary data, not bibliography text.");
        if (c == '\r') {
            if (i + 1 >= raw.size() || raw[i + 1] != '\n') out += '\n';
        } else if (static_cast<unsigned char>(c) < 0x20 && c != '\n' && c != '\t') {
            out += ' ';
            ++controls;
        } else out += c;
    }
    context.tally.add("control_characters_replaced", controls);
    return out;
}
std::string_view Trim(std::string_view s) {
    while (!s.empty() && IsSpace(s.front())) s.remove_prefix(1);
    while (!s.empty() && IsSpace(s.back())) s.remove_suffix(1);
    return s;
}
std::string Lower(std::string_view s) {
    std::string out(s);
    for (auto& c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return out;
}
std::string Collapse(std::string_view s) {
    std::string out;
    for (const char c : Trim(s)) {
        if (!IsSpace(c)) out += c;
        else if (out.back() != ' ') out += ' ';
    }
    return out;
}
bool StartsWithNoCase(std::string_view text, std::string_view prefix) {
    return text.size() >= prefix.size() && Lower(text.substr(0, prefix.size())) == Lower(prefix);
}
std::string PlainDoi(std::string_view s) {
    s = Trim(s);
    for (const std::string_view prefix : {"https://doi.org/", "http://doi.org/", "https://dx.doi.org/", "http://dx.doi.org/", "doi.org/", "doi:"})
        if (StartsWithNoCase(s, prefix)) return std::string(Trim(s.substr(prefix.size())));
    return std::string(s);
}
bool LooksLikeUrl(std::string_view s) {
    if (!StartsWithNoCase(s, "http://") && !StartsWithNoCase(s, "https://") && !StartsWithNoCase(s, "ftp://")) return false;
    return std::none_of(s.begin(), s.end(), IsSpace);
}
std::string JoinKeywords(const std::vector<std::string>& words) {
    const bool comma = std::any_of(words.begin(), words.end(), [](const std::string& w) { return w.find(',') != std::string::npos; });
    std::string out;
    for (const auto& word : words) {
        if (word.empty()) continue;
        if (!out.empty()) out += comma ? "; " : ", ";
        out += word;
    }
    return out;
}
std::vector<std::string> SplitKeywords(std::string_view s) {
    const char separator = s.find(';') != std::string_view::npos ? ';' : ',';
    std::vector<std::string> out;
    while (true) {
        const auto at = s.find(separator);
        const auto word = Trim(s.substr(0, at));
        if (!word.empty()) out.emplace_back(word);
        if (at == std::string_view::npos) return out;
        s.remove_prefix(at + 1);
    }
}
std::string_view SerialVariable(std::string_view s) {
    std::size_t digits = 0;
    for (const char c : s) {
        if (IsDigit(c) || ((c == 'X' || c == 'x') && digits == 7)) ++digits;
        else if (c != '-' && digits) break;
    }
    return digits == 8 ? "ISSN" : digits == 10 || digits == 9 || digits == 13 ? "ISBN" : "";
}

// Values ----------------------------------------------------------------------------------
const Value* Find(const Value& object, std::string_view name) {
    if (object.kind != Kind::object) return nullptr;
    for (const auto& member : object.object)
        if (member.name == name) return &member.value;
    return nullptr;
}
std::string_view TextOf(const Value& object, std::string_view name) {
    const auto* value = Find(object, name);
    return value && value->kind == Kind::text ? std::string_view(value->text) : std::string_view();
}
void Put(Context& context, Value& object, std::string_view name, Value value) {
    context.node();
    context.text(name.size());
    object.object.push_back(models::Member{std::string(name), std::move(value)});
}
void PutText(Context& context, Value& object, std::string_view name, std::string text) {
    if (text.empty()) return;
    context.text(text.size());
    Put(context, object, name, Value::Text(std::move(text)));
}
void Custom::add(Context& context, std::string name, std::string value) {
    context.node();
    context.text(name.size() + value.size());
    values_[std::move(name)].push_back(std::move(value));
}
void Custom::store(Context& context, Value& item) {
    if (values_.empty()) return;
    auto custom = Value::Object();
    std::uint64_t count = 0;
    for (auto& [name, values] : values_) {
        count += values.size();
        if (values.size() == 1) {
            Put(context, custom, name, Value::Text(std::move(values.front())));
            continue;
        }
        auto list = Value::Array();
        for (auto& value : values) {
            context.node();
            list.array.push_back(Value::Text(std::move(value)));
        }
        Put(context, custom, name, std::move(list));
    }
    context.tally.add("fields_kept_as_custom", count);
    Put(context, item, "custom", std::move(custom));
}
std::string TakeTag(Tags& tags, std::string_view tag) {
    const auto it = tags.find(tag);
    if (it == tags.end()) return {};
    auto value = std::move(it->second.front());
    it->second.erase(it->second.begin());
    if (it->second.empty()) tags.erase(it);
    return value;
}
void PutTag(Context& context, Value& item, Tags& tags, std::string_view variable, std::initializer_list<std::string_view> names) {
    if (Find(item, variable)) return;
    for (const auto tag : names)
        if (auto value = TakeTag(tags, tag); !value.empty()) {
            PutText(context, item, variable, std::move(value));
            return;
        }
}
void KeepTags(Context& context, Custom& custom, Tags& tags, std::string_view prefix, const Value& item) {
    std::unordered_set<std::string_view> held;
    for (const auto& member : item.object)
        if (member.value.kind == Kind::text) held.insert(member.value.text);
    for (auto& [tag, values] : tags)
        for (auto& value : values) {
            if (value.size() > 3 && held.contains(value)) context.tally.add("repeated_values_merged");
            else custom.add(context, std::string(prefix) + tag, std::move(value));
        }
    tags.clear();
}
std::string AsciiFold(std::string_view s, std::size_t maximum) {
    std::string out;
    for (std::size_t at = 0; at < s.size() && out.size() < maximum;) {
        char32_t c = BaseLetter(NextCodePoint(s, at));
        if (c >= 'A' && c <= 'Z') c = c - 'A' + 'a';
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) out += static_cast<char>(c);
    }
    return out;
}
void AssignIds(Context& context, Value& items) {
    std::unordered_set<std::string> used;
    std::unordered_map<std::string, std::uint64_t> next;
    std::uint64_t duplicates = 0;
    for (const auto& item : items.array) {
        const auto id = TextOf(item, "id");
        if (!id.empty() && !used.insert(std::string(id)).second) ++duplicates;
    }
    context.tally.add("duplicate_ids", duplicates);
    for (auto& item : items.array) {
        if (!TextOf(item, "id").empty()) continue;
        std::string base;
        for (const std::string_view variable : {"author", "editor"}) {
            const auto* names = Find(item, variable);
            if (!base.empty() || !names || names->array.empty()) continue;
            const auto name = NameFrom(names->array.front());
            base = AsciiFold(name.family.empty() ? name.literal : name.family, 24);
        }
        if (base.empty()) {
            auto title = TextOf(item, "title");
            base = AsciiFold(title.substr(0, title.find(' ')), 24);
        }
        if (base.empty()) base = "ref";
        if (const auto* issued = Find(item, "issued")) {
            const auto date = DateFrom(*issued);
            if (!date.parts.empty()) base += std::to_string(date.parts.front().year);
        }
        std::string id = base;
        auto& number = next.try_emplace(base, 1).first->second;
        while (!used.insert(id).second) id = base + "-" + std::to_string(++number);
        context.text(id.size());
        context.tally.add("ids_generated");
        auto* existing = const_cast<Value*>(Find(item, "id"));
        if (existing) *existing = Value::Text(std::move(id));
        else {
            context.node();
            item.object.insert(item.object.begin(), models::Member{"id", Value::Text(std::move(id))});
        }
    }
}

// Names -----------------------------------------------------------------------------------
Value NameValue(Context& context, const Name& name) {
    auto value = Value::Object();
    PutText(context, value, "family", name.family);
    PutText(context, value, "given", name.given);
    PutText(context, value, "dropping-particle", name.dropping);
    PutText(context, value, "non-dropping-particle", name.nonDropping);
    PutText(context, value, "suffix", name.suffix);
    PutText(context, value, "literal", name.literal);
    return value;
}
Name NameFrom(const Value& value) {
    Name name;
    name.family = TextOf(value, "family");
    name.given = TextOf(value, "given");
    name.dropping = TextOf(value, "dropping-particle");
    name.nonDropping = TextOf(value, "non-dropping-particle");
    name.suffix = TextOf(value, "suffix");
    name.literal = TextOf(value, "literal");
    return name;
}
Name ParseInvertedName(std::string_view text) {
    Name name;
    text = Trim(text);
    const auto first = text.find(',');
    if (first == std::string_view::npos || text.back() == ',') { // "World Health Organization," is the notation for a corporate name
        while (!text.empty() && (text.back() == ',' || IsSpace(text.back()))) text.remove_suffix(1);
        name.literal = text;
        return name;
    }
    const auto rest = Trim(text.substr(first + 1));
    name.family = Trim(text.substr(0, first));
    const auto second = rest.rfind(',');
    name.given = Trim(rest.substr(0, second));
    if (second != std::string_view::npos) name.suffix = Trim(rest.substr(second + 1));
    if (name.family.empty()) {
        name = {};
        name.literal = text;
    }
    return name;
}
void PutNames(Context& context, Value& item, std::string_view variable, const std::vector<Name>& names) {
    auto list = Value::Array();
    for (const auto& name : names) {
        if (name.empty()) continue;
        context.node();
        list.array.push_back(NameValue(context, name));
    }
    if (!list.array.empty()) Put(context, item, variable, std::move(list));
}
void AppendName(Context& context, Value& item, std::string_view variable, const Name& name) {
    if (name.empty()) return;
    auto* list = const_cast<Value*>(Find(item, variable));
    if (!list) {
        Put(context, item, variable, Value::Array());
        list = &item.object.back().value;
    }
    context.node();
    list->array.push_back(NameValue(context, name));
}
void CheckOutput(const Context& context, std::size_t size) {
    if (size > context.limits.maximumOutputBytes) Fail("output_limit", "The converted bibliography is larger than this conversion admits.");
}
std::vector<std::byte> ToBytes(const Context& context, std::string_view text) {
    CheckOutput(context, text.size());
    const auto* data = reinterpret_cast<const std::byte*>(text.data());
    return {data, data + text.size()};
}
} // namespace arken::fmt::biblio::detail
