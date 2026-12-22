#include "detail.hpp"
#include <algorithm>

namespace arken::fmt::pdfw::detail {
void AppendNumber(std::string& out, std::uint64_t value) { out += std::to_string(value); }
void AppendLength(std::string& out, Unit value) {
    // Thousandths of a point, rounded half away from zero.
    constexpr Unit step = point / 1000;
    if (value < 0) {
        value = -value;
        if (value >= step / 2) out += '-';
    }
    const Unit thousandths = (value + step / 2) / step;
    out += std::to_string(thousandths / 1000);
    const auto fraction = static_cast<int>(thousandths % 1000);
    if (!fraction) return;
    const char digits[3] = {static_cast<char>('0' + fraction / 100), static_cast<char>('0' + fraction / 10 % 10),
                            static_cast<char>('0' + fraction % 10)};
    std::size_t count = 3;
    while (digits[count - 1] == '0') --count;
    out += '.';
    out.append(digits, count);
}
void AppendHex(std::string& out, std::uint32_t value, int digits) {
    for (int shift = digits * 4 - 4; shift >= 0; shift -= 4) out += "0123456789ABCDEF"[(value >> shift) & 15];
}
char32_t NextScalar(std::string_view text, std::size_t& at, bool& bad) {
    const auto byte = [&](std::size_t i) { return static_cast<unsigned char>(text[i]); };
    const unsigned first = byte(at++);
    if (first < 0x80) return first;
    const auto invalid = [&] { bad = true; return char32_t{0xFFFD}; };
    unsigned length = 0;
    char32_t value = 0, minimum = 0;
    if (first >= 0xC2 && first <= 0xDF) { length = 1; value = first & 0x1F; minimum = 0x80; }
    else if (first >= 0xE0 && first <= 0xEF) { length = 2; value = first & 0x0F; minimum = 0x800; }
    else if (first >= 0xF0 && first <= 0xF4) { length = 3; value = first & 0x07; minimum = 0x10000; }
    else return invalid();
    for (unsigned i = 0; i < length; ++i) {
        if (at >= text.size() || (byte(at) & 0xC0) != 0x80) return invalid();
        value = (value << 6) | (byte(at++) & 0x3Fu);
    }
    if (value < minimum || value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF)) return invalid();
    return value;
}
void AppendUtf16Hex(std::string& out, char32_t scalar) {
    if (scalar >= 0x10000) {
        AppendHex(out, 0xD800 + ((scalar - 0x10000) >> 10), 4);
        AppendHex(out, 0xDC00 + ((scalar - 0x10000) & 0x3FF), 4);
    } else {
        AppendHex(out, scalar, 4);
    }
}
std::string TextString(std::string_view utf8) {
    const bool plain = std::all_of(utf8.begin(), utf8.end(), [](char c) { return c >= 0x20 && c < 0x7F; });
    std::string out;
    if (plain) {
        out += '(';
        for (const char c : utf8) {
            if (c == '(' || c == ')' || c == '\\') out += '\\';
            out += c;
        }
        out += ')';
        return out;
    }
    out = "<FEFF";
    for (std::size_t at = 0; at < utf8.size();) {
        bool bad = false;
        AppendUtf16Hex(out, NextScalar(utf8, at, bad));
    }
    out += '>';
    return out;
}
Size Dimensions(PageSize size) {
    switch (size) {
        case PageSize::a3: return {Millimetres(297), Millimetres(420)};
        case PageSize::a5: return {Millimetres(148), Millimetres(210)};
        case PageSize::letter: return {612 * point, 792 * point};
        case PageSize::legal: return {612 * point, 1008 * point};
        case PageSize::image:
        case PageSize::a4: break;
    }
    return {Millimetres(210), Millimetres(297)};
}

