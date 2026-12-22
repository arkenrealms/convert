#include "arken_fmt_ini_v1/ini.hpp"

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace ini = arken::fmt::ini;
using Specs = std::vector<registry::OptionSpec>;

ini::Limits Bounded(const registry::Limits& limits) {
    return {limits.maximumSourceBytes, limits.maximumOutputBytes, limits.maximumModelBytes, limits.maximumItems};
}
registry::Decoded Invalid(const std::string& name) {
    return registry::DecodeFailure("invalid_options", "Option '" + name + "' has an unsupported value.");
}
registry::Decoded Finish(ini::DecodeResult decoded) {
    if (!decoded) {
        std::string message(ini::ErrorMessage(decoded.error));
        if (decoded.line) message = "Line " + std::to_string(decoded.line) + ": " + message;
        return registry::DecodeFailure(std::string(ini::ErrorCode(decoded.error)), std::move(message));
    }
    registry::Decoded result;
    result.report = std::move(decoded.report);
    result.model = registry::MakeModel(registry::kind::data, std::move(decoded.value));
    return result;
}
// Sets `out` to the position of the option's text among `names`; false when it is not one of them.
template <class Enum>
bool Choose(const registry::Options& options, std::string_view name, std::initializer_list<std::string_view> names, Enum& out) {
    const auto text = options.text(name);
    if (!text) return true;
    unsigned index = 0;
    for (const auto candidate : names) {
        if (candidate == *text) {
            out = static_cast<Enum>(index);
            return true;
        }
        ++index;
    }
    return false;
}
registry::OptionSpec EncodingSpec(std::string description) {
    return {"encoding", "choice:auto|utf-8|iso-8859-1", "auto", std::move(description)};
}
registry::OptionSpec DuplicatesSpec(std::string value) {
    return {"duplicate_keys", "choice:error|last|array", std::move(value),
            "Repeated keys: a failure, the last value (dropped values are counted), or an array of the values."};
}

