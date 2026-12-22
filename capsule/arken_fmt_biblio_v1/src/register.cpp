#include "internal.hpp"

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace biblio = arken::fmt::biblio;
namespace detail = arken::fmt::biblio::detail;
biblio::Limits Bounded(const registry::Limits& limits) {
    biblio::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumModelBytes = limits.maximumModelBytes;
    bounded.maximumItems = limits.maximumItems;
    return bounded;
}
registry::Decoded Decoded(biblio::ReadResult read) {
    if (!read) return registry::DecodeFailure(std::move(read.failure->code), std::move(read.failure->message));
    registry::Decoded result;
    result.report = std::move(read.report);
    result.model = registry::MakeModel(registry::kind::data, std::move(read.items));
    return result;
}
registry::Encoded Encoded(biblio::WriteResult written) {
    if (!written) return registry::EncodeFailure(std::move(written.failure->code), std::move(written.failure->message));
    registry::Encoded result;
    result.report = std::move(written.report);
    result.bytes = std::move(written.bytes);
    return result;
}
std::string_view Head(registry::Bytes bytes) {
    std::string_view text(reinterpret_cast<const char*>(bytes.data()), std::min<std::size_t>(bytes.size(), 65536));
    if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
    return text;
}
template <class Test> bool AnyLine(std::string_view text, Test test) {
    while (!text.empty()) {
        const auto end = std::min(text.find_first_of("\r\n"), text.size());
        if (test(text.substr(0, end))) return true;
        text.remove_prefix(std::min(end + 1, text.size()));
    }
    return false;
}
bool SniffBibtex(registry::Bytes bytes) {
    return AnyLine(Head(bytes), [](std::string_view line) {
        line = detail::Trim(line);
        if (line.empty() || line.front() != '@') return false;
        std::size_t end = 1;
        while (end < line.size() && end < 40 && detail::IsAlpha(line[end])) ++end;
        const auto type = detail::Lower(line.substr(1, end - 1));
        const auto rest = detail::Trim(line.substr(end));
        return !rest.empty() && (rest.front() == '{' || rest.front() == '(') && (!detail::BibtexToCslType(type).empty() || type == "string" || type == "preamble" || type == "xdata");
    });
}
bool SniffRis(registry::Bytes bytes) {
    return AnyLine(Head(bytes), [](std::string_view line) { return line.starts_with("TY  - ") && line.size() >= 8 && line[6] >= 'A' && line[6] <= 'Z'; });
}
bool SniffMedline(registry::Bytes bytes) {
    return AnyLine(Head(bytes), [](std::string_view line) { return line.starts_with("PMID- ") && line.size() > 6 && detail::IsDigit(line[6]); });
}
bool SniffCsl(registry::Bytes bytes) {
    const auto text = Head(bytes);
    const auto trimmed = detail::Trim(text);
    if (trimmed.empty() || (trimmed.front() != '[' && trimmed.front() != '{') || text.find("\"type\"") == std::string_view::npos) return false;
    for (const std::string_view name : {"\"date-parts\"", "\"container-title\"", "\"article-journal\"", "\"collection-title\"", "\"publisher-place\""})
        if (text.find(name) != std::string_view::npos) return true;
    return false;
}
bool SniffEndnote(registry::Bytes bytes) {
    const auto text = Head(bytes);
    return detail::Trim(text).starts_with("<") && text.find("<records>") != std::string_view::npos && text.find("<record>") != std::string_view::npos
        && (text.find("<ref-type") != std::string_view::npos || text.find("<source-app") != std::string_view::npos || text.find("<contributors>") != std::string_view::npos);
}
void Format(registry::Registry& target, std::string id, std::string name, std::vector<std::string> extensions, std::string mediaType, bool (*sniff)(registry::Bytes)) {
    registry::FormatInfo info;
    info.id = std::move(id);
    info.name = std::move(name);
    info.family = "bibliography";
    info.extensions = std::move(extensions);
    info.mediaType = std::move(mediaType);
    info.sniff = sniff;
    target.addFormat(std::move(info));
}
template <class Read> void Decoder(registry::Registry& target, std::string format, std::string notes, Read read, std::vector<registry::OptionSpec> options = {}) {
    registry::Decoder decoder;
    decoder.format = std::move(format);
    decoder.model = std::string(registry::kind::data);
    decoder.notes = std::move(notes);
    decoder.options = std::move(options);
    decoder.run = read;
    target.addDecoder(std::move(decoder));
}
template <class Write> void Encoder(registry::Registry& target, std::string format, std::string notes, bool lossy, Write write, std::vector<registry::OptionSpec> options = {}) {
    registry::Encoder encoder;
    encoder.format = std::move(format);
    encoder.model = std::string(registry::kind::data);
    encoder.notes = std::move(notes);
    encoder.lossy = lossy;
    encoder.options = std::move(options);
    encoder.run = write;
    target.addEncoder(std::move(encoder));
}
void Sample(registry::Registry& target, std::string format, std::string name, std::string_view text) {
    registry::Sample sample;
    sample.format = std::move(format);
    sample.name = std::move(name);
    const auto* data = reinterpret_cast<const std::byte*>(text.data());
    sample.bytes.assign(data, data + text.size());
    target.addSample(std::move(sample));
}
}