namespace {
constexpr std::size_t pagesPerNode = 128;
// "YYYY-MM-DD" or "YYYY-MM-DDThh:mm:ssZ" -> "D:YYYYMMDDhhmmssZ"; empty on malformed input.
std::string PdfDate(std::string_view date) {
    constexpr std::string_view shape = "0000-00-00T00:00:00Z";
    if (date.size() != 10 && date.size() != shape.size()) return {};
    std::string digits;
    for (std::size_t i = 0; i < date.size(); ++i) {
        if (shape[i] == '0') {
            if (date[i] < '0' || date[i] > '9') return {};
            digits += date[i];
        } else if (date[i] != shape[i]) return {};
    }
    digits.resize(14, '0');
    const auto two = [&](std::size_t at) { return (digits[at] - '0') * 10 + (digits[at + 1] - '0'); };
    const int year = two(0) * 100 + two(2), month = two(4), day = two(6);
    if (month < 1 || month > 12 || day < 1) return {};
    constexpr int lengths[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    const bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
    if (day > lengths[month - 1] + (month == 2 && leap ? 1 : 0)) return {};
    if (two(8) > 23 || two(10) > 59 || two(12) > 59) return {};
    return "D:" + digits + "Z";
}
}
void CheckMetadata(const Metadata& metadata) {
    if (metadata.title.size() > 1024 || metadata.author.size() > 1024) Stop(Error::invalid_options);
    if (!metadata.date.empty() && PdfDate(metadata.date).empty()) Stop(Error::invalid_options);
}

File::File(std::uint64_t maximumBytes) : maximum_(std::min<std::uint64_t>(maximumBytes, 9'999'999'999ull)) {
    offsets_.push_back(0);
    put("%PDF-1.7\n%\xE2\xE3\xCF\xD3\n");
}
void File::put(std::string_view text) {
    if (text.size() > maximum_ || out_.size() > maximum_ - text.size()) Stop(Error::output_limit);
    out_ += text;
}
int File::reserve() {
    if (offsets_.size() >= 8'000'000) Stop(Error::output_limit); // reader limit on indirect objects (2^23 - 1)
    offsets_.push_back(0);
    return static_cast<int>(offsets_.size() - 1);
}
void File::object(int id, std::string_view body) {
    offsets_[static_cast<std::size_t>(id)] = out_.size();
    put(std::to_string(id) + " 0 obj\n");
    put(body);
    put("\nendobj\n");
}
void File::stream(int id, std::string_view dictionary, std::string_view raw) {
    const auto compressed = Deflate(raw);
    offsets_[static_cast<std::size_t>(id)] = out_.size();
    put(std::to_string(id) + " 0 obj\n<< ");
    put(dictionary);
    put(" /Filter /FlateDecode /Length " + std::to_string(compressed.size()) + " >>\nstream\n");
    put(compressed);
    put("\nendstream\nendobj\n");
}
int File::beginPage() {
    if (pages_.size() % pagesPerNode == 0) nodes_.push_back(reserve());
    pages_.push_back(reserve());
    return pages_.back();
}
void File::endPage(int id, Size size, std::string_view entries) {
    std::string body = "<< /Type /Page /Parent " + std::to_string(nodes_.back()) + " 0 R /MediaBox [0 0 ";
    AppendLength(body, size.width);
    body += ' ';
    AppendLength(body, size.height);
    body += "] ";
    body += entries;
    body += " >>";
    object(id, body);
}
std::vector<std::byte> File::finish(const Metadata& metadata, std::string_view catalogEntries) {
    const int root = reserve();
    std::string kids;
    for (std::size_t n = 0; n < nodes_.size(); ++n) {
        const auto first = n * pagesPerNode, last = std::min(first + pagesPerNode, pages_.size());
        std::string body = "<< /Type /Pages /Parent " + std::to_string(root) + " 0 R /Count " + std::to_string(last - first) + " /Kids [";
        for (auto i = first; i < last; ++i) body += (i > first ? " " : "") + std::to_string(pages_[i]) + " 0 R";
        object(nodes_[n], body + "] >>");
        kids += (n ? " " : "") + std::to_string(nodes_[n]) + " 0 R";
    }
    object(root, "<< /Type /Pages /Count " + std::to_string(pages_.size()) + " /Kids [" + kids + "] >>");
    const int info = reserve(), catalog = reserve();
    std::string body = "<< /Producer (Arken convert)";
    if (!metadata.title.empty()) body += " /Title " + TextString(metadata.title);
    if (!metadata.author.empty()) body += " /Author " + TextString(metadata.author);
    if (const auto date = PdfDate(metadata.date); !date.empty()) body += " /CreationDate (" + date + ") /ModDate (" + date + ")";
    object(info, body + " >>");
    body = "<< /Type /Catalog /Pages " + std::to_string(root) + " 0 R";
    if (!metadata.title.empty()) body += " /ViewerPreferences << /DisplayDocTitle true >>";
    if (!catalogEntries.empty()) body += " " + std::string(catalogEntries);
    object(catalog, body + " >>");
    // Two independent FNV-1a sums of everything written so far form the file identifier.
    std::uint64_t a = 0xcbf29ce484222325ull, b = 0x84222325cbf29ce4ull;
    for (const char c : out_) {
        a = (a ^ static_cast<unsigned char>(c)) * 0x100000001b3ull;
        b = (b ^ static_cast<unsigned char>(c) ^ 0x5a) * 0x100000001b3ull;
        b ^= b >> 29;
    }
    const auto start = out_.size();
    std::string table = "xref\n0 " + std::to_string(offsets_.size()) + "\n0000000000 65535 f \n";
    for (std::size_t i = 1; i < offsets_.size(); ++i) {
        const auto digits = std::to_string(offsets_[i]);
        table.append(10 - digits.size(), '0');
        table += digits + " 00000 n \n";
    }
    std::string identifier;
    for (const auto value : {a, b}) {
        AppendHex(identifier, static_cast<std::uint32_t>(value >> 32), 8);
        AppendHex(identifier, static_cast<std::uint32_t>(value), 8);
    }
    table += "trailer\n<< /Size " + std::to_string(offsets_.size()) + " /Root " + std::to_string(catalog) + " 0 R /Info "
        + std::to_string(info) + " 0 R /ID [<" + identifier + "> <" + identifier + ">] >>\nstartxref\n" + std::to_string(start) + "\n%%EOF\n";
    put(table);
    const auto bytes = std::as_bytes(std::span(out_));
    return {bytes.begin(), bytes.end()};
}
} // namespace arken::fmt::pdfw::detail

namespace arken::fmt::pdfw {
std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::invalid_options: return "invalid_options";
        case Error::invalid_image: return "invalid_image";
        case Error::image_limit: return "image_limit";
        case Error::text_limit: return "text_limit";
        case Error::item_limit: return "item_limit";
        case Error::column_limit: return "column_limit";
        case Error::page_limit: return "page_limit";
        case Error::output_limit: return "output_limit";
        case Error::allocation_failed: return "allocation_failed";
        case Error::font_invalid: return "font_invalid";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "PDF written.";
        case Error::invalid_options: return "A PDF option is malformed, out of range, or leaves no room for content on the page.";
        case Error::invalid_image: return "The image has no pixels or its size does not match its pixel data.";
        case Error::image_limit: return "The image is larger than PDF output admits.";
        case Error::text_limit: return "The document holds more text than PDF output admits.";
        case Error::item_limit: return "The document holds more blocks or table cells than PDF output admits.";
        case Error::column_limit: return "A table has more columns than PDF output admits.";
        case Error::page_limit: return "The document needs more pages than PDF output admits.";
        case Error::output_limit: return "The PDF output is larger than this conversion admits.";
        case Error::allocation_failed: return "PDF output ran out of memory.";
        case Error::font_invalid: return "An embedded font program could not be read.";
    }
    return "PDF output failed.";
}
} // namespace arken::fmt::pdfw