enum class Target { ini, properties, env };
void Encoder(registry::Registry& target, std::string format, Target kind, Specs extra, std::string notes) {
    registry::Encoder encoder;
    encoder.format = std::move(format);
    encoder.model = std::string(registry::kind::data);
    encoder.notes = std::move(notes);
    encoder.options = {
        {"flatten", "boolean", "true", "Join the names of nested objects into one key; false makes nesting a failure."},
        {"key_separator", "choice:dot|underscore|double_underscore", "dot", "What joins flattened names."},
        {"arrays", kind == Target::ini ? "choice:index|repeat|error" : "choice:index|error", "index",
         kind == Target::ini ? "Arrays as key.0, key.1, as repeated keys, or as a failure." : "Arrays as key.0, key.1, or as a failure."},
        {"null_values", kind == Target::properties ? "choice:empty|omit|error" : "choice:empty|omit|error|bare", "empty",
         "Null as an empty value, left out, a failure, or a key without a delimiter."}};
    for (auto& spec : extra) encoder.options.push_back(std::move(spec));
    encoder.run = [kind](const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
        ini::WriteOptions settings;
        const auto invalid = [](std::string_view name) {
            return registry::EncodeFailure("invalid_options", "Option '" + std::string(name) + "' has an unsupported value.");
        };
        if (!options.boolean("flatten", settings.flatten)) return invalid("flatten");
        std::string separator = "dot";
        if (!options.choice("key_separator", {"dot", "underscore", "double_underscore"}, separator)) return invalid("key_separator");
        settings.separator = separator == "dot" ? "." : separator == "underscore" ? "_" : "__";
        std::string arrays = "index", nulls = "empty";
        if (!options.choice("arrays", {"index", "error", "repeat"}, arrays) || (arrays == "repeat" && kind != Target::ini)) return invalid("arrays");
        settings.arrays = arrays == "index" ? ini::Arrays::index : arrays == "repeat" ? ini::Arrays::repeat : ini::Arrays::error;
        if (!options.choice("null_values", {"empty", "omit", "error", "bare"}, nulls) || (nulls == "bare" && kind == Target::properties))
            return invalid("null_values");
        settings.nulls = nulls == "empty" ? ini::Nulls::empty : nulls == "omit" ? ini::Nulls::omit
            : nulls == "error" ? ini::Nulls::error : ini::Nulls::bare;
        if (kind != Target::properties && !options.boolean("quote_all", settings.quoteAll)) return invalid("quote_all");
        if (kind == Target::ini && !options.boolean("compact", settings.compact)) return invalid("compact");
        if (kind == Target::ini && !options.boolean("indented_lines", settings.indentedLines)) return invalid("indented_lines");
        if (kind == Target::properties && !options.boolean("ascii", settings.ascii)) return invalid("ascii");
        if (kind == Target::env && !options.boolean("export", settings.exported)) return invalid("export");
        const auto& value = registry::ModelAs<ini::Value>(model);
        const auto bounded = Bounded(limits);
        auto encoded = kind == Target::ini ? ini::EncodeIni(value, settings, bounded)
            : kind == Target::properties ? ini::EncodeProperties(value, settings, bounded) : ini::EncodeEnv(value, settings, bounded);
        if (!encoded)
            return registry::EncodeFailure(std::string(ini::ErrorCode(encoded.error)), std::string(ini::ErrorMessage(encoded.error)));
        registry::Encoded result;
        const auto bytes = std::as_bytes(std::span(encoded.text));
        result.bytes.assign(bytes.begin(), bytes.end());
        result.report = std::move(encoded.report);
        return result;
    };
    target.addEncoder(std::move(encoder));
}
void TextDecoder(registry::Registry& target, std::string format, bool properties, std::string notes) {
    registry::Decoder decoder;
    decoder.format = std::move(format);
    decoder.model = std::string(registry::kind::data);
    decoder.notes = std::move(notes);
    decoder.options = {EncodingSpec(properties ? "auto reads UTF-8 (or UTF-16 with a byte order mark) and falls back to ISO-8859-1, as Java resource bundles do."
                                               : "auto reads UTF-8, or UTF-16 with a byte order mark."),
                       DuplicatesSpec("last")};
    decoder.run = [properties](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        ini::TextReadOptions settings;
        if (!Choose(options, "encoding", {"auto", "utf-8", "iso-8859-1"}, settings.encoding)) return Invalid("encoding");
        if (!Choose(options, "duplicate_keys", {"error", "last", "array"}, settings.duplicates)) return Invalid("duplicate_keys");
        return Finish(properties ? ini::DecodeProperties(source, settings, Bounded(limits)) : ini::DecodeEnv(source, settings, Bounded(limits)));
    };
    target.addDecoder(std::move(decoder));
}
void IniDecoder(registry::Registry& target) {
    registry::Decoder decoder;
    decoder.format = "ini";
    decoder.model = std::string(registry::kind::data);
    decoder.notes = "Sections become objects; keys before the first section stay at the top. '=' or ':' separates, ';' and '#' start comment "
                    "lines. Double quotes with escapes, single quotes literally; indented lines continue a value. Values stay text unless "
                    "typed_values is set. Names keep their case; [DEFAULT] and %(name)s references have no special meaning.";
    decoder.options = {
        EncodingSpec("auto reads UTF-8, or UTF-16 with a byte order mark."),
        {"typed_values", "boolean", "false", "Resolve unquoted true/false, yes/no, on/off and numbers."},
        DuplicatesSpec("error"),
        {"delimiters", "choice:both|equals|colon", "both", "Characters that separate a key from its value."},
        {"quotes", "choice:escapes|literal|keep", "escapes", "Double-quoted text: remove the quotes and decode escapes, remove the quotes only, or keep everything."},
        {"multiline", "boolean", "true", "A line indented more than its key continues the value."},
        {"inline_comments", "boolean", "false", "White space followed by ';' or '#' starts a comment after an unquoted value."},
        {"bracket_arrays", "boolean", "false", "key[] = value appends to an array named key."},
        {"allow_no_value", "boolean", "true", "A key without a delimiter reads as null instead of failing."}};
    decoder.run = [](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        ini::IniReadOptions settings;
        if (!Choose(options, "encoding", {"auto", "utf-8", "iso-8859-1"}, settings.encoding)) return Invalid("encoding");
        if (!Choose(options, "duplicate_keys", {"error", "last", "array"}, settings.duplicates)) return Invalid("duplicate_keys");
        if (!Choose(options, "delimiters", {"both", "equals", "colon"}, settings.delimiters)) return Invalid("delimiters");
        if (!Choose(options, "quotes", {"escapes", "literal", "keep"}, settings.quotes)) return Invalid("quotes");
        if (!options.boolean("typed_values", settings.typedValues)) return Invalid("typed_values");
        if (!options.boolean("multiline", settings.multiline)) return Invalid("multiline");
        if (!options.boolean("inline_comments", settings.inlineComments)) return Invalid("inline_comments");
        if (!options.boolean("bracket_arrays", settings.bracketArrays)) return Invalid("bracket_arrays");
        if (!options.boolean("allow_no_value", settings.allowNoValue)) return Invalid("allow_no_value");
        return Finish(ini::DecodeIni(source, settings, Bounded(limits)));
    };
    target.addDecoder(std::move(decoder));
}
void Sample(registry::Registry& target, std::string format, std::string name, std::string_view text) {
    const auto bytes = std::as_bytes(std::span(text));
    target.addSample({std::move(format), std::move(name), {bytes.begin(), bytes.end()}});
}
}

