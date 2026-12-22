#include "support.hpp"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <unistd.h>

// Values compared with fastavro (tests/oracle.py): files it writes at test time and, when a
// corpus directory exists, files made by other software. Without python3 and fastavro the
// comparison is reported as skipped; avro_tests.cpp does not depend on either.
//   arken-fmt-avro-oracle_tests [--verbose] [--corpus DIR]
namespace {
using namespace test;
namespace fs = std::filesystem;
using avro::Error;

Buffer Read(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), {});
    Check(bool(in) || in.eof(), "unreadable file " + path.string());
    return Chars(text);
}
std::string ReadText(const fs::path& path) {
    std::string out;
    for (const auto b : Read(path)) out.push_back(static_cast<char>(b));
    return out;
}
bool Same(const models::Value& value, const tabular::TableCell& cell) {
    using K = models::ValueKind;
    using C = tabular::CellKind;
    switch (value.kind) {
        case K::null: return cell.kind == C::empty && cell.value.empty();
        case K::boolean: return cell.kind == C::boolean && cell.value == (value.boolean ? "true" : "false");
        case K::integer: return cell.kind == C::number && cell.value == std::to_string(value.integer);
        case K::real: {
            if (!std::isfinite(value.real)) return cell.kind == C::text;
            const double read = std::strtod(cell.value.c_str(), nullptr);
            return cell.kind == C::number && (read == value.real || std::strtof(cell.value.c_str(), nullptr) == static_cast<float>(value.real));
        }
        case K::text: return (cell.kind == C::text || cell.kind == C::number) && cell.value == value.text;
        case K::timestamp: return cell.kind == (value.text.back() == 'Z' ? C::text : C::date) && cell.value == value.text;
        case K::bytes: return cell.kind == C::text && cell.value.size() == (value.bytes.size() + 2) / 3 * 4;
        default: return false;
    }
}
// The table must hold the same values as the data model, with record fields flattened.
void CompareTable(const avro::DecodeResult& data, const avro::TableResult& table, const std::string& name) {
    Check(table.table.rows.size() == data.value.array.size() + 1, name + ": table row count");
    const auto& header = table.table.rows[0];
    for (std::size_t r = 0; r < data.value.array.size(); ++r) {
        const auto& row = table.table.rows[r + 1];
        Check(row.size() == header.size() && table.table.columns == header.size(), name + ": table shape");
        std::size_t c = 0;
        for (const auto& member : data.value.array[r].object) {
            if (member.value.kind == models::ValueKind::object) {
                for (const auto& inner : member.value.object) {
                    Check(c < row.size() && header[c].value == member.name + "." + inner.name && Same(inner.value, row[c]), name + ": flattened cell");
                    ++c;
                }
            } else if (member.value.kind == models::ValueKind::null) { // a null scalar, or a null record of several columns
                while (c < row.size() && (header[c].value == member.name || header[c].value.starts_with(member.name + "."))) {
                    Check(row[c].kind == tabular::CellKind::empty, name + ": null cell");
                    ++c;
                }
            } else {
                Check(c < row.size() && header[c].value == member.name && Same(member.value, row[c]), name + ": cell");
                ++c;
            }
        }
        Check(c == row.size(), name + ": columns left over");
    }
}

