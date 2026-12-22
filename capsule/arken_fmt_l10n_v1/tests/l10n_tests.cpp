#include "arken_fmt_l10n_v1/l10n.hpp"
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>

namespace {
namespace l10n = arken::fmt::l10n;
namespace registry = arken::file_conversion::v1::registry;
namespace tabular = arken::document::v1::tabular;
using Rows = std::vector<std::vector<std::string>>;
using namespace std::string_literals;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
registry::Bytes Raw(std::string_view text) { return std::as_bytes(std::span(text)); }
std::string Text(const std::vector<std::byte>& bytes) { return {reinterpret_cast<const char*>(bytes.data()), bytes.size()}; }
using Reader = registry::Decoded (*)(registry::Bytes, const registry::Limits&) noexcept;
using Writer = registry::Encoded (*)(const l10n::Table&, const l10n::WriteOptions&, const registry::Limits&) noexcept;
const Rows::value_type header{"key", "source", "target", "context", "comment", "plural_index", "flags"};
Rows Cells(const registry::Decoded& decoded) {
    Rows rows;
    const auto& table = registry::ModelAs<l10n::Table>(decoded.model);
    for (const auto& row : table.rows) {
        Check(row.size() == table.columns, "the table is not rectangular");
        auto& out = rows.emplace_back();
        for (const auto& cell : row) out.push_back(cell.value);
    }
    Check(!rows.empty() && rows.front() == header, "the header row is wrong");
    rows.erase(rows.begin());
    return rows;
}
l10n::Table Make(const Rows& rows) {
    l10n::Table table;
    for (const auto& row : rows) {
        auto& out = table.rows.emplace_back();
        for (const auto& value : row) out.push_back({value.empty() ? tabular::CellKind::empty : tabular::CellKind::text, value, {}});
        table.columns = std::max<std::uint64_t>(table.columns, row.size());
    }
    return table;
}
l10n::Table Full(Rows rows) {
    rows.insert(rows.begin(), header);
    return Make(rows);
}
std::string Show(const Rows& rows) {
    std::string out;
    for (const auto& row : rows) {
        for (const auto& cell : row) out += "[" + cell + "]";
        out += "\n";
    }
    return out;
}
std::string Count(const registry::Report& report, std::string_view name) {
    for (const auto& [k, v] : report)
        if (k == name) return v;
    return "";
}
registry::Report Reads(Reader read, std::string_view source, const Rows& expected, const std::string& what) {
    const auto decoded = read(Raw(source), {});
    Check(bool(decoded), what + ": rejected with " + (decoded ? "" : decoded.failure->code + " " + decoded.failure->message));
    const auto rows = Cells(decoded);
    Check(rows == expected, what + ": read\n" + Show(rows) + "expected\n" + Show(expected));
    Check(Count(decoded.report, "rows") == std::to_string(expected.size()), what + ": row count");
    return decoded.report;
}
void Refuses(Reader read, std::string_view source, std::string_view code, const std::string& what, const registry::Limits& limits = {}) {
    const auto decoded = read(Raw(source), limits);
    Check(!decoded && !decoded.model.value, what + ": accepted");
    Check(decoded.failure->code == code && !decoded.failure->message.empty(), what + ": failed with " + decoded.failure->code);
}
std::string Writes(Writer write, const l10n::Table& table, const l10n::WriteOptions& options = {}, registry::Report* report = nullptr) {
    const auto encoded = write(table, options, {});
    Check(bool(encoded), "write rejected with " + (encoded ? "" : encoded.failure->code + " " + encoded.failure->message));
    Check(write(table, options, {}).bytes == encoded.bytes, "writing is not deterministic");
    if (report) *report = encoded.report;
    return Text(encoded.bytes);
}
void WriteRefuses(Writer write, const l10n::Table& table, std::string_view code, const l10n::WriteOptions& options = {}, const registry::Limits& limits = {}) {
    const auto encoded = write(table, options, limits);
    Check(!encoded && encoded.bytes.empty(), "write accepted, expected " + std::string(code));
    Check(encoded.failure->code == code, "write failed with " + encoded.failure->code + ", expected " + std::string(code));
}
void Has(const std::string& text, std::string_view part) { Check(text.find(part) != std::string::npos, "missing '" + std::string(part) + "' in\n" + text); }

void Po() {
    const std::string source = "# Translator\n#\nmsgid \"\"\nmsgstr \"\"\n\"Language: pl\\n\"\n\"Content-Type: text/plain; charset=UTF-8\\n\"\n\n"
        "# note\n#. extracted\n#. # odd\n#: a.c:1 b.c:2\n#, fuzzy, c-format\n#| msgid \"old\"\nmsgctxt \"menu\"\nmsgid \"\"\n\"two \"\n\"lines\\n\"\n\"\\ttab \\\"q\\\" \\\\ \\101\\x42\"\nmsgstr \"ok\"\n"
        "msgid \"%d file\" msgid_plural \"%d files\"\nmsgstr[0] \"a\"\nmsgstr[1] \"b\"\nmsgstr [ 2 ] \"c\"\n\n# gone\n#~ msgid \"x\"\n#~ msgstr \"y\"\n\n#, fuzzy\n#~ msgid \"z\"\n#~ msgstr \"\"\n\nmsgid \"last\"\nmsgstr \"\"";
    const Rows expected{{"", "", "Language: pl\nContent-Type: text/plain; charset=UTF-8\n", "", "# Translator\n#", "", ""},
        {"two lines\n\ttab \"q\" \\ AB", "two lines\n\ttab \"q\" \\ AB", "ok", "menu", "# note\nextracted\n#. # odd\n#: a.c:1 b.c:2\n#| msgid \"old\"", "", "fuzzy, c-format"},
        {"%d file", "%d files", "a", "", "", "0", ""}, {"%d file", "%d files", "b", "", "", "1", ""}, {"%d file", "%d files", "c", "", "", "2", ""},
        {"last", "last", "", "", "", "", ""}};
    const auto report = Reads(l10n::ReadPo, source, expected, "PO");
    Check(Count(report, "obsolete_entries_dropped") == "2" && Count(report, "obsolete_comments_dropped") == "1" && Count(report, "language") == "pl", "PO report");
    const auto written = Writes(l10n::WritePo, Full(expected));
    Reads(l10n::ReadPo, written, expected, "PO round trip");
    Has(written, "#, fuzzy, c-format\n#| msgid \"old\"\nmsgctxt \"menu\"\nmsgid \"\"\n\"two lines\\n\"\n\"\\ttab");
    std::string crlf;
    for (const char c : source) crlf += c == '\n' ? "\r\n"s : std::string(1, c);
    Reads(l10n::ReadPo, crlf, expected, "PO with CRLF");
    std::string cr;
    for (const char c : source) cr += c == '\n' ? '\r' : c;
    Reads(l10n::ReadPo, cr, expected, "PO with CR only");
    registry::Report comments;
    Has(Writes(l10n::WritePo, Full({{"k", "", "v", "", "a\rb ", "", ""}}), {}, &comments), "#. ab\nmsgid");
    Check(Count(comments, "comments_adjusted") == "1", "PO comment change not reported");
    Reads(l10n::ReadPo, "\xEF\xBB\xBF" + source, expected, "PO with BOM");
    // Character encodings.
    const auto encoded = [](const std::string& charset, const std::string& text) {
        return "msgid \"\"\nmsgstr \"Content-Type: text/plain; charset=" + charset + "\\n\"\nmsgid \"k\"\nmsgstr \"" + text + "\"\n";
    };
    const auto one = [&](const std::string& charset, const std::string& text, const std::string& value) {
        const auto decoded = l10n::ReadPo(Raw(encoded(charset, text)));
        Check(bool(decoded) && Cells(decoded)[1][2] == value, "charset " + charset);
    };
    one("ISO-8859-1", "\xA4\xE9", "\xC2\xA4\xC3\xA9");
    one("iso-8859-15", "\xA4\xBD\\351", "\xE2\x82\xAC\xC5\x93\xC3\xA9");
    one("Windows-1252", "\x80\x92\xFF", "\xE2\x82\xAC\xE2\x80\x99\xC3\xBF");
    one("CHARSET", "abc", "abc");
    Refuses(l10n::ReadPo, encoded("windows-1252", "\x81"), "invalid_encoding", "unassigned Windows-1252 byte");
    Refuses(l10n::ReadPo, encoded("UTF-8", "\xE9"), "invalid_encoding", "invalid UTF-8");
    Refuses(l10n::ReadPo, encoded("UTF-8", "\\351"), "invalid_encoding", "escape that breaks UTF-8");
    Refuses(l10n::ReadPo, encoded("KOI8-R", "x"), "unsupported_charset", "KOI8-R");
    registry::Report changes;
    Has(Writes(l10n::WritePo, Full({{"", "", "Content-Type: text/plain; charset=ISO-8859-1\n", "", "", "", ""}}), {}, &changes), "charset=UTF-8\\n");
    Check(Count(changes, "header_charset_replaced") == "1", "charset replacement not reported");
    const std::pair<const char*, const char*> bad[] = {{"msgid \"a\"", "po_malformed"}, {"msgid \"a\"\nmsgstr", "po_malformed"}, {"msgid \"a\nmsgstr \"\"", "po_malformed"},
        {"msgstr \"a\"", "po_malformed"}, {"\"a\"", "po_malformed"}, {"msgid \"a\"\nmsgid \"b\"\nmsgstr \"\"", "po_malformed"}, {"msgid \"a\"\nmsgstr \"\\q\"", "po_malformed"},
        {"msgid \"a\"\nmsgstr[0] \"\"", "po_malformed"}, {"msgid \"a\"\nmsgid_plural \"b\"\nmsgstr \"\"", "po_malformed"}, {"msgid \"a\"\nmsgid_plural \"b\"\nmsgstr[1] \"\"", "po_malformed"},
        {"msgid \"a\"\nmsgstr \"\"\nmsgstr \"\"", "po_malformed"}, {"msgctxt \"a\"\nmsgctxt \"b\"\nmsgid \"a\"\nmsgstr \"\"", "po_malformed"}, {"domain \"x\"\nmsgid \"a\"\nmsgstr \"\"", "unsupported_variant"},
        {"# only\n", "no_entries"}, {"hello", "po_malformed"}, {"Hello", "po_malformed"}, {"msgid \"a\"\nmsgstr \"\\000\"", "po_malformed"}, {"\xFF\xFEm", "unsupported_charset"}};
    for (const auto& [text, code] : bad) Refuses(l10n::ReadPo, text, code, text);
    std::string many = "msgid \"a\"\nmsgid_plural \"b\"\n";
    for (int i = 0; i < 64; ++i) many += "msgstr[" + std::to_string(i) + "] \"x\"\n";
    Check(bool(l10n::ReadPo(Raw(many))), "64 plural forms rejected");
    Refuses(l10n::ReadPo, many + "msgstr[64] \"x\"\n", "plural_limit", "65 plural forms");
    // Tables from elsewhere: any column order, symbolic keys, named plurals, synthesized header.
    registry::Report report2;
    const auto other = Writes(l10n::WritePo, Make({{"Target", "note", " KEY ", "plural_index", "flags", "source"}, {"Hallo", "ignored", "greet", "", "state=needs-translation", "Hello"},
        {"viele", "", "n", "other", "", ""}, {"eins", "", "n", "one", "", ""}, {"", "", "", "", "", ""}}), {.language = "de"}, &report2);
    Has(other, "\"Language: de\\n\"");
    Has(other, "Plural-Forms: nplurals=2; plural=(n != 1);");
    Has(other, "#, fuzzy, state=needs-translation\nmsgctxt \"greet\"\nmsgid \"Hello\"\nmsgstr \"Hallo\"");
    Has(other, "msgid \"n\"\nmsgid_plural \"n\"\nmsgstr[0] \"eins\"\nmsgstr[1] \"viele\"");
    Check(Count(report2, "unknown_columns_ignored") == "1" && Count(report2, "empty_rows_skipped") == "1" && Count(report2, "keys_written_as_context") == "1"
        && Count(report2, "plural_categories_numbered") == "1" && Count(report2, "header_synthesized") == "true", "PO write report");
    const auto shared = Writes(l10n::WritePo, Full({{"n", "", "x", "", "", "", ""}, {"n", "", "a", "", "", "one", ""}, {"n", "", "b", "", "", "other", ""}}), {}, &report2);
    Has(shared, "msgid \"n\"\nmsgstr \"x\"\n\nmsgctxt \"plural\"\nmsgid \"n\"\nmsgid_plural \"n\"\nmsgstr[0] \"a\"\nmsgstr[1] \"b\"");
    Check(Count(report2, "contexts_added") == "1", "added context not reported");
    WriteRefuses(l10n::WritePo, Full({{"a", "", "", "", "", "", ""}, {"a", "", "", "", "", "", ""}}), "duplicate_key");
    WriteRefuses(l10n::WritePo, Full({{"a", "", "", "", "", "0", ""}, {"a", "", "", "", "", "2", ""}}), "plural_invalid");
    WriteRefuses(l10n::WritePo, Full({{"a", "", "", "", "", "0", ""}, {"a", "", "", "", "", "0", ""}}), "plural_invalid");
    WriteRefuses(l10n::WritePo, Full({{"a", "", "", "", "", "one", ""}, {"a", "", "", "", "", "one", ""}}), "plural_invalid");
    WriteRefuses(l10n::WritePo, Full({{"", "", "", "ctx", "", "", ""}}), "missing_key");
    WriteRefuses(l10n::WritePo, Full({{"a", "", "", "", "", "", ""}}), "invalid_options", {.language = "d e"});
}
std::string MakeMo(bool big, const std::vector<std::pair<std::string, std::string>>& entries, std::uint32_t revision = 0) {
    std::string out, pool;
    const auto word = [&](std::size_t v) {
        for (int i = 0; i < 4; ++i) out += static_cast<char>((v >> (big ? 24 - 8 * i : 8 * i)) & 0xFF);
    };
    const auto n = entries.size();
    word(0x950412DE); word(revision); word(n); word(28); word(28 + 8 * n); word(0); word(28 + 16 * n);
    for (const bool second : {false, true})
        for (const auto& e : entries) {
            const auto& text = second ? e.second : e.first;
            word(text.size());
            word(28 + 16 * n + pool.size());
            pool += text + '\0';
        }
    return out + pool;
}
void Mo() {
    const std::vector<std::pair<std::string, std::string>> entries{{"", "Content-Type: text/plain; charset=ISO-8859-1\nLanguage: de\n"}, {"%d file\0%d files"s, "%d Datei\0%d Dateien"s},
        {"menu\4Open", "\xD6" "ffnen"}};
    const Rows expected{{"", "", entries[0].second, "", "", "", ""}, {"%d file", "%d files", "%d Datei", "", "", "0", ""}, {"%d file", "%d files", "%d Dateien", "", "", "1", ""},
        {"Open", "Open", "\xC3\x96" "ffnen", "menu", "", "", ""}};
    for (const bool big : {false, true}) {
        const auto source = MakeMo(big, entries);
        const auto report = Reads(l10n::ReadMo, source, expected, "MO");
        Check(Count(report, "byte_order") == (big ? "big" : "little") && Count(report, "language") == "de", "MO report");
        for (std::size_t cut = 0; cut < source.size(); ++cut) {
            const auto partial = l10n::ReadMo(Raw(std::string_view(source).substr(0, cut)));
            Check(!partial && !partial.model.value, "truncated MO accepted");
        }
    }
    auto bad = MakeMo(false, entries);
    bad[0] = 'x';
    Refuses(l10n::ReadMo, bad, "wrong_magic", "MO magic");
    Refuses(l10n::ReadMo, MakeMo(false, entries, 2u << 16), "unsupported_variant", "MO revision");
    Refuses(l10n::ReadMo, MakeMo(false, {{"a", "b\0c"s}}), "mo_malformed", "NUL without a plural");
    Refuses(l10n::ReadMo, MakeMo(false, {{"a\0b\0c"s, "b"}}), "mo_malformed", "three originals");
    bad = MakeMo(false, entries);
    bad.back() = 'x';
    Refuses(l10n::ReadMo, bad, "mo_malformed", "unterminated string");
    bad = MakeMo(false, entries);
    bad[11] = '\x7F'; // two billion entries
    Refuses(l10n::ReadMo, bad, "truncated", "absurd count");
    // Many table entries that share one string must not multiply it past the model limit.
    std::string bomb = MakeMo(false, {{"k", std::string(100000, 'x')}});
    const std::size_t n = 3000, pool = 28;
    const auto word = [](std::size_t v) { return std::string{static_cast<char>(v & 0xFF), static_cast<char>((v >> 8) & 0xFF), static_cast<char>((v >> 16) & 0xFF), static_cast<char>(v >> 24)}; };
    std::string shared = "\xDE\x12\x04\x95"s + word(0) + word(n) + word(pool + 100001) + word(pool + 100001) + word(0) + word(0) + std::string(100000, 'x') + '\0';
    for (std::size_t i = 0; i < n; ++i) shared += word(100000) + word(pool);
    registry::Limits small;
    small.maximumModelBytes = 16u << 20;
    Refuses(l10n::ReadMo, shared, "model_limit", "shared-string bomb", small);
}
void Xliff() {
    const std::string source = "<?xml version=\"1.0\"?>\n<!-- c --><x:xliff version=\"1.2\" xmlns:x=\"urn:oasis:names:tc:xliff:document:1.2\" xmlns:o=\"urn:other\">\n"
        "<x:file original=\"a\" source-language=\"en-US\" target-language=\"de\" datatype=\"plaintext\"><x:header><x:note>n</x:note></x:header><x:body>\n"
        "<x:trans-unit id=\"1\" resname=\"hello\" approved=\"yes\" translate=\"no\"><x:source>Hi <x:g id=\"1\"><x:ph id=\"2\">%s</x:ph>!</x:g><x:x id=\"3\" equiv-text=\"{{n}}\"/></x:source>"
        "<x:seg-source>zz</x:seg-source><x:target state=\"final\">Hallo<![CDATA[ <b>]]>&#x20AC;</x:target><x:note>one</x:note><x:note from=\"dev\">two</x:note>"
        "<x:alt-trans><x:source>alt</x:source><x:target>alt</x:target></x:alt-trans><o:source>foreign</o:source></x:trans-unit>\n"
        "<x:group id=\"g\"><x:group restype=\"x-gettext-plurals\"><x:trans-unit id=\"7[0]\"><x:source>%d file</x:source><x:target>A</x:target></x:trans-unit>"
        "<x:trans-unit id=\"7[1]\"><x:source>%d files</x:source></x:trans-unit></x:group></x:group></x:body></x:file></x:xliff>\n";
    const Rows expected{{"hello", "Hi %s!{{n}}", "Hallo <b>\xE2\x82\xAC", "", "one\ntwo", "", "approved, translate=no, state=final"},
        {"%d file", "%d files", "A", "", "", "0", ""}, {"%d file", "%d files", "", "", "", "1", ""}};
    const auto report = Reads(l10n::ReadXliff, source, expected, "XLIFF 1.2");
    Check(Count(report, "inline_tags_reduced") == "3" && Count(report, "dropped_alt-trans_elements") == "1" && Count(report, "foreign_elements_dropped") == "1"
        && Count(report, "dropped_header_elements") == "1" && Count(report, "source_language") == "en-US" && Count(report, "target_language") == "de", "XLIFF report");
    Rows rich = expected;
    rich.push_back({"", "", "Language: pt_BR\n", "", "", "", ""});
    rich.push_back({"k\n\"&<", " a\tb\r\n ", "", "ctx", "", "", "fuzzy, c-format"});
    rich.push_back({"hello", "again", "x", "ctx", "", "", ""});
    const auto written = Writes(l10n::WriteXliff, Full(rich));
    Has(written, "target-language=\"pt-BR\"");
    Has(written, "state=\"needs-review-translation\"");
    Has(written, "resname=\"hello\"");
    Reads(l10n::ReadXliff, written, rich, "XLIFF 1.2 round trip");
    Rows two = rich;
    two[0][6] = "translate=no, approved, state=final"; // 2.0 has no approved attribute; it travels as a note
    const auto written2 = Writes(l10n::WriteXliff, Full(rich), {.language = "de", .sourceLanguage = "en", .xliff2 = true, .utf16 = false});
    Has(written2, "srcLang=\"en\" trgLang=\"de\"");
    auto again = l10n::ReadXliff(Raw(written2));
    Check(bool(again), "XLIFF 2.0 rejected");
    auto rows = Cells(again);
    Check(rows.size() == rich.size() && rows[0][6].find("approved") != std::string::npos && rows[0][6].find("state=final") != std::string::npos, "XLIFF 2.0 flags");
    rows[0][6] = rich[0][6];
    Check(rows == rich, "XLIFF 2.0 round trip changed\n" + Show(rows));
    const auto v2 = Reads(l10n::ReadXliff, "<xliff xmlns=\"urn:oasis:names:tc:xliff:document:2.0\" xmlns:m=\"urn:m\" version=\"2.0\" srcLang=\"en\"><file id=\"f\"><group id=\"g\"><unit id=\"u\"><m:x><source>no</source></m:x>"
        "<originalData><data id=\"d\">x</data></originalData><segment state=\"final\"><source>One<pc id=\"1\"> b</pc>.</source><target>Eins.</target></segment><ignorable><source> </source></ignorable>"
        "<segment state=\"final\"><source>Two<ph id=\"2\" equiv=\"%d\"/></source><target>Zwei</target></segment></unit></group></file></xliff>",
        {{"u", "One b. Two%d", "Eins. Zwei", "", "", "", "state=final"}}, "XLIFF 2.0 segments");
    Check(Count(v2, "segments_joined") == "2", "segments not counted");
    Reads(l10n::ReadXliff, "<xliff xmlns=\"urn:oasis:names:tc:xliff:document:2.0\" xmlns:p=\"urn:oasis:names:tc:xliff:pgs:1.0\" version=\"2.2\" srcLang=\"en\"><file id=\"f\"><unit id=\"u\" name=\"n\" p:switch=\"plural:c\">"
        "<segment p:case=\"0\"><source>none</source></segment><segment p:case=\"other\"><source><ph id=\"1\" disp=\"c\"/> files</source><target>x</target></segment></unit></file></xliff>",
        {{"n[0]", "none", "", "", "", "", ""}, {"n", "c files", "x", "", "", "other", ""}}, "XLIFF 2.2 plural cases");
    Reads(l10n::ReadXliff, "<xliff version=\"1.1\"><file original=\"a\"><body><trans-unit id=\"k\"><source>1</source></trans-unit></body></file><file original=\"b\"><body><trans-unit id=\"k\"><source>2</source></trans-unit></body></file></xliff>",
        {{"k", "1", "", "a", "", "", ""}, {"k", "2", "", "b", "", "", ""}}, "two files");
    const auto wrap = [](const std::string& body, const std::string& version = "1.2") { return "<xliff version=\"" + version + "\"><file original=\"a\"><body>" + body + "</body></file></xliff>"; };
    const std::string unit = "<trans-unit id=\"k\"><source>1</source></trans-unit>";
    Refuses(l10n::ReadXliff, wrap(unit, "3.0"), "unsupported_variant", "XLIFF 3");
    Refuses(l10n::ReadXliff, "<tmx/>", "not_xliff", "TMX");
    Refuses(l10n::ReadXliff, "<xliff version=\"1.2\"/>", "xliff_malformed", "no file");
    Refuses(l10n::ReadXliff, wrap("<trans-unit id=\"k\"/>"), "xliff_malformed", "no source");
    Refuses(l10n::ReadXliff, "<!DOCTYPE xliff [<!ENTITY a \"b\">]>" + wrap(unit), "xml_doctype", "DOCTYPE");
    Refuses(l10n::ReadXliff, wrap("<trans-unit id=\"k\"><source>&a;</source></trans-unit>"), "xml_entity", "entity");
    for (const std::string part : {"<a", "</b>", "<a b=c/>", "<a b=\"1\" b=\"2\"/>", "<a b=\"<\"/>", "&#0;", "&#xD800;", "&#x110000;", "&amp", "]]>", "<!-- a -- b -->", "<q:a/>", "<a q:b=\"\"/>", "<![CDATA[", "\x01", "<a b=\"1\"c=\"2\"/>", "\xEF\xBF\xBF"})
        Refuses(l10n::ReadXliff, wrap(part), "xml_malformed", part);
    Refuses(l10n::ReadXliff, wrap(unit) + "<a/>", "xml_malformed", "second root");
    const auto nested = [&](std::size_t n) {
        std::string body;
        for (std::size_t i = 0; i < n; ++i) body += "<group>";
        body += unit;
        for (std::size_t i = 0; i < n; ++i) body += "</group>";
        return wrap(body);
    };
    Check(bool(l10n::ReadXliff(Raw(nested(123)))), "nesting at the limit rejected"); // xliff, file, body, groups, trans-unit, source = 128
    Refuses(l10n::ReadXliff, nested(124), "xml_limit", "nesting over the limit");
    std::string attributes;
    for (int i = 0; i < 65; ++i) attributes += " a" + std::to_string(i) + "=\"\"";
    Refuses(l10n::ReadXliff, wrap("<x" + attributes + "/>"), "xml_limit", "65 attributes");
    std::string utf16 = "\xFF\xFE";
    for (const char c : "<?xml version=\"1.0\" encoding=\"UTF-16\"?>" + wrap(unit)) utf16 += {c, '\0'};
    Reads(l10n::ReadXliff, utf16, {{"k", "1", "", "", "", "", ""}}, "UTF-16 XLIFF");
    Reads(l10n::ReadXliff, "<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?>" + wrap("<trans-unit id=\"k\"><source>\xE9</source></trans-unit>"), {{"k", "\xC3\xA9", "", "", "", "", ""}}, "Latin-1 XLIFF");
    Refuses(l10n::ReadXliff, "<?xml version=\"1.0\" encoding=\"Shift_JIS\"?>" + wrap(unit), "unsupported_charset", "Shift_JIS");
    WriteRefuses(l10n::WriteXliff, Full({{"a", "\x01", "", "", "", "", ""}}), "unrepresentable_text");
    WriteRefuses(l10n::WriteXliff, Full({{"a", "b", "", "", "", "", ""}}), "invalid_options", {.language = "", .sourceLanguage = ""});
    const auto lost = Reads(l10n::ReadXliff, "<xliff version=\"2.2\" xmlns=\"urn:oasis:names:tc:xliff:document:2.2\" xmlns:pgs=\"urn:oasis:names:tc:xliff:pgs:1.0\" srcLang=\"en\"><!-- a --><file id=\"f\">stray"
        "<unit id=\"u\" pgs:switch=\"plural:n\"><ignorable><source>Lead</source></ignorable><segment pgs:case=\"other\"><source>x<!-- b -->y</source></segment></unit></file></xliff>",
        {{"u", "xy", "", "", "", "other", ""}}, "XLIFF losses");
    Check(Count(lost, "xml_comments_dropped") == "2" && Count(lost, "stray_text_dropped") == "1" && Count(lost, "dropped_ignorable_elements") == "1", "XLIFF losses not reported");
}
void Resx() {
    const std::string source = "<root><xsd:schema id=\"root\" xmlns:xsd=\"http://www.w3.org/2001/XMLSchema\"><xsd:element name=\"data\"/></xsd:schema><resheader name=\"resmimetype\"><value>text/microsoft-resx</value></resheader>"
        "<data name=\"A\" xml:space=\"preserve\"><value> x &lt;b&gt;\r\ny </value><comment>c</comment></data><data name=\"I\" type=\"System.Drawing.Bitmap, System.Drawing\" mimetype=\"m\"><value>AAAA</value></data>"
        "<data name=\"S\" type=\"System.String, mscorlib\"><value>s</value></data><metadata name=\"m\"><value>1</value></metadata><assembly alias=\"a\" name=\"b\"/></root>";
    const Rows expected{{"A", "", " x <b>\ny ", "", "c", "", ""}, {"S", "", "s", "", "", "", ""}};
    const auto report = Reads(l10n::ReadResx, source, expected, "RESX");
    Check(Count(report, "non_string_entries_dropped") == "1" && Count(report, "metadata_entries_dropped") == "1" && Count(report, "assembly_entries_dropped") == "1", "RESX report");
    registry::Report w;
    const auto written = Writes(l10n::WriteResx, Full(expected), {}, &w);
    Reads(l10n::ReadResx, written, expected, "RESX round trip");
    Has(written, "<resheader name=\"resmimetype\">\n    <value>text/microsoft-resx</value>");
    const auto fallback = Writes(l10n::WriteResx, Full({{"", "", "Language: de", "", "", "", ""}, {"k", "Source", "", "", "", "", "x"}, {"p", "s", "t", "c", "", "1", ""}}), {}, &w);
    Has(fallback, "name=\"k\" xml:space=\"preserve\">\n    <value>Source</value>");
    Has(fallback, "name=\"c|p[1]\"");
    Check(Count(w, "header_rows_dropped") == "1" && Count(w, "values_from_source") == "1" && Count(w, "sources_dropped") == "1" && Count(w, "flags_dropped") == "1"
        && Count(w, "plural_forms_joined_to_key") == "1" && Count(w, "contexts_joined_to_key") == "1", "RESX write report");
    Refuses(l10n::ReadResx, "<root><data><value/></data></root>", "resx_malformed", "nameless data");
    Refuses(l10n::ReadResx, "<root/>", "not_resx", "empty root");
    const auto lost = Reads(l10n::ReadResx, "<root><!-- a --><data name=\"k\"><!-- b --><value>x<!-- c -->y</value>stray</data></root>", {{"k", "", "xy", "", "", "", ""}}, "RESX comments");
    Check(Count(lost, "xml_comments_dropped") == "3" && Count(lost, "stray_text_dropped") == "1", "RESX losses not reported");
    Refuses(l10n::ReadResx, "<resources/>", "not_resx", "resources");
    Refuses(l10n::ReadResx, "<root><resheader name=\"resmimetype\"><value>text/other</value></resheader></root>", "unsupported_variant", "resmimetype");
    WriteRefuses(l10n::WriteResx, Full({{"a", "", "1", "", "", "", ""}, {"a", "", "2", "", "", "", ""}}), "duplicate_key");
    WriteRefuses(l10n::WriteResx, Full({{"", "s", "1", "", "", "", ""}}), "missing_key");
}
void Strings() {
    const std::string source = "/* File */\n\n// Second\n\"a \\\"b\\\"\" = \"x\\n\\t\\\\ \\U00e9\\UD83D\\UDE00 \xC3\xA9\\101\";\nplain.key='it''s';";
    Refuses(l10n::ReadStrings, source, "strings_malformed", "two adjacent strings");
    const auto good = source.substr(0, source.find("'it''s'")) + "'it s'; \"alone\"; /* end */";
    const Rows expected{{"a \"b\"", "", "x\n\t\\ \xC3\xA9\xF0\x9F\x98\x80 \xC3\xA9" "A", "", "File\nSecond", "", ""}, {"plain.key", "", "it s", "", "", "", ""}, {"alone", "", "alone", "", "", "", ""}};
    const auto report = Reads(l10n::ReadStrings, good, expected, "strings");
    Check(Count(report, "trailing_comments_dropped") == "1" && Count(report, "shorthand_entries") == "1", "strings report");
    for (const bool utf16 : {false, true}) {
        const auto written = Writes(l10n::WriteStrings, Full(expected), {.language = "", .sourceLanguage = "en", .xliff2 = false, .utf16 = utf16});
        Check(written.starts_with(utf16 ? "\xFF\xFE" : "/* File"), "strings encoding");
        Reads(l10n::ReadStrings, written, expected, "strings round trip");
        if (!utf16) continue;
        std::string swapped = written;
        for (std::size_t i = 0; i < swapped.size(); i += 2) std::swap(swapped[i], swapped[i + 1]);
        Reads(l10n::ReadStrings, swapped, expected, "big-endian strings");
        Reads(l10n::ReadStrings, std::string_view(swapped).substr(2), expected, "strings without BOM");
        Refuses(l10n::ReadStrings, std::string_view(written).substr(0, written.size() - 1), "invalid_encoding", "odd UTF-16");
    }
    registry::Report w;
    Has(Writes(l10n::WriteStrings, Full({{"k", "", "\x02", "", "a */ b", "", ""}}), {}, &w), "/* a * / b */\n\"k\" = \"\\U0002\";");
    Check(Count(w, "comments_adjusted") == "1", "comment change not reported");
    const std::pair<const char*, const char*> bad[] = {{"\"a\" = \"b\"", "strings_malformed"}, {"\"a\" \"b\";", "strings_malformed"}, {"\"a\" = ;", "strings_malformed"}, {"\"a", "strings_malformed"}, {"/* a", "strings_malformed"},
        {"\"a\" = {b = c;};", "unsupported_value"}, {"\"a\" = <00>;", "unsupported_value"}, {"bplist00", "unsupported_variant"}, {"<?xml version=\"1.0\"?><plist/>", "unsupported_variant"}, {"{a=b;}", "unsupported_variant"},
        {"\"a\" = \"\\U12\";", "strings_malformed"}, {"\"a\" = \"\\UD800\";", "strings_malformed"}, {"\"a\" = \"\\351\";", "unsupported_escape"}, {"\"a\" = \"\xE9\";", "invalid_encoding"}};
    for (const auto& [text, code] : bad) Refuses(l10n::ReadStrings, text, code, text);
}
void Android() {
    const std::string source = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<!-- licence -->\n<resources xmlns:xliff=\"urn:oasis:names:tc:xliff:document:1.2\" xmlns:tools=\"t\">\n<!-- one --><!-- two -->\n"
        "<string name=\"a\" translatable=\"false\" tools:ignore=\"x\">  It\\'s \n  <b>bold</b> <xliff:g id=\"n\">%1$s</xliff:g>\\n\\u00e9\\@  </string>\n<string name=\"q\">\"  two  spaces \"</string>\n<string name=\"r\">@string/a</string>"
        "<color name=\"c\">#fff</color>\n<string name=\"p\" product=\"tablet\" formatted=\"false\">T</string><string name=\"p\">D</string>\n"
        "<string-array name=\"arr\"><item>x</item><!-- why --><item><![CDATA[<i>y</i>]]></item></string-array><!-- n --><plurals name=\"f\"><item quantity=\"one\">1</item><item quantity=\"other\">n</item></plurals><item name=\"i\" type=\"string\">\\?i</item></resources>";
    const Rows expected{{"a", "", "It's bold %1$s\n\xC3\xA9@", "", "one\ntwo", "", "translate=no"}, {"q", "", "  two  spaces ", "", "", "", ""}, {"r", "", "@string/a", "", "", "", "reference"},
        {"p", "", "T", "", "", "", "product=tablet, formatted=false"}, {"p", "", "D", "", "", "", ""}, {"arr[0]", "", "x", "", "", "", "array"}, {"arr[1]", "", "<i>y</i>", "", "why", "", "array"},
        {"f", "", "1", "", "n", "one", ""}, {"f", "", "n", "", "", "other", ""}, {"i", "", "?i", "", "", "", ""}};
    const auto report = Reads(l10n::ReadAndroid, source, expected, "Android");
    Check(Count(report, "inline_tags_reduced") == "2" && Count(report, "other_resources_dropped") == "1" && Count(report, "attributes_dropped") == "1", "Android report");
    const auto written = Writes(l10n::WriteAndroid, Full(expected));
    Reads(l10n::ReadAndroid, written, expected, "Android round trip");
    Has(written, "<string name=\"q\">\"  two  spaces \"</string>");
    Has(written, "<string name=\"i\">\\?i</string>");
    registry::Report w;
    const auto other = Writes(l10n::WriteAndroid, Full({{"1 file!", "", "@home", "", "a -- b-", "", "x"}, {"1 file?", "", "y", "", "", "", ""}, {"n", "", "a", "", "", "0", ""}, {"n", "", "b", "", "", "1", ""}, {"n", "", "c", "", "", "2", ""}}), {}, &w);
    Has(other, "<!-- a - - b- -->\n    <string name=\"_1_file_\">\\@home</string>\n    <string name=\"_1_file__2\">y</string>");
    Has(other, "<item quantity=\"one\">a</item>\n        <item quantity=\"few\">b</item>\n        <item quantity=\"other\">c</item>");
    Check(Count(w, "names_rewritten") == "2" && Count(w, "plural_forms_named") == "1" && Count(w, "flags_dropped") == "1" && Count(w, "comments_adjusted") == "1", "Android write report");
    Check(bool(l10n::ReadAndroid(Raw(other))), "own output rejected");
    Refuses(l10n::ReadAndroid, "<resources><string>x</string></resources>", "android_malformed", "nameless string");
    Refuses(l10n::ReadAndroid, "<resources><plurals name=\"p\"><item quantity=\"some\">x</item></plurals></resources>", "android_malformed", "quantity");
    Refuses(l10n::ReadAndroid, "<resources><string name=\"a\">\\u12</string></resources>", "invalid_escape", "short escape");
    Refuses(l10n::ReadAndroid, "<manifest/>", "not_android_resources", "manifest");
    WriteRefuses(l10n::WriteAndroid, Full({{"a", "", "1", "", "", "", ""}, {"a", "", "2", "", "", "", ""}}), "duplicate_key");
    // A rewritten key must not take the name of a later valid key; a name cannot start with '-'.
    const auto names = Writes(l10n::WriteAndroid, Full({{"a b", "", "1", "", "", "", ""}, {"a_b", "", "2", "", "", "", ""}, {"-c", "", "3", "", "", "", ""}, {"p", "", "4", "", "", "one", ""},
        {"p", "", "5", "", "", "other", "fuzzy"}}), {}, &w);
    Has(names, "<string name=\"a_b_2\">1</string>\n    <string name=\"a_b\">2</string>\n    <string name=\"_-c\">3</string>");
    Check(Count(w, "names_rewritten") == "2" && Count(w, "flags_dropped") == "1", "Android names report");
    const auto lost = Reads(l10n::ReadAndroid, "<!-- l --><resources><string name=\"a\">x<!-- in -->y</string><plurals name=\"p\">stray<item quantity=\"other\">z</item></plurals></resources>",
        {{"a", "", "xy", "", "", "", ""}, {"p", "", "z", "", "", "other", ""}}, "Android comments");
    Check(Count(lost, "xml_comments_dropped") == "2" && Count(lost, "stray_text_dropped") == "1", "Android losses not reported");
    WriteRefuses(l10n::WriteAndroid, Full({{"a[1]", "", "1", "", "", "", "array"}}), "array_invalid");
    WriteRefuses(l10n::WriteAndroid, Full({{"a", "", "1", "", "", "x", ""}}), "plural_invalid");
}
void Arb() {
    const std::string source = "{\"@@locale\":\"de\", \"@@x\":[1,{\"a\":-0.5e3}], \"a\":\"H\\u00e9\\n{n}\\uD83D\\uDE00\", \"@a\":{\"description\":\"d\",\"context\":\"c\",\"placeholders\":{\"n\":{}},\"type\":\"text\"}, \"n\":5, \"@gone\":{}, \"b\":\"\"}";
    const Rows expected{{"@@locale", "", "de", "", "", "", ""}, {"a", "", "H\xC3\xA9\n{n}\xF0\x9F\x98\x80", "c", "d", "", ""}, {"b", "", "", "", "", "", ""}};
    const auto report = Reads(l10n::ReadArb, source, expected, "ARB");
    Check(Count(report, "non_string_entries_dropped") == "2" && Count(report, "placeholder_metadata_dropped") == "1" && Count(report, "metadata_attributes_dropped") == "1"
        && Count(report, "orphan_metadata_dropped") == "1" && Count(report, "language") == "de", "ARB report");
    Reads(l10n::ReadArb, Writes(l10n::WriteArb, Full(expected)), expected, "ARB round trip");
    const auto written = Writes(l10n::WriteArb, Full(expected), {.language = "fr"});
    Check(written.starts_with("{\n  \"@@locale\": \"fr\",\n  \"a\""), "language option ignored");
    Check(Writes(l10n::WriteArb, Full({})) == "{\n}\n", "empty ARB");
    for (const std::string text : {"{\"a\":\"b\",}", "{\"a\" \"b\"}", "{\"a\":\"b\"", "{\"a\":\"b\"} x", "{\"a\":01}", "{\"a\":\"\\uD800\"}", "{\"a\":tru}", "{\"a\":\"\n\"}", "{\"a\":[1,}}", "{\"a\":{\"b\"}}", "{,}"})
        Refuses(l10n::ReadArb, text, "json_malformed", text);
    Refuses(l10n::ReadArb, "[]", "not_arb", "array");
    // flutter/gallery's intl_en.arb repeats a key: the last one wins, as in every JSON reader.
    const auto repeated = Reads(l10n::ReadArb, "{\"a\":\"1\",\"@a\":{\"description\":\"x\",\"context\":\"y\"},\"b\":\"3\",\"a\":\"2\",\"@a\":{\"description\":\"z\"}}",
        {{"a", "", "2", "", "z", "", ""}, {"b", "", "3", "", "", "", ""}}, "ARB repeated key");
    Check(Count(repeated, "duplicate_keys_replaced") == "2", "ARB repeated key not reported");
    Refuses(l10n::ReadArb, "{\"a\":\"1\",\"a\":2}", "duplicate_key", "text replaced by a number");
    Check(bool(l10n::ReadArb(Raw("{\"a\":" + std::string(64, '[') + std::string(64, ']') + "}"))), "depth 64 rejected");
    Refuses(l10n::ReadArb, "{\"a\":" + std::string(65, '[') + std::string(65, ']') + "}", "json_limit", "depth 65");
    WriteRefuses(l10n::WriteArb, Full({{"@a", "", "1", "", "", "", ""}}), "invalid_key");
}
void Columns() {
    const Writer writers[] = {l10n::WritePo, l10n::WriteXliff, l10n::WriteResx, l10n::WriteStrings, l10n::WriteAndroid, l10n::WriteArb};
    for (const auto write : writers) {
        const bool xliff = write == static_cast<Writer>(l10n::WriteXliff);
        WriteRefuses(write, l10n::Table{}, "missing_header");
        WriteRefuses(write, Make({{"source", "target"}, {"a", "b"}}), "missing_column");
        WriteRefuses(write, Make({{"key", xliff ? "target" : "source"}, {"a", "b"}}), "missing_column");
        WriteRefuses(write, Make({{"key", "source", "target", "Key"}, {"a", "b", "c", "d"}}), "duplicate_column");
        WriteRefuses(write, Full({{"a", "\xFF", "b", "", "", "", ""}}), "invalid_text");
        const auto table = Full({{"a", "s", "t", "", "", "", ""}, {"b", "s2", "t2", "", "", "", ""}});
        const auto whole = write(table, {}, {});
        registry::Limits limits;
        limits.maximumOutputBytes = whole.bytes.size();
        Check(bool(write(table, {}, limits)), "output at the limit rejected");
        --limits.maximumOutputBytes;
        WriteRefuses(write, table, "output_limit", {}, limits);
        limits = {};
        limits.maximumItems = 2;
        Check(bool(write(table, {}, limits)), "rows at the limit rejected");
        limits.maximumItems = 1;
        WriteRefuses(write, table, "item_limit", {}, limits);
    }
    const auto message = l10n::WriteXliff(Make({{"key"}, {"a"}}));
    Check(message.failure->message.find("'source'") != std::string::npos, "the missing column is not named");
    registry::Report ragged;
    (void)Writes(l10n::WriteArb, Make({{"key", "target"}, {"a", "b", "c", ""}}), {}, &ragged);
    Check(Count(ragged, "cells_without_column_ignored") == "1", "cells beyond the header not reported");
}
void Registry() {
    registry::Registry formats;
    arken_fmt_l10n_register(formats);
    const std::string ids[] = {"po", "mo", "xliff", "resx", "strings", "androidxml", "arb"};
    Check(formats.formats().size() == 7, "format count");
    Check(formats.formatForFileName("Template.POT") == formats.format("po") && formats.formatForFileName("a.xlf") == formats.format("xliff")
        && !formats.formatForFileName("strings.xml") && !formats.formatForFileName("a.xml"), "file name lookup");
    for (const auto& sample : formats.samples()) {
        for (const auto& id : ids) {
            Check(formats.format(id)->sniff(sample.bytes) == (id == sample.format), "sniffing " + sample.format + " as " + id);
            if (id == "mo") continue;
            const auto converted = formats.convert(sample.format, id, sample.bytes);
            Check(bool(converted) && converted.mediaType == formats.format(id)->mediaType, sample.format + " sample to " + id + (converted ? "" : ": " + converted.failure->message));
            Check(formats.convert(sample.format, id, sample.bytes).bytes == converted.bytes, "conversion is not deterministic");
            // What was written is readable and stable.
            const auto again = formats.convert(id, id, converted.bytes);
            Check(bool(again) && again.bytes == converted.bytes, sample.format + " to " + id + " is not stable");
        }
        for (const auto& decoder : formats.decoders()) {
            if (decoder.format != sample.format) continue;
            registry::Limits limits;
            const auto rows = std::stoull(Count(decoder.run(sample.bytes, {}, limits).report, "rows"));
            limits.maximumItems = rows;
            Check(bool(decoder.run(sample.bytes, {}, limits)), "rows at the limit rejected");
            limits.maximumItems = rows - 1;
            Check(decoder.run(sample.bytes, {}, limits).failure->code == "item_limit", "row limit ignored");
            limits = {};
            limits.maximumModelBytes = 700;
            Check(decoder.run(sample.bytes, {}, limits).failure->code == "model_limit", "model limit ignored");
            limits = {};
            limits.maximumSourceBytes = sample.bytes.size() - 1;
            Check(decoder.run(sample.bytes, {}, limits).failure->code == "source_limit", "source limit ignored");
        }
    }
    const auto& po = formats.samples().front().bytes;
    registry::Options options;
    options.set("version", "2.0");
    Has(Text(formats.convert("po", "xliff", po, options).bytes), "trgLang=\"de\"");
    options.set("version", "3");
    Check(formats.convert("po", "xliff", po, options).failure->code == "invalid_options", "bad version accepted");
    registry::Options wide;
    wide.set("utf16", "true");
    Check(Text(formats.convert("po", "strings", po, wide).bytes).starts_with("\xFF\xFE"), "utf16 option ignored");
    Check(formats.convert("po", "resx", po, wide).failure->code == "invalid_options", "undeclared option accepted");
    Check(!formats.canConvert("po", "mo"), "MO must be read-only");
    // Sniffers must not claim neighbours.
    for (const std::string text : {"\"a\",\"b\"\n\"c\",\"d\"\n", "\"a\" = \"b\"\n", "{\"a\": 1, \"b\": \"@c\"}", "<html><body/></html>", "<root><item/></root>", "// js\nvar a = 1;\n", "/* css */ a { b: c }", "# comment\n", "plain"})
        for (const auto& id : ids) Check(!formats.format(id)->sniff(Raw(text)), id + " claims " + text);
}
// Truncation at every prefix and seeded mutations: a typed failure or a valid table that every
// writer handles; never a crash.
void Sweeps() {
    registry::Registry formats;
    arken_fmt_l10n_register(formats);
    const Writer writers[] = {l10n::WritePo, l10n::WriteXliff, l10n::WriteResx, l10n::WriteStrings, l10n::WriteAndroid, l10n::WriteArb};
    std::uint32_t seed = 20240607;
    const auto random = [&](std::size_t n) {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        return static_cast<std::size_t>(seed) % n;
    };
    std::size_t accepted = 0;
    const auto attempt = [&](const registry::Decoder& decoder, const std::string& bytes) {
        const auto decoded = decoder.run(Raw(bytes), {}, {});
        for (const auto& info : formats.formats()) (void)info.sniff(Raw(bytes));
        if (!decoded) {
            Check(!decoded.model.value && !decoded.failure->code.empty() && !decoded.failure->message.empty(), "untyped failure");
            return false;
        }
        (void)Cells(decoded);
        for (const auto write : writers) {
            const auto encoded = write(registry::ModelAs<l10n::Table>(decoded.model), {}, {});
            Check(bool(encoded) ? !encoded.bytes.empty() : !encoded.failure->code.empty(), "untyped write failure");
        }
        ++accepted;
        return true;
    };
    for (const auto& sample : formats.samples())
        for (const auto& decoder : formats.decoders()) {
            if (decoder.format != sample.format) continue;
            const auto text = Text(sample.bytes);
            const bool closed = sample.format != "po" && sample.format != "strings"; // those two are plain sequences of entries
            const auto end = text.find_last_not_of("\n");
            for (std::size_t cut = 0; cut < text.size(); ++cut) {
                const bool ok = attempt(decoder, text.substr(0, cut));
                Check(!ok || !closed || cut > end, "truncated " + sample.format + " accepted");
            }
            for (int round = 0; round < 1500; ++round) {
                auto bytes = text;
                for (std::size_t edits = 1 + random(4); edits > 0; --edits) {
                    const auto at = random(bytes.size());
                    switch (random(4)) {
                        case 0: bytes[at] = static_cast<char>(random(256)); break;
                        case 1: bytes[at] = "<>&\"'\\[]{}#;=/*~\n@?"[random(20)]; break;
                        case 2: bytes.erase(at, 1 + random(8)); break;
                        default: bytes.insert(at, bytes.substr(random(bytes.size()), 1 + random(40))); break;
                    }
                    if (bytes.empty()) bytes = "x";
                }
                attempt(decoder, bytes);
            }
        }
    Check(accepted > 1000, "the sweeps never reached the writers");
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) {
            std::printf("%s\n", std::string(l10n::revision).c_str());
            return 0;
        }
    try {
        Po();
        Mo();
        Xliff();
        Resx();
        Strings();
        Android();
        Arb();
        Columns();
        Registry();
        Sweeps();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("Localisation format checks passed: %u\n", checks);
    return 0;
}
