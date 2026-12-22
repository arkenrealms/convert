#include "xml.hpp"
#include <algorithm>

// XLIFF 1.0-1.2 and 2.0-2.2. Columns this capsule adds and XLIFF has no plain place for travel
// in a context-group (1.2: x-gettext-msgctxt, x-plural-index, x-flags) or in notes with a
// category (2.0: context, plural-index, flags), so they survive a round trip.
namespace arken::fmt::l10n {
using namespace detail;
namespace {
using Event = XmlReader::Event;
constexpr std::string_view reviewState = "needs-review-translation";
class XliffReader {
public:
    XliffReader(XmlReader& x, Reading& r) : x_(x), r_(r) {}
    void run() {
        while (x_.child(r_.counts) != Event::start) {} // comments before the root
        if (x_.name() != "xliff") Fail("not_xliff", "The XML root element is not xliff.");
        core_ = std::string(x_.space());
        const auto version = value("version");
        two_ = version.starts_with("2.");
        if (version != "1.0" && version != "1.1" && version != "1.2" && version != "2.0" && version != "2.1" && version != "2.2")
            Fail("unsupported_variant", "Only XLIFF 1.0 to 1.2 and 2.0 to 2.2 are read.");
        if (!core_.empty() && !core_.starts_with("urn:oasis:names:tc:xliff:document:")) Fail("not_xliff", "The xliff element is in an unknown namespace.");
        r_.report.emplace_back("xliff_version", version);
        if (two_) languages(value("srcLang"), value("trgLang"));
        for (;;) {
            const auto event = x_.child(r_.counts);
            if (event == Event::end) break;
            if (event != Event::start) continue;
            if (core("file")) file();
            else drop();
        }
        while (x_.child(r_.counts) != Event::done) {}
        if (!files_) Fail("xliff_malformed", "The XLIFF holds no file element.");
        r_.counts.add("files", files_);
        r_.counts.add("inline_tags_reduced", inline_);
        r_.counts.add("xml_comments_dropped", x_.innerComments());
        r_.counts.add("processing_instructions_dropped", x_.instructions());
        if (files_ == 1) for (auto& u : r_.units.items)
            if (u.context.starts_with('\1')) u.context.clear();
        if (files_ > 1) for (auto& u : r_.units.items)
            if (u.context.starts_with('\1')) {
                u.context.erase(0, 1);
                if (!u.context.empty()) r_.counts.add("contexts_from_file_original");
            }
    }

private:
    [[nodiscard]] std::string value(std::string_view name) const {
        const auto* found = x_.attribute(name);
        return found ? *found : std::string();
    }
    [[nodiscard]] bool core(std::string_view name) const { return x_.name() == name && x_.space() == core_; }
    void drop() {
        r_.counts.add(x_.space() == core_ ? std::string("dropped_") + known(x_.name()) : "foreign_elements_dropped");
        x_.skip();
    }
    static std::string known(std::string_view name) {
        for (const std::string_view n : {"alt-trans", "seg-source", "bin-unit", "count-group", "prop-group", "header", "note", "skeleton", "notes", "ignorable", "originalData"})
            if (n == name) return std::string(n) + "_elements";
        return "other_elements";
    }
    void languages(const std::string& source, const std::string& target) {
        if (reported_) return;
        reported_ = true;
        if (const auto tag = LanguageTag(source); !tag.empty()) r_.report.emplace_back("source_language", tag);
        if (const auto tag = LanguageTag(target); !tag.empty()) r_.report.emplace_back("target_language", tag);
    }
    void file() {
        ++files_;
        original_ = value(two_ ? "id" : "original");
        if (two_ && !value("original").empty()) original_ = value("original");
        if (original_.size() > 4096) Fail("xliff_malformed", "A file element has an over-long original attribute.");
        if (!two_) languages(value("source-language"), value("target-language"));
        // Groups nest; frames remember where a gettext plural group began.
        std::vector<std::size_t> frames;
        constexpr auto none = static_cast<std::size_t>(-1);
        frames.push_back(none);
        while (!frames.empty()) {
            const auto event = x_.child(r_.counts);
            if (event == Event::end) {
                if (frames.back() != none) plurals(frames.back());
                frames.pop_back();
            } else if (event == Event::start) {
                if (!two_ && core("body")) frames.push_back(none);
                else if (core("group")) {
                    r_.counts.add("groups_flattened");
                    frames.push_back(!two_ && value("restype") == "x-gettext-plurals" ? r_.units.items.size() : none);
                } else if (!two_ && core("trans-unit")) unit1();
                else if (two_ && core("unit")) unit2();
                else drop();
            }
        }
    }
    // translate-toolkit's PO XLIFF: a group of units "id[0]", "id[1]", ...
    void plurals(std::size_t from) {
        auto& items = r_.units.items;
        const auto count = items.size() - from;
        if (!count || count > maximumPluralForms) return;
        for (std::size_t i = 0; i < count; ++i)
            if (!items[from + i].plural.empty() || !items[from + i].key.ends_with("[" + std::to_string(i) + "]")) return;
        const auto key = items[from].source, source = items.back().source;
        r_.units.budget.text((key.size() + source.size()) * count);
        for (std::size_t i = 0; i < count; ++i) {
            items[from + i].key = key;
            items[from + i].source = source;
            items[from + i].plural = std::to_string(i);
        }
        r_.counts.add("plural_groups");
    }
    // Text of a source or target element: inline markup is reduced to its text.
    std::string content() {
        std::string out;
        const auto level = x_.depth();
        for (;;) {
            const auto event = x_.next();
            if (event == Event::end && x_.depth() < level) return out;
            if (event == Event::text) out += x_.text();
            if (event == Event::comment) r_.counts.add("xml_comments_dropped");
            if (event != Event::start) continue;
            ++inline_;
            const auto name = x_.name();
            if (two_) {
                if (name == "ph" || name == "sc" || name == "ec") out += x_.attribute("equiv") ? value("equiv") : value("disp");
                else if (name == "cp") r_.counts.add("control_characters_dropped");
            } else if (name == "x" || name == "bx" || name == "ex") out += value("equiv-text");
        }
    }
    void finish(Unit unit) {
        if (unit.context.empty() && !original_.empty()) unit.context = '\1' + original_;
        if (!ids_.insert(std::to_string(files_) + '\1' + (unit.context.starts_with('\1') ? "" : unit.context) + '\1' + unit.key + '\1' + unit.plural).second)
            r_.counts.add("duplicate_keys");
        r_.units.add(std::move(unit));
    }
    void special(Unit& unit, std::string_view kind, std::string text) {
        // One of each per unit; a repeated one is counted, not merged.
        if (text.empty()) return;
        if (kind == "context" ? !unit.context.empty() : kind == "plural" ? !unit.plural.empty() : flagged_) r_.counts.add("contexts_dropped");
        else if (kind == "context") unit.context = std::move(text);
        else if (kind == "plural") unit.plural = std::move(text);
        else {
            flagged_ = true;
            unit.flags = text + (unit.flags.empty() ? "" : ", ") + unit.flags;
        }
    }
    void state(Unit& unit, const std::string& state) {
        if (!state.empty()) AddFlag(unit.flags, "state=" + state);
    }
    void unit1() {
        Unit unit;
        flagged_ = false;
        const auto* resname = x_.attribute("resname");
        unit.key = resname ? *resname : value("id");
        if (resname && !value("id").empty() && *resname != value("id")) r_.counts.add("ids_replaced_by_name");
        if (value("approved") == "yes") AddFlag(unit.flags, "approved");
        if (value("translate") == "no") AddFlag(unit.flags, "translate=no");
        bool source = false, target = false;
        std::string wanted;
        for (;;) {
            const auto event = x_.child(r_.counts);
            if (event == Event::end) break;
            if (event != Event::start) continue;
            if (core("source")) {
                if (source) Fail("xliff_malformed", "A trans-unit has two source elements.");
                source = true;
                unit.source = content();
            } else if (core("target")) {
                if (target) Fail("xliff_malformed", "A trans-unit has two target elements.");
                target = true;
                wanted = value("state");
                unit.target = content();
            } else if (core("note")) Join(unit.comment, x_.content(inline_), "\n");
            else if (core("context-group")) contexts(unit);
            else drop();
        }
        if (!source) Fail("xliff_malformed", "A trans-unit has no source element.");
        if (wanted != reviewState || !HasFlag(unit.flags, "fuzzy")) state(unit, wanted);
        finish(std::move(unit));
    }
    void contexts(Unit& unit) {
        for (;;) {
            const auto event = x_.child(r_.counts);
            if (event == Event::end) return;
            if (event != Event::start) continue;
            const auto type = value("context-type");
            const std::string_view kind = !core("context") ? "" : type == "x-gettext-msgctxt" ? "context" : type == "x-plural-index" ? "plural"
                : type == "x-flags" ? "flags" : "";
            if (kind.empty()) {
                r_.counts.add("contexts_dropped");
                x_.skip();
            } else special(unit, kind, x_.content(inline_));
        }
    }
    void unit2() {
        Unit unit;
        flagged_ = false;
        const auto* name = x_.attribute("name");
        unit.key = name ? *name : value("id");
        if (name && *name != value("id")) r_.counts.add("ids_replaced_by_name");
        if (value("translate") == "no") AddFlag(unit.flags, "translate=no");
        // Plural, gender and select module (2.2): the segments are alternatives, not a sequence.
        const auto* choice = x_.attributeIn("switch", "urn:oasis:names:tc:xliff:pgs:");
        const bool cases = choice, plural = choice && choice->starts_with("plural") && choice->find(' ') == std::string::npos;
        std::vector<Unit> alternatives;
        std::size_t segments = 0, translated = 0, untranslated = 0;
        std::string wanted;
        bool mixed = false;
        for (;;) {
            const auto event = x_.child(r_.counts);
            if (event == Event::end) break;
            if (event != Event::start) continue;
            if (core("notes")) notes(unit);
            else if (cases && core("ignorable")) drop(); // text between alternatives belongs to none of them
            else if (core("segment") || core("ignorable")) {
                const bool segment = core("segment");
                if (cases && segment) {
                    alternatives.push_back(alternative(plural));
                    ++segments;
                    continue;
                }
                if (segment) {
                    const auto own = value("state");
                    if (segments++ && own != wanted) mixed = true;
                    wanted = own;
                }
                bool source = false, target = false;
                std::string sourceText;
                for (;;) {
                    const auto inner = x_.child(r_.counts);
                    if (inner == Event::end) break;
                    if (inner != Event::start) continue;
                    if (core("source") && !source) {
                        source = true;
                        sourceText = content();
                    } else if (core("target") && !target) {
                        target = true;
                        unit.target += content();
                    } else drop();
                }
                if (!source) Fail("xliff_malformed", "A segment has no source element.");
                unit.source += sourceText;
                if (segment) ++(target ? translated : untranslated);
                else if (!target) unit.target += sourceText; // an ignorable stands for itself
            } else drop();
        }
        if (!segments) Fail("xliff_malformed", "A unit has no segment.");
        if (cases) {
            const auto shared = unit.key.size() + unit.context.size() + unit.comment.size() + unit.flags.size();
            for (auto& a : alternatives) {
                r_.units.budget.text(shared);
                a.key = unit.key + a.key;
                a.context = unit.context;
                a.comment = std::move(unit.comment); // on the first row only
                unit.comment.clear();
                a.flags = unit.flags + (unit.flags.empty() || a.flags.empty() ? "" : ", ") + a.flags;
                finish(std::move(a));
            }
            r_.counts.add("pgs_units_split");
            return;
        }
        if (segments > 1) r_.counts.add("segments_joined", segments);
        if (!translated) unit.target.clear();
        else if (untranslated) r_.counts.add("segments_without_target", untranslated);
        if (mixed) r_.counts.add("segment_states_dropped");
        else state(unit, wanted);
        finish(std::move(unit));
    }
    // One case of a plural/gender/select unit; the key holds only "[case]" when it is not a
    // CLDR plural category.
    Unit alternative(bool plural) {
        Unit unit;
        const auto* name = x_.attributeIn("case", "urn:oasis:names:tc:xliff:pgs:");
        if (!name || name->empty()) Fail("xliff_malformed", "A segment of a plural, gender or select unit has no case.");
        if (plural && CategoryRank(*name) >= 0) unit.plural = *name;
        else unit.key = "[" + *name + "]";
        state(unit, value("state"));
        bool source = false, target = false;
        for (;;) {
            const auto event = x_.child(r_.counts);
            if (event == Event::end) break;
            if (event != Event::start) continue;
            if (core("source") && !source) {
                source = true;
                unit.source = content();
            } else if (core("target") && !target) {
                target = true;
                unit.target = content();
            } else drop();
        }
        if (!source) Fail("xliff_malformed", "A segment has no source element.");
        return unit;
    }
    void notes(Unit& unit) {
        for (;;) {
            const auto event = x_.child(r_.counts);
            if (event == Event::end) return;
            if (event != Event::start) continue;
            if (!core("note")) {
                drop();
                continue;
            }
            const auto category = value("category");
            auto text = x_.content(inline_);
            if (category == "context") special(unit, "context", std::move(text));
            else if (category == "plural-index") special(unit, "plural", std::move(text));
            else if (category == "flags") special(unit, "flags", std::move(text));
            else Join(unit.comment, text, "\n");
        }
    }

