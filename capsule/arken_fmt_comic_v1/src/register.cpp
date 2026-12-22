#include "arken_fmt_comic_v1/comic.hpp"
#include <algorithm>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace comic = arken::fmt::comic;
comic::Limits Bounded(const registry::Limits& limits) {
    comic::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumMembers = std::min(bounded.maximumMembers, limits.maximumItems);
    bounded.maximumPages = std::min(bounded.maximumPages, limits.maximumItems);
    // One member or decoded page is resident at a time; the totals bound work, not memory.
    bounded.maximumMemberBytes = std::min(bounded.maximumMemberBytes, limits.maximumModelBytes);
    bounded.maximumPixels = std::min(bounded.maximumPixels, limits.maximumModelBytes / 4);
    return bounded;
}
registry::Encoded Finish(comic::Result result) {
    registry::Encoded encoded;
    encoded.failure = std::move(result.failure);
    encoded.bytes = std::move(result.bytes);
    encoded.report = std::move(result.report);
    return encoded;
}
void AddFormat(registry::Registry& target, const char* id, const char* name, const char* mediaType, comic::Container container) {
    registry::FormatInfo info;
    info.id = id;
    info.name = name;
    info.family = "ebook";
    info.extensions = {id};
    info.mediaType = mediaType;
    info.sniff = [container](registry::Bytes bytes) { return comic::LooksLikeComic(container, bytes); };
    target.addFormat(std::move(info));

    registry::Transcoder transcoder;
    transcoder.from = id;
    transcoder.to = "pdf";
    transcoder.options = {
        {"dpi", "integer:10..2400", "96", "Image resolution that sets the page size; used with page_size=image."},
        {"page_size", "choice:image|a4|letter", "image", "image: each page has the size of its picture. a4, letter: the picture is fitted and centred, landscape when it is wider than tall."}};
    transcoder.notes = "One page per image in natural order. Baseline and progressive JPEG data is embedded untouched; PNG, WebP, GIF, BMP and TIFF "
        "pages are decoded and stored losslessly at 8 bits (first frame only). ComicInfo.xml title, series, number, writer and reading direction "
        "are kept; other files are skipped and counted. Encrypted, split, ZIP64 and damaged archives are rejected, as are RAR and 7-Zip containers.";
    transcoder.run = [container](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        comic::Settings settings;
        std::int64_t dpi = settings.dpi;
        std::string size = "image";
        if (!options.integer("dpi", 10, 2400, dpi)) return registry::EncodeFailure("invalid_options", "Option 'dpi' must be a whole number from 10 to 2400.");
        if (!options.choice("page_size", {"image", "a4", "letter"}, size))
            return registry::EncodeFailure("invalid_options", "Option 'page_size' must be image, a4 or letter.");
        settings.dpi = static_cast<std::uint32_t>(dpi);
        settings.pageSize = size == "a4" ? comic::PageSize::a4 : size == "letter" ? comic::PageSize::letter : comic::PageSize::image;
        return Finish(comic::ToPdf(container, source, settings, Bounded(limits)));
    };
    target.addTranscoder(std::move(transcoder));
}
// Two 1x1 GIF pages, the second in a folder, and a ComicInfo.xml.
arken::file_conversion::v1::models::Archive SampleBook() {
    arken::file_conversion::v1::models::Archive archive;
    const auto add = [&](const char* path, std::string_view content) {
        arken::file_conversion::v1::models::ArchiveEntry entry;
        entry.path = path;
        for (const char c : content) entry.data.push_back(static_cast<std::byte>(c));
        archive.entries.push_back(std::move(entry));
    };
    const std::string_view gif("GIF89a\x01\0\x01\0\x80\0\0\xff\0\0\xff\xff\xff,\0\0\0\0\x01\0\x01\0\0\x02\x02" "D\x01\0;", 35);
    add("page2.gif", gif);
    add("page10.gif", gif);
    add("ComicInfo.xml", "<?xml version=\"1.0\"?><ComicInfo><Title>Sample</Title><Series>Arken</Series><Number>1</Number></ComicInfo>");
    return archive;
}
std::vector<std::byte> SampleTar() {
    std::vector<std::byte> out;
    for (const auto& entry : SampleBook().entries) {
        std::string header(512, '\0');
        const auto put = [&](std::size_t at, std::string_view text) { std::copy(text.begin(), text.end(), header.begin() + static_cast<std::ptrdiff_t>(at)); };
        const auto octal = [&](std::size_t at, std::size_t digits, std::uint64_t value) {
            for (std::size_t i = digits; i-- > 0; value >>= 3) header[at + i] = static_cast<char>('0' + (value & 7));
        };
        put(0, entry.path);
        octal(100, 7, 0644);
        octal(108, 7, 0);
        octal(116, 7, 0);
        octal(124, 11, entry.data.size());
        octal(136, 11, 0);
        put(148, "        ");
        header[156] = '0';
        put(257, std::string_view("ustar\0" "00", 8));
        std::uint64_t sum = 0;
        for (const char c : header) sum += static_cast<std::uint8_t>(c);
        octal(148, 6, sum);
        header[154] = '\0';
        for (const char c : header) out.push_back(static_cast<std::byte>(c));
        out.insert(out.end(), entry.data.begin(), entry.data.end());
        out.resize((out.size() + 511) / 512 * 512);
    }
    out.resize(out.size() + 1024);
    return out;
}
}

void arken_fmt_comic_register(registry::Registry& target) {
    AddFormat(target, "cbz", "Comic book archive (ZIP)", "application/vnd.comicbook+zip", comic::Container::zip);
    AddFormat(target, "cbt", "Comic book archive (TAR)", "application/x-cbt", comic::Container::tar);

    registry::Encoder encoder;
    encoder.format = "cbz";
    encoder.model = std::string(registry::kind::archive);
    encoder.notes = "Archives that hold only images (and an optional ComicInfo.xml): stored members in natural page order. Folders and operating-system "
        "files (.DS_Store, Thumbs.db, desktop.ini, __MACOSX) are left out and counted; any other member is rejected.";
    encoder.run = [](const registry::Model& model, const registry::Options&, const registry::Limits& limits) {
        return Finish(comic::WriteCbz(registry::ModelAs<arken::file_conversion::v1::models::Archive>(model), Bounded(limits)));
    };
    target.addEncoder(std::move(encoder));

    auto book = comic::WriteCbz(SampleBook());
    target.addSample({"cbz", "two-gif-pages", std::move(book.bytes)});
    target.addSample({"cbt", "two-gif-pages", SampleTar()});
}
