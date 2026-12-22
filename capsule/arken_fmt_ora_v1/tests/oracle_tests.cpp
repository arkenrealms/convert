#include "arken_fmt_ora_v1/ora.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <unistd.h>

// Compares this capsule with tests/oracle.py (Python zipfile, Pillow, numpy). Without arguments the
// oracle authors its own packages; "--corpus DIR" checks every .ora and .kra file below DIR.
// Without python3, Pillow and numpy the comparison is skipped and says so.
namespace {
namespace ora = arken::fmt::ora;
std::vector<std::byte> ReadFile(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(file)), {});
    const auto* begin = reinterpret_cast<const std::byte*>(text.data());
    return {begin, begin + text.size()};
}
int Difference(const std::vector<std::uint8_t>& got, const std::byte* want, bool premultiplied) {
    int worst = 0;
    for (std::size_t i = 0; i < got.size(); i += 4) {
        const int a = got[i + 3], b = std::to_integer<int>(want[i + 3]);
        worst = std::max(worst, std::abs(a - b));
        for (std::size_t c = 0; c < 3; ++c) {
            const int left = got[i + c], right = std::to_integer<int>(want[i + c]);
            worst = std::max(worst, premultiplied ? std::abs(left * a - right * b) / 255 : std::abs(left - right));
        }
    }
    return worst;
}
}
int main(int argc, char** argv) {
    std::string corpus;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(ora::revision).c_str()); return 0; }
        if (!std::strcmp(argv[i], "--corpus") && i + 1 < argc) corpus = argv[++i];
    }
    if (std::system("python3 -I -c 'import numpy, PIL.ImageCms' >/dev/null 2>&1") != 0) {
        std::printf("SKIPPED: python3 with Pillow and numpy is not installed\n");
        return 0;
    }
    const auto folder = std::filesystem::temp_directory_path() / ("arken-fmt-ora-" + std::to_string(::getpid()));
    std::filesystem::create_directories(folder);
    const auto quoted = [](const std::string& text) { return "'" + text + "'"; };
    std::string command = "python3 -I -W ignore " + quoted(std::string(ARKEN_FMT_CAPSULE_DIR) + "/tests/oracle.py") + " " + quoted(folder.string());
    if (!corpus.empty()) command += " " + quoted(corpus);
    unsigned checked = 0, exact = 0, rejected = 0, failed = 0;
    if (std::system(command.c_str()) != 0) {
        std::fprintf(stderr, "FAILED: the oracle script did not run\n");
        ++failed;
    }
    std::ifstream cases(folder / "cases.txt");
    for (std::string line; std::getline(cases, line);) {
        std::istringstream fields(line);
        std::string kind, path, mode, expected;
        std::getline(fields, kind, '\t');
        std::getline(fields, path, '\t');
        std::getline(fields, mode, '\t');
        std::getline(fields, expected);
        ++checked;
        const auto source = ReadFile(path);
        const auto result = kind == "kra" ? ora::DecodeKra(source) : kind == "layers" ? ora::CompositeOra(source) : ora::DecodeOra(source);
        const auto complain = [&](const std::string& what) {
            ++failed;
            std::fprintf(stderr, "FAILED: %s %s: %s\n", kind.c_str(), path.c_str(), what.c_str());
        };
        if (mode == "fail") {
            ++rejected;
            if (result) complain("accepted, expected " + expected);
            else if (result.failure->code != expected) complain(result.failure->code + " instead of " + expected);
            continue;
        }
        if (!result) { complain(result.failure->code + ": " + result.failure->message); continue; }
        const auto want = ReadFile(expected);
        std::uint32_t size[2]{};
        if (want.size() >= 8) std::memcpy(size, want.data(), 8);
        if (size[0] != result.image.width || size[1] != result.image.height || want.size() != 8 + result.image.rgba8.size()) {
            complain("wrong dimensions");
            continue;
        }
        const auto colon = mode.find(':');
        const int admitted = colon == mode.npos ? 0 : std::atoi(mode.c_str() + colon + 1);
        const int difference = Difference(result.image.rgba8, want.data() + 8, mode.starts_with("premultiplied"));
        if (difference > admitted) complain("pixels differ by " + std::to_string(difference));
        if (difference == 0) ++exact;
    }
    std::filesystem::remove_all(folder);
    if (!checked) { std::fprintf(stderr, "FAILED: the oracle produced no cases\n"); ++failed; }
    std::printf("Oracle cases: %u, identical pixels: %u, expected rejections: %u, failures: %u\n", checked, exact, rejected, failed);
    return failed ? 1 : 0;
}
