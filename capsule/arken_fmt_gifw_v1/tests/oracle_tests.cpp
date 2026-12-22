#include "arken_fmt_gifw_v1/gifw.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

// Pillow and FFmpeg as independent readers; oracle.py makes the images and compares.
//   (no arguments)            run oracle.py on generated images; skipped when python3/Pillow is missing
//   --corpus <directory>      the same over every image Pillow can open below a directory
//   --encode IN OUT COLORS DITHER THRESHOLD   (used by oracle.py) IN is two LE32 sizes, then RGBA8
namespace {
namespace gifw = arken::fmt::gifw;
int EncodeFile(char** argv) {
    std::ifstream in(argv[0], std::ios::binary);
    const std::string bytes{std::istreambuf_iterator<char>(in), {}};
    if (bytes.size() < 8) return 2;
    const auto le32 = [&](std::size_t at) {
        std::uint32_t value = 0;
        for (std::size_t i = 4; i--;) value = (value << 8) | static_cast<unsigned char>(bytes[at + i]);
        return value;
    };
    arken::image::v1::Image image;
    image.width = le32(0); image.height = le32(4);
    image.rgba8.assign(bytes.begin() + 8, bytes.end());
    gifw::Options options;
    options.colors = static_cast<std::uint32_t>(std::atoi(argv[2]));
    options.dither = std::atoi(argv[3]) != 0;
    options.alphaThreshold = static_cast<std::uint32_t>(std::atoi(argv[4]));
    const auto encoded = gifw::Encode(image, options);
    if (!encoded) { std::fprintf(stderr, "%s\n", std::string(gifw::ErrorCode(encoded.error)).c_str()); return 1; }
    std::ofstream out(argv[1], std::ios::binary);
    out.write(reinterpret_cast<const char*>(encoded.bytes.data()), static_cast<std::streamsize>(encoded.bytes.size()));
    std::printf("{\"before\":%u,\"after\":%u,\"quantized\":%s,\"thresholded\":%llu}\n", encoded.colorsBefore, encoded.colorsAfter,
        encoded.quantized ? "true" : "false", static_cast<unsigned long long>(encoded.alphaThresholded));
    return out ? 0 : 1;
}
std::string Quote(const std::string& text) {
    std::string result = "'";
    for (const char c : text) { if (c == '\'') result += "'\\''"; else result += c; }
    return result + "'";
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(gifw::revision).c_str()); return 0; }
    if (argc == 7 && !std::strcmp(argv[1], "--encode")) return EncodeFile(argv + 2);
    if (std::system("python3 -c 'import PIL.Image, numpy' >/dev/null 2>&1") != 0) {
        std::printf("GIF writer oracle SKIPPED: python3 with Pillow and numpy is not available\n");
        return 0;
    }
    std::error_code error;
    const auto self = std::filesystem::absolute(argv[0], error).string();
    std::string command = "python3 -I " + Quote(std::string(ARKEN_FMT_CAPSULE_DIR) + "/tests/oracle.py") + " " + Quote(self);
    if (argc == 3 && !std::strcmp(argv[1], "--corpus")) command += " " + Quote(argv[2]);
    return std::system(command.c_str()) == 0 ? 0 : 1;
}
