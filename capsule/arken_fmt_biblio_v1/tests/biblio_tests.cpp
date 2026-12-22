#include "arken_fmt_biblio_v1/biblio.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

// Without arguments: every check. Two further modes serve the oracle and corpus work in NOTES.md:
//   --convert FROM TO FILE [name=value ...]   converted bytes on stdout, the report on stderr
//   --corpus DIRECTORY                        reads every known file and checks the round trips
namespace {
namespace biblio = arken::fmt::biblio;
namespace registry = arken::file_conversion::v1::registry;
namespace models = arken::file_conversion::v1::models;
using biblio::Value;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
biblio::Bytes In(std::string_view s) { return {reinterpret_cast<const std::byte*>(s.data()), s.size()}; }
std::string Out(const std::vector<std::byte>& b) { return {reinterpret_cast<const char*>(b.data()), b.size()}; }
std::string Json(const Value& v) {
    const auto written = biblio::WriteCslJson(v);
    if (!written) throw std::runtime_error("CSL-JSON writer: " + written.failure->message);
    return Out(written.bytes);
}
std::string Compact(const Value& v) { // CSL-JSON without layout, for expected values
    const auto text = Json(v);
    std::string out;
    bool quoted = false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '"' && (i == 0 || text[i - 1] != '\\' || (i > 1 && text[i - 2] == '\\'))) quoted = !quoted;
        if (!quoted && (c == ' ' || c == '\n')) continue;
        out += c;
    }
    return out;
}
std::string Read(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}