void arken_fmt_ini_register(registry::Registry& target) {
    // No signatures: these are plain text, and a guess would also claim TOML, YAML and shell files.
    target.addFormat({"ini", "INI configuration", "data", {"ini", "cfg"}, "text/plain", {}});
    target.addFormat({"properties", "Java properties", "data", {"properties"}, "text/x-java-properties", {}});
    target.addFormat({"env", "dotenv variables", "data", {"env"}, "text/plain", {}});

    IniDecoder(target);
    TextDecoder(target, "properties", true,
        "The java.util.Properties syntax: '=', ':' or white space separators, line continuations, \\t \\n \\r \\f and \\uXXXX escapes. "
        "Malformed \\u escapes and unpaired surrogates are rejected. Dotted keys stay flat.");
    TextDecoder(target, "env", false,
        "KEY=value lines with an optional export prefix, single and double quotes (escapes, line breaks) and comments, as python-dotenv "
        "reads them. ${NAME} references are kept as text. Lines that are not assignments are rejected.");

    Encoder(target, "ini", Target::ini,
        {{"quote_all", "boolean", "false", "Quote every value, not only those that need it."},
         {"compact", "boolean", "false", "Write key=value without spaces."},
         {"indented_lines", "boolean", "true", "Write multi-line text as indented lines where that is exact; false uses quoted text with \\n."}},
        "UTF-8, LF. Keys first, then one section per top-level object; deeper levels are flattened. Types become text.");
    Encoder(target, "properties", Target::properties,
        {{"ascii", "boolean", "true", "Write characters above U+007E as \\uXXXX; false writes UTF-8."}},
        "key=value lines escaped as java.util.Properties.store does, without its date comment. Types become text.");
    Encoder(target, "env", Target::env,
        {{"quote_all", "boolean", "false", "Quote every value, not only those that need it."},
         {"export", "boolean", "false", "Write export before each key."}},
        "UTF-8 KEY=value lines, quoted where needed. Names that are not shell identifiers are written and counted. Types become text.");

    Sample(target, "ini", "sections",
        "; sample\nname = demo\n\n[server]\nhost = localhost\nport: 8080\nbanner = \"hello\\tworld\"\npaths =\n\t/srv/a\n\t/srv/b\n\n[empty]\n");
    Sample(target, "properties", "escapes",
        "# sample\ngreeting=Gr\\u00fc\\u00dfe\npath : c\\:\\\\temp\nlist one,\\\n     two\n");
    Sample(target, "env", "quotes",
        "# sample\nexport HOST=localhost\nTITLE='a # b'\nTEXT=\"line one\\nline two\" # note\nEMPTY=\n");
}
