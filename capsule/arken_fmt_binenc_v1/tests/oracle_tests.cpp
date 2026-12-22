// Independent oracle: tests/oracle.py (python3 base64/binascii and the openssl command) writes
// sources, a manifest and what it expects; this program converts them through the registry; the
// script then compares. Without python3 the oracle is skipped and says so.
//   (no arguments)        generated cases
//   --corpus DIR          real files below DIR instead (never run by CTest)
#include "arken_fmt_binenc_v1/binenc.hpp"
#include <cstdio>
#include <cstdlib>
#include <unistd.h>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>

namespace {
namespace fs = std::filesystem;
namespace registry = arken::file_conversion::v1::registry;
std::string Quoted(const std::string& text) {
    std::string out = "'";
    for (const char c : text) out += c == '\'' ? std::string("'\\''") : std::string(1, c);
    return out + "'";
}
int Script(const std::string& mode, const fs::path& root, const std::string& extra = {}) {
    std::fflush(stdout);
    return std::system(("python3 -I " + Quoted(std::string(ARKEN_FMT_CAPSULE_DIR) + "/tests/oracle.py") + " " + mode + " " + Quoted(root.string())
        + (extra.empty() ? "" : " " + Quoted(extra))).c_str());
}
// Manifest lines: id TAB from TAB to TAB source path TAB option=value ...
std::size_t Convert(const fs::path& root) {
    registry::Registry formats;
    arken_fmt_binenc_register(formats);
    std::ifstream manifest(root / "manifest.tsv");
    std::size_t count = 0;
    for (std::string line; std::getline(manifest, line); ++count) {
        std::istringstream fields(line);
        std::string id, from, to, path, option;
        std::getline(fields, id, '\t');
        std::getline(fields, from, '\t');
        std::getline(fields, to, '\t');
        std::getline(fields, path, '\t');
        registry::Options options;
        while (std::getline(fields, option, '\t')) options.set(option.substr(0, option.find('=')), option.substr(option.find('=') + 1));
        std::ifstream file(path, std::ios::binary);
        const std::string text{std::istreambuf_iterator<char>(file), {}};
        const auto result = formats.convert(from, to, std::as_bytes(std::span(text)), options);
        std::ofstream out(root / (id + (result ? ".out" : ".err")), std::ios::binary);
        if (result) out.write(reinterpret_cast<const char*>(result.bytes.data()), static_cast<std::streamsize>(result.bytes.size()));
        else out << result.failure->code << '\t' << result.failure->message;
    }
    return count;
}
} // namespace
int main(int argc, char** argv) {
    std::string corpus;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--version")) {
            std::printf("%s\n", std::string(arken::fmt::binenc::revision).c_str());
            return 0;
        }
        if (!std::strcmp(argv[i], "--corpus") && i + 1 < argc) corpus = argv[++i];
    }
    if (std::system("python3 -I -c 'import base64, binascii' >/dev/null 2>&1") != 0) {
        std::printf("SKIPPED: python3 is not available; the oracle did not run\n");
        return 0;
    }
    std::string name = (fs::temp_directory_path() / "arken-binenc-XXXXXX").string();
    if (!mkdtemp(name.data())) return 1;
    const fs::path root = name;
    int status = Script(corpus.empty() ? "generate" : "corpus", root, corpus);
    if (!status) {
        std::printf("conversions: %zu\n", Convert(root));
        status = Script("verify", root);
    }
    std::error_code ignored;
    fs::remove_all(root, ignored);
    if (status) std::fprintf(stderr, "FAILED: the oracle disagrees\n");
    return status ? 1 : 0;
}