int Convert(int argc, char** argv) {
    registry::Registry formats;
    arken_fmt_biblio_register(formats);
    registry::Options options;
    for (int i = 5; i < argc; ++i) {
        const std::string_view pair = argv[i];
        const auto at = pair.find('=');
        if (at != std::string_view::npos) options.set(std::string(pair.substr(0, at)), std::string(pair.substr(at + 1)));
    }
    const auto source = Read(argv[4]);
    const auto result = formats.convert(argv[2], argv[3], In(source), options);
    if (!result) {
        std::fprintf(stderr, "%s: %s\n", result.failure->code.c_str(), result.failure->message.c_str());
        return 1;
    }
    std::fwrite(result.bytes.data(), 1, result.bytes.size(), stdout);
    for (const auto& [name, value] : result.report) std::fprintf(stderr, "%s=%s\n", name.c_str(), value.c_str());
    return 0;
}
int Corpus(const char* root) {
    std::map<std::string, std::array<unsigned, 4>> counts; // files, read, references, round-trip differences
    std::vector<std::filesystem::path> files;
    for (auto it = std::filesystem::recursive_directory_iterator(root); it != std::filesystem::recursive_directory_iterator(); ++it) {
        if (it->path().filename() == ".git") it.disable_recursion_pending();
        else if (it->is_regular_file()) files.push_back(it->path());
    }
    std::sort(files.begin(), files.end());
    for (const auto& path : files) {
        const auto name = path.filename().string();
        const auto text = Read(path);
        const auto has = [&](std::string_view end) { return name.size() >= end.size() && name.compare(name.size() - end.size(), end.size(), end) == 0; };
        std::string kind = has(".bib") ? "bibtex" : has(".ris") ? "ris" : has(".csl.json") ? "csljson" : has(".xml") && text.find("<records>") != std::string::npos ? "endnotexml"
            : has(".nbib") || (has(".txt") && text.find("PMID") != std::string::npos) ? "medline" : "";
        if (kind.empty()) continue;
        auto& count = counts[kind];
        ++count[0];
        const auto read = kind == "bibtex" ? biblio::ReadBibtex(In(text)) : kind == "ris" ? biblio::ReadRis(In(text)) : kind == "csljson" ? biblio::ReadCslJson(In(text))
            : kind == "medline" ? biblio::ReadMedline(In(text)) : biblio::ReadEndnoteXml(In(text));
        if (!read) {
            std::printf("REJECTED %s: %s (%s)\n", path.c_str(), read.failure->message.c_str(), read.failure->code.c_str());
            continue;
        }
        ++count[1];
        count[2] += static_cast<unsigned>(read.items.array.size());
        const auto first = read.items.array.empty() ? std::string() : Json(read.items);
        if (first.empty()) continue;
        const auto same = [&](const char* what, const biblio::WriteResult& written, bool ris) {
            if (!written) {
                ++count[3];
                std::printf("UNWRITTEN %s as %s: %s\n", path.c_str(), what, written.failure->message.c_str());
                return;
            }
            const auto again = ris ? biblio::ReadRis(written.bytes) : biblio::ReadBibtex(written.bytes);
            // The second pass must be stable: what one conversion keeps, every later one keeps.
            const auto second = again ? (ris ? biblio::WriteRis(again.items) : biblio::WriteBibtex(again.items)) : biblio::WriteResult{};
            const auto third = again && second ? (ris ? biblio::ReadRis(second.bytes) : biblio::ReadBibtex(second.bytes)) : biblio::ReadResult{};
            const bool exact = kind == what && again && Json(again.items) == first;
            const bool stable = again && second && third && Json(third.items) == Json(again.items);
            if (!stable || (kind == what && !exact)) {
                ++count[3];
                std::printf("DIFFERS %s through %s%s\n", path.c_str(), what, again ? (stable ? "" : " (unstable)") : (" " + again.failure->message).c_str());
            }
        };
        same("bibtex", biblio::WriteBibtex(read.items), false);
        same("ris", biblio::WriteRis(read.items), true);
    }
    for (const auto& [kind, count] : counts)
        std::printf("%s: %u files, %u read, %u references, %u round-trip differences\n", kind.c_str(), count[0], count[1], count[2], count[3]);
    return 0;
}
constexpr std::string_view whole = R"bib(Text outside entries is a comment, name@example.org too.
@comment{ignored {nested} text}
@preamble{"\newcommand{\noopsort}[1]{}" # " more"}
@string(cup = "Cambridge UP")
@String{joe = {Journal of } # "Examples"}
%@book{commented, title={Out}}
@Article{key:1+a,
  Author    = {von der Berg, Jr., Hans and {World Health Org} and Charles Louis Xavier Joseph de la Vall{\'e}e Poussin and others},
  TITLE     = "The {DNA} of {\"O}ne: a {\em big} \textbf{thing} \& $x^2$ --- 50\% {``}quoted''",
  journal   = joe,
  year      = 2001, month = mar # "~7",
  volume    = {3}, number = 4, pages = {1--20},
  keywords  = {alpha, beta},
  doi       = {https://doi.org/10.1000/a_b},
  url       = {http://example.org/a\_b/\~{}c%20d},
  timestamp = {2020-01-01 \x},
  unknownmacro = foo,
}
@inproceedings{part, crossref = {WHOLE}, author = {Doe, Jane}, title = {Part}, pages = "5"}
@proceedings{whole, title = {Proceedings}, editor = {Roe, R.}, year = 1999, publisher = cup, isbn={1}, note={n}}
)bib";
void BibtexReading() {
    const auto read = biblio::ReadBibtex(In(whole));
    Check(bool(read), "BibTeX sample rejected: " + (read ? "" : read.failure->message));
    const std::string expected =
        R"j([{"id":"key:1+a","type":"article-journal","title":"The DNA of Öne: a <i>big</i> <b>thing</b> & x<sup>2</sup> — 50% “quoted”",)j"
        R"j("author":[{"family":"Berg","given":"Hans","dropping-particle":"von der","suffix":"Jr."},{"literal":"World Health Org"},)j"
        R"j({"family":"Vallée Poussin","given":"Charles Louis Xavier Joseph","dropping-particle":"de la"},{"literal":"others"}],)j"
        R"j("container-title":"Journal of Examples","issued":{"date-parts":[[2001,3,7]]},"volume":"3","issue":"4","page":"1-20","DOI":"10.1000/a_b",)j"
        R"j("URL":"http://example.org/a_b/~c%20d","keyword":"alpha, beta","custom":{"bibtex:timestamp":"2020-01-01 \\x","bibtex:unknownmacro":"foo"}},)j"
        R"j({"id":"part","type":"paper-conference","title":"Part","author":[{"family":"Doe","given":"Jane"}],"editor":[{"family":"Roe","given":"R."}],)j"
        R"j("container-title":"Proceedings","issued":{"date-parts":[[1999]]},"page":"5","publisher":"Cambridge UP","ISBN":"1","note":"n","custom":{"bibtex:crossref":"WHOLE"}},)j"
        R"j({"id":"whole","type":"book","title":"Proceedings","editor":[{"family":"Roe","given":"R."}],"issued":{"date-parts":[[1999]]},"publisher":"Cambridge UP","ISBN":"1","note":"n",)j"
        R"j("custom":{"bibtex:type":"proceedings"}}])j";
    Check(Compact(read.items) == expected, "BibTeX sample read as\n" + Compact(read.items));
    const auto has = [&](std::string_view name, std::string_view value) {
        return std::find(read.report.begin(), read.report.end(), std::pair(std::string(name), std::string(value))) != read.report.end();
    };
    Check(has("references", "3") && has("comments_skipped", "1") && has("preambles_skipped", "1") && has("macros", "2") && has("undefined_macro", "foo") && has("crossrefs_resolved", "1")
        && has("commented_entries_skipped", "1") && has("case_protection_dropped", "1"), "BibTeX report is incomplete");
    biblio::BibtexReadOptions keep;
    keep.keepCaseProtection = true;
    Check(Compact(biblio::ReadBibtex(In("@misc{a,title={The {DNA} of {it}}}"), keep).items).find(R"(The <span class=\"nocase\">DNA</span> of it)") != std::string::npos, "case protection lost");
}
std::string Tex(std::string_view raw, std::string_view field = "title", std::string_view variable = "title") {
    const auto read = biblio::ReadBibtex(In("@misc{a," + std::string(field) + "={" + std::string(raw) + "}}"));
    if (!read) throw std::runtime_error("rejected TeX " + std::string(raw) + ": " + read.failure->message);
    for (const auto& member : read.items.array[0].object)
        if (member.name == variable) return member.value.text;
    return "<none>";
}
void TexTables() {
    const std::pair<const char*, const char*> cases[] = {{R"(\'e\`e\^e\"e\~n\=a\.z)", "éèêëñāż"}, {R"(\'{e}{\'e}{\'{e}}\' e)", "éééé"}, {R"(\u{a}\v{c}\v s\H{o}\c{c}\c c\d{h}\k{a}\r{a}\b{d})", "ăčšőççḥąåḏ"},
        {R"({\'\i}\'{\i}\u{\i}\v{\j})", "ííĭǰ"}, {R"(\ss{}\ae\AE\oe\OE\aa\AA\o\O\l\L\dh\DH\th\TH\dj\ng)", "ßæÆœŒåÅøØłŁðÐþÞđŋ"}, {R"(\o re{\o}re {\O}re)", "øreøre Øre"},
        {R"(\'{\^e}\"{\'u})", "ế\xc3\xba\xcc\x88"}, {R"(a--b---c ``d'' `e' ?`f !`g)", "a–b—c “d” ‘e' ¿f ¡g"}, {R"(\& \% \$ \# \_ \{\})", "& % $ # _ {}"}, {R"(a~b\,c\ d\\e)", "a\u00a0b\u2009c d e"},
        {R"(\textit{a} \emph{b} {\bf c} {\it d e} f)", "<i>a</i> <i>b</i> <b>c</b> <i>d e</i> f"}, {R"(H\textsubscript{2}O 10\textsuperscript{3} \textsc{x})", "H<sub>2</sub>O 10<sup>3</sup> <span style=\"font-variant:small-caps;\">x</span>"},
        {R"($\alpha$-decay, $H_2O$, $10^{-3}$, $a \leq b$)", "α-decay, H<sub>2</sub>O, 10<sup>-3</sup>, a ≤b"}, {R"($\frac{1}{2}$ of it)", "$\\frac{1}{2}$ of it"}, {R"(costs $5 and $6)", "costs $5 and $6"},
        {R"(\textregistered\texttrademark\copyright\pounds\S\P\ldots\textbackslash\textasciitilde)", "®™©£§¶…\\~"}, {R"(\enquote{q} \enquote*{r} \url{u} \mbox{m n})", "“q” “r” u m n"}, {R"(\foo{bar} \baz x)", "\\foo{bar} \\baz x"},
        {R"(\href{http://a.b}{text})", "text (http://a.b)"}, {R"(\noopsort{1973}x)", "x"}, {R"({\relax Ch}ris)", "Chris"}, {"a\n   b\n\nc", "a b\nc"}, {R"(\"\i\~{}\^{})", "ï~^"}, {R"(\symbol{126}\discretionary{}{}{}x)", "~x"},
        {R"(\TeX\ and \LaTeX{} x)", "TeX and LaTeX x"}, {R"(\ensuremath{\beta} \texttimes)", "β ×"}, {R"(\textcommabelow{s}\ocirc{u}\t{oo})", "șůo͡o"}, {"\\", "\\"}, {R"(\'{})", "´"}};
    for (const auto& [raw, expected] : cases) Check(Tex(raw) == expected, "TeX " + std::string(raw) + " read as " + Tex(raw));
    // Everything the writer encodes comes back: every composed letter, every table symbol, every ASCII character.
    std::string all;
    const auto add = [&](char32_t v) {
        if (v < 0x80) all += static_cast<char>(v);
        else if (v < 0x800) {
            all += static_cast<char>(0xc0 | (v >> 6));
            all += static_cast<char>(0x80 | (v & 63));
        } else {
            all += static_cast<char>(0xe0 | (v >> 12));
            all += static_cast<char>(0x80 | ((v >> 6) & 63));
            all += static_cast<char>(0x80 | (v & 63));
        }
    };
    for (char32_t v = 0x21; v < 0x7f; ++v) {
        all += 'x';
        add(v);
        add(v);
    }
    for (const auto& [from, to] : {std::pair<char32_t, char32_t>{0xa1, 0x24f}, {0x300, 0x3ff}, {0x400, 0x45f}, {0x1e00, 0x1eff}, {0x2010, 0x2027}, {0x2030, 0x203a}, {0x20ac, 0x20ac}, {0x2190, 0x22ff}, {0x4e00, 0x4e20}})
        for (char32_t v = from; v <= to; ++v)
            if (v != 0xad) {
                all += 'y';
                add(v);
            }
    auto item = Value::Object();
    item.object.push_back({"id", Value::Text("a")});
    item.object.push_back({"type", Value::Text("book")});
    item.object.push_back({"title", Value::Text(all)});
    item.object.push_back({"note", Value::Text("first line\nsecond <i>italic {x}</i> <sup>2</sup> a<b & c>d </i> $x$ -- ''")});
    auto list = Value::Array();
    list.array.push_back(item);
    for (const bool ascii : {true, false})
        for (const bool protect : {true, false}) {
            biblio::BibtexWriteOptions options;
            options.ascii = ascii;
            options.protectCase = protect;
            const auto written = biblio::WriteBibtex(list, options);
            Check(bool(written), "BibTeX writer failed on the character sweep");
            const auto again = biblio::ReadBibtex(written.bytes);
            Check(again && Json(again.items) == Json(list), "a character changed through BibTeX: " + (again ? Json(again.items) : again.failure->message));
        }
    const auto text = Out(biblio::WriteBibtex(list).bytes);
    Check(text.find("{\\'i}") != std::string::npos && text.find("{$\\Omega$}") != std::string::npos, "TeX forms");
    Check(Tex("{~}x{\\_}y\\%20z", "url", "URL") == "~x_y%20z", "URL escapes");
}
void NameLists() {
    const auto names = [](std::string_view raw) {
        const auto read = biblio::ReadBibtex(In("@misc{a,author={" + std::string(raw) + "}}"));
        if (!read) throw std::runtime_error("names rejected: " + read.failure->message);
        const auto text = Compact(read.items);
        const auto from = text.find("\"author\":");
        return from == std::string::npos ? std::string() : text.substr(from + 9, text.size() - from - 11);
    };
    const std::pair<const char*, const char*> cases[] = {{"Donald E. Knuth", R"([{"family":"Knuth","given":"Donald E."}])"}, {"Knuth, Donald E.", R"([{"family":"Knuth","given":"Donald E."}])"},
        {"Ludwig van Beethoven", R"([{"family":"Beethoven","given":"Ludwig","dropping-particle":"van"}])"}, {"van Beethoven, Ludwig", R"([{"family":"Beethoven","given":"Ludwig","dropping-particle":"van"}])"},
        {"King, Jr, Martin Luther", R"([{"family":"King","given":"Martin Luther","suffix":"Jr"}])"}, {"Plato", R"([{"family":"Plato"}])"}, {"{Barnes and Noble}", R"([{"literal":"Barnes and Noble"}])"},
        {"{Barnes and Noble} and Doe, J", R"([{"literal":"Barnes and Noble"},{"family":"Doe","given":"J"}])"}, {"A B AND C D\n  and\tE F", R"([{"family":"B","given":"A"},{"family":"D","given":"C"},{"family":"F","given":"E"}])"},
        {R"({\'E}mile Zola and \'{e}lan Vital)", R"([{"family":"Zola","given":"Émile"},{"family":"Vital","dropping-particle":"élan"}])"}, {"{van Gogh}, Vincent", R"([{"family":"van Gogh","given":"Vincent"}])"},
        {"family=Berg, given=Hans, prefix=von, suffix=Jr", R"([{"family":"Berg","given":"Hans","dropping-particle":"von","suffix":"Jr"}])"}, {"Jean{-}Paul~Sartre", R"([{"family":"Sartre","given":"Jean-Paul"}])"},
        {"A and and B", R"([{"family":"A"},{"family":"B"}])"}, {"von und zu Stein", R"([{"family":"Stein","dropping-particle":"von und zu"}])"}, {" and ", ""}};
    for (const auto& [raw, expected] : cases) Check(names(raw) == expected, "names " + std::string(raw) + " read as " + names(raw));
    Check(Compact(biblio::ReadBibtex(In("@misc{a,author={van Dam, Jan},options={useprefix = true}}")).items).find(R"("non-dropping-particle":"van")") != std::string::npos, "useprefix ignored");
}
void Dates() {
    const auto issued = [](std::string_view fields, std::string_view key = "\"issued\":") {
        const auto read = biblio::ReadBibtex(In("@misc{a,title={t}," + std::string(fields) + "}"));
        if (!read) throw std::runtime_error("date rejected: " + read.failure->message);
        const auto text = Compact(read.items);
        const auto from = text.find(key);
        return from == std::string::npos ? std::string() : text.substr(from + key.size(), text.size() - from - key.size() - 2);
    };
    const std::pair<const char*, const char*> cases[] = {{"year=1999", R"({"date-parts":[[1999]]})"}, {"year={1999/2000}", R"({"date-parts":[[1999],[2000]]})"}, {"year={c. 1999}", R"({"date-parts":[[1999]],"circa":true})"},
        {"year={forthcoming}", R"({"literal":"forthcoming"})"}, {"year=1999,month=dec", R"({"date-parts":[[1999,12]]})"}, {"year=1999,month=\"7~\" # jan", R"({"date-parts":[[1999,1,7]]})"},
        {"year=1999,month={May--June}", R"({"date-parts":[[1999,5],[1999,6]]})"}, {"year=1999,month=3,day=4", R"({"date-parts":[[1999,3,4]]})"}, {"year=1999,month={Spring}", R"({"date-parts":[[1999]],"season":1})"},
        {"date={2001-02-03}", R"({"date-parts":[[2001,2,3]]})"}, {"date={2001-02/2001-05~}", R"({"date-parts":[[2001,2],[2001,5]],"circa":true})"}, {"date={-0043}", R"({"date-parts":[[-44]]})"},
        {"date={2001/..}", R"({"date-parts":[[2001],[0]]})"}, {"date={2001-23}", R"({"date-parts":[[2001]],"season":3})"}, {"date={2001-02-03T10:00:00}", R"({"date-parts":[[2001,2,3]]})"}};
    for (const auto& [fields, expected] : cases) Check(issued(fields) == expected, "date " + std::string(fields) + " read as " + issued(fields));
    Check(issued("urldate={2010-01-02}", "\"accessed\":") == R"({"date-parts":[[2010,1,2]]})", "urldate lost");
}
void BibtexRejections() {
    const auto code = [](std::string_view text, biblio::Limits limits = {}) {
        const auto read = biblio::ReadBibtex(In(text), {}, limits);
        return read ? std::string("accepted") : read.failure->code;
    };
    const std::pair<const char*, const char*> cases[] = {{"@article{a, title={x}", "truncated"}, {"@article{a, title={x", "truncated"}, {"@article{a, title=\"x", "truncated"}, {"@article{a", "truncated"}, {"@article", "truncated"},
        {"@article{a, title=}", "syntax_error"}, {"@article{a, title {x}}", "syntax_error"}, {"@article{a, title=\"x}\"}", "syntax_error"}, {"@book{a, title={x})", "syntax_error"}, {"just text", "no_entries"},
        {"@comment{x}", "no_entries"}, {"@string{a={b}}", "no_entries"}, {"", "empty_source"}, {"@article(a, title={x})", "accepted"}, {"@article{a, title={x} year=2000}", "accepted"}, {"@article{title={x}}", "accepted"},
        {"@article{a,,title={x},,}", "accepted"}, {"@article{a}", "accepted"}, {"@newtype{a,title={x}}", "accepted"}, {"@comment{open\n@book{b,title={x}}", "accepted"}};
    for (const auto& [text, expected] : cases) Check(code(text) == expected, std::string(text) + " gives " + code(text));
    Check(code(std::string("@book{a,title={x") + '\0' + "}}") == "binary_content", "NUL accepted");
    Check(Compact(biblio::ReadBibtex(In("@book{a,title={caf\xe9}}")).items).find("café") != std::string::npos, "Windows-1252 text not decoded");
    const auto deep = [](unsigned n) { return "@book{a,title={" + std::string(n, '{') + "x" + std::string(n, '}') + "}}"; };
    biblio::Limits limits;
    Check(code(deep(64)) == "accepted" && code(deep(65)) == "nesting_limit" && code(deep(200000)) == "nesting_limit", "brace depth boundary");
    std::string accents = "@book{a,title={";
    for (int i = 0; i < 100000; ++i) accents += "\\'";
    Check(code(accents + "}}") == "nesting_limit", "accent recursion is not bounded");
    limits = {};
    limits.maximumEntries = 2;
    Check(code("@a{x,b={c}}@a{y,b={c}}", limits) == "accepted" && code("@a{x,b={c}}@a{y,b={c}}@a{z,b={c}}", limits) == "entry_limit", "entry limit boundary");
    limits = {};
    limits.maximumFieldBytes = 8;
    Check(code("@a{x,b={12345678}}", limits) == "accepted" && code("@a{x,b={123456789}}", limits) == "field_limit" && code("@a{x,b={12345} # {6789}}", limits) == "field_limit", "field limit boundary");
    std::string bomb = "@string{a={0123456789}}"; // doubling macros
    for (int i = 0; i < 40; ++i) bomb += "@string{a=a # a}";
    Check(code(bomb + "@book{x,title=a}") == "field_limit", "macro expansion is not bounded");
    std::string many = "@string{m={" + std::string(1 << 20, 'x') + "}}";
    for (int i = 0; i < 2000; ++i) many += "@book{k" + std::to_string(i) + ",title=m}";
    Check(code(many) == "model_limit", "repeated expansion is not bounded");
    limits = {};
    limits.maximumFieldsPerEntry = 3;
    Check(code("@a{x,b={},c={},d={}}", limits) == "accepted" && code("@a{x,b={},c={},d={},e={}}", limits) == "field_limit", "fields per entry boundary");
    limits = {};
    limits.maximumSourceBytes = 10;
    Check(code("@book{abc}", limits) == "accepted" && code("@book{abcd}", limits) == "source_limit", "source limit boundary");
    Check(Compact(biblio::ReadBibtex(In("@article{a,title={A},crossref={p}}@periodical{p,title={P},year=2001}")).items).find(R"("title":"A","container-title":"P","issued":{"date-parts":[[2001]]})") != std::string::npos, "periodical cross-reference");
    // Cross-reference cycles end.
    Check(code("@book{a,crossref={b}}@book{b,crossref={a}}@book{c,crossref={c}}@book{d,crossref={none}}") == "accepted", "cross-reference cycle");
}
void BibtexWriting() {
    const std::string source = R"j([{"id":"a b,c","type":"article-journal","title":"mRNA in <i>E. coli</i> & Ünï","author":[{"family":"Berg","given":"Hans","dropping-particle":"von","suffix":"Jr."},{"literal":"World, Inc"},
        {"family":"Dam","non-dropping-particle":"van","given":"Jan"},{"family":"Ibn Sina"},{"literal":"others"}],"container-title":"J. Ex.","issued":{"date-parts":[["2001","3",7]]},"volume":3,"issue":"4","page":"1-20","DOI":"10.1/x_y",
        "URL":"http://x.org/{a","medium":"print","original-author":[{"family":"X","given":"Y"}],"submitted":{"date-parts":[[2000,1]]},"custom":{"bibtex:file":"C\\:a.pdf","ris:U1":["p","q"],"deep":{"a":[1]}}},
        {"id":"A_B_C","type":"song","title":"S","issued":{"literal":"no date"}},{"id":"t","type":"thesis","genre":"Master's thesis","publisher":"MIT","issued":{"date-parts":[[2001],[2002]],"circa":true}},{"type":"webpage","title":"Page","author":[{"family":"Müller"}],"issued":"2019-05-01"}])j";
    const auto read = biblio::ReadCslJson(In(source));
    Check(bool(read), "CSL source rejected: " + (read ? "" : read.failure->message));
    const auto written = biblio::WriteBibtex(read.items);
    const std::string expected = R"bib(@article{a_b_c,
  author = {von Berg, Jr., Hans and {World, Inc} and van Dam, Jan and Ibn Sina, and others},
  options = {useprefix=true},
  title = {{mRNA} in \emph{E. coli} \& {\"U}n{\"i}},
  journal = {J. Ex.},
  year = {2001},
  month = mar,
  day = {7},
  volume = {3},
  number = {4},
  pages = {1--20},
  doi = {10.1/x_y},
  url = {http://x.org/%7Ba},
  csl-medium = {print},
  csl-original-author = {X, Y},
  csl-submitted = {2000-01},
  file = {C\:a.pdf},
  ris:u1 = {p; q}
}

@music{A_B_C-2,
  title = {S},
  year = {no date}
}

@mastersthesis{t,
  date = {2001~/2002},
  year = {2001},
  school = {MIT}
}

@online{muller2019,
  author = {M{\"u}ller},
  title = {Page},
  year = {2019},
  month = may,
  day = {1}
}
)bib";
    Check(written && Out(written.bytes) == expected, "BibTeX written as\n" + (written ? Out(written.bytes) : written.failure->message));
    Check(std::find(written.report.begin(), written.report.end(), std::pair<std::string, std::string>("dropped_field", "deep")) != written.report.end(), "dropped member not reported");
    biblio::BibtexWriteOptions biblatex;
    biblatex.biblatex = true;
    biblatex.ascii = false;
    const auto modern = Out(biblio::WriteBibtex(read.items, biblatex).bytes);
    Check(modern.find("journaltitle = {J. Ex.}") != std::string::npos && modern.find("date = {2001-03-07}") != std::string::npos && modern.find("Ünï") != std::string::npos && modern.find("@thesis{t") != std::string::npos
        && modern.find("institution = {MIT}") != std::string::npos, "BibLaTeX written as\n" + modern);
    biblio::Limits limits;
    limits.maximumOutputBytes = expected.size();
    Check(bool(biblio::WriteBibtex(read.items, {}, limits)), "output limit boundary");
    --limits.maximumOutputBytes;
    Check(biblio::WriteBibtex(read.items, {}, limits).failure->code == "output_limit", "output limit ignored");
    Check(biblio::WriteBibtex(Value::Array()).failure->code == "no_entries", "empty bibliography written");
}
void Ris() {
    const std::string source = "\xef\xbb\xbfProvider: X\r\n1.\r\nTY  - JOUR\r\nAU  - Marx, Karl, Jr.\r\nA1  - World Health Organization\r\nED  - Ed, It\r\nT1  - A title\r\n that wraps\r\nT2  - Full Journal\r\nJO  - F. J.\r\nPY  - 2014\r\nDA  - 2014/03/07/\r\n"
        "VL  - 9\r\nIS  - 3\r\nSP  - 815\r\nEP  - 822\r\nKW  - a, b\r\nKW  - c\r\nSN  - 1932-6208\r\nDO  - doi:10.1/x\r\nUR  - http://a\r\nUR  - http://b\r\nAB  - One.\r\nTwo.\r\nN1  - note\r\nC1  - x\r\nXX  - y\r\nER  - \r\n\r\n"
        "TY  - BOOK\r\nTI  - B\r\nT2  - Series\r\nY1  - 1999///Spring\r\nSN  - 978-3-16-148410-0\r\nER  -\r\nTY  - WHAT\r\nTI  - C\r\nPY  - soon\r\nER  - ";
    const auto read = biblio::ReadRis(In(source));
    const std::string expected = R"j([{"id":"marx2014","type":"article-journal","author":[{"family":"Marx","given":"Karl","suffix":"Jr."},{"literal":"World Health Organization"}],"editor":[{"family":"Ed","given":"It"}],)j"
        R"j("title":"A title that wraps","container-title":"Full Journal","container-title-short":"F. J.","issued":{"date-parts":[[2014,3,7]]},"volume":"9","issue":"3","page":"815-822","DOI":"10.1/x","URL":"http://a","ISSN":"1932-6208",)j"
        R"j("keyword":"a, b; c","abstract":"One.\nTwo.","note":"note","custom":{"ris:C1":"x","ris:UR":"http://b","ris:XX":"y"}},)j"
        R"j({"id":"b1999","type":"book","title":"B","collection-title":"Series","issued":{"date-parts":[[1999]],"season":1},"ISBN":"978-3-16-148410-0"},)j"
        R"j({"id":"c","type":"document","title":"C","issued":{"literal":"soon"},"custom":{"ris:TY":"WHAT"}}])j";
    Check(read && Compact(read.items) == expected, "RIS read as\n" + (read ? Compact(read.items) : read.failure->message));
    const auto written = biblio::WriteRis(read.items);
    const auto again = biblio::ReadRis(written.bytes);
    Check(again && Json(again.items) == Json(read.items), "RIS round trip changed\n" + Out(written.bytes));
    Check(Out(written.bytes).starts_with("TY  - JOUR\r\nAU  - Marx, Karl, Jr.\r\n") && Out(written.bytes).find("SP  - 815\r\nEP  - 822\r\n") != std::string::npos, "RIS layout");
    // Variables without a tag come back from "{:variable: value}" notes.
    const std::string rare = R"([{"id":"x","type":"interview","title":"T","author":[{"family":"A","given":"B"}],"director":[{"family":"D","given":"E"}],"issued":{"date-parts":[[2001],[2002]]},"medium":"tape","custom":{"bibtex:file":"f.pdf"}}])";
    const auto model = biblio::ReadCslJson(In(rare));
    const auto back = biblio::ReadRis(biblio::WriteRis(model.items).bytes);
    Check(back && Compact(back.items).find(R"("director":[{"family":"D","given":"E"}])") != std::string::npos && Compact(back.items).find(R"("type":"interview")") != std::string::npos
        && Compact(back.items).find(R"("date-parts":[[2001],[2002]])") != std::string::npos && Compact(back.items).find(R"("medium":"tape")") != std::string::npos && Compact(back.items).find(R"("bibtex:file":"f.pdf")") != std::string::npos,
        "RIS extension notes lost: " + Out(biblio::WriteRis(model.items).bytes));
    // A line of text that looks like a tag stays text.
    const auto tricky = biblio::ReadCslJson(In(R"([{"id":"x","type":"book","title":"T","abstract":"a\nER  - \nTY  - BOOK\n\nb"}])"));
    Check(Json(biblio::ReadRis(biblio::WriteRis(tricky.items).bytes).items) == Json(biblio::ReadCslJson(In(R"([{"id":"x","type":"book","title":"T","abstract":"a\nER  -\nTY  - BOOK\n\nb"}])")).items), "tag-like text broke the record");
    Check(biblio::ReadRis(In("TY  - JOUR\nTI  - x\n")).failure->code == "truncated", "missing ER accepted");
    Check(biblio::ReadRis(In("hello\n")).failure->code == "no_entries", "text accepted as RIS");
    Check(biblio::ReadRis(In("TY  - JOUR\nTI  - x\nTY  - BOOK\nTI  - y\nER  - \n")).items.array.size() == 2, "record without ER before the next one");
}
void CslJson() {
    const auto code = [](std::string_view text, biblio::Limits limits = {}) {
        const auto read = biblio::ReadCslJson(In(text), limits);
        return read ? std::string("accepted") : read.failure->code;
    };
    const std::pair<const char*, const char*> cases[] = {{"[]", "accepted"}, {R"({"id":1,"type":"book"})", "accepted"}, {R"({"references":[{"id":"a","type":"book"}]})", "accepted"}, {R"({"items":[{"id":"a","title":"x"}]})", "accepted"},
        {R"([{"a":1}])", "not_bibliography"}, {R"({"a":1})", "not_bibliography"}, {"3", "not_bibliography"}, {"[3]", "invalid_item"}, {R"([{"title":{"a":1}}])", "invalid_field"}, {R"([{"title":"x","author":[3]}])", "invalid_name"},
        {R"([{"title":"x","issued":{"date-parts":[[1],[2],[3]]}}])", "invalid_date"}, {R"([{"title":"x","issued":{"date-parts":[3]}}])", "invalid_date"}, {R"([{"title":"x","title":"y"}])", "duplicate_member"}, {R"([{"title":"x"})", "truncated"},
        {R"([{"title":"x"},])", "invalid_json"}, {R"([{"title":"\ud800"}])", "invalid_json"}, {R"([{"title":01}])", "invalid_json"}, {"[] x", "invalid_json"}, {R"([{"title":"\q"}])", "invalid_json"}, {R"([{"title":tru)", "truncated"}, {"[1e999]", "invalid_json"}};
    for (const auto& [text, expected] : cases) Check(code(text) == expected, std::string(text) + " gives " + code(text));
    Check(code(std::string(65, '[') + std::string(65, ']')) == "nesting_limit" || code(std::string(66, '[') + std::string(66, ']')) == "nesting_limit", "JSON depth is not bounded");
    Check(code(std::string(1000000, '[')) == "nesting_limit", "deep JSON");
    biblio::Limits limits;
    limits.maximumItems = 20;
    Check(code("[{\"title\":\"x\"}]", limits) == "accepted" && code("[" + std::string("{\"title\":\"x\"},{\"title\":\"x\"},{\"title\":\"x\"},{\"title\":\"x\"},{\"title\":\"x\"},{\"title\":\"x\"},{\"title\":\"x\"}") + "]", limits) == "item_limit", "item limit");
    const auto read = biblio::ReadCslJson(In(R"([{"shortTitle":"s","type":"book","id":12,"volume":2.5,"ISBN":["1","2"],"author":[{"literal":""},{"family":"A","x":true}],"issued":{"raw":"2001-02-03","circa":1},"accessed":{"date-parts":[["2001","13"]]},"event-date":{"date-parts":[[]]},
        "original-date":{"date-parts":[[2001,4,1998]]},"DOI":null,"zz":[1,2.0,true],"note":""}])"));
    const std::string expected = R"j([{"id":"12","type":"book","title-short":"s","volume":"2.5","ISBN":"1, 2","author":[{"family":"A","x":true}],"issued":{"date-parts":[[2001,2,3]],"circa":true},"accessed":{"date-parts":[[2001]],"season":1},)j"
        R"j("original-date":{"literal":"2001-4-1998"},"zz":[1,2.0,true]}])j";
    Check(read && Compact(read.items) == expected, "CSL-JSON normalised as\n" + (read ? Compact(read.items) : read.failure->message));
    Check(Json(biblio::ReadCslJson(In(Json(read.items))).items) == Json(read.items), "normalisation is not idempotent");
    // Data from other formats: a table row with a name list, a timestamp and bytes.
    auto row = Value::Object();
    row.object.push_back({"title", Value::Text("T")});
    row.object.push_back({"author", Value::Text("Smith, J.; Doe, K.")});
    row.object.push_back({"issued", Value::Timestamp("2020-02-29")});
    row.object.push_back({"blob", Value::Bytes({std::byte{1}, std::byte{2}})});
    Check(Compact(row) == R"([{"id":"smith2020","type":"document","title":"T","author":[{"family":"Smith","given":"J."},{"family":"Doe","given":"K."}],"issued":{"date-parts":[[2020,2,29]]},"blob":"AQI="}])", "row read as " + Compact(row));
    row.object.push_back({"bad", Value::Real(1e308 * 10)});
    Check(biblio::WriteCslJson(row).failure->code == "invalid_number", "infinity written as JSON");
    Value deep = Value::Array();
    for (int i = 0; i < 300; ++i) {
        auto outer = Value::Array();
        outer.array.push_back(std::move(deep));
        deep = std::move(outer);
    }
    auto item = Value::Object();
    item.object.push_back({"title", Value::Text("T")});
    item.object.push_back({"deep", std::move(deep)});
    Check(biblio::WriteCslJson(item).failure->code == "nesting_limit", "deep values written");
}
void Endnote() {
    const std::string head = "<?xml version='1.0' encoding='UTF-8'?>\n<!-- c --><xml><records><record>";
    const std::string tail = "</record></records></xml>\n";
    const std::string body = "<database name=\"L\" path=\"p\">L</database><rec-number>7</rec-number><ref-type name=\"Book Section\">5</ref-type><contributors><authors><author><style face=\"bold\">Doe, &#x4A;ane</style></author><author>ACME, Inc.,</author></authors>"
        "<secondary-authors><author>Ed, A</author></secondary-authors></contributors><titles><title><style>A &amp; </style><style face=\"italic\">B</style>\n   c</title><secondary-title><![CDATA[Book <x>]]></secondary-title></titles>"
        "<pages>1\xe2\x80\x93" "9</pages><dates><year>2004</year><pub-dates><date>Mar 5</date></pub-dates></dates><isbn>0-306-40615-2&#xD;x</isbn><keywords><keyword>a</keyword><keyword>b</keyword></keywords><urls><related-urls><url>http://u</url></related-urls></urls><custom1>c</custom1><empty/>";
    const auto read = biblio::ReadEndnoteXml(In(head + body + tail));
    const std::string expected = R"j([{"id":"7","type":"chapter","author":[{"family":"Doe","given":"Jane"},{"literal":"ACME, Inc."}],"editor":[{"family":"Ed","given":"A"}],"title":"A & B c","container-title":"Book <x>","issued":{"date-parts":[[2004,3,5]]},)j"
        R"j("page":"1-9","ISBN":"0-306-40615-2 x","URL":"http://u","keyword":"a, b","custom":{"endnote:custom1":"c","endnote:database":"L","endnote:ref-type":"book section"}}])j";
    Check(read && Compact(read.items) == expected, "EndNote read as\n" + (read ? Compact(read.items) : read.failure->message));
    const auto code = [](const std::string& text) {
        const auto result = biblio::ReadEndnoteXml(In(text));
        return result ? std::string("accepted") : result.failure->code;
    };
    const std::pair<std::string, const char*> cases[] = {{"<html></html>", "not_endnote_xml"}, {"plain", "not_endnote_xml"}, {"<xml><records></records></xml>", "no_entries"}, {head + "<a></b>" + tail, "invalid_xml"}, {head + "&foo;" + tail, "invalid_xml"},
        {head + "&#0;" + tail, "invalid_xml"}, {head + "&#xD800;" + tail, "invalid_xml"}, {"<!DOCTYPE xml [<!ENTITY a \"b\">]>" + head + tail, "unsupported_doctype"}, {head + body + "</record>", "truncated"}, {head + "<a b=c/>" + tail, "invalid_xml"},
        {head + tail + "<xml/>", "invalid_xml"}, {"<records><record><titles><title>x</title></titles></record></records>", "accepted"}};
    for (const auto& [text, expectedCode] : cases) Check(code(text) == expectedCode, text + " gives " + code(text));
    std::string deep = head;
    for (int i = 0; i < 100000; ++i) deep += "<a>";
    Check(code(deep) == "nesting_limit", "deep XML");
    const auto whole = head + body + tail;
    for (std::size_t cut = 0; cut + 2 < whole.size(); ++cut) Check(!biblio::ReadEndnoteXml(In(std::string_view(whole).substr(0, cut))), "truncated EndNote XML accepted at " + std::to_string(cut));
}
void Medline() {
    const std::string source = "\nPMID- 1\nTI  - A title\n      continued.\nFAU - Long, Vicky\nAU  - Long V\nAU  - Smith JA Jr\nCN  - The Group\nFED - Ed, X\nED  - Ed X\nDP  - 2004 Nov-Dec\nIS  - 0955-2359 (Print)\nIS  - 1111-1111 (Linking)\nVI  - 1\nIP  - 2\nPG  - 454-81\n"
        "AID - 10.1/a [doi]\nAID - S1 [pii]\nJT  - Journal\nTA  - J.\nPMC - PMC9\nMH  - M1\nMH  - M2\nOT  - k1\nOT  - k2\n\nPMID- 2\nBTI - Book\nISBN- 9783161484100\nPB  - P\nDP  - 1998 Dec 28-1999 Jan 3\n";
    const auto read = biblio::ReadMedline(In(source));
    const std::string expected = R"j([{"id":"1","type":"article-journal","author":[{"family":"Long","given":"Vicky"},{"family":"Smith","given":"J A","suffix":"Jr"},{"literal":"The Group"}],"editor":[{"family":"Ed","given":"X"}],"title":"A title continued.",)j"
        R"j("container-title":"Journal","container-title-short":"J.","issued":{"date-parts":[[2004,11],[2004,12]]},"volume":"1","issue":"2","page":"454-81","DOI":"10.1/a","ISSN":"0955-2359","PMID":"1","PMCID":"PMC9","keyword":"k1, k2",)j"
        R"j("custom":{"medline:AID":"S1 [pii]","medline:IS":"1111-1111 (Linking)","medline:MH":["M1","M2"]}},)j"
        R"j({"id":"2","type":"book","title":"Book","issued":{"date-parts":[[1998,12,28],[1999,1,3]]},"publisher":"P","ISBN":"9783161484100","PMID":"2"}])j";
    Check(read && Compact(read.items) == expected, "MEDLINE read as\n" + (read ? Compact(read.items) : read.failure->message));
    Check(biblio::ReadMedline(In("hello\n")).failure->code == "no_entries", "text accepted as MEDLINE");
    Check(biblio::ReadMedline(In("AB  - x\n")).failure->code == "not_medline", "record without identity accepted");
    Check(biblio::ReadMedline(In("PMID- \n\nVI  - 3\n")).failure->code == "invalid_record", "record without identity accepted");
}
// Defects found in review: text that breaks out of a record, and values that vanished without a trace.
void Review() {
    // A carriage return or a byte order mark before tag-like text must not end the RIS record.
    const auto breaking = biblio::ReadCslJson(In(R"([{"id":"x","type":"book","title":"T\rER  - ","abstract":"a\rER  - \rTY  - BOOK\r\nTI  - no","note":"n\n\ufeffER  - \nq"}])"));
    const auto kept = biblio::ReadRis(biblio::WriteRis(breaking.items).bytes);
    Check(kept && kept.items.array.size() == 1 && Compact(kept.items).find(R"("abstract":"a\nER  -\nTY  - BOOK\nTI  - no")") != std::string::npos && Compact(kept.items).find(R"("id":"x")") != std::string::npos, "text broke out of the RIS record");
    const auto untyped = biblio::ReadCslJson(In(R"([{"id":"x","type":"document","title":"T","custom":{"ris:TY":" "}}])"));
    Check(Out(biblio::WriteRis(untyped.items).bytes).starts_with("TY  - GEN\r\n"), "a blank ris:TY removed the TY line");
    const auto twice = biblio::ReadRis(In("TY  - JOUR\nTI  - x\nDO  - 10.1/a\nN1  - {:DOI: 10.1/b}\nER  - \n"));
    Check(twice && biblio::WriteRis(twice.items) && Compact(twice.items).find(R"("DOI":"10.1/b","title":"x","custom":{"ris:DO":"10.1/a"})") != std::string::npos, "a DOI in a tag and in a note gave two members");
    const auto day = biblio::ReadRis(In("TY  - JOUR\nPY  - 2014\nDA  - 2014/02/31/\nER  - \n"));
    Check(day && Compact(day.items).find(R"("issued":{"date-parts":[[2014]]},"custom":{"ris:DA":"2014/02/31/"})") != std::string::npos, "an impossible RIS day was accepted");
    // Fields that contradict the date stay in custom.
    const auto apart = biblio::ReadBibtex(In("@article{a, title={X}, date={2010-03-05}, year={2011}, month=jul, day=4}\n@article{b, title={X}, date={2010-03-05}, year={2010}, month=mar, day=5}"));
    Check(apart && Compact(apart.items).find(R"("custom":{"bibtex:day":"4","bibtex:month":"jul","bibtex:year":"2011"}},{"id":"b")") != std::string::npos && Compact(apart.items).ends_with(R"("issued":{"date-parts":[[2010,3,5]]}}])"),
        "year, month and day beside a date: " + Compact(apart.items));
    for (const char* year : {"-44", "-1", "44", "12345"}) {
        const auto old = biblio::ReadCslJson(In(std::string(R"([{"id":"o","type":"book","title":"T","issued":{"date-parts":[[)") + year + "]]}}]"));
        const auto back = biblio::ReadBibtex(biblio::WriteBibtex(old.items).bytes);
        Check(back && Json(back.items) == Json(old.items), std::string("year ") + year + " through BibTeX");
    }
    const auto zero = biblio::ReadBibtex(In("@book{z, title={T}, year={0000}}"));
    Check(zero && zero.items.array[0].object.back().value.object[0].value.array[0].array[0].integer == -1, "year 0000 read as a year 0 that CSL does not have");
    // EndNote: markup inside a style run, and a year that is not one beside a full date.
    const auto endnote = biblio::ReadEndnoteXml(In("<xml><records><record>stray<rec-number>1</rec-number><ref-type name=\"Book\">6</ref-type><titles><title><style>A<sup>2</sup> B</style></title></titles>"
        "<dates><year>in press</year><pub-dates><date>2010 Jan</date></pub-dates></dates></record></records></xml>"));
    Check(endnote && Compact(endnote.items).find(R"("custom":{"endnote:dates/year":"in press","endnote:ref-type":"book","endnote:titles/title/sup":"2"})") != std::string::npos, "EndNote text lost: " + Compact(endnote.items));
    Check(std::any_of(endnote.report.begin(), endnote.report.end(), [](const auto& e) { return e.first == "text_outside_fields_dropped"; }), "dropped EndNote text not reported");
    const auto owned = biblio::ReadMedline(In("OWN - NLM\nPMID- 1\nTI  - x\nPMID- 2\nTI  - y\n"));
    Check(owned && owned.items.array.size() == 2 && biblio::ReadMedline(In("OWN - NLM\n")).failure->code == "invalid_record", "OWN before PMID");
}
// Truncation at every prefix and seeded mutations: a typed failure or a model that writes and reads again.
void Sweeps() {
    registry::Registry formats;
    arken_fmt_biblio_register(formats);
    std::uint32_t seed = 20260731;
    const auto next = [&] {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        return seed;
    };
    static constexpr std::string_view pieces[] = {"{", "}", "\"", "\\", "@", ",", "=", "#", "\n", "<", ">", "&", "&#", "$", "\\'", " and ", "  - ", "ER  - \n", "[", "]", "\\u12", "\xff", "\xc3", "%", "~", "/", "-", "0", "]]>", "<![CDATA["};
    unsigned accepted = 0, rejected = 0;
    for (const auto& sample : formats.samples()) {
        std::vector<std::string> sources{Out(sample.bytes)};
        if (sample.format == "bibtex") sources.emplace_back(whole);
        for (const auto& source : sources) {
            const auto run = [&](std::string_view text) {
                for (const std::string_view to : {"bibtex", "ris", "csljson"}) {
                    const auto result = formats.convert(sample.format, to, In(text));
                    if (!result) {
                        Check(!result.failure->code.empty() && !result.failure->message.empty() && result.bytes.empty() && result.failure->code != "internal_failure", "untyped failure");
                        ++rejected;
                        continue;
                    }
                    ++accepted;
                    const auto again = formats.convert(to, to, result.bytes);
                    Check(bool(again), std::string(sample.format) + " to " + std::string(to) + " wrote a file that its own reader rejects: " + (again ? "" : again.failure->message) + "\nsource:\n" + std::string(text) + "\noutput:\n" + Out(result.bytes));
                }
            };
            for (std::size_t cut = 1; cut < source.size(); ++cut) run(std::string_view(source).substr(0, cut));
            for (int round = 0; round < 3000; ++round) {
                auto text = source;
                for (unsigned edits = 1 + next() % 4; edits; --edits) {
                    const auto at = next() % text.size();
                    switch (next() % 4) {
                        case 0: text[at] = static_cast<char>(next()); break;
                        case 1: text.erase(at, 1 + next() % 8); break;
                        case 2: text.insert(at, pieces[next() % std::size(pieces)]); break;
                        default: text.insert(at, text.substr(next() % text.size(), next() % 40)); break;
                    }
                    if (text.empty()) text = "x";
                }
                run(text);
            }
        }
    }
    Check(accepted > 1000 && rejected > 1000, "the sweep did not exercise both outcomes");
}
void Registry() {
    registry::Registry formats;
    arken_fmt_biblio_register(formats);
    Check(formats.formats().size() == 5, "format count");
    Check(formats.formatForFileName("Refs.BIB") == formats.format("bibtex") && formats.formatForFileName("a.ris") == formats.format("ris") && formats.formatForFileName("a.nbib") == formats.format("medline")
        && formats.formatForFileName("a.csl.json") == formats.format("csljson") && !formats.formatForFileName("a.json") && !formats.formatForFileName("a.xml"), "extensions");
    for (const auto& sample : formats.samples()) {
        for (const auto& info : formats.formats()) Check(info.sniff(sample.bytes) == (info.id == sample.format), info.id + " sniff on the " + sample.format + " sample");
        for (const std::string_view to : {"bibtex", "ris", "csljson"}) {
            const auto one = formats.convert(sample.format, to, sample.bytes), two = formats.convert(sample.format, to, sample.bytes);
            Check(one && one.bytes == two.bytes && one.report == two.report && one.route == "decode:data:encode", sample.format + " to " + std::string(to));
            const auto direct = formats.convert(sample.format, "csljson", sample.bytes);
            const auto back = formats.convert(to, "csljson", one.bytes);
            if (to != "ris") {
                auto a = biblio::ReadCslJson(direct.bytes).items, b = biblio::ReadCslJson(back.bytes).items;
                const auto sorted = [](Value& items) {
                    for (auto& item : items.array) std::sort(item.object.begin(), item.object.end(), [](const auto& x, const auto& y) { return x.name < y.name; });
                    return Json(items);
                };
                if (sample.format != "medline" && sample.format != "endnotexml") Check(sorted(a) == sorted(b), sample.format + " through " + std::string(to) + " changed:\n" + sorted(a) + sorted(b));
            }
        }
        Check(!formats.canConvert(sample.format, "medline") && !formats.canConvert(sample.format, "endnotexml"), "reader-only formats are writable");
    }
    const auto& bib = formats.samples().front().bytes;
    registry::Options options;
    options.set("dialect", "biblatex");
    options.set("encoding", "unicode");
    options.set("protect_case", "false");
    options.set("keep_case_protection", "true");
    Check(bool(formats.convert("bibtex", "bibtex", bib, options)), "declared options rejected");
    for (const auto& [name, value] : {std::pair{"dialect", "x"}, {"encoding", "x"}, {"protect_case", "x"}, {"keep_case_protection", "x"}, {"unknown", "x"}}) {
        registry::Options bad;
        bad.set(name, value);
        Check(formats.convert("bibtex", "bibtex", bib, bad).failure->code == "invalid_options", std::string(name) + " accepted a bad value");
    }
    registry::Limits limits;
    limits.maximumModelBytes = 100;
    Check(formats.convert("bibtex", "csljson", bib, {}, limits).failure->code == "model_limit", "registry model limit ignored");
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) {
            std::printf("%s\n", std::string(biblio::revision).c_str());
            return 0;
        }
    if (argc == 3 && !std::strcmp(argv[1], "--corpus")) return Corpus(argv[2]);
    if (argc >= 5 && !std::strcmp(argv[1], "--convert")) return Convert(argc, argv);
    try {
        BibtexReading();
        TexTables();
        NameLists();
        Dates();
        BibtexRejections();
        BibtexWriting();
        Ris();
        CslJson();
        Endnote();
        Medline();
        Review();
        Registry();
        Sweeps();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("Bibliography format checks passed: %u\n", checks);
    return 0;
}
