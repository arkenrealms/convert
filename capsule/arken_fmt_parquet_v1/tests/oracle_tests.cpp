// Compares the reader with pyarrow. Without arguments: tests/oracle.py writes fixtures with
// pyarrow and the values pyarrow reads back, and every fixture must match (skipped, and said
// so, when python3 has no pyarrow). With --compare DIR: checks a directory prepared by
// `oracle.py corpus` and prints one line per file.
#include "arken_fmt_parquet_v1/parquet.hpp"
#include <algorithm>
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <unistd.h>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <stdexcept>
#include <string>

namespace {
namespace fs = std::filesystem;
namespace parquet = arken::fmt::parquet;

std::string Slurp(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot read " + path.string());
    return {std::istreambuf_iterator<char>(in), {}};
}
parquet::DecodeResult Read(const fs::path& path) {
    const auto bytes = Slurp(path);
    parquet::Limits limits; // corpus files may be larger than a tool call
    limits.maximumSourceBytes = 1ull << 30;
    return parquet::Decode(std::as_bytes(std::span(bytes)), {}, limits);
}
// The expected file: a line "columns rows", then one line per cell, row by row, header first:
// a kind letter and the text with \, newline and carriage return escaped. Kinds: e empty, t text,
// b boolean, n exact number text, d date, f binary32 bits, F binary64 bits (hexadecimal).
std::string Compare(const parquet::DecodeResult& got, const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::uint64_t columns = 0, rows = 0;
    std::string line;
    in >> columns >> rows;
    std::getline(in, line);
    if (got.table.columns != columns || got.table.rows.size() != rows + 1)
        return "size " + std::to_string(got.table.columns) + "x" + std::to_string(got.table.rows.size());
    for (std::uint64_t r = 0; r <= rows; ++r)
        for (std::uint64_t c = 0; c < columns; ++c) {
            if (!std::getline(in, line) || line.empty()) return "expected file is short";
            const auto& cell = got.table.rows[r][c];
            using Kind = parquet::CellKind;
            std::string value;
            for (const char ch : cell.value) {
                if (ch == '\\') value += "\\\\";
                else if (ch == '\n') value += "\\n";
                else if (ch == '\r') value += "\\r";
                else value += ch;
            }
            const auto expected = line.substr(1);
            bool same = false;
            switch (line[0]) {
                case 'e': same = cell.kind == Kind::empty && value.empty(); break;
                case 't': same = cell.kind == Kind::text && value == expected; break;
                case 'b': same = cell.kind == Kind::boolean && value == expected; break;
                case 'n': same = cell.kind == Kind::number && value == expected; break;
                case 'd': same = cell.kind == Kind::date && value == expected; break;
                case 'f':
                    same = cell.kind == Kind::number
                        && std::bit_cast<std::uint32_t>(std::strtof(value.c_str(), nullptr)) == std::strtoul(expected.c_str(), nullptr, 16);
                    break;
                case 'F':
                    same = cell.kind == Kind::number
                        && std::bit_cast<std::uint64_t>(std::strtod(value.c_str(), nullptr)) == std::strtoull(expected.c_str(), nullptr, 16);
                    break;
                default: break;
            }
            if (!same) return "row " + std::to_string(r) + " column " + std::to_string(c) + ": got '" + value.substr(0, 80) + "' expected '" + line.substr(0, 80) + "'";
        }
    return {};
}
int CompareDirectory(const fs::path& root, bool verbose, bool strict) {
    std::map<std::string, int> tally;
    std::vector<fs::path> files;
    for (const auto& entry : fs::recursive_directory_iterator(root))
        if (entry.path().extension() == ".parquet") files.push_back(entry.path());
    std::sort(files.begin(), files.end());
    int failures = 0;
    for (const auto& path : files) {
        const auto got = Read(path);
        auto expected = path, code = path;
        expected += ".expected";
        code += ".error";
        std::string status;
        if (fs::exists(code)) { // the typed failure the fixture must produce
            const auto want = Slurp(code);
            status = want == parquet::ErrorCode(got.error) ? "rejected as expected: " + got.detail : "WRONG failure " + std::string(parquet::ErrorCode(got.error)) + ", expected " + want;
        } else if (!got) status = "rejected " + std::string(parquet::ErrorCode(got.error)) + ": " + got.detail;
        else if (!fs::exists(expected)) status = "read, no oracle: " + std::to_string(got.report.rows) + "x" + std::to_string(got.report.columns);
        else {
            const auto difference = Compare(got, expected);
            status = difference.empty() ? "equal " + std::to_string(got.report.rows) + "x" + std::to_string(got.report.columns) : "WRONG " + difference;
        }
        ++tally[status.substr(0, status.find_first_of(" :"))];
        const bool bad = status.starts_with("WRONG") || (strict && !status.starts_with("equal") && !status.starts_with("rejected as"));
        failures += bad;
        if (verbose || bad) std::printf("%s: %s\n", path.lexically_relative(root).c_str(), status.c_str());
    }
    for (const auto& [name, count] : tally) std::printf("%s: %d\n", name.c_str(), count);
    if (files.empty()) return 1;
    return failures ? 1 : 0;
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 2 && !std::strcmp(argv[1], "--version")) {
            std::printf("%s\n", std::string(parquet::revision).c_str());
            return 0;
        }
        if (argc == 3 && !std::strcmp(argv[1], "--compare")) return CompareDirectory(argv[2], true, false);
        if (std::system("python3 -I -c 'import pyarrow.parquet, numpy' >/dev/null 2>&1") != 0) {
            std::printf("SKIPPED: python3 with pyarrow and numpy is not installed; no oracle comparison was made.\n");
            return 0;
        }
        auto pattern = (fs::temp_directory_path() / "arken-parquet-XXXXXX").string();
        if (!mkdtemp(pattern.data())) throw std::runtime_error("no temporary directory");
        struct Cleanup {
            fs::path path;
            ~Cleanup() { std::error_code ignored; fs::remove_all(path, ignored); }
        } cleanup{pattern};
        const auto command = "python3 -I '" ARKEN_FMT_CAPSULE_DIR "/tests/oracle.py' generate '" + pattern + "'";
        if (std::system(command.c_str()) != 0) throw std::runtime_error("oracle.py failed");
        return CompareDirectory(pattern, false, true);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
}
