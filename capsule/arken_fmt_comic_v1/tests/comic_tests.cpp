#include "arken_fmt_comic_v1/comic.hpp"
#include "arken_image_codecs_v1/api.hpp"
#include "fixtures.inc"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace {
namespace comic = arken::fmt::comic;
namespace registry = arken::file_conversion::v1::registry;
namespace models = arken::file_conversion::v1::models;
namespace image = arken::image::v1;
using Data = std::vector<std::byte>;
unsigned checks = 0;
void Check(bool ok, const std::string& what) { ++checks; if (!ok) throw std::runtime_error(what); }

Data Hex(const char* text) {
    const auto digit = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
    Data out;
    for (; *text; text += 2) out.push_back(static_cast<std::byte>(digit(text[0]) * 16 + digit(text[1])));
    return out;
}
Data Raw(std::string_view text) {
    const auto bytes = std::as_bytes(std::span(text));
    return {bytes.begin(), bytes.end()};
}
std::string Text(std::span<const std::byte> bytes) { return {reinterpret_cast<const char*>(bytes.data()), bytes.size()}; }
struct File {
    std::string name;
    Data data;
};
Data Zip(const std::vector<File>& files) {
    models::Archive archive;
    for (const auto& file : files) {
        models::ArchiveEntry entry;
        entry.path = file.name;
        entry.data = file.data;
        archive.entries.push_back(std::move(entry));
    }
    const auto packed = comic::WriteCbz(archive);
    if (packed.failure) throw std::runtime_error("cannot build a test archive: " + packed.failure->message);
    return packed.bytes;
}
Data One(const char* name, Data data) { return Zip({{name, std::move(data)}}); }
void Put(Data& data, std::size_t at, std::uint32_t value, int bytes) {
    for (int i = 0; i < bytes; ++i) data.at(at + static_cast<std::size_t>(i)) = std::byte(value >> (8 * i) & 0xff);
}
std::size_t Find(const Data& data, std::string_view what, std::size_t from = 0) {
    const auto at = Text(data).find(what, from);
    Check(at != std::string::npos, "test marker not found");
    return at;
}

unsigned U8At(const Data& data, std::size_t at) { return std::to_integer<unsigned>(data.at(at)); }

std::string Value(const comic::Result& result, std::string_view name) {
    for (const auto& [key, value] : result.report)
        if (key == name) return value;
    return "-";
}
void Rejects(const comic::Result& result, std::string_view code, const std::string& what) {
    Check(!result && result.bytes.empty() && result.report.empty() && result.failure->code == code,
        what + ": expected " + std::string(code) + ", got " + (result.failure ? result.failure->code + " (" + result.failure->message + ")" : "success"));
    Check(!result.failure->message.empty(), what + ": no message");
}

// A strict reader for the PDFs this capsule writes: every offset, length and reference is checked.
struct PdfImage {
    std::string dictionary, page, contents;
    Data stream;
    std::string mask;
    Data maskStream;
};
class Pdf {
public:
    explicit Pdf(const Data& bytes) : text_(Text(bytes)) {
        Check(text_.starts_with("%PDF-1.7\n") && text_.ends_with("%%EOF\n"), "PDF frame missing");
        const auto at = text_.rfind("startxref\n");
        const auto start = std::stoull(text_.substr(at + 10));
        Check(text_.compare(start, 7, "xref\n0 ") == 0, "startxref is wrong");
        const auto count = std::stoull(text_.substr(start + 7));
        auto p = text_.find('\n', start + 5) + 1;
        for (std::size_t i = 0; i < count; ++i, p += 20) {
            Check(text_[p + 18] == ' ' && text_[p + 19] == '\n', "xref entry is not 20 bytes");
            if (!i) continue;
            const auto offset = std::stoull(text_.substr(p, 10));
            const auto head = std::to_string(i) + " 0 obj\n";
            Check(text_.compare(offset, head.size(), head) == 0, "xref offset is wrong");
            objects_.push_back(offset + head.size());
        }
        Check(text_.compare(p, 8, "trailer\n") == 0, "xref count is wrong");
        trailer = text_.substr(p);
        catalog = body(reference(trailer, "/Root "));
        info = body(reference(trailer, "/Info "));
        const auto tree = body(reference(catalog, "/Pages "));
        auto kids = tree.substr(tree.find("/Kids [") + 7);
        for (std::size_t used = 0; !kids.starts_with("]"); kids.erase(0, used + 5)) {
            PdfImage page;
            page.page = body(std::stoull(kids, &used));
            page.contents = Text(stream(reference(page.page, "/Contents ")));
            const auto id = reference(page.page, "/Im0 ");
            page.dictionary = body(id);
            page.stream = stream(id);
            if (page.dictionary.find("/SMask") != std::string::npos) {
                const auto mask = reference(page.dictionary, "/SMask ");
                page.mask = body(mask);
                page.maskStream = stream(mask);
            }
            pages.push_back(std::move(page));
        }
        Check(tree.find("/Count " + std::to_string(pages.size()) + " ") != std::string::npos, "page count is wrong");
    }
    [[nodiscard]] static std::size_t reference(const std::string& text, std::string_view key) {
        const auto at = text.find(key);
        Check(at != std::string::npos, "reference missing: " + std::string(key));
        return std::stoull(text.substr(at + key.size()));
    }
    [[nodiscard]] std::string body(std::size_t id) const {
        const auto start = objects_.at(id - 1);
        return text_.substr(start, std::min(text_.find("\nstream\n", start), text_.find("\nendobj\n", start)) - start);
    }
    [[nodiscard]] Data stream(std::size_t id) const {
        const auto dictionary = body(id);
        const auto length = reference(dictionary, "/Length ");
        const auto start = objects_.at(id - 1) + dictionary.size() + 8;
        Check(text_.compare(start + length, 18, "\nendstream\nendobj\n") == 0, "stream length is wrong");
        return Raw(std::string_view(text_).substr(start, length));
    }
    std::string trailer, catalog, info;
    std::vector<PdfImage> pages;

private:
    std::string text_;
    std::vector<std::size_t> objects_;
};
Pdf Convert(const Data& source, const comic::Settings& settings = {}, comic::Container container = comic::Container::zip) {
    const auto result = comic::ToPdf(container, source, settings);
    Check(bool(result), "conversion failed: " + (result.failure ? result.failure->message : ""));
    return Pdf(result.bytes);
}

