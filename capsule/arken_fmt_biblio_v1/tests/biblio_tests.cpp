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
}
int main(int argc, char** argv) {
    if (argc == 3 && !std::strcmp(argv[1], "--corpus")) return Corpus(argv[2]);
    if (argc >= 5 && !std::strcmp(argv[1], "--convert")) return Convert(argc, argv);
    Check(!Compact(Value::Array()).empty(), "x");
    return 0;
}
