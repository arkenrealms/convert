#include "fixtures.hpp"
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <unistd.h>

// Independent readers: poppler (pdftotext, pdfinfo), qpdf and Python. A tool that is not
// installed is skipped and named; run without arguments.
namespace {
using namespace fixtures;
namespace fs = std::filesystem;
fs::path work;
bool Have(const char* tool) {
    const bool found = std::system(("command -v " + std::string(tool) + " >/dev/null 2>&1").c_str()) == 0;
    if (!found) std::printf("oracle skipped: %s is not installed\n", tool);
    return found;
}
std::string Read(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}
void Save(const std::string& name, std::string_view bytes) {
    std::ofstream out(work / name, std::ios::binary);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}
std::string Shell(const std::string& command) {
    const auto status = std::system(("cd '" + work.string() + "' && " + command + " >out.txt 2>err.txt").c_str());
    Check(status == 0, command + " failed: " + Read(work / "err.txt") + Read(work / "out.txt"));
    return Read(work / "out.txt");
}
std::string Tokens(std::string_view text) { // single spaces; form feeds and line breaks are spaces
    std::string out;
    for (const char c : text) {
        const bool blank = c == ' ' || c == '\n' || c == '\f' || c == '\r' || c == '\t';
        if (!blank) out += c;
        else if (!out.empty() && out.back() != ' ') out += ' ';
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}
// The reading-order text the document should extract to, with list markers.
std::string Expected(const Document& document) {
    std::string out;
    std::vector<int> counters;
    for (const auto& block : document.blocks) {
        if (block.kind == BlockKind::list_item) {
            counters.resize(block.level + 1u, 0);
            static constexpr const char* bullets[] = {"\xE2\x80\xA2", "\xE2\x80\x93", "\xC2\xB7"};
            out += block.ordered ? std::to_string(++counters[block.level]) + ". " : std::string(bullets[block.level % 3]) + " ";
            if (!block.ordered) counters[block.level] = 0;
        } else counters.clear();
        for (const auto& run : block.runs) out += run.text;
        for (const auto& row : block.rows)
            for (const auto& cell : row) {
                for (const auto& run : cell) out += run.text;
                out += "\n";
            }
        out += "\n";
    }
    return Tokens(out);
}
struct Tools { bool text, info, qpdf, python; };
void Inspect(const Tools& tools, const std::string& name, const pdfw::Result& written) {
    Check(bool(written), name + " was not written");
    Save("a.pdf", String(written.bytes));
    if (tools.qpdf) {
        const auto report = Shell("qpdf --check a.pdf");
        Check(report.find("No syntax or stream encoding errors found") != std::string::npos, name + ": " + report);
    }
    if (tools.info) {
        const auto report = Shell("pdfinfo a.pdf");
        const auto at = report.find("Pages:");
        Check(at != std::string::npos && std::stoull(report.substr(at + 6)) == written.statistics.pages, name + ": pdfinfo page count differs");
        Check(Read(work / "err.txt").empty(), name + ": pdfinfo warned");
    }
}
void Documents(const Tools& tools) {
    Document lengthy, table, many;
    for (int i = 0; i < 60; ++i) lengthy.blocks.push_back(Make(i % 7 ? BlockKind::paragraph : BlockKind::heading, Words(i % 7 ? 90 : 5, static_cast<std::uint64_t>(i)), 2));
    table.blocks.push_back(Table({{"Name", "Quantity", "Price"}, {"Bolt", "12", "0.10"}, {"Nut", "7", "0.05"}}));
    for (int i = 0; i < 300; ++i) many.blocks.push_back(Make(BlockKind::list_item, "entry " + std::to_string(i), static_cast<std::uint8_t>(i % 3), i % 2 == 0));
    const std::pair<const char*, Document> list[] = {{"everything", Everything()}, {"international", International()}, {"lengthy", lengthy}, {"table", table}, {"many", many}};
    for (const auto& [name, document] : list)
        for (const auto family : {pdfw::FontFamily::helvetica, pdfw::FontFamily::times, pdfw::FontFamily::courier})
            for (const std::uint32_t size : {8u, 11u, 16u}) {
                pdfw::DocumentOptions options;
                options.family = family;
                options.fontSize = size;
                Inspect(tools, name, pdfw::WriteDocument(document, options));
                if (!tools.text) continue;
                const auto text = Tokens(Shell("pdftotext -enc UTF-8 -raw a.pdf -"));
                Check(Read(work / "err.txt").empty(), std::string(name) + ": pdftotext warned: " + Read(work / "err.txt"));
                Check(text == Expected(document), std::string(name) + ": extracted text differs\n--- expected\n" + Expected(document) + "\n--- found\n" + text);
                // Word boxes must stay inside the margins: the metrics used for wrapping are right.
                std::istringstream boxes(Shell("pdftotext -enc UTF-8 -bbox a.pdf -"));
                std::string line;
                unsigned words = 0;
                while (std::getline(boxes, line)) {
                    if (line.find("<word ") == std::string::npos) continue;
                    const auto at = [&](const char* key) { return std::stod(line.substr(line.find(key) + std::strlen(key) + 2)); };
                    Check(at("xMin") > 56.6 && at("xMax") < 595.276 - 56.6 && at("yMin") > 50 && at("yMax") < 841.89 - 50, std::string(name) + ": text leaves the margins: " + line);
                    ++words;
                }
                Check(words > 0, "no words found");
            }
    pdfw::DocumentOptions options;
    options.metadata = {"\xD0\x9E\xD1\x82\xD1\x87\xD1\x91\xD1\x82", "Ann (Bob)", "2024-05-06T07:08:09Z"};
    options.pageNumbers = true;
    options.pageSize = pdfw::PageSize::letter;
    Inspect(tools, "metadata", pdfw::WriteDocument(lengthy, options));
    if (tools.info) {
        const auto report = Shell("TZ=UTC pdfinfo -enc UTF-8 a.pdf");
        for (const auto* piece : {"\xD0\x9E\xD1\x82\xD1\x87\xD1\x91\xD1\x82", "Ann (Bob)", "May  6 07:08:09 2024", "612 x 792 pts (letter)", "1.7"})
            Check(report.find(piece) != std::string::npos, std::string("pdfinfo lacks ") + piece + "\n" + report);
    }
    if (tools.text) Check(Tokens(Shell("pdftotext -f 2 -l 2 -raw a.pdf -")).ends_with(" 2"), "page number missing");
    // Characters drawn as plain letters and characters without a glyph stay searchable.
    Document chinese;
    chinese.blocks.push_back(Make(BlockKind::paragraph, "\xE4\xB8\xAD\xE6\x96\x87\xE5\xAD\x97 \xF0\x9D\x91\x96"));
    Inspect(tools, "missing glyphs", pdfw::WriteDocument(chinese));
    if (tools.text) Check(Tokens(Shell("pdftotext -enc UTF-8 a.pdf -")) == "\xE4\xB8\xAD\xE6\x96\x87\xE5\xAD\x97 \xF0\x9D\x91\x96", "missing glyphs lost their text");
}
constexpr std::string_view script = R"py(
import re, sys, zlib
data = open('a.pdf', 'rb').read()
raw = open('a.rgba', 'rb').read()
images = []
for m in re.finditer(rb'\d+ 0 obj\n(<<[^\n]*/Subtype /Image[^\n]*>>)\nstream\n', data):
    d = m[1]
    num = lambda k: int(re.search(rb'/' + k + rb' (\d+)', d)[1])
    w, h, colors = num(b'Width'), num(b'Height'), num(b'Colors')
    body = zlib.decompress(data[m.end():m.end() + num(b'Length')])
    stride = w * colors
    assert len(body) == (stride + 1) * h
    prior, out = bytearray(stride), bytearray()
    for y in range(h):
        kind, row = body[y * (stride + 1)], bytearray(body[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for x in range(stride):
            a = row[x - colors] if x >= colors else 0
            b = prior[x]
            c = prior[x - colors] if x >= colors else 0
            if kind == 1: p = a
            elif kind == 2: p = b
            elif kind == 3: p = (a + b) // 2
            elif kind == 4:
                e = a + b - c
                p = min((abs(e - a), 0, a), (abs(e - b), 1, b), (abs(e - c), 2, c))[2]
            else: p = 0
            row[x] = (row[x] + p) & 255
        out += row
        prior = row
    images.append((colors, b'/SMask' in d, bytes(out)))
picture = [i for i in images if i[1]] or images
colors, masked, pixels = picture[0]
n = len(raw) // 4
for c in range(3):
    assert pixels[(c if colors == 3 else 0)::colors] == raw[c::4], 'colour differs'
if masked:
    mask = [i for i in images if not i[1]][0]
    assert mask[2] == raw[3::4], 'alpha differs'
else:
    assert raw[3::4] == b'\xff' * n, 'alpha lost'
print('ok')
)py";
void Images(const Tools& tools) {
    Save("check.py", script);
    for (int kind = 0; kind < 4; ++kind)
        for (const auto& [width, height] : {std::pair{1u, 1u}, {33u, 21u}, {200u, 120u}}) {
            const auto image = Picture(width, height, kind);
            Inspect(tools, "image", WriteImage(image));
            Save("a.rgba", std::string_view(reinterpret_cast<const char*>(image.rgba8.data()), image.rgba8.size()));
            if (tools.python) Check(Shell("python3 -I check.py").starts_with("ok"), "Python read other pixels");
        }
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(pdfw::revision).c_str()); return 0; }
    int status = 0;
    try {
        auto pattern = (fs::temp_directory_path() / "arken-pdfw-XXXXXX").string();
        Check(mkdtemp(pattern.data()) != nullptr, "no scratch directory");
        work = pattern;
        const Tools tools{Have("pdftotext"), Have("pdfinfo"), Have("qpdf"), Have("python3")};
        Documents(tools);
        Images(tools);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        status = 1;
    }
    std::error_code ignored;
    if (!work.empty()) fs::remove_all(work, ignored);
    if (!status) std::printf("PDF writer oracle checks passed: %u\n", checks);
    return status;
}