// A PDF Flate stream with /Predictor 15 is exactly a PNG IDAT, so the image codec can read it back.
std::vector<std::uint8_t> Samples(const Data& stream, std::uint32_t width, std::uint32_t height, bool gray) {
    std::string png("\x89PNG\r\n\x1a\n", 8);
    const auto be = [](std::uint32_t v) {
        std::string out;
        for (int shift = 24; shift >= 0; shift -= 8) out += static_cast<char>(v >> shift & 0xff);
        return out;
    };
    const auto chunk = [&](const std::string& type, const std::string& data) {
        std::uint32_t crc = 0xffffffffu;
        for (const char c : type + data) {
            crc ^= static_cast<std::uint8_t>(c);
            for (int k = 0; k < 8; ++k) crc = (crc & 1) ? 0xedb88320u ^ (crc >> 1) : crc >> 1;
        }
        png += be(static_cast<std::uint32_t>(data.size())) + type + data + be(~crc);
    };
    chunk("IHDR", be(width) + be(height) + '\x08' + (gray ? '\0' : '\x02') + std::string(3, '\0'));
    chunk("IDAT", Text(stream));
    chunk("IEND", "");
    const auto decoded = image::DecodeDataPng8(Raw(png));
    Check(bool(decoded) && decoded.image.width == width && decoded.image.height == height, "Flate image stream is not readable");
    return decoded.image.rgba8;
}

void NaturalOrder() {
    const std::vector<std::string> ordered{"cover.jpg", "Vol 1/1.jpg", "vol 1/2.jpg", "Vol 1/ch2/001.jpg", "Vol 1/ch2/2.jpg", "Vol 1/ch2/10.jpg",
        "Vol 1/ch10/1.jpg", "vol 2/a.jpg", "Vol 02/b.jpg", "z.jpg"};
    // Ordering is total and strict over a mixed set, including names equal but for case or zeros.
    std::vector<std::string> names{"1.jpg", "01.jpg", "001.jpg", "a1/2.jpg", "a01/1.jpg", "A1/1.jpg", "a1\\3.jpg", "a.jpg", "a10.jpg", "a9.jpg", "B.jpg", "",
        "a", "a/", "a//b", "99999999999999999999999999.jpg", "100000000000000000000000000.jpg", "\xc3\xa9.jpg", "\xff.jpg", "p-1.jpg", "p1.jpg", "p 1.jpg"};
    names.insert(names.end(), ordered.begin(), ordered.end());
    for (const auto& a : names)
        for (const auto& b : names) {
            Check(!(comic::NaturalLess(a, b) && comic::NaturalLess(b, a)), "order is not antisymmetric");
            Check(a == b || comic::NaturalLess(a, b) || comic::NaturalLess(b, a), "order is not total: " + a + " " + b);
            for (const auto& c : names)
                Check(!(comic::NaturalLess(a, b) && comic::NaturalLess(b, c)) || comic::NaturalLess(a, c), "order is not transitive");
        }
    Check(comic::NaturalLess("2.jpg", "10.jpg") && comic::NaturalLess("page9.jpg", "Page10.jpg") && comic::NaturalLess("B2/1.jpg", "b10/1.jpg")
        && comic::NaturalLess("page.jpg", "page2.jpg") && comic::NaturalLess("99999999999999999999999999.jpg", "100000000000000000000000000.jpg")
        && comic::NaturalLess("a\\2.jpg", "a/10.jpg"), "natural order is wrong");
    // Folders that differ only by zeros stay contiguous.
    Check(comic::NaturalLess("a01/1.jpg", "a1/2.jpg") == comic::NaturalLess("a01/2.jpg", "a1/1.jpg"), "folders interleave");
}

void Books() {
    using enum comic::Container;
    const auto baseline = Hex(jpeg_baseline), gray = Hex(jpeg_gray);
    for (const auto* fixture : {cbz_book, cbz_stored, cbz_streamed}) {
        const auto source = Hex(fixture);
        Check(comic::LooksLikeComic(zip, source), "book not recognised");
        const auto result = comic::ToPdf(zip, source);
        Check(bool(result), "book rejected");
        const Pdf pdf(result.bytes);
        // ch2 (9, 10, 11) before ch10.
        Check(pdf.pages.size() == 4 && pdf.pages[0].stream == baseline && pdf.pages[3].stream == gray, "page order or JPEG data changed");
        Check(pdf.pages[1].dictionary.find("/SMask") != std::string::npos && pdf.pages[2].dictionary.find("/SMask") == std::string::npos, "masks are wrong");
        Check(Value(result, "pages") == "4" && Value(result, "jpeg_pages_untouched") == "2" && Value(result, "decoded_pages") == "2"
            && Value(result, "comic_info") == "used" && Value(result, "skipped_members") == "4" && Value(result, "skipped_companion_files") == "1"
            && Value(result, "skipped_system_files") == "2" && Value(result, "transparent_pages") == "1" && Value(result, "right_to_left") == "true"
            && Value(result, "title") == "Caf\xc3\xa9 & Co (1)" && Value(result, "number") == "3" && Value(result, "writer") == "A. Writer",
            "book report is wrong");
        Check(pdf.info.find("/Title <FEFF00430061006600E9") != std::string::npos
            && pdf.info.find("/Subject <FEFF90326483002000230033>") != std::string::npos && pdf.info.find("/Author (A. Writer)") != std::string::npos
            && pdf.info.find("/Number (3)") != std::string::npos, "Info dictionary is wrong: " + pdf.info);
        Check(pdf.catalog.find("/Direction /R2L") != std::string::npos, "reading direction lost");
        Check(comic::ToPdf(zip, source).bytes == result.bytes, "output is not deterministic");
    }
    for (const auto* fixture : {cbt_pax, cbt_gnu, cbt_ustar}) {
        const auto result = comic::ToPdf(tar, Hex(fixture));
        Check(bool(result), "TAR book rejected");
        const Pdf pdf(result.bytes);
        // ch2 x3, ch10, the hard link ch11.jpg, the long name; the symlink is counted.
        Check(pdf.pages.size() == 6 && pdf.pages[0].stream == baseline && pdf.pages[3].stream == gray && pdf.pages[4].stream == gray
            && pdf.pages[5].stream == baseline, "TAR page order or data changed");
        Check(Value(result, "skipped_links_and_devices") == "1" && Value(result, "skipped_members") == "5", "TAR report is wrong");
    }
}

