#include "arken_fmt_l10n_v1/l10n.hpp"

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace l10n = arken::fmt::l10n;
using registry::OptionSpec;
using Reader = registry::Decoded (*)(registry::Bytes, const registry::Limits&) noexcept;
using Writer = registry::Encoded (*)(const l10n::Table&, const l10n::WriteOptions&, const registry::Limits&) noexcept;

void Format(registry::Registry& target, const char* id, const char* name, std::vector<std::string> extensions, const char* media,
            bool (*sniff)(registry::Bytes), Reader reader, const char* notes) {
    target.addFormat({id, name, "localisation", std::move(extensions), media, sniff});
    registry::Decoder decoder;
    decoder.format = id;
    decoder.model = std::string(registry::kind::table);
    decoder.notes = std::string("Columns key, source, target, context, comment, plural_index, flags. ") + notes;
    decoder.run = [reader](registry::Bytes source, const registry::Options&, const registry::Limits& limits) { return reader(source, limits); };
    target.addDecoder(std::move(decoder));
}
void Write(registry::Registry& target, const char* id, std::vector<OptionSpec> options, Writer writer, const char* notes) {
    registry::Encoder encoder;
    encoder.format = id;
    encoder.model = std::string(registry::kind::table);
    encoder.options = std::move(options);
    encoder.lossy = true;
    encoder.notes = std::string("Columns are found by header name, in any order; unknown ones are ignored and counted. ") + notes;
    encoder.run = [writer](const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
        l10n::WriteOptions write;
        const auto bad = [](const char* message) { return registry::EncodeFailure("invalid_options", message); };
        if (const auto text = options.text("language")) {
            if (text->empty()) return bad("language must be a language tag.");
            write.language = std::string(*text);
        }
        if (const auto text = options.text("source_language")) write.sourceLanguage = std::string(*text);
        std::string version = "1.2";
        if (!options.choice("version", {"1.2", "2.0"}, version)) return bad("version must be 1.2 or 2.0.");
        write.xliff2 = version == "2.0";
        if (!options.boolean("utf16", write.utf16)) return bad("utf16 must be true or false.");
        return writer(registry::ModelAs<l10n::Table>(model), write, limits);
    };
    target.addEncoder(std::move(encoder));
}
void Sample(registry::Registry& target, const char* format, const char* name, std::string_view text) {
    registry::Sample sample;
    sample.format = format;
    sample.name = name;
    const auto view = std::as_bytes(std::span(text));
    sample.bytes.assign(view.begin(), view.end());
    target.addSample(std::move(sample));
}
OptionSpec Language(const char* what) { return {"language", "text", "", what}; }
}

