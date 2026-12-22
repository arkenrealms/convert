#include "format_sniffers.hpp"

namespace arken::file_conversion::v1::registry::sniff {
namespace {
std::uint32_t At(Bytes b, std::size_t p) noexcept { return p < b.size() ? std::to_integer<std::uint32_t>(b[p]) : 0; }
std::uint32_t Le16(Bytes b, std::size_t p) noexcept { return At(b, p) | At(b, p + 1) << 8; }
std::uint32_t Le32(Bytes b, std::size_t p) noexcept { return Le16(b, p) | Le16(b, p + 2) << 16; }
bool Has(Bytes b, std::size_t p, std::string_view text) noexcept {
    if (p > b.size() || b.size() - p < text.size()) return false;
    for (std::size_t i = 0; i < text.size(); ++i)
        if (At(b, p + i) != static_cast<unsigned char>(text[i])) return false;
    return true;
}
std::string_view Text(Bytes b) noexcept {
    std::string_view text(reinterpret_cast<const char*>(b.data()), b.size());
    if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
    return text;
}
bool Icon(Bytes b, unsigned type) noexcept {
    const auto count = Le16(b, 4);
    return b.size() >= 22 && Le16(b, 0) == 0 && Le16(b, 2) == type && count > 0 && count <= 1024 && At(b, 9) == 0
        && Le32(b, 18) >= 6 + 16 * count;
}
// True when `wanted` accepts the major brand or a compatible brand of a leading ISOBMFF ftyp box.
template <class Wanted> bool Brand(Bytes b, Wanted wanted) {
    const std::size_t size = std::size_t{At(b, 0)} << 24 | At(b, 1) << 16 | At(b, 2) << 8 | At(b, 3);
    if (!Has(b, 4, "ftyp") || size < 16 || size > b.size()) return false;
    if (wanted(b.subspan(8, 4))) return true;
    for (std::size_t at = 16; at + 4 <= size; at += 4)
        if (wanted(b.subspan(at, 4))) return true;
    return false;
}
bool HevcBrand(Bytes b) {
    for (const std::string_view brand : {"heic", "heix", "hevc", "hevx", "heim", "heis"})
        if (Has(b, 0, brand)) return true;
    return false;
}
bool AvifBrand(Bytes b) { return Has(b, 0, "avif") || Has(b, 0, "avis"); }
// First packet of the first Ogg page.
bool OggPacket(Bytes b, std::string_view magic) noexcept { return Has(b, 0, "OggS") && Has(b, 27 + At(b, 26), magic); }
// ODF and EPUB packages start with a stored "mimetype" member.
bool Mimetype(Bytes b, std::string_view type) noexcept {
    return Has(b, 0, std::string_view("PK\x03\x04", 4)) && Le16(b, 26) == 8 && Has(b, 30, "mimetype")
        && Le32(b, 18) == type.size() && Has(b, 38 + Le16(b, 28), type);
}
// An Open Packaging file with a member name that starts with `part`, from the ZIP central directory.
bool Package(Bytes b, std::string_view part) noexcept {
    if (b.size() < 22 || !Has(b, 0, std::string_view("PK\x03\x04", 4))) return false;
    const auto last = b.size() - 22;
    const auto first = last > 65535 ? last - 65535 : 0;
    for (auto end = last + 1; end-- > first;) {
        if (!Has(b, end, std::string_view("PK\x05\x06", 4))) continue;
        std::size_t at = Le32(b, end + 16);
        bool types = false, found = false;
        for (auto left = Le16(b, end + 10); left > 0 && Has(b, at, std::string_view("PK\x01\x02", 4)); --left) {
            types = types || Has(b, at + 46, "[Content_Types].xml");
            found = found || (Le16(b, at + 28) >= part.size() && Has(b, at + 46, part));
            at += 46 + Le16(b, at + 28) + Le16(b, at + 30) + Le16(b, at + 32);
        }
        return types && found;
    }
    return false;
}
}
bool Png(Bytes b) { return Has(b, 0, "\x89PNG\r\n\x1a\n"); }
bool Jpeg(Bytes b) { return Has(b, 0, "\xFF\xD8\xFF"); }
bool Bmp(Bytes b) {
    const auto header = Le32(b, 14);
    return Has(b, 0, "BM") && b.size() >= 26 && (header == 12 || (header >= 16 && header <= 124));
}
bool Tga(Bytes b) { return b.size() >= 44 && Has(b, b.size() - 18, std::string_view("TRUEVISION-XFILE.\0", 18)); }
bool Gif(Bytes b) { return Has(b, 0, "GIF87a") || Has(b, 0, "GIF89a"); }
bool Ico(Bytes b) { return Icon(b, 1); }
bool Cur(Bytes b) { return Icon(b, 2); }
bool Tiff(Bytes b) {
    return Has(b, 0, std::string_view("II*\0", 4)) || Has(b, 0, std::string_view("MM\0*", 4))
        || Has(b, 0, std::string_view("II+\0\x08\0", 6)) || Has(b, 0, std::string_view("MM\0+\0\x08", 6));
}
bool Webp(Bytes b) { return Has(b, 0, "RIFF") && Has(b, 8, "WEBP"); }
bool Dds(Bytes b) { return Has(b, 0, "DDS ") && Le32(b, 4) == 124; }
// mif1 and msf1 name the container, not the codec, so they never match without an HEVC brand.
bool Heic(Bytes b) { return Brand(b, HevcBrand) && !AvifBrand(b.subspan(8, 4)); }
bool Avif(Bytes b) { return Brand(b, AvifBrand); }
bool Wav(Bytes b) { return Has(b, 0, "RIFF") && Has(b, 8, "WAVE"); }
bool Flac(Bytes b) { return Has(b, 0, "fLaC"); }
bool Aiff(Bytes b) { return Has(b, 0, "FORM") && (Has(b, 8, "AIFF") || Has(b, 8, "AIFC")); }
bool Mp3(Bytes b) {
    // An ID3v2 tag, or an MPEG audio Layer III frame header with a legal version, bitrate and rate.
    if (Has(b, 0, "ID3")) return true;
    return b.size() >= 4 && At(b, 0) == 0xFF && (At(b, 1) & 0xE6u) == 0xE2 && (At(b, 1) & 0x18u) != 0x08
        && At(b, 2) >> 4 != 15 && At(b, 2) >> 4 != 0 && (At(b, 2) & 0x0Cu) != 0x0C;
}
bool Opus(Bytes b) { return OggPacket(b, "OpusHead"); }
bool Vorbis(Bytes b) { return OggPacket(b, "\x01vorbis"); }
bool Docx(Bytes b) { return Package(b, "word/document"); }
bool Rtf(Bytes b) { return Has(b, 0, "{\\rtf"); }
bool Pptx(Bytes b) { return Package(b, "ppt/presentation"); }
bool Xlsx(Bytes b) { return Package(b, "xl/workbook"); }
bool Odt(Bytes b) { return Mimetype(b, "application/vnd.oasis.opendocument.text"); }
bool Odp(Bytes b) { return Mimetype(b, "application/vnd.oasis.opendocument.presentation"); }
bool Ods(Bytes b) { return Mimetype(b, "application/vnd.oasis.opendocument.spreadsheet"); }
bool Epub(Bytes b) { return Mimetype(b, "application/epub+zip"); }
bool Html(Bytes b) {
    auto text = Text(b);
    const auto start = text.find_first_not_of(" \t\r\n");
    if (start == text.npos) return false;
    text.remove_prefix(start);
    for (const std::string_view opening : {"<!doctype html", "<html"}) {
        if (text.size() <= opening.size()) continue;
        bool same = true;
        for (std::size_t i = 0; i < opening.size(); ++i) {
            const char c = text[i];
            same = same && (c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c) == opening[i];
        }
        const char next = text[opening.size()];
        if (same && (next == '>' || next == ' ' || next == '\t' || next == '\r' || next == '\n')) return true;
    }
    return false;
}
bool Srt(Bytes b) {
    // An index line of digits, then "HH:MM:SS,mmm --> ".
    const auto text = Text(b.first(b.size() < 256 ? b.size() : 256));
    std::size_t at = text.find_first_not_of("\r\n");
    if (at == text.npos) return false;
    const auto digits = text.find_first_not_of("0123456789", at);
    if (digits == text.npos || digits == at) return false;
    const auto time = text.find_first_not_of(" \t\r\n", digits);
    if (time == text.npos || text.find('\n', digits) >= time || text.size() < time + 17) return false;
    return text[time + 2] == ':' && text[time + 5] == ':' && text[time + 8] == ',' && text.substr(time + 12, 5) == " --> ";
}
bool Vtt(Bytes b) {
    const auto text = Text(b);
    return text.starts_with("WEBVTT") && (text.size() == 6 || text[6] == ' ' || text[6] == '\t' || text[6] == '\r' || text[6] == '\n');
}
}