void JpegPages() {
    for (const auto* fixture : {jpeg_baseline, jpeg_progressive, jpeg_gray, jpeg_cmyk, jpeg_icc, jpeg_rotated}) {
        const auto data = Hex(fixture);
        const auto pdf = Convert(One("p.jpg", data));
        const auto& page = pdf.pages.at(0);
        const auto has = [&](std::string_view what) { return page.dictionary.find(what) != std::string::npos; };
        Check(page.stream == data && has("/DCTDecode") && has("/Width 16 /Height 12"), "JPEG page changed");
        Check(has("/Decode [1 0 1 0 1 0 1 0]") == (fixture == jpeg_cmyk) && has("/DeviceCMYK") == (fixture == jpeg_cmyk), "CMYK page is wrong");
        Check(has("/DeviceGray") == (fixture == jpeg_gray) && has("/ICCBased") == (fixture == jpeg_icc), "colour space is wrong");
        if (fixture == jpeg_rotated)
            Check(page.page.find("/MediaBox [0 0 9 12]") != std::string::npos && page.contents == "q 0 -12 9 0 0 12 cm /Im0 Do Q", "orientation is wrong");
        else
            Check(page.page.find("/MediaBox [0 0 12 9]") != std::string::npos && page.contents == "q 12 0 0 9 0 0 cm /Im0 Do Q", "page box is wrong");
    }
    // The type follows the content, not the extension.
    const auto swapped = Convert(Zip({{"1.png", Hex(jpeg_baseline)}, {"2.jpg", Hex(png_rgb)}}));
    Check(swapped.pages[0].stream == Hex(jpeg_baseline) && swapped.pages[1].dictionary.find("/FlateDecode") != std::string::npos, "misnamed pages");
    // One profile object serves every page.
    const auto shared = comic::ToPdf(comic::Container::zip, Zip({{"1.jpg", Hex(jpeg_icc)}, {"2.jpg", Hex(jpeg_icc)}}));
    const auto text = Text(shared.bytes);
    Check(text.find("/Alternate") != std::string::npos && text.find("/Alternate") == text.rfind("/Alternate"), "profile repeated");
    // All eight orientations give a box of the right shape.
    auto rotated = Hex(jpeg_rotated);
    const auto tag = Find(rotated, std::string_view("\x01\x12\0\3\0\0\0\1\0\6", 10)) + 9;
    for (unsigned value = 0; value < 10; ++value) {
        rotated[tag] = std::byte(value);
        const auto pdf = Convert(One("p.jpg", rotated));
        Check((pdf.pages[0].page.find("[0 0 9 12]") != std::string::npos) == (value >= 5 && value <= 8), "orientation box is wrong");
    }
    const auto bad = [&](Data data, std::string_view code, const std::string& what) {
        const auto result = comic::ToPdf(comic::Container::zip, Zip({{"0.jpg", Hex(jpeg_gray)}, {"dir/bad page.jpg", std::move(data)}}));
        Rejects(result, code, what);
        Check(result.failure->message.find("'dir/bad page.jpg'") != std::string::npos, what + ": member not named");
    };
    const auto good = Hex(jpeg_baseline);
    for (std::size_t cut = 3; cut < good.size(); ++cut) bad(Data(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(cut)), "invalid_jpeg", "truncated JPEG");
    const auto frame = Find(good, std::string_view("\xff\xc0\0\x11", 4));
    const auto with = [&](std::size_t at, unsigned value) { auto data = good; data[frame + at] = std::byte(value); return data; };
    bad(with(1, 0xc9), "unsupported_jpeg", "arithmetic JPEG");
    bad(with(1, 0xc3), "unsupported_jpeg", "lossless JPEG");
    bad(with(4, 12), "unsupported_jpeg", "12-bit JPEG");
    bad(with(6, 0), "unsupported_jpeg", "zero height");
    bad(with(8, 0), "invalid_jpeg", "zero width");
    bad(with(9, 2), "unsupported_jpeg", "two components");
    bad(with(9, 4), "invalid_jpeg", "component count beyond the header");
    bad(with(11, 0), "invalid_jpeg", "zero sampling");
    // Damaged coding tables and scan parameters leave a page that no decoder can show.
    const auto damaged = [&](const Data& source, std::string_view marker, std::size_t offset, unsigned value, const char* what) {
        auto data = source;
        data[Find(data, marker) + offset] = std::byte(value);
        bad(std::move(data), "invalid_jpeg", what);
    };
    const std::string_view dqt("\xff\xdb\0\x43", 4), dht("\xff\xc4\0", 3), sos("\xff\xda\0", 3);
    damaged(good, dqt, 4, 0x04, "quantisation table number");
    damaged(good, dqt, 4, 0x20, "quantisation precision");
    damaged(good, dqt, 4, 0x10, "16-bit quantisation table of 8-bit size");
    damaged(good, dqt, 4, 0x03, "quantisation table a component needs");
    damaged(good, dht, 4, 0x04, "Huffman table number");
    damaged(good, dht, 4, 0x20, "Huffman table class");
    damaged(good, dht, 4, 0x03, "Huffman table a scan needs");
    damaged(good, dht, 5, 200, "Huffman table longer than its segment");
    damaged(good, dht, 5, 2, "two one-bit Huffman codes");
    damaged(good, dht, 21, 16, "DC symbol above 15");
    damaged(good, sos, 6, 0x30, "scan table selector");
    damaged(good, sos, 6, 0x05, "scan table selector out of range");
    damaged(good, sos, 7, U8At(good, Find(good, sos) + 5), "component named twice");
    bad(with(11, 0x44), "invalid_jpeg", "more than ten blocks in a unit");
    const auto progressive = Hex(jpeg_progressive);
    damaged(progressive, sos, 11, 5, "DC scan with AC coefficients");
    damaged(progressive, sos, 13, 0x0e, "bit position out of range");
    damaged(progressive, sos, 13, 0x30, "refinement by more than one bit");
    // 'R','G','B' component ids without JFIF or APP14 mean untransformed RGB.
    auto rgb = good;
    rgb[Find(rgb, "JFIF")] = std::byte{'X'};
    const auto scan = Find(rgb, std::string_view("\xff\xda\0\x0c\3", 5)) + 5;
    for (std::size_t i = 0; i < 3; ++i) rgb[frame + 10 + i * 3] = rgb[scan + i * 2] = std::byte("RGB"[i]);
    Check(Convert(One("p.jpg", rgb)).pages[0].dictionary.find("/ColorTransform 0") != std::string::npos, "untagged RGB JPEG");
    // An ICC profile for another colour model is ignored and reported.
    auto profile = Hex(jpeg_icc);
    profile[Find(profile, "RGB XYZ ")] = std::byte{'X'};
    const auto ignored = comic::ToPdf(comic::Container::zip, One("p.jpg", profile));
    Check(bool(ignored) && Value(ignored, "ignored_icc_profiles") == "1" && Text(ignored.bytes).find("ICCBased") == std::string::npos, "mismatched profile used");
}