void arken_fmt_l10n_register(registry::Registry& target) {
    Format(target, "po", "gettext PO", {"po", "pot"}, "text/x-gettext-translation", l10n::LooksLikePo, l10n::ReadPo,
        "One row per message or plural form; the header entry has an empty key. UTF-8, ISO-8859-1/15 and Windows-1252. Obsolete entries are dropped and counted.");
    Write(target, "po", {Language("Language header field, for example de or pt_BR.")}, l10n::WritePo,
        "Needs key and target. UTF-8; a header is written when the table has none. A source that differs from its key becomes the msgid and the key its context.");
    Format(target, "mo", "gettext MO", {"mo"}, "application/x-gettext-mo", l10n::LooksLikeMo, l10n::ReadMo,
        "Both byte orders, revisions 0 and 1, contexts and plural forms.");
    Format(target, "xliff", "XLIFF", {"xlf", "xliff"}, "application/xliff+xml", l10n::LooksLikeXliff, l10n::ReadXliff,
        "Versions 1.0 to 1.2 and 2.0 to 2.2. Inline markup is reduced to its text; alternatives, skeletons and extensions are dropped; all counted.");
    Write(target, "xliff", {{"version", "choice:1.2|2.0", "1.2", "XLIFF version to write."}, Language("Target language, for example de."),
        {"source_language", "text", "en", "Source language."}}, l10n::WriteXliff,
        "Needs key and source. Context, plural index and flags travel in context groups (1.2) or categorised notes (2.0).");
    Format(target, "resx", ".NET resources (RESX)", {"resx"}, "application/x-microsoft-resx", l10n::LooksLikeResx, l10n::ReadResx,
        "String entries with their comments; the value is in target. Typed, binary and metadata entries are dropped and counted.");
    Write(target, "resx", {}, l10n::WriteResx, "Needs key and target; an empty target falls back to source. Plural forms become key[index].");
    Format(target, "strings", "Apple strings", {"strings"}, "text/x-apple-strings", l10n::LooksLikeStrings, l10n::ReadStrings,
        "UTF-8 and UTF-16 text form with comments and escapes; the value is in target. Binary and XML property lists are rejected.");
    Write(target, "strings", {{"utf16", "boolean", "false", "Write UTF-16LE with a byte order mark instead of UTF-8."}}, l10n::WriteStrings,
        "Needs key and target; an empty target falls back to source. Plural forms become key[index].");
    Format(target, "androidxml", "Android string resources", {"strings.xml"}, "application/xml", l10n::LooksLikeAndroid, l10n::ReadAndroid,
        "string, string-array (key[n], flag array) and plurals (plural_index is the quantity); the value is in target. Styling tags are reduced to their text and counted. Name the format explicitly: a plain .xml or strings.xml file name does not select it.");
    Write(target, "androidxml", {}, l10n::WriteAndroid,
        "Needs key and target; an empty target falls back to source. Keys that are not resource names are rewritten and counted.");
    Format(target, "arb", "Application Resource Bundle", {"arb"}, "application/arb+json", l10n::LooksLikeArb, l10n::ReadArb,
        "String entries; the @key description is the comment and its context the context; @@ attributes are rows. Other metadata is dropped and counted.");
    Write(target, "arb", {Language("The @@locale attribute, for example de.")}, l10n::WriteArb,
        "Needs key and target; an empty target falls back to source. Plural forms become key[index].");

    Sample(target, "po", "plural", "msgid \"\"\nmsgstr \"\"\n\"Language: de\\n\"\n\"Content-Type: text/plain; charset=UTF-8\\n\"\n"
        "\"Plural-Forms: nplurals=2; plural=(n != 1);\\n\"\n\n# Checked\n#. Button\n#: app.c:12\n#, fuzzy\nmsgctxt \"menu\"\nmsgid \"Open\"\nmsgstr \"\xC3\x96" "ffnen\"\n\n"
        "msgid \"%d file\"\nmsgid_plural \"%d files\"\nmsgstr[0] \"%d Datei\"\nmsgstr[1] \"%d Dateien\"\n");
    // Header entry and "Yes" -> "Ja", little-endian.
    constexpr char mo[] = "\xDE\x12\x04\x95\0\0\0\0\2\0\0\0\x1C\0\0\0\x2C\0\0\0\0\0\0\0\x3C\0\0\0"
        "\0\0\0\0\x3C\0\0\0\3\0\0\0\x3D\0\0\0\x27\0\0\0\x41\0\0\0\2\0\0\0\x69\0\0\0\0Yes\0Content-Type: text/plain; charset=UTF-8\0Ja";
    Sample(target, "mo", "basic", std::string_view(mo, sizeof mo));
    Sample(target, "xliff", "v12", "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<xliff xmlns=\"urn:oasis:names:tc:xliff:document:1.2\" version=\"1.2\">"
        "<file original=\"app\" source-language=\"en\" target-language=\"fr\" datatype=\"plaintext\"><body><group><trans-unit id=\"hello\">"
        "<source>Hello <g id=\"1\">world</g></source><target state=\"translated\">Bonjour le monde</target><note>Greeting</note></trans-unit></group></body></file></xliff>\n");
    Sample(target, "xliff", "v20", "<xliff xmlns=\"urn:oasis:names:tc:xliff:document:2.0\" version=\"2.0\" srcLang=\"en\" trgLang=\"fr\"><file id=\"f\">"
        "<unit id=\"hello\"><notes><note>Greeting</note></notes><segment><source>Hello</source><target>Bonjour</target></segment></unit></file></xliff>\n");
    Sample(target, "resx", "string", "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<root>\n  <resheader name=\"resmimetype\">\n    <value>text/microsoft-resx</value>\n  </resheader>\n"
        "  <data name=\"Hello\" xml:space=\"preserve\">\n    <value>Hallo &amp; Willkommen</value>\n    <comment>Greeting</comment>\n  </data>\n</root>\n");
    Sample(target, "strings", "comment", "/* Greeting */\n\"hello\" = \"Hallo \\\"Welt\\\"\\n\";\n");
    Sample(target, "androidxml", "kinds", "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<resources>\n    <!-- Greeting -->\n    <string name=\"hello\">Don\\'t panic</string>\n"
        "    <string-array name=\"days\">\n        <item>Mo</item>\n        <item>Di</item>\n    </string-array>\n"
        "    <plurals name=\"files\">\n        <item quantity=\"one\">%d Datei</item>\n        <item quantity=\"other\">%d Dateien</item>\n    </plurals>\n</resources>\n");
    Sample(target, "arb", "description", "{\n  \"@@locale\": \"de\",\n  \"hello\": \"Hallo {name}\",\n  \"@hello\": {\n    \"description\": \"Greeting\"\n  }\n}\n");
}
