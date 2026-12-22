// Corpus/oracle mode used by tests/oracle/compare.py (never by CTest):
//   arken-fmt-eml-eml_tests --dump archive|document|mbox [--lossy] < list-of-paths
// Prints one tab-separated, hex-encoded record per line.
std::string HexOf(std::string_view s) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string out;
    for (const char c : s) {
        out.push_back(digits[static_cast<unsigned char>(c) >> 4]);
        out.push_back(digits[static_cast<unsigned char>(c) & 15]);
    }
    return out;
}
int Dump(std::string_view mode, bool lossy) {
    std::string path;
    eml::Options options;
    options.lossy = lossy;
    while (std::getline(std::cin, path)) {
        std::ifstream file(path, std::ios::binary);
        const std::string source((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        std::printf("FILE\t%s\n", path.c_str());
        const auto bytes = std::as_bytes(std::span(source.data(), source.size()));
        const auto finish = [&](const auto& result) {
            if (result.failure) std::printf("FAIL\t%s\t%s\n", result.failure->code.c_str(), result.failure->message.c_str());
            for (const auto& [name, value] : result.report) std::printf("REPORT\t%s\t%s\n", name.c_str(), value.c_str());
        };
        if (mode == "document") {
            const auto result = eml::ReadDocument(bytes, options);
            finish(result);
            for (const auto& block : result.document.blocks) {
                std::string text;
                for (const auto& run : block.runs) text += run.text;
                for (const auto& row : block.rows) {
                    for (const auto& cell : row) text += cell.at(0).text + "\t";
                    text += "\n";
                }
                std::printf("BLOCK\t%d\t%s\n", static_cast<int>(block.kind), HexOf(text).c_str());
            }
        } else {
            const auto result = mode == "mbox" ? eml::ReadMbox(bytes) : eml::ReadArchive(bytes, options);
            finish(result);
            for (const auto& entry : result.archive.entries)
                std::printf("ENTRY\t%s\t%lld\t%s\n", HexOf(entry.path).c_str(), entry.hasModified ? static_cast<long long>(entry.modifiedUnixSeconds) : -1,
                    HexOf(std::string_view(reinterpret_cast<const char*>(entry.data.data()), entry.data.size())).c_str());
        }
    }
    return 0;
}