void DecodedPages() {
    const struct { const char* fixture; image::Format format; bool mask, gray; } cases[]{{png_rgb, image::Format::png, false, false},
        {png_rgba, image::Format::png, true, false}, {png_palette, image::Format::png, false, false}, {png_gray16, image::Format::png, false, true},
        {webp_lossless, image::Format::webp, false, false}, {bmp_rgb, image::Format::bmp, false, false}, {tiff_lzw, image::Format::tiff, false, false},
        {gif_animated, image::Format::gif, false, true}};
    for (const auto& one : cases) {
        const auto data = Hex(one.fixture);
        image::DecodeOptions options;
        options.allowPng16BitRenderingDerivative = true;
        const auto expected = image::DecodeImage(one.format, data, options);
        const auto result = comic::ToPdf(comic::Container::zip, One("p.png", data));
        Check(bool(expected) && bool(result), "decoded page rejected");
        const Pdf pdf(result.bytes);
        const auto& page = pdf.pages.at(0);
        const auto width = expected.image.width, height = expected.image.height;
        const auto colour = Samples(page.stream, width, height, one.gray);
        const auto alpha = one.mask ? Samples(page.maskStream, width, height, true) : std::vector<std::uint8_t>{};
        for (std::size_t i = 0; i < std::size_t(width) * height * 4; i += 4) {
            Check(std::equal(colour.begin() + static_cast<std::ptrdiff_t>(i), colour.begin() + static_cast<std::ptrdiff_t>(i) + 3,
                expected.image.rgba8.begin() + static_cast<std::ptrdiff_t>(i)), "decoded pixels changed");
            Check(!one.mask || alpha[i] == expected.image.rgba8[i + 3], "decoded alpha changed");
        }
        Check(page.mask.empty() != one.mask && (page.dictionary.find("/DeviceGray") != std::string::npos) == one.gray, "decoded colour space is wrong");
        Check((Value(result, "pages_reduced_to_8_bit") == "1") == (one.fixture == png_gray16)
            && (Value(result, "dropped_frames") == "1") == (one.fixture == gif_animated)
            && (Value(result, "lossy_output") == "true") == (one.fixture == gif_animated || one.fixture == png_gray16), "loss is not reported");
    }
    const auto reject = [](const char* name, Data data, std::string_view code) {
        Rejects(comic::ToPdf(comic::Container::zip, One(name, std::move(data))), code, name);
    };
    reject("a.jxl", Hex(jxl_header), "unsupported_image");
    auto broken = Hex(png_rgb);
    broken.resize(broken.size() / 2);
    reject("half.png", broken, "invalid_image");
    auto huge = Hex(png_rgb);
    huge[18] = std::byte{0x20}; // width 8192 + the original
    reject("huge.png", huge, "pixel_limit");
    huge = Hex(gif_animated);
    Put(huge, 8, 8193, 2);
    reject("huge.gif", huge, "pixel_limit");
    // Exif orientation 6 in a WebP (VP8X + VP8L + EXIF) is not applied, and said so.
    const auto still = Text(Hex(webp_lossless));
    const image::DecodeResult plain = image::DecodeImage(image::Format::webp, Hex(webp_lossless));
    for (const char orientation : {'\6', '\1'}) {
        std::string body("WEBPVP8X\x0a\0\0\0\x08\0\0\0", 16);
        for (const auto side : {plain.image.width, plain.image.height})
            for (int shift = 0; shift < 24; shift += 8) body += static_cast<char>((side - 1) >> shift & 0xff);
        body += still.substr(still.find("VP8L")) + std::string("EXIF\x1a\0\0\0II*\0\x08\0\0\0\1\0\x12\1\3\0\1\0\0\0", 26) + orientation + std::string(7, '\0');
        std::string file = "RIFF";
        for (int shift = 0; shift < 32; shift += 8) file += static_cast<char>(body.size() >> shift & 0xff);
        const auto turned = comic::ToPdf(comic::Container::zip, One("1.webp", Raw(file + body)));
        Check(bool(turned), "WebP with Exif: " + (turned ? std::string() : turned.failure->message));
        Check(Value(turned, "pages_with_ignored_orientation") == (orientation == 6 ? "1" : "-"), "ignored orientation is not reported");
    }
    // A page kind that is not read stops the conversion instead of vanishing from the book.
    auto vector = One("page1.jpg", Hex(jpeg_gray));
    for (std::size_t at = 0; (at = Text(vector).find("page1.jpg", at)) != std::string::npos; ++at)
        for (std::size_t i = 0; i < 3; ++i) vector[at + 6 + i] = std::byte("svg"[i]);
    Check(bool(comic::ToPdf(comic::Container::zip, vector)), "the content decides, not the extension");
    std::string tar(1024 * 3, '\0');
    const std::string_view picture = "<svg xmlns='http://www.w3.org/2000/svg'/>";
    std::copy_n("page.svg", 8, tar.begin());
    std::copy_n("00000000051", 11, tar.begin() + 124);
    std::copy_n("ustar", 5, tar.begin() + 257);
    std::copy(picture.begin(), picture.end(), tar.begin() + 512);
    std::copy_n("        ", 8, tar.begin() + 148);
    unsigned sum = 0;
    for (std::size_t i = 0; i < 512; ++i) sum += static_cast<std::uint8_t>(tar[i]);
    for (std::size_t i = 6; i-- > 0; sum >>= 3) tar[148 + i] = static_cast<char>('0' + (sum & 7));
    Rejects(comic::ToPdf(comic::Container::tar, Raw(tar)), "unrecognized_image", "SVG page");
    const auto avif = comic::ToPdf(comic::Container::zip, One("a.avif", Hex(avif_header)));
    Check(!avif && avif.failure->message.find("'a.avif'") != std::string::npos, "AVIF header accepted");
}

