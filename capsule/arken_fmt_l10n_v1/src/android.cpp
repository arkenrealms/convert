#include "xml.hpp"
#include <algorithm>

// Android string resources (res/values*/strings.xml): string, string-array and plurals.
namespace arken::fmt::l10n {
using namespace detail;
namespace {
// "@string/x", "@null", "?attr/x": a reference to another resource rather than text.
bool IsReference(std::string_view s) {
    if (s == "@null" || s == "@empty") return true;
    if (s.size() < 4 || (s[0] != '@' && s[0] != '?') || s.find('/') == std::string_view::npos) return false;
    return std::all_of(s.begin() + 1, s.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '/' || c == ':' || c == '+' || c == '*';
    });
}
// aapt2 rules: unquoted white space collapses and is trimmed, double quotes preserve it,
// a backslash escapes.
std::string Unescape(std::string_view s, Counts& counts) {
    std::string out;
    bool quoted = false, pending = false, started = false;
    const auto four = [&](std::size_t& i) {
        std::uint32_t value = 0;
        for (int k = 0; k < 4; ++k) {
            const int digit = i + 1 < s.size() ? HexDigit(s[i + 1]) : -1;
            if (digit < 0) Fail("invalid_escape", "A string has a \\u escape without four hexadecimal digits.");
            value = value * 16 + static_cast<std::uint32_t>(digit);
            ++i;
        }
        return value;
    };
    for (std::size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (!quoted && IsSpace(c)) {
            pending = started;
            continue;
        }
        if (pending) out += ' ';
        pending = false;
        started = true;
        if (c == '"') quoted = !quoted;
        else if (c != '\\') {
            if (c == '\'' && !quoted) counts.add("unescaped_apostrophes");
            out += c;
        } else if (i + 1 >= s.size()) counts.add("dangling_escapes");
        else {
            const char e = s[++i];
            if (e == 'n') out += '\n';
            else if (e == 't') out += '\t';
            else if (e == 'u') {
                auto point = four(i);
                if (point >= 0xD800 && point < 0xDC00 && s.substr(i + 1).starts_with("\\u")) {
                    i += 2;
                    const auto low = four(i);
                    if (low < 0xDC00 || low >= 0xE000) Fail("invalid_escape", "A string has a broken surrogate pair.");
                    point = 0x10000 + ((point - 0xD800) << 10) + (low - 0xDC00);
                } else if (point >= 0xD800 && point < 0xE000) Fail("invalid_escape", "A string has a broken surrogate pair.");
                if (!point) Fail("invalid_escape", "A string holds a NUL character.");
                AppendUtf8(out, point);
            } else {
                if (std::string_view("\\'\"@?#").find(e) == std::string_view::npos) counts.add("unknown_escapes");
                out += e; // the escaped character stands for itself
            }
        }
    }
    if (quoted) counts.add("unclosed_quotes");
    return out;
}
void Escape(Out& out, std::string_view s) {
    const bool spaces = !s.empty() && (s.front() == ' ' || s.back() == ' ' || s.find("  ") != std::string_view::npos);
    std::string text = spaces ? "\"" : "";
    for (std::size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        const auto u = static_cast<std::uint8_t>(c);
        if (c == '\n') text += "\\n";
        else if (c == '\t') text += "\\t";
        else if (c == '\\' || c == '\'' || c == '"' || (i == 0 && (c == '@' || c == '?'))) {
            text += '\\';
            text += c;
        } else if (u < 0x20) {
            constexpr std::string_view digits = "0123456789abcdef";
            text += "\\u00";
            text += digits[u >> 4];
            text += digits[u & 15];
        } else text += c;
    }
    if (spaces) text += '"';
    WriteXml(out, text);
}
class AndroidReader {
public:
    AndroidReader(XmlReader& x, Reading& r) : x_(x), r_(r) {}
    void run() {
        using Event = XmlReader::Event;
        while (x_.child(r_.counts) != Event::start) {}
        if (x_.name() != "resources" || !x_.space().empty()) Fail("not_android_resources", "The XML root element is not Android's resources element.");
        std::string comment;
        for (;;) {
            const auto event = x_.next();
            if (event == Event::end) break;
            if (event == Event::comment) note(comment);
            else if (event == Event::text) {
                if (!Trim(x_.text()).empty()) r_.counts.add("stray_text_dropped");
            } else if (event == Event::start) {
                const auto* type = x_.attribute("type");
                if (x_.name() == "string" || (x_.name() == "item" && type && *type == "string")) {
                    auto unit = resource(comment);
                    value(unit);
                    add(std::move(unit));
                } else if (x_.name() == "string-array" || x_.name() == "plurals") group(comment);
                else {
                    r_.counts.add("other_resources_dropped");
                    x_.skip();
                }
                comment.clear();
            }
        }
        if (!comment.empty()) r_.counts.add("trailing_comments_dropped");
        while (x_.child(r_.counts) != Event::done) {}
        r_.counts.add("inline_tags_reduced", inline_);
        r_.counts.add("xml_comments_dropped", x_.innerComments());
    }

private:
    void note(std::string& comment) {
        r_.units.budget.text(x_.text().size() + 1);
        Join(comment, Trim(x_.text()), "\n");
    }
    Unit resource(std::string& comment) {
        Unit unit;
        const auto* name = x_.attribute("name");
        if (!name || name->empty()) Fail("android_malformed", "A resource has no name.");
        unit.key = *name;
        unit.comment = std::move(comment);
        comment.clear();
        for (const auto& a : x_.attributes()) {
            if (a.prefix == "xmlns" || a.name == "xmlns" || (a.prefix.empty() && (a.name == "name" || a.name == "type"))) continue;
            if (a.prefix.empty() && a.name == "translatable") {
                if (a.value == "false") AddFlag(unit.flags, "translate=no");
            } else if (a.prefix.empty() && a.name == "formatted") {
                if (a.value == "false") AddFlag(unit.flags, "formatted=false");
            } else if (a.prefix.empty() && a.name == "product" && a.value.find_first_of(",\n") == std::string::npos) {
                if (!a.value.empty()) AddFlag(unit.flags, "product=" + a.value);
            } else r_.counts.add("attributes_dropped");
        }
        return unit;
    }
    void value(Unit& unit) {
        const auto before = inline_;
        const auto raw = x_.content(inline_);
        const auto trimmed = Trim(raw);
        if (before == inline_ && IsReference(trimmed)) {
            unit.target = std::string(trimmed);
            AddFlag(unit.flags, "reference");
            r_.counts.add("resource_references");
        } else unit.target = Unescape(raw, r_.counts);
    }
    void add(Unit unit) {
        std::string identity = unit.key + '\1' + unit.plural;
        for (const auto& flag : SplitFlags(unit.flags))
            if (flag.starts_with("product=")) identity += '\1' + flag;
        if (!seen_.insert(std::move(identity)).second) r_.counts.add("duplicate_keys");
        r_.units.add(std::move(unit));
    }
    void group(std::string& comment) {
        using Event = XmlReader::Event;
        const bool plurals = x_.name() == "plurals";
        const auto base = resource(comment);
        std::string own = base.comment;
        std::size_t items = 0;
        for (;;) {
            const auto event = x_.next();
            if (event == Event::end) break;
            if (event == Event::comment) note(own);
            if (event == Event::text && !Trim(x_.text()).empty()) r_.counts.add("stray_text_dropped");
            if (event != Event::start) continue;
            if (x_.name() != "item") {
                r_.counts.add("other_resources_dropped");
                x_.skip();
                continue;
            }
            Unit unit;
            unit.key = base.key;
            unit.flags = base.flags;
            unit.comment = std::move(own);
            own.clear();
            if (plurals) {
                const auto* quantity = x_.attribute("quantity");
                if (!quantity || CategoryRank(*quantity) < 0) Fail("android_malformed", "A plurals item has no valid quantity.");
                unit.plural = *quantity;
            } else {
                unit.key += "[" + std::to_string(items) + "]";
                AddFlag(unit.flags, "array");
            }
            value(unit);
            add(std::move(unit));
            ++items;
        }
        if (!own.empty()) r_.counts.add("trailing_comments_dropped");
        if (!items) r_.counts.add("empty_groups_dropped");
        r_.counts.add(plurals ? "plurals" : "string_arrays");
    }
    XmlReader& x_;
    Reading& r_;
    std::uint64_t inline_ = 0;
    std::set<std::string> seen_;
};
std::string ResourceName(std::string_view key) {
    std::string name;
    for (std::size_t i = 0; i < key.size(); ++i) {
        const char c = key[i];
        const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
        const bool later = (c >= '0' && c <= '9') || c == '.' || c == '-';
        if (i == 0 && ((c >= '0' && c <= '9') || c == '-')) name += '_';
        if (letter || (later && (i || c != '.'))) name += c;
        else if ((static_cast<std::uint8_t>(c) & 0xC0) != 0x80) name += '_'; // one per character
        if (name.size() >= 200 && key.size() > 200) break; // a sentence used as a key
    }
    return name;
}
struct Resource {
    enum Kind { string, array, plurals } kind = string;
    std::string name, flags;
    std::vector<std::pair<const Unit*, std::size_t>> items; // with array index or category rank
};
struct Target {
    Resource::Kind kind = Resource::string;
    std::string key, product;
    std::size_t index = 0;
};
}
Decoded ReadAndroid(Bytes source, const Limits& limits) noexcept {
    return GuardRead(source, limits, [&](Reading& reading) {
        const auto text = XmlText(source);
        XmlReader xml(text);
        AndroidReader(xml, reading).run();
    });
}
Encoded WriteAndroid(const Table& table, const WriteOptions&, const Limits& limits) noexcept {
    return GuardWrite([&] {
        auto w = FromTable(table, {"key", "target"}, limits);
        DropHeaders(w);
        std::vector<Resource> resources;
        std::map<std::string, std::size_t> groups; // kind, key, product -> resource
        std::map<std::string, std::uint64_t> serials; // last suffix given to a rewritten name
        std::set<std::string> written;             // kind-class, name, product
        const auto classify = [](const Unit& u, Counts& counts) {
            Target t;
            if (!u.plural.empty()) t.kind = Resource::plurals;
            t.key = SingleKey(u, false, counts);
            for (const auto& flag : SplitFlags(u.flags))
                if (flag.starts_with("product=")) t.product = flag;
            if (t.kind == Resource::string && HasFlag(u.flags, "array") && t.key.ends_with(']')) {
                const auto open = t.key.rfind('[');
                if (open != std::string::npos && open && ParseIndex(std::string_view(t.key).substr(open + 1, t.key.size() - open - 2), 999999, t.index)) {
                    t.kind = Resource::array;
                    t.key.resize(open);
                }
            }
            return t;
        };
        const auto scopeOf = [](const Target& t) {
            return std::string(t.kind == Resource::string ? "s" : t.kind == Resource::array ? "a" : "p") + t.product + '\1';
        };
        // Names that some key has as it is; a rewritten key never takes one, wherever it stands.
        std::set<std::string> taken;
        for (const auto& u : w.units) {
            Counts ignored;
            const auto t = classify(u, ignored);
            if (ResourceName(t.key) == t.key) taken.insert(scopeOf(t) + t.key);
        }
        for (const auto& u : w.units) {
            const auto target = classify(u, w.counts);
            const auto& [kind, key, product, index] = target;
            if (kind != Resource::string) {
                const auto [found, fresh] = groups.emplace(std::to_string(kind) + '\1' + key + '\1' + product, resources.size());
                if (!fresh) {
                    resources[found->second].items.emplace_back(&u, index);
                    continue;
                }
            }
            auto name = ResourceName(key);
            const auto wanted = name;
            // An unusable key is rewritten and made unique; a repeated valid key is an error.
            const auto scope = scopeOf(target);
            if (name != key) {
                w.counts.add("names_rewritten");
                if (written.contains(scope + name) || taken.contains(scope + name)) {
                    auto& n = serials.try_emplace(scope + wanted, 1).first->second; // never restarts, so this stays linear
                    do name = wanted + "_" + std::to_string(++n);
                    while (written.contains(scope + name) || taken.contains(scope + name));
                }
            }
            if (!written.insert(scope + name).second) Fail("duplicate_key", "Two rows have the same resource name.");
            resources.push_back({kind, name, u.flags, {{&u, index}}});
        }
        Out out(limits);
        out << "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<resources>\n";
        const auto content = [&](const Unit& u) {
            const auto& value = SingleValue(u, w.counts);
            if (HasFlag(u.flags, "reference") && IsReference(value)) WriteXml(out, value);
            else Escape(out, value);
        };
        for (auto& r : resources) {
            WriteXmlComment(out, "    ", r.items.front().first->comment, w.counts);
            const std::string_view element = r.kind == Resource::string ? "string" : r.kind == Resource::array ? "string-array" : "plurals";
            out << "    <" << element << " name=\"";
            WriteXml(out, r.name, true);
            out << "\"";
            for (const auto& flag : SplitFlags(r.flags)) {
                if (flag == "translate=no") out << " translatable=\"false\"";
                else if (flag == "formatted=false") out << " formatted=\"false\"";
                else if (flag.starts_with("product=")) {
                    out << " product=\"";
                    WriteXml(out, std::string_view(flag).substr(8), true);
                    out << "\"";
                } else if (flag != "array" && flag != "reference") w.counts.add("flags_dropped");
            }
            out << ">";
            if (r.kind == Resource::string) {
                content(*r.items.front().first);
                out << "</string>\n";
                continue;
            }
            // Attributes stand on the group, so they come from its first row.
            const auto held = SplitFlags(r.flags);
            const std::set<std::string> known(held.begin(), held.end());
            for (std::size_t i = 1; i < r.items.size(); ++i)
                for (const auto& flag : SplitFlags(r.items[i].first->flags))
                    if (flag != "array" && flag != "reference" && !known.contains(flag)) w.counts.add("flags_dropped");
            out << "\n";
            std::vector<std::string_view> quantities(r.items.size());
            if (r.kind == Resource::plurals) {
                std::set<std::string_view> distinct;
                bool numbered = false;
                for (std::size_t i = 0; i < r.items.size(); ++i) {
                    const auto& plural = r.items[i].first->plural;
                    if (CategoryRank(plural) >= 0) quantities[i] = plural;
                    else {
                        std::size_t n = 0;
                        if (!ParseIndex(plural, maximumPluralForms, n) || (quantities[i] = PluralCategory(n, r.items.size())).empty())
                            Fail("plural_invalid", "The plural_index values of one key must be CLDR categories or 0 to 5 without gaps.");
                        numbered = true;
                    }
                    if (!distinct.insert(quantities[i]).second) Fail("plural_invalid", "Two rows hold the same plural form of one key.");
                }
                if (numbered) w.counts.add("plural_forms_named");
            } else {
                std::stable_sort(r.items.begin(), r.items.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
                for (std::size_t i = 0; i < r.items.size(); ++i)
                    if (r.items[i].second != i) Fail("array_invalid", "The items of a string array are not numbered 0, 1, 2, ...");
            }
            for (std::size_t i = 0; i < r.items.size(); ++i) {
                if (i) WriteXmlComment(out, "        ", r.items[i].first->comment, w.counts);
                if (r.kind == Resource::plurals) out << "        <item quantity=\"" << quantities[i] << "\">";
                else out << "        <item>";
                content(*r.items[i].first);
                out << "</item>\n";
            }
            out << "    </" << element << ">\n";
        }
        out << "</resources>\n";
        w.report.emplace_back("resources", std::to_string(resources.size()));
        return FinishWrite(std::move(w), out.text());
    });
}
bool LooksLikeAndroid(Bytes bytes) {
    const auto text = SniffText(bytes, 65536);
    return XmlRootName(text) == "resources" && (text.find("<string") != std::string::npos || text.find("<plurals") != std::string::npos);
}
} // namespace arken::fmt::l10n