void arken_fmt_biblio_register(registry::Registry& target) {
    Format(target, "bibtex", "BibTeX / BibLaTeX bibliography", {"bib", "bibtex"}, "application/x-bibtex", SniffBibtex);
    Format(target, "ris", "RIS citations", {"ris"}, "application/x-research-info-systems", SniffRis);
    // The registry requires an extension for every format; "json" and "xml" belong to the generic formats.
    Format(target, "csljson", "CSL-JSON citations", {"csl.json", "csljson"}, "application/vnd.citationstyles.csl+json", SniffCsl);
    Format(target, "endnotexml", "EndNote XML export", {"endnote.xml", "endnotexml"}, "application/x-endnote+xml", SniffEndnote);
    Format(target, "medline", "MEDLINE / PubMed citations", {"nbib"}, "application/nbib", SniffMedline);

    Decoder(target, "bibtex", "BibTeX and BibLaTeX entries as a CSL-JSON array: @string macros, # concatenation, crossref and xdata, TeX accents and symbols to Unicode, name lists with particles and "
        "suffixes, month macros and EDTF dates. @preamble and @comment are skipped; fields without a CSL variable are kept in custom as \"bibtex:<field>\". Malformed entries are rejected with their line.",
        [](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
            biblio::BibtexReadOptions read;
            if (!options.boolean("keep_case_protection", read.keepCaseProtection)) return registry::DecodeFailure("invalid_options", "keep_case_protection must be true or false.");
            return Decoded(biblio::ReadBibtex(source, read, Bounded(limits)));
        },
        {{"keep_case_protection", "boolean", "false", "Keep {braced} capitals in titles as <span class=\"nocase\"> instead of plain text"}});
    Decoder(target, "ris", "RIS references (TY to ER) as a CSL-JSON array; tags without a CSL variable are kept in custom as \"ris:<tag>\". A last reference without ER is rejected as truncated.",
        [](registry::Bytes source, const registry::Options&, const registry::Limits& limits) { return Decoded(biblio::ReadRis(source, Bounded(limits))); });
    Decoder(target, "csljson", "CSL-JSON arrays, single items and {\"references\": [...]} or {\"items\": [...]} wrappers, validated and normalised (numbers to text, date text to date-parts). Unknown members are kept.",
        [](registry::Bytes source, const registry::Options&, const registry::Limits& limits) { return Decoded(biblio::ReadCslJson(source, Bounded(limits))); });
    Decoder(target, "endnotexml", "EndNote XML exports (xml/records/record) as a CSL-JSON array; style runs are flattened and other elements are kept in custom as \"endnote:<path>\".",
        [](registry::Bytes source, const registry::Options&, const registry::Limits& limits) { return Decoded(biblio::ReadEndnoteXml(source, Bounded(limits))); });
    Decoder(target, "medline", "PubMed/MEDLINE tagged records as a CSL-JSON array; tags without a CSL variable are kept in custom as \"medline:<tag>\".",
        [](registry::Bytes source, const registry::Options&, const registry::Limits& limits) { return Decoded(biblio::ReadMedline(source, Bounded(limits))); });

    Encoder(target, "bibtex", "BibTeX (default) or BibLaTeX entries from CSL-JSON shaped data, with the source citation keys. Variables without a BibTeX field are written as csl-<variable> fields; nested values that have no "
        "text form are dropped and reported. Data without bibliographic fields is rejected.", true,
        [](const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
            biblio::BibtexWriteOptions write;
            std::string dialect = "bibtex", encoding = "latex";
            if (!options.choice("dialect", {"bibtex", "biblatex"}, dialect)) return registry::EncodeFailure("invalid_options", "dialect must be bibtex or biblatex.");
            if (!options.choice("encoding", {"latex", "unicode"}, encoding)) return registry::EncodeFailure("invalid_options", "encoding must be latex or unicode.");
            if (!options.boolean("protect_case", write.protectCase)) return registry::EncodeFailure("invalid_options", "protect_case must be true or false.");
            write.biblatex = dialect == "biblatex";
            write.ascii = encoding == "latex";
            return Encoded(biblio::WriteBibtex(registry::ModelAs<biblio::Value>(model), write, Bounded(limits)));
        },
        {{"dialect", "choice:bibtex|biblatex", "bibtex", "Entry and field names"}, {"encoding", "choice:latex|unicode", "latex", "Write non-ASCII characters as TeX commands or as UTF-8"},
            {"protect_case", "boolean", "true", "Brace title words that hold capitals after their first letter"}});
    Encoder(target, "ris", "RIS references from CSL-JSON shaped data. Variables without a tag are written as notes \"{:variable: value}\" that this reader restores; nested values without a text form are dropped and reported.", true,
        [](const registry::Model& model, const registry::Options&, const registry::Limits& limits) { return Encoded(biblio::WriteRis(registry::ModelAs<biblio::Value>(model), Bounded(limits))); });
    Encoder(target, "csljson", "A validated CSL-JSON array, two-space indented, from CSL-JSON shaped data.", false,
        [](const registry::Model& model, const registry::Options&, const registry::Limits& limits) { return Encoded(biblio::WriteCslJson(registry::ModelAs<biblio::Value>(model), Bounded(limits))); });

    Sample(target, "bibtex", "article-and-crossref",
        "@string{cup = \"Cambridge University Press\"}\n"
        "@article{godel1931,\n  author = {Kurt G{\\\"o}del and van der Waerden, Bartel L.},\n  title = {{\\\"U}ber formal unentscheidbare S{\\\"a}tze der {PM}},\n"
        "  journal = {Monatshefte f{\\\"u}r Mathematik},\n  year = 1931,\n  month = dec,\n  volume = 38,\n  pages = {173--198},\n  doi = {10.1007/BF01700692}\n}\n"
        "@inproceedings{part, author = \"Doe, Jr., Jane\", title = \"A Part\", crossref = {whole}, pages = \"1--9\"}\n"
        "@proceedings{whole, title = {Proceedings of the Whole}, editor = {Roe, Richard}, publisher = cup # { and Friends}, year = {2001}}\n");
    Sample(target, "ris", "journal-article",
        "TY  - JOUR\r\nAU  - Marx, Karl\r\nAU  - Lindgren, Astrid\r\nTI  - Title of reference\r\nJF  - Lorem\r\nPY  - 2014\r\nDA  - 2014/03/07/\r\nVL  - 9\r\nIS  - 3\r\nSP  - 815\r\nEP  - 822\r\n"
        "KW  - Pippi\r\nKW  - Nordwind\r\nSN  - 1932-6208\r\nDO  - 10.1000/xyz123\r\nID  - marx2014\r\nER  - \r\n");
    Sample(target, "csljson", "article",
        "[{\"id\":\"doe2020\",\"type\":\"article-journal\",\"title\":\"An example\",\"author\":[{\"family\":\"Doe\",\"given\":\"Jane\"}],"
        "\"issued\":{\"date-parts\":[[2020,5,17]]},\"container-title\":\"Journal of Examples\",\"volume\":4,\"page\":\"1-12\"}]\n");
    Sample(target, "endnotexml", "journal-article",
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?><xml><records><record><source-app name=\"EndNote\" version=\"15.0\">EndNote</source-app><rec-number>7</rec-number><ref-type name=\"Journal Article\">17</ref-type>"
        "<contributors><authors><author><style face=\"normal\" font=\"default\" size=\"100%\">Chapman, A. G.</style></author></authors></contributors><titles><title><style face=\"normal\">On </style>"
        "<style face=\"italic\">Quercus</style></title><secondary-title><style face=\"normal\">Ecology</style></secondary-title></titles><pages>93-105</pages><volume>18</volume>"
        "<dates><year>1937</year><pub-dates><date>Jan</date></pub-dates></dates></record></records></xml>\n");
    Sample(target, "medline", "pubmed-record",
        "PMID- 20481061\nOWN - NLM\nIS  - 0955-2359 (Print)\nVI  - 20\nIP  - 4\nDP  - 2009 Nov-Dec\nTI  - From danger and motherhood to health and beauty: health advice for the factory\n"
        "      girl in early twentieth-century Britain.\nPG  - 454-81\nLID - 10.1000/abc123 [doi]\nFAU - Long, Vicky\nAU  - Long V\nLA  - eng\nPT  - Journal Article\nTA  - 20 Century Br Hist\nJT  - 20 century British history\n");
}