void PageSizes() {
    const auto source = Zip({{"1.jpg", Hex(jpeg_baseline)}, {"2.jpg", Hex(jpeg_rotated)}});
    comic::Settings settings;
    settings.pageSize = comic::PageSize::a4;
    auto pdf = Convert(source, settings);
    Check(pdf.pages[0].page.find("[0 0 841.89 595.276]") != std::string::npos && pdf.pages[0].contents == "q 793.701 0 0 595.276 24.094 0 cm /Im0 Do Q",
        "A4 landscape page is wrong: " + pdf.pages[0].contents);
    Check(pdf.pages[1].page.find("[0 0 595.276 841.89]") != std::string::npos, "A4 portrait page is wrong");
    settings.pageSize = comic::PageSize::letter;
    Check(Convert(source, settings).pages[1].page.find("[0 0 612 792]") != std::string::npos, "Letter page is wrong");
    settings = {};
    settings.dpi = 300;
    Check(Convert(source, settings).pages[0].page.find("[0 0 3.84 3]") != std::string::npos, "300 dpi page is wrong");
    settings.dpi = 9;
    Rejects(comic::ToPdf(comic::Container::zip, source, settings), "invalid_options", "9 dpi");
    settings.dpi = 2401;
    Rejects(comic::ToPdf(comic::Container::zip, source, settings), "invalid_options", "2401 dpi");
    // A very long strip is scaled to the largest PDF page, not cut.
    auto strip = Hex(jpeg_baseline);
    Put(strip, Find(strip, std::string_view("\xff\xc0\0\x11", 4)) + 5, 0xffff, 2);
    settings.dpi = 72;
    const auto scaled = comic::ToPdf(comic::Container::zip, One("p.jpg", strip), settings);
    Check(bool(scaled) && Value(scaled, "pages_scaled_to_pdf_limit") == "1" && Pdf(scaled.bytes).pages[0].page.find(" 14400]") != std::string::npos, "strip page");
}

void Metadata() {
    const auto status = [](std::string_view xml, std::string_view key = "comic_info") {
        const auto result = comic::ToPdf(comic::Container::zip, Zip({{"1.jpg", Hex(jpeg_gray)}, {"ComicInfo.xml", Raw(xml)}}));
        Check(bool(result), "metadata stopped the conversion");
        (void)Pdf(result.bytes);
        return Value(result, key);
    };
    Check(status("<ComicInfo><Title>a &#x263A;<![CDATA[ <b>]]></Title></ComicInfo>", "title") == "a \xe2\x98\xba <b>", "entities or CDATA");
    Check(status("<ComicInfo><Series>S)</Series></ComicInfo>", "series") == "S)", "series");
    Check(status("<ComicInfo/>") == "used" && status("<!-- c --><ComicInfo a='>'></ComicInfo>\n") == "used", "empty metadata");
    Check(status(std::string("<ComicInfo><Title>") + std::string(5000, 'x') + "</Title></ComicInfo>", "title").size() == 1000, "long title");
    for (const auto* bad : {"x", "<ComicInfo>", "<ComicInfo><Title>&bogus;</Title></ComicInfo>", "<!DOCTYPE a [<!ENTITY b 'c'>]><ComicInfo/>", "<Other/>",
             "</ComicInfo>", "<ComicInfo/><ComicInfo/>", "<ComicInfo><Title>\xff</Title></ComicInfo>", "<ComicInfo", "<!--", "<?", "<>",
             "<ComicInfo><Title>&#xD800;</Title></ComicInfo>", "\xff\xfe<"})
        Check(status(bad) == "malformed", std::string("malformed metadata used: ") + bad);
    Check(status(std::string(1024 * 1024 + 1, ' ')) == "too_large", "metadata size limit");
    Check(status("<ComicInfo><Title>t</Title><Year>1999</Year><Pages><Page Image='0'/></Pages><Notes/></ComicInfo>", "comic_info_unused_fields") == "2"
        && status("<ComicInfo><Title>t</Title></ComicInfo>", "comic_info_unused_fields") == "-", "unused metadata is not counted");
    Check(status("<ComicInfo><Title>" + std::string(1001, 'x') + "</Title></ComicInfo>", "comic_info_shortened_values") == "1"
        && status("<ComicInfo><Title>" + std::string(1000, 'x') + "</Title></ComicInfo>", "comic_info_shortened_values") == "-", "shortened metadata is not counted");
    auto commented = Zip({{"1.jpg", Hex(jpeg_gray)}});
    Check(Value(comic::ToPdf(comic::Container::zip, commented), "dropped_archive_comment") == "-", "comment invented");
    Put(commented, commented.size() - 2, 2, 2);
    commented.insert(commented.end(), 2, std::byte{'c'});
    Check(Value(comic::ToPdf(comic::Container::zip, commented), "dropped_archive_comment") == "true", "archive comment is not reported");
    std::string wide("\xff\xfe", 2);
    for (const char c : std::string("<ComicInfo><Number>7</Number></ComicInfo>")) (wide += c) += '\0';
    Check(status(wide, "number") == "7", "UTF-16 metadata");
}