struct Totals {
    std::map<std::string, unsigned> outcomes;
    unsigned files = 0, equal = 0, tables = 0;
};
Totals Run(const fs::path& manifest, bool corpus, bool verbose) {
    Totals totals;
    std::ifstream in(manifest);
    Check(bool(in), "the oracle wrote no manifest");
    for (std::string line; std::getline(in, line);) {
        if (line.empty()) continue;
        const auto a = line.find('\t'), b = line.find('\t', a + 1);
        const auto status = line.substr(0, a), path = line.substr(a + 1, b - a - 1), note = line.substr(b + 1);
        const auto name = fs::path(path).filename().string();
        const auto bytes = Read(path);
        ++totals.files;
        const auto data = avro::Decode(bytes);
        const auto code = std::string(avro::ErrorCode(data.error));
        const auto table = avro::DecodeTable(bytes, {true});
        Check(data || Fails(data, data.error), name + ": failure with content");
        Check(table || Fails(table, table.error), name + ": table failure with content");
        if (table) {
            Check(bool(data), name + ": table accepted, data refused (" + code + ")");
            CompareTable(data, table, name);
            ++totals.tables;
        }
        if (status == "ok") {
            const bool same = data && Dump(data.value) == ReadText(note);
            if (same) ++totals.equal;
            ++totals.outcomes[same ? "equal to the oracle" : "oracle reads, capsule: " + (data ? "different" : code)];
            if (verbose && !same) std::printf("%s %s: %s %s (%s)\n", data ? "DIFFERENT" : "REFUSED", path.c_str(), code.c_str(), data.detail.c_str(), note.c_str());
            const bool outsideProfile = data.error == Error::unsupported_codec || data.error == Error::item_limit;
            Check(same || (corpus && outsideProfile), name + ": differs from the oracle (" + code + " " + data.detail + ")");
        } else if (status.starts_with("rejected:")) {
            Check(code == status.substr(9), name + ": expected " + status + ", got " + code);
            ++totals.outcomes[status];
        } else {
            ++totals.outcomes["oracle refuses, capsule: " + code];
            if (verbose) std::printf("ORACLE %s: capsule %s %s (%s)\n", path.c_str(), code.c_str(), data.detail.c_str(), note.c_str());
        }
    }
    return totals;
}
void Print(const char* title, const Totals& t) {
    std::printf("%s: %u files, %u equal, %u also as tables\n", title, t.files, t.equal, t.tables);
    for (const auto& [what, count] : t.outcomes) std::printf("  %4u %s\n", count, what.c_str());
}
struct Scratch {
    fs::path path = fs::temp_directory_path() / ("arken-fmt-avro-" + std::to_string(::getpid()));
    Scratch() { fs::create_directories(path); }
    ~Scratch() { std::error_code ignored; fs::remove_all(path, ignored); }
};
int Oracle(const std::string& arguments) { // exit status, 77 when python3 or fastavro is missing
    const auto status = std::system(("python3 -I \"" ARKEN_FMT_CAPSULE_DIR "/tests/oracle.py\" " + arguments).c_str());
    if (!WIFEXITED(status)) return 1;
    return WEXITSTATUS(status) == 127 ? 77 : WEXITSTATUS(status);
}
}
int main(int argc, char** argv) {
    bool verbose = false;
    fs::path corpus = "/tmp/arken-scratch/corpus/avro";
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        if (argument == "--version") { std::printf("%s\n", std::string(avro::revision).c_str()); return 0; }
        if (argument == "--verbose") verbose = true;
        if (argument == "--corpus" && i + 1 < argc) corpus = argv[++i];
    }
    try {
        const Scratch scratch;
        const auto fixtures = (scratch.path / "fixtures").string(), dumps = (scratch.path / "corpus").string();
        const int status = Oracle("fixtures \"" + fixtures + "\"");
        if (status == 77) { std::printf("SKIPPED: python3 with fastavro is not available\n"); return 0; }
        Check(status == 0, "the oracle failed");
        const auto written = Run(scratch.path / "fixtures" / "manifest", false, verbose);
        Print("Fixtures written by fastavro", written);
        Check(written.equal >= 380 && written.tables >= 20, "too few fixtures compared");
        if (fs::is_directory(corpus)) {
            Check(Oracle("corpus \"" + corpus.string() + "\" \"" + dumps + "\"") == 0, "the corpus oracle failed");
            Print("Corpus", Run(scratch.path / "corpus" / "manifest", true, verbose));
        } else std::printf("Corpus skipped: %s is absent\n", corpus.c_str());
    } catch (const std::exception& error) { std::fprintf(stderr, "FAILED: %s\n", error.what()); return 1; }
    std::printf("Avro oracle checks passed: %u\n", checks);
    return 0;
}
