// Oracle bridge, not part of the product: mesh_convert FROM TO INPUT OUTPUT [ascii]
// Converts through the registry; prints "ok", the report, or "fail CODE MESSAGE".
#include "arken_fmt_mesh_v1/mesh.hpp"
#include <cstdio>
#include <fstream>
#include <iterator>

int main(int argc, char** argv) {
    if (argc < 5) return 2;
    std::ifstream in(argv[3], std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(in), {}};
    arken::file_conversion::v1::registry::Registry registry;
    arken_fmt_mesh_register(registry);
    arken::file_conversion::v1::registry::Options options;
    if (argc > 5) options.set("ascii", "true");
    const auto result = registry.convert(argv[1], argv[2], std::as_bytes(std::span(text)), options);
    if (!result) {
        std::printf("fail %s %s\n", result.failure->code.c_str(), result.failure->message.c_str());
        return 1;
    }
    std::ofstream(argv[4], std::ios::binary).write(reinterpret_cast<const char*>(result.bytes.data()), static_cast<std::streamsize>(result.bytes.size()));
    std::printf("ok");
    for (const auto& [name, value] : result.report) std::printf(" %s=%s", name.c_str(), value.c_str());
    std::printf("\n");
    return 0;
}