void Containers() {
    using enum comic::Container;
    Rejects(comic::ToPdf(zip, Hex(cbz_encrypted)), "encrypted", "ZipCrypto");
    Rejects(comic::ToPdf(zip, Hex(cbz_aes)), "encrypted", "AES");
    Rejects(comic::ToPdf(zip, Hex(cbz_zip64)), "zip64_unsupported", "ZIP64");
    Rejects(comic::ToPdf(zip, Hex(cbz_bzip2)), "unsupported_compression", "bzip2 member");
    Rejects(comic::ToPdf(zip, Hex(cb7)), "sevenzip_container", "7z");
    Rejects(comic::ToPdf(zip, Raw("Rar!\x1a\x07 and more")), "rar_container", "RAR");
    Rejects(comic::ToPdf(tar, Raw("Rar!\x1a\x07 and more")), "rar_container", "RAR as CBT");
    Rejects(comic::ToPdf(zip, Hex(cbt_pax)), "wrong_container", "TAR as CBZ");
    Rejects(comic::ToPdf(tar, Hex(cbz_book)), "wrong_container", "ZIP as CBT");
    Rejects(comic::ToPdf(tar, Raw("\x1f\x8b\x08 gz")), "compressed_tar", "gzip as CBT");
    Rejects(comic::ToPdf(zip, Raw("%PDF-1.4 ................")), "wrong_container", "PDF as CBZ");
    Rejects(comic::ToPdf(zip, Raw(std::string(100, 'x'))), "wrong_container", "noise as CBZ");
    Rejects(comic::ToPdf(tar, Raw(std::string(2048, 'x'))), "wrong_container", "noise as CBT");
    Rejects(comic::ToPdf(zip, {}), "truncated", "empty CBZ");
    Rejects(comic::ToPdf(tar, {}), "truncated", "empty CBT");
    Rejects(comic::ToPdf(tar, Data(1024)), "no_pages", "CBT with no members");
    Rejects(comic::ToPdf(zip, Raw(std::string("PK\x05\x06", 4) + std::string(18, '\0'))), "no_pages", "CBZ with no members");

    const auto good = Zip({{"1.jpg", Hex(jpeg_gray)}, {"2.jpg", Hex(jpeg_gray)}});
    const auto central = Find(good, "PK\x01\x02"), second = Find(good, "PK\x01\x02", central + 4), end = Find(good, "PK\x05\x06");
    const auto patched = [&](std::size_t at, std::uint32_t value, int bytes) { auto data = good; Put(data, at, value, bytes); return comic::ToPdf(zip, data); };
    Rejects(patched(central + 16, 1, 4), "invalid_zip", "CRC disagreement");
    auto crc = good;
    crc[central - 1] ^= std::byte{1};
    Rejects(comic::ToPdf(zip, crc), "crc_mismatch", "damaged data");
    Rejects(patched(second + 42, 0, 4), "invalid_zip", "header reuse");
    Rejects(patched(central + 24, 0xffffffffu, 4), "zip64_unsupported", "saturated size");
    Rejects(patched(end + 8, 1, 2), "multi_volume", "split archive");
    Rejects(patched(end + 16, 0, 4), "invalid_zip", "directory offset");
    Rejects(patched(central + 8, 1, 2), "encrypted", "encryption flag");
    auto duplicate = good;
    for (const auto at : {second + 46, Find(good, "2.jpg")}) duplicate[at] = std::byte{'1'};
    Rejects(comic::ToPdf(zip, duplicate), "duplicate_member", "duplicate");
    // A deflated member that claims more than deflate can produce is refused before allocation,
    // and one that lies within the possible range is refused after a bounded inflate.
    const auto deflated = Hex(cbz_book);
    const auto entry = Find(deflated, "PK\x01\x02"), size = entry + 24;
    for (const std::uint32_t claim : {60'000'000u, 5'000u, 1u}) {
        auto lie = deflated;
        Put(lie, size, claim, 4);
        Put(lie, 22, claim, 4);
        Rejects(comic::ToPdf(zip, lie), "corrupt_member", "false size");
    }

    const auto book = Hex(cbt_ustar);
    auto broken = book;
    broken[0] ^= std::byte{1};
    Rejects(comic::ToPdf(tar, broken), "wrong_container", "first header checksum");
    broken = book;
    broken[512] ^= std::byte{1};
    Rejects(comic::ToPdf(tar, broken), "invalid_tar", "second header checksum");
    broken = book;
    broken.back() = std::byte{1};
    Rejects(comic::ToPdf(tar, broken), "invalid_tar", "data after the end");
}

void Sweeps() {
    using enum comic::Container;
    for (const auto& [container, fixture] : {std::pair{zip, cbz_book}, std::pair{zip, cbz_streamed}, std::pair{tar, cbt_pax}, std::pair{tar, cbt_gnu}}) {
        const auto source = Hex(fixture);
        // TAR padding after the first end block is optional, so only cuts before it are truncations.
        auto last = source.size();
        if (container == tar) {
            while (source[last - 1] == std::byte{0}) --last;
            last = (last + 511) / 512 * 512 + 512;
        }
        for (std::size_t cut = 0; cut < last; cut += container == tar ? 61 : 7)
            Check(!comic::ToPdf(container, std::span(source).first(cut)), "truncated container accepted");
        Check(!comic::ToPdf(container, std::span(source).first(last - 1)), "container without its last byte accepted");
        std::uint32_t seed = 20260731, accepted = 0;
        const auto next = [&] { seed = seed * 1664525u + 1013904223u; return seed >> 8; };
        for (int round = 0; round < 5000; ++round) {
            auto mutated = source;
            for (std::uint32_t n = 1 + next() % 4; n; --n) mutated[next() % mutated.size()] = std::byte(next() & 0xff);
            const auto result = comic::ToPdf(container, mutated);
            Check(bool(result) != result.bytes.empty(), "mutation gave neither a result nor a failure");
            if (result) {
                ++accepted;
                (void)Pdf(result.bytes);
            }
        }
        Check(accepted < 5000, "no mutation was noticed");
    }
    // Images behind a valid checksum: the pages' own parsers see the damage.
    for (const auto* fixture : {jpeg_baseline, jpeg_progressive, jpeg_icc, jpeg_rotated, png_rgba, webp_lossless, gif_animated, bmp_rgb, tiff_lzw}) {
        const auto source = Hex(fixture);
        std::uint32_t seed = 7;
        const auto next = [&] { seed = seed * 1664525u + 1013904223u; return seed >> 8; };
        for (int round = 0; round < 2000; ++round) {
            auto mutated = source;
            for (std::uint32_t n = 1 + next() % 3; n; --n) mutated[4 + next() % (mutated.size() - 4)] = std::byte(next() & 0xff);
            models::Archive archive;
            archive.entries.emplace_back();
            archive.entries[0].path = "p.jpg";
            archive.entries[0].data = std::move(mutated);
            const auto packed = comic::WriteCbz(archive);
            if (!packed) continue; // the signature itself was hit
            comic::Limits limits;
            limits.maximumPixels = 1024 * 1024;
            const auto result = comic::ToPdf(zip, packed.bytes, {}, limits);
            Check(bool(result) != result.bytes.empty(), "image mutation gave neither a result nor a failure");
            if (result) (void)Pdf(result.bytes);
        }
    }
    std::uint32_t seed = 99;
    const auto info = Hex(comic_info);
    for (int round = 0; round < 1500; ++round) {
        auto mutated = info;
        for (int n = 0; n < 3; ++n) {
            seed = seed * 1664525u + 1013904223u;
            mutated[(seed >> 8) % mutated.size()] = std::byte(seed >> 24);
        }
        (void)Pdf(comic::ToPdf(zip, Zip({{"1.jpg", Hex(jpeg_gray)}, {"ComicInfo.xml", mutated}})).bytes);
    }
}

void Boundaries() {
    using enum comic::Container;
    const auto source = Hex(cbz_book);
    const auto pdf = comic::ToPdf(zip, source).bytes;
    const auto expanded = [&] {
        std::uint64_t total = 0;
        for (const auto* f : {jpeg_gray, png_rgba, jpeg_baseline, webp_lossless, comic_info}) total += Hex(f).size();
        return total;
    }();
    const auto largest = std::max({Hex(jpeg_gray).size(), Hex(png_rgba).size(), Hex(jpeg_baseline).size(), Hex(webp_lossless).size()});
    const auto boundary = [&](std::uint64_t comic::Limits::*member, std::uint64_t value, std::string_view code) {
        comic::Limits limits;
        limits.*member = value;
        Check(comic::ToPdf(zip, source, {}, limits).bytes == pdf, "limit rejects its own boundary: " + std::string(code));
        limits.*member = value - 1;
        Rejects(comic::ToPdf(zip, source, {}, limits), code, "one below the boundary");
    };
    boundary(&comic::Limits::maximumSourceBytes, source.size(), "source_limit");
    boundary(&comic::Limits::maximumOutputBytes, pdf.size(), "output_limit");
    boundary(&comic::Limits::maximumMembers, 8, "member_limit");
    boundary(&comic::Limits::maximumPages, 4, "page_limit");
    boundary(&comic::Limits::maximumMemberBytes, largest, "member_size_limit");
    boundary(&comic::Limits::maximumExpandedBytes, expanded, "expanded_limit");
    boundary(&comic::Limits::maximumPixels, 192, "pixel_limit");
    boundary(&comic::Limits::maximumDecodedPixels, 384, "pixel_limit");
    boundary(&comic::Limits::maximumJpegPixels, 192, "pixel_limit");
    comic::Limits limits;
    limits.maximumMembers = 3;
    Rejects(comic::ToPdf(tar, Hex(cbt_pax), {}, limits), "member_limit", "TAR members");
    for (std::uint64_t cap = 0; cap < pdf.size(); cap += 97) {
        comic::Limits small;
        small.maximumOutputBytes = cap;
        Rejects(comic::ToPdf(zip, source, {}, small), "output_limit", "small output");
    }
}

void Writer() {
    models::Archive archive;
    const auto add = [&](const char* path, Data data, models::ArchiveEntryKind kind = models::ArchiveEntryKind::file) {
        models::ArchiveEntry entry;
        entry.path = path;
        entry.kind = kind;
        entry.data = std::move(data);
        archive.entries.push_back(std::move(entry));
    };
    add("b", {}, models::ArchiveEntryKind::directory);
    add("b/10.jpg", Hex(jpeg_gray));
    add("b/2.jpg", Hex(jpeg_baseline));
    add("b/\xc3\xa9.png", Hex(png_rgb));
    add("ComicInfo.xml", Hex(comic_info));
    add("__MACOSX/b/._2.jpg", Raw("x"));
    archive.entries[1].hasModified = true;
    archive.entries[1].modifiedUnixSeconds = 1580702706; // 2020-02-03 04:05:06 UTC
    const auto packed = comic::WriteCbz(archive);
    Check(bool(packed) && Value(packed, "pages") == "3" && Value(packed, "comic_info") == "kept" && Value(packed, "dropped_directory_entries") == "1"
        && Value(packed, "dropped_system_files") == "1", "CBZ writer report");
    Check(comic::WriteCbz(archive).bytes == packed.bytes, "CBZ writer is not deterministic");
    Check(comic::LooksLikeComic(comic::Container::zip, packed.bytes) && !comic::LooksLikeComic(comic::Container::tar, packed.bytes), "own CBZ not recognised");
    const auto at = Find(packed.bytes, "b/10.jpg") - 30;
    Check(packed.bytes[at + 10] == std::byte{0xa3} && packed.bytes[at + 11] == std::byte{0x20} && packed.bytes[at + 12] == std::byte{0x43}
        && packed.bytes[at + 13] == std::byte{0x50}, "DOS time is wrong");
    const auto pdf = Convert(packed.bytes);
    Check(pdf.pages.size() == 3 && pdf.pages[0].stream == Hex(jpeg_baseline) && pdf.pages[1].stream == Hex(jpeg_gray), "written CBZ does not read back");
    comic::Limits limits;
    limits.maximumOutputBytes = packed.bytes.size();
    Check(bool(comic::WriteCbz(archive, limits)), "CBZ output boundary");
    --limits.maximumOutputBytes;
    Rejects(comic::WriteCbz(archive, limits), "output_limit", "CBZ output limit");
    const auto fails = [&](const char* path, Data data, models::ArchiveEntryKind kind, std::string_view code) {
        const auto saved = archive;
        add(path, std::move(data), kind);
        Rejects(comic::WriteCbz(archive), code, path);
        archive = saved;
    };
    using enum models::ArchiveEntryKind;
    fails("readme.txt", Raw("hello"), file, "not_images");
    fails("fake.jpg", Raw("hello"), file, "not_images");
    fails("empty.jpg", {}, file, "not_images");
    fails("link.jpg", {}, symlink, "not_images");
    fails("b/2.jpg", Hex(jpeg_gray), file, "duplicate_member");
    for (const auto* path : {"../a.jpg", "/a.jpg", "a//b.jpg", "a\\b.jpg", "C:/a.jpg", "a\nb.jpg", "\xff.jpg", ""}) fails(path, Hex(jpeg_gray), file, "invalid_model");
    Rejects(comic::WriteCbz({}), "no_pages", "empty archive");
}

void Registration() {
    registry::Registry formats;
    arken_fmt_comic_register(formats);
    registry::FormatInfo pdf;
    pdf.id = "pdf"; pdf.name = "PDF"; pdf.family = "document"; pdf.extensions = {"pdf"}; pdf.mediaType = "application/pdf";
    formats.addFormat(pdf);
    // A stand-in archive reader: every source is one JPEG page.
    registry::FormatInfo box;
    box.id = "box"; box.name = "Box"; box.family = "archive"; box.extensions = {"box"}; box.mediaType = "application/x-box";
    formats.addFormat(box);
    registry::Decoder decoder;
    decoder.format = "box"; decoder.model = std::string(registry::kind::archive);
    decoder.run = [](registry::Bytes source, const registry::Options&, const registry::Limits&) {
        models::Archive archive;
        archive.entries.emplace_back();
        archive.entries[0].path = "p.jpg";
        archive.entries[0].data.assign(source.begin(), source.end());
        registry::Decoded result;
        result.model = registry::MakeModel(registry::kind::archive, std::move(archive));
        return result;
    };
    formats.addDecoder(decoder);

    Check(formats.format("cbz") == formats.formatForFileName("Book 1.CBZ") && formats.format("cbt")->mediaType == "application/x-cbt", "format lookup");
    Check(formats.samples().size() == 2, "samples missing");
    for (const auto& sample : formats.samples()) {
        for (const auto* id : {"cbz", "cbt"}) Check(formats.format(id)->sniff(sample.bytes) == (sample.format == id), "sniffer is wrong");
        const auto converted = formats.convert(sample.format, "pdf", sample.bytes);
        Check(bool(converted) && converted.mediaType == "application/pdf" && converted.route == "transcode" && !converted.lossy, "sample does not convert");
        Check(converted.bytes == formats.convert(sample.format, "pdf", sample.bytes).bytes, "sample is not deterministic");
        const Pdf read(converted.bytes);
        Check(read.pages.size() == 2 && read.info.find("/Title (Sample)") != std::string::npos && read.info.find("(Arken #1)") != std::string::npos, "sample PDF is wrong");
        for (const auto& [name, value, ok] : {std::tuple{"dpi", "10", true}, {"dpi", "2400", true}, {"dpi", "2401", false}, {"dpi", "x", false},
                 {"page_size", "a4", true}, {"page_size", "letter", true}, {"page_size", "image", true}, {"page_size", "a3", false}, {"quality", "5", false}}) {
            registry::Options options;
            options.set(name, value);
            const auto result = formats.convert(sample.format, "pdf", sample.bytes, options);
            Check(bool(result) == ok && (ok || result.failure->code == "invalid_options"), std::string("option ") + name + "=" + value);
        }
        registry::Limits limits;
        limits.maximumOutputBytes = 100;
        Check(formats.convert(sample.format, "pdf", sample.bytes, {}, limits).failure->code == "output_limit", "registry output limit");
    }
    const auto packed = formats.convert("box", "cbz", Hex(jpeg_baseline));
    Check(bool(packed) && packed.route == "decode:archive:encode" && packed.mediaType == "application/vnd.comicbook+zip", "archive to CBZ route");
    const auto pages = formats.convert("cbz", "pdf", packed.bytes);
    Check(bool(pages) && Pdf(pages.bytes).pages[0].stream == Hex(jpeg_baseline), "archive to CBZ to PDF");
    Check(formats.convert("box", "cbz", Raw("text")).failure->code == "not_images", "archive without images became CBZ");
}

// comic_tests --convert cbz|cbt SOURCE OUTPUT [DPI|a4|letter]: used by oracle.py, never by CTest.
int ConvertFile(int argc, char** argv) {
    if (argc < 5) return 2;
    std::ifstream in(argv[3], std::ios::binary);
    const std::string source((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    comic::Settings settings;
    if (argc > 5) {
        const std::string option = argv[5];
        if (option == "a4") settings.pageSize = comic::PageSize::a4;
        else if (option == "letter") settings.pageSize = comic::PageSize::letter;
        else settings.dpi = static_cast<std::uint32_t>(std::stoul(option));
    }
    const auto result = comic::ToPdf(std::string(argv[2]) == "cbt" ? comic::Container::tar : comic::Container::zip, std::as_bytes(std::span(source)), settings);
    if (!result) {
        std::printf("failure=%s\nmessage=%s\n", result.failure->code.c_str(), result.failure->message.c_str());
        return 3;
    }
    for (const auto& [name, value] : result.report) std::printf("%s=%s\n", name.c_str(), value.c_str());
    std::ofstream out(argv[4], std::ios::binary);
    out.write(reinterpret_cast<const char*>(result.bytes.data()), static_cast<std::streamsize>(result.bytes.size()));
    return out ? 0 : 2;
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(comic::revision).c_str()); return 0; }
    try {
        if (argc > 1 && !std::strcmp(argv[1], "--convert")) return ConvertFile(argc, argv);
        NaturalOrder(); Books(); JpegPages(); DecodedPages(); PageSizes(); Metadata(); Containers(); Sweeps(); Boundaries(); Writer(); Registration();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("Comic format checks passed: %u\n", checks);
    return 0;
}
