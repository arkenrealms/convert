#include "text.hpp"
#include <algorithm>

namespace arken::fmt::pptxw::detail {
namespace {
struct Point { std::uint32_t value = 0; std::size_t length = 1; };
// Lenient UTF-8: an invalid byte is one U+FFFD, exactly as the XML writer replaces it.
Point Next(std::string_view text, std::size_t at) noexcept {
    const auto byte = [&](std::size_t i) { return static_cast<std::uint32_t>(static_cast<unsigned char>(text[i])); };
    const std::uint32_t lead = byte(at);
    if (lead < 0x80) return {lead, 1};
    std::size_t length = 0;
    std::uint32_t value = 0, minimum = 0;
    if (lead >= 0xc2 && lead <= 0xdf) { length = 2; value = lead & 0x1f; minimum = 0x80; }
    else if ((lead & 0xf0) == 0xe0) { length = 3; value = lead & 0x0f; minimum = 0x800; }
    else if (lead >= 0xf0 && lead <= 0xf4) { length = 4; value = lead & 0x07; minimum = 0x10000; }
    else return {0xfffd, 1};
    if (text.size() - at < length) return {0xfffd, 1};
    for (std::size_t i = 1; i < length; ++i) {
        const auto next = byte(at + i);
        if ((next & 0xc0) != 0x80) return {0xfffd, 1};
        value = (value << 6) | (next & 0x3f);
    }
    if (value < minimum || value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff)) return {0xfffd, 1};
    return {value, length};
}
bool Within(std::uint32_t c, std::uint32_t first, std::uint32_t last) noexcept { return c >= first && c <= last; }
bool Wide(std::uint32_t c) noexcept {
    return Within(c, 0x1100, 0x115f) || Within(c, 0x2e80, 0xa4cf) || Within(c, 0xac00, 0xd7a3) || Within(c, 0xf900, 0xfaff)
        || Within(c, 0xfe30, 0xfe6f) || Within(c, 0xff00, 0xff60) || Within(c, 0xffe0, 0xffe6) || Within(c, 0x1f300, 0x1faff)
        || Within(c, 0x20000, 0x3fffd);
}
bool ZeroWidth(std::uint32_t c) noexcept {
    return Within(c, 0x300, 0x36f) || Within(c, 0x591, 0x5bd) || Within(c, 0x64b, 0x65f) || Within(c, 0x200b, 0x200f)
        || Within(c, 0x20d0, 0x20ff) || Within(c, 0xfe00, 0xfe0f) || Within(c, 0x1f3fb, 0x1f3ff) || c == 0x2060 || c == 0xfeff;
}
// Advance in thousandths of an em, near Calibri/Carlito for Latin text.
std::int64_t Advance(std::uint32_t c, bool monospace) noexcept {
    if (ZeroWidth(c)) return 0;
    if (Wide(c)) return 1000;
    if (monospace) return 601;
    if (c < 0x80) {
        const char k = static_cast<char>(c);
        if (k == ' ') return 230;
        if (std::string_view("iljI.,;:'|!`").find(k) != std::string_view::npos) return 260;
        if (std::string_view("frt()[]{}-/\\\"").find(k) != std::string_view::npos) return 350;
        if (std::string_view("mMwW@%").find(k) != std::string_view::npos) return 830;
        if (k >= 'A' && k <= 'Z') return 610;
        return 515;
    }
    return 570;
}
class Meter {
public:
    explicit Meter(const Measure& m) : scale_(m.size), monospace_(m.monospace), bold_(m.bold) {}
    // 1/100000 point.
    [[nodiscard]] std::int64_t of(std::uint32_t c, bool bold) const noexcept {
        if (c == '\t') return 72 * 100000;
        const auto width = Advance(c, monospace_) * scale_;
        return (bold || bold_) && !monospace_ ? width * 104 / 100 : width;
    }
    [[nodiscard]] static std::int64_t fromEmu(std::int64_t emu) noexcept { return emu * 1000 / 127; }
    [[nodiscard]] static std::int64_t toEmu(std::int64_t width) noexcept { return width * 127 / 1000 + 1; }
private:
    std::int64_t scale_;
    bool monospace_, bold_;
};
bool Letter(char c) noexcept { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool Digit(char c) noexcept { return c >= '0' && c <= '9'; }
bool Hex(char c) noexcept { return Digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
bool StartsNoCase(std::string_view text, std::string_view lower) noexcept {
    if (text.size() < lower.size()) return false;
    for (std::size_t i = 0; i < lower.size(); ++i) {
        const char c = text[i];
        if ((c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c) != lower[i]) return false;
    }
    return true;
}
void Percent(std::string& out, std::string_view text, std::string_view admitted) {
    static constexpr char hex[] = "0123456789ABCDEF";
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (Letter(c) || Digit(c) || (c != '\0' && admitted.find(c) != std::string_view::npos)) { out.push_back(c); continue; }
        if (c == '%' && text.size() - i > 2 && Hex(text[i + 1]) && Hex(text[i + 2])) { out.push_back(c); continue; }
        const auto byte = static_cast<unsigned char>(c);
        out.push_back('%');
        out.push_back(hex[byte >> 4]);
        out.push_back(hex[byte & 15]);
    }
}
// Name, IPv4 or bracketed IPv6 host with an optional port; no user information.
bool Authority(std::string_view text) noexcept {
    std::string_view port;
    if (!text.empty() && text.front() == '[') {
        const auto close = text.find(']');
        if (close == std::string_view::npos || close < 3) return false;
        for (const char c : text.substr(1, close - 1))
            if (!Hex(c) && c != ':' && c != '.') return false;
        port = text.substr(close + 1);
        if (!port.empty() && port.front() != ':') return false;
    } else {
        const auto colon = text.find(':');
        const auto host = text.substr(0, colon);
        if (host.empty() || host.size() > 253 || host.front() == '.' || host.front() == '-') return false;
        for (std::size_t i = 0; i < host.size();) {
            const auto point = Next(host, i);
            const char c = host[i];
            if (point.value < 0x80 ? !(Letter(c) || Digit(c) || c == '.' || c == '-' || c == '_') : point.value < 0xa1 || Within(point.value, 0x2000, 0x2fff) || point.value >= 0xfff0) return false;
            if (c == '.' && i + 1 < host.size() && host[i + 1] == '.') return false;
            i += point.length;
        }
        if (colon != std::string_view::npos) port = text.substr(colon);
    }
    if (port.empty()) return true;
    if (port.size() > 6) return false;
    std::uint32_t number = 0;
    for (const char c : port.substr(1)) {
        if (!Digit(c)) return false;
        number = number * 10 + static_cast<std::uint32_t>(c - '0');
    }
    return number <= 65535;
}
void AddNormalized(Rich& out, std::string_view text, bool bold, bool italic, const std::string& link, bool& carriage) {
    if (!carriage && text.find('\r') == std::string_view::npos) { out.add(text, bold, italic, link); return; }
    std::string clean;
    clean.reserve(text.size());
    for (const char c : text) {
        if (c == '\n' && carriage) { carriage = false; continue; } // CR LF, possibly across runs.
        carriage = c == '\r';
        clean.push_back(carriage ? '\n' : c);
    }
    out.add(clean, bold, italic, link);
}
} // namespace

void Rich::add(std::string_view part, bool bold, bool italic, const std::string& link) {
    if (part.empty()) return;
    text.append(part);
    if (!spans.empty() && spans.back().bold == bold && spans.back().italic == italic && spans.back().link == link)
        spans.back().end = text.size();
    else
        spans.push_back(Span{text.size(), bold, italic, link});
}

std::optional<std::string> EncodeLink(std::string_view target) {
    while (!target.empty() && (target.front() == ' ' || target.front() == '\t' || target.front() == '\n')) target.remove_prefix(1);
    while (!target.empty() && (target.back() == ' ' || target.back() == '\t' || target.back() == '\n')) target.remove_suffix(1);
    constexpr std::size_t maximumBytes = 2048;
    if (target.size() > maximumBytes) return std::nullopt;
    std::string out;
    if (StartsNoCase(target, "mailto:")) {
        const auto rest = target.substr(7);
        if (rest.empty() || rest.front() == '?') return std::nullopt;
        out = "mailto:";
        Percent(out, rest, "-._~!$&'*+,;=:@/?()");
    } else {
        const bool secure = StartsNoCase(target, "https://");
        if (!secure && !StartsNoCase(target, "http://")) return std::nullopt;
        const auto rest = target.substr(secure ? 8 : 7);
        const auto end = std::min(rest.find_first_of("/?#"), rest.size());
        const auto authority = rest.substr(0, end);
        if (!Authority(authority)) return std::nullopt;
        out = secure ? "https://" : "http://";
        out += authority;
        const auto path = rest.substr(end);
        const auto hash = path.find('#');
        Percent(out, path.substr(0, hash), "-._~!$&'()*+,;=:@/?");
        if (hash != std::string_view::npos) {
            out += '#';
            Percent(out, path.substr(hash + 1), "-._~!$&'()*+,;=:@/?");
        }
    }
    if (out.size() > maximumBytes) return std::nullopt;
    return out;
}

Rich Flatten(const std::vector<arken::document::v1::Run>& runs, Shape shape, Report& report) {
    Rich out;
    bool carriage = false;
    if (shape == Shape::code) {
        for (const auto& run : runs) AddNormalized(out, run.text, false, false, {}, carriage);
        return out;
    }
    // A text of nothing but white space would be left out together with its link.
    const bool blank = std::all_of(runs.begin(), runs.end(), [](const auto& run) { return run.text.find_first_not_of(" \t\r\n") == std::string::npos; });
    for (std::size_t i = 0; i < runs.size();) {
        auto j = i + 1;
        while (j < runs.size() && runs[j].link == runs[i].link) ++j;
        std::string link;
        bool empty = true;
        if (!blank) for (auto k = i; k < j; ++k) empty = empty && runs[k].text.empty();
        if (!runs[i].link.empty()) {
            if (auto encoded = EncodeLink(runs[i].link)) {
                link = std::move(*encoded);
                ++report.hyperlinks;
            } else ++report.linksDropped;
        }
        // A link without text shows its address, so it stays reachable.
        if (empty && !link.empty())
            out.add(link.starts_with("mailto:") ? std::string_view(link).substr(7) : std::string_view(link), runs[i].bold, runs[i].italic, link);
        for (; i < j; ++i) AddNormalized(out, runs[i].text, runs[i].bold, runs[i].italic, link, carriage);
    }
    return out;
}

std::vector<Line> Wrap(const Rich& rich, const Measure& measure, std::size_t maximumLines) {
    constexpr std::size_t maximumLinePoints = 4096; // Bounds lines of zero-width characters.
    const Meter meter(measure);
    const auto available = Meter::fromEmu(std::max<std::int64_t>(measure.widthEmu, 1));
    const std::string_view text = rich.text;
    std::vector<Line> lines;
    std::size_t begin = 0, opportunity = 0, points = 0, pointsAfter = 0, span = 0;
    std::int64_t width = 0, widthAfter = 0; // Since `begin`, since `opportunity`.
    bool joined = false; // The previous character forbids a break after it.
    std::size_t at = 0;
    while (at < text.size() && lines.size() <= maximumLines) {
        const auto point = Next(text, at);
        if (point.value == '\n') {
            lines.push_back({begin, at});
            begin = opportunity = ++at;
            points = pointsAfter = 0;
            width = widthAfter = 0;
            joined = false;
            continue;
        }
        while (span < rich.spans.size() && rich.spans[span].end <= at) ++span;
        const auto advance = meter.of(point.value, span < rich.spans.size() && rich.spans[span].bold);
        const bool space = point.value == ' ';
        const bool combines = advance == 0 || joined;
        if (Wide(point.value) && !combines && at > begin) { opportunity = at; widthAfter = 0; pointsAfter = 0; }
        const bool over = !space && !combines && width + advance > available;
        if (at > begin && (over || points >= maximumLinePoints)) {
            if (opportunity > begin && points < maximumLinePoints) {
                lines.push_back({begin, opportunity});
                begin = opportunity;
                width = widthAfter;
                points = pointsAfter;
            } else {
                lines.push_back({begin, at});
                begin = opportunity = at;
                width = 0;
                points = 0;
            }
            widthAfter = width;
            pointsAfter = points;
            opportunity = begin;
            continue; // Reconsider this character on the new line.
        }
        at += point.length;
        width += advance;
        widthAfter += advance;
        ++points;
        ++pointsAfter;
        joined = point.value == 0x200d;
        if (space || point.value == '\t' || (point.value == '-' && at < text.size() && Letter(text[at])) || Wide(point.value)) {
            opportunity = at;
            widthAfter = 0;
            pointsAfter = 0;
        }
    }
    lines.push_back({begin, text.size()});
    return lines;
}

std::int64_t NaturalWidth(const Rich& rich, const Measure& measure, std::int64_t cap) {
    const Meter meter(measure);
    const std::string_view text = rich.text;
    std::int64_t width = 0, widest = 0;
    std::size_t span = 0;
    for (std::size_t at = 0; at < text.size();) {
        const auto point = Next(text, at);
        while (span < rich.spans.size() && rich.spans[span].end <= at) ++span;
        width = point.value == '\n' ? 0 : width + meter.of(point.value, span < rich.spans.size() && rich.spans[span].bold);
        widest = std::max(widest, width);
        at += point.length;
        if (Meter::toEmu(widest) >= cap) return cap;
    }
    return Meter::toEmu(widest);
}

std::size_t CodePoints(std::string_view text) noexcept {
    std::size_t count = 0;
    for (std::size_t at = 0; at < text.size(); at += Next(text, at).length) ++count;
    return count;
}
std::size_t PrefixOf(std::string_view text, std::size_t codePoints) noexcept {
    std::size_t at = 0;
    while (at < text.size() && codePoints-- > 0) at += Next(text, at).length;
    return at;
}
bool RightToLeft(std::string_view text) noexcept {
    for (std::size_t at = 0; at < text.size();) {
        const auto point = Next(text, at);
        const auto c = point.value;
        if (Within(c, 0x5be, 0x64a) || Within(c, 0x66d, 0x8ff) || Within(c, 0xfb1d, 0xfdff) || Within(c, 0xfe70, 0xfefe)) return true;
        if ((c < 0x80 && Letter(static_cast<char>(c))) || (c >= 0xc0 && c != 0xd7 && c != 0xf7 && !Within(c, 0x2000, 0x2bff) && !ZeroWidth(c) && c != 0xfffd)) return false;
        at += point.length;
    }
    return false;
}
} // namespace arken::fmt::pptxw::detail