    XmlReader& x_;
    Reading& r_;
    std::string core_, original_;
    bool two_ = false, reported_ = false, flagged_ = false;
    std::uint64_t files_ = 0, inline_ = 0;
    std::set<std::string> ids_;
};
std::string Bcp47(std::string tag) {
    if (const auto cut = tag.find_first_of(".@"); cut != std::string::npos) tag.resize(cut);
    std::replace(tag.begin(), tag.end(), '_', '-');
    return tag;
}
}
Decoded ReadXliff(Bytes source, const Limits& limits) noexcept {
    return GuardRead(source, limits, [&](Reading& reading) {
        const auto text = XmlText(source);
        XmlReader xml(text);
        XliffReader(xml, reading).run();
    });
}
Encoded WriteXliff(const Table& table, const WriteOptions& options, const Limits& limits) noexcept {
    return GuardWrite([&] {
        auto w = FromTable(table, {"key", "source"}, limits);
        const auto sourceLanguage = Bcp47(LanguageTag(options.sourceLanguage));
        if (sourceLanguage.empty()) Fail("invalid_options", "source_language must be a language tag.");
        auto language = LanguageTag(options.language);
        if (!options.language.empty() && language.empty()) Fail("invalid_options", "language must be a language tag.");
        bool targets = false;
        for (const auto& u : w.units) {
            targets = targets || !u.target.empty();
            if (language.empty() && IsHeader(u)) language = LanguageTag(HeaderField(u.target, "Language"));
        }
        language = Bcp47(language);
        const bool two = options.xliff2;
        if (two && targets && language.empty()) {
            language = "und"; // trgLang is required as soon as there is a target
            w.report.emplace_back("target_language_undetermined", "true");
        }
        Out out(limits);
        const auto attribute = [&](std::string_view name, std::string_view value) {
            out << " " << name << "=\"";
            WriteXml(out, value, true);
            out << "\"";
        };
        const auto element = [&](std::string_view open, std::string_view close, std::string_view text) {
            out << open;
            WriteXml(out, text);
            out << close << "\n";
        };
        out << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
        if (two) {
            out << "<xliff xmlns=\"urn:oasis:names:tc:xliff:document:2.0\" version=\"2.0\"";
            attribute("srcLang", sourceLanguage);
            if (!language.empty()) attribute("trgLang", language);
            out << ">\n  <file id=\"f1\" xml:space=\"preserve\">\n";
        } else {
            out << "<xliff xmlns=\"urn:oasis:names:tc:xliff:document:1.2\" version=\"1.2\">\n  <file original=\"messages\"";
            attribute("source-language", sourceLanguage);
            if (!language.empty()) attribute("target-language", language);
            out << " datatype=\"plaintext\" xml:space=\"preserve\">\n    <body>\n";
        }
        // Ids already used by a key are never generated.
        std::set<std::string_view> keys, used;
        if (!two) for (const auto& u : w.units) keys.insert(u.key);
        std::set<std::string> identities;
        std::uint64_t serial = 0;
        for (const auto& u : w.units) {
            if (!identities.insert(u.context + '\1' + u.key + '\1' + u.plural).second) w.counts.add("duplicate_keys");
            if (u.source.empty() && !IsHeader(u)) w.counts.add("units_without_source");
            std::string flags, state;
            bool approved = false, frozen = false;
            const bool fuzzy = HasFlag(u.flags, "fuzzy");
            for (const auto& flag : SplitFlags(u.flags)) {
                if (flag == "approved" && !two) approved = true;
                else if (flag == "translate=no") frozen = true;
                else if (flag.starts_with("state=") && flag.size() > 6 && state.empty()
                    && (!two || flag == "state=initial" || flag == "state=translated" || flag == "state=reviewed" || flag == "state=final")) state = flag.substr(6);
                else AddFlag(flags, flag);
            }
            if (fuzzy && state.empty() && !two) state = reviewState;
            const bool target = !u.target.empty() || !state.empty();
            if (two) {
                out << "    <unit id=\"u" << std::to_string(++serial) << "\"";
                attribute("name", u.key);
                if (frozen) attribute("translate", "no");
                out << ">\n";
                if (!u.comment.empty() || !u.context.empty() || !u.plural.empty() || !flags.empty()) {
                    out << "      <notes>\n";
                    if (!u.context.empty()) element("        <note category=\"context\">", "</note>", u.context);
                    if (!u.plural.empty()) element("        <note category=\"plural-index\">", "</note>", u.plural);
                    if (!flags.empty()) element("        <note category=\"flags\">", "</note>", flags);
                    if (!u.comment.empty()) element("        <note>", "</note>", u.comment);
                    out << "      </notes>\n";
                }
                out << "      <segment";
                if (!state.empty()) attribute("state", state);
                out << ">\n";
                element("        <source>", "</source>", u.source);
                if (!u.target.empty()) element("        <target>", "</target>", u.target);
                out << "      </segment>\n    </unit>\n";
                continue;
            }
            out << "      <trans-unit";
            if (!u.key.empty() && used.insert(u.key).second) attribute("id", u.key);
            else {
                std::string id;
                do id = "u" + std::to_string(++serial);
                while (keys.contains(id));
                attribute("id", id);
                attribute("resname", u.key);
            }
            if (approved) attribute("approved", "yes");
            if (frozen) attribute("translate", "no");
            out << ">\n";
            element("        <source>", "</source>", u.source);
            if (target) {
                out << "        <target";
                if (!state.empty()) attribute("state", state);
                element(">", "</target>", u.target);
            }
            if (!u.context.empty() || !u.plural.empty() || !flags.empty()) {
                out << "        <context-group purpose=\"information\">\n";
                if (!u.context.empty()) element("          <context context-type=\"x-gettext-msgctxt\">", "</context>", u.context);
                if (!u.plural.empty()) element("          <context context-type=\"x-plural-index\">", "</context>", u.plural);
                if (!flags.empty()) element("          <context context-type=\"x-flags\">", "</context>", flags);
                out << "        </context-group>\n";
            }
            if (!u.comment.empty()) element("        <note>", "</note>", u.comment);
            out << "      </trans-unit>\n";
        }
        out << (two ? "  </file>\n</xliff>\n" : "    </body>\n  </file>\n</xliff>\n");
        w.report.emplace_back("xliff_version", two ? "2.0" : "1.2");
        w.report.emplace_back("units", std::to_string(w.units.size()));
        return FinishWrite(std::move(w), out.text());
    });
}
bool LooksLikeXliff(Bytes bytes) { return XmlRootName(SniffText(bytes, 16384)) == "xliff"; }
} // namespace arken::fmt::l10n
