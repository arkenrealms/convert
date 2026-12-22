#include "filters.hpp"
#include <algorithm>
#include <cstdlib>

namespace arken::fmt::pdf::detail {
namespace {
FilterStatus AsciiHex(std::string_view in, std::string& out) {
    int high = -1;
    for (const char c : in) {
        int v = -1;
        if (c >= '0' && c <= '9') v = c - '0';
        else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
        else if (c == '>') break;
        else if (IsSpace(c)) continue;
        else return FilterStatus::corrupt;
        if (high < 0) high = v;
        else { out.push_back(static_cast<char>(high * 16 + v)); high = -1; }
    }
    if (high >= 0) out.push_back(static_cast<char>(high * 16));
    return FilterStatus::ok;
}
FilterStatus Ascii85(std::string_view in, std::size_t maximum, std::string& out) {
    std::uint64_t value = 0;
    int count = 0;
    std::size_t at = 0;
    while (at < in.size() && IsSpace(in[at])) ++at;
    if (in.substr(at, 2) == "<~") at += 2;
    for (; at < in.size(); ++at) {
        const char c = in[at];
        if (IsSpace(c)) continue;
        if (c == '~') break;
        if (out.size() + 4 > maximum) return FilterStatus::overflow;
        if (c == 'z' && count == 0) { out.append(4, '\0'); continue; }
        if (c < '!' || c > 'u') return FilterStatus::corrupt;
        value = value * 85 + static_cast<std::uint64_t>(c - '!');
        if (++count == 5) {
            if (value > 0xffffffffull) return FilterStatus::corrupt;
            for (int s = 24; s >= 0; s -= 8) out.push_back(static_cast<char>((value >> s) & 0xff));
            value = 0;
            count = 0;
        }
    }
    if (count == 1) return FilterStatus::corrupt;
    if (count) {
        for (int i = count; i < 5; ++i) value = value * 85 + 84;
        value &= 0xffffffffull;
        for (int i = 0; i < count - 1; ++i) out.push_back(static_cast<char>((value >> (24 - 8 * i)) & 0xff));
    }
    return FilterStatus::ok;
}
FilterStatus RunLength(std::string_view in, std::size_t maximum, std::string& out) {
    for (std::size_t at = 0; at < in.size();) {
        const unsigned n = static_cast<unsigned char>(in[at++]);
        if (n == 128) return FilterStatus::ok;
        const std::size_t length = n < 128 ? n + 1 : 257 - n;
        if (out.size() + length > maximum) return FilterStatus::overflow;
        if (n < 128) {
            if (in.size() - at < length) return FilterStatus::corrupt;
            out.append(in.substr(at, length));
            at += length;
        } else {
            if (at >= in.size()) return FilterStatus::corrupt;
            out.append(length, in[at++]);
        }
    }
    return FilterStatus::ok; // a missing end marker at the exact end loses nothing
}
FilterStatus Lzw(std::string_view in, bool early, std::size_t maximum, std::string& out) {
    // Each code is a slice of the output already written: previous code's text plus one byte.
    struct Slice { std::size_t at; std::uint32_t length; };
    std::vector<Slice> table(4096);
    unsigned next = 258, width = 9;
    bool havePrevious = false;
    Slice previous{};
    std::uint32_t bits = 0;
    unsigned have = 0;
    for (std::size_t at = 0;;) {
        while (have < width) {
            if (at >= in.size()) return FilterStatus::ok; // no end marker: every whole code was used
            bits = (bits << 8) | static_cast<unsigned char>(in[at++]);
            have += 8;
        }
        const unsigned code = (bits >> (have - width)) & ((1u << width) - 1);
        have -= width;
        if (code == 257) return FilterStatus::ok;
        if (code == 256) { next = 258; width = 9; havePrevious = false; continue; }
        const std::size_t start = out.size();
        if (code < 256) {
            if (start + 1 > maximum) return FilterStatus::overflow;
            out.push_back(static_cast<char>(code));
        } else {
            Slice slice{};
            if (code < next) slice = table[code];
            else if (code == next && havePrevious) slice = Slice{previous.at, previous.length + 1};
            else return FilterStatus::corrupt;
            if (slice.length > maximum - start) return FilterStatus::overflow;
            for (std::uint32_t i = 0; i < slice.length; ++i) out.push_back(out[slice.at + i]);
        }
        if (havePrevious && next < 4096) table[next++] = Slice{previous.at, previous.length + 1};
        previous = Slice{start, static_cast<std::uint32_t>(out.size() - start)};
        havePrevious = true;
        const unsigned threshold = next + (early ? 1 : 0);
        width = threshold >= 2048 ? 12 : threshold >= 1024 ? 11 : threshold >= 512 ? 10 : 9;
    }
}
FilterStatus Predict(const Object& params, Document& document, std::string& data) {
    const auto predictor = document.get(params, "Predictor").whole(1);
    if (predictor <= 1) return FilterStatus::ok;
    const auto colors = document.get(params, "Colors").whole(1), bits = document.get(params, "BitsPerComponent").whole(8),
               columns = document.get(params, "Columns").whole(1);
    if (colors < 1 || colors > 64 || columns < 1 || columns > (1 << 26)
        || (bits != 1 && bits != 2 && bits != 4 && bits != 8 && bits != 16))
        return FilterStatus::corrupt;
    if (data.empty()) return FilterStatus::ok;
    // Never longer than the data: the declared row alone must not size a buffer.
    const auto row = std::min(data.size(), static_cast<std::size_t>((colors * bits * columns + 7) / 8));
    const auto pixel = static_cast<std::size_t>(std::max<std::int64_t>(1, colors * bits / 8));
    const auto byte = [&](std::size_t i) { return static_cast<unsigned char>(data[i]); };
    if (predictor == 2) {
        for (std::size_t start = 0; start < data.size(); start += row) {
            const std::size_t end = std::min(data.size(), start + row);
            if (bits == 8) {
                for (std::size_t i = start + pixel; i < end; ++i) data[i] = static_cast<char>(byte(i) + byte(i - pixel));
            } else if (bits == 16) {
                for (std::size_t i = start + pixel; i + 1 < end; i += 2) {
                    const unsigned v = (byte(i) * 256u + byte(i + 1)) + (byte(i - pixel) * 256u + byte(i - pixel + 1));
                    data[i] = static_cast<char>((v >> 8) & 0xff);
                    data[i + 1] = static_cast<char>(v & 0xff);
                }
            } else {
                const unsigned mask = (1u << bits) - 1;
                std::vector<unsigned> left(static_cast<std::size_t>(colors), 0);
                const auto samples = static_cast<std::size_t>(colors * columns);
                for (std::size_t s = 0; s < samples; ++s) {
                    const std::size_t at = start + s * static_cast<std::size_t>(bits) / 8;
                    if (at >= end) break;
                    const unsigned shift = 8 - static_cast<unsigned>(bits) - static_cast<unsigned>(s * static_cast<std::size_t>(bits) % 8);
                    auto& l = left[s % static_cast<std::size_t>(colors)];
                    l = (l + ((byte(at) >> shift) & mask)) & mask;
                    data[at] = static_cast<char>((byte(at) & ~(mask << shift)) | (l << shift));
                }
            }
        }
        return FilterStatus::ok;
    }
    std::string out;
    out.reserve(data.size());
    std::string prior(row, '\0'), line(row, '\0');
    for (std::size_t at = 0; at < data.size();) {
        const unsigned tag = byte(at++);
        const std::size_t length = std::min(row, data.size() - at);
        if (length == 0) break;
        for (std::size_t i = 0; i < length; ++i) {
            const int a = i >= pixel ? static_cast<unsigned char>(line[i - pixel]) : 0;
            const int b = static_cast<unsigned char>(prior[i]);
            const int c = i >= pixel ? static_cast<unsigned char>(prior[i - pixel]) : 0;
            int v = byte(at + i);
            switch (tag) {
                case 0: break;
                case 1: v += a; break;
                case 2: v += b; break;
                case 3: v += (a + b) / 2; break;
                case 4: {
                    const int p = a + b - c, pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
                    v += pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
                    break;
                }
                default: return FilterStatus::corrupt;
            }
            line[i] = static_cast<char>(v & 0xff);
        }
        out.append(line, 0, length);
        prior = line;
        at += length;
    }
    data = std::move(out);
    return FilterStatus::ok;
}
}
bool IsImageFilter(std::string_view name) {
    return name == "DCTDecode" || name == "DCT" || name == "JPXDecode" || name == "CCITTFaxDecode" || name == "CCF" || name == "JBIG2Decode";
}
FilterStatus ApplyFilter(std::string_view name, const Object& params, Document& document, std::string& data, std::size_t maximum) {
    std::string out;
    std::size_t produced = 0;
    auto status = FilterStatus::unsupported;
    if (name == "FlateDecode" || name == "Fl") {
        status = Inflate(data, maximum, out, produced);
        if (status == FilterStatus::ok || status == FilterStatus::unfinished)
            if (const auto predicted = Predict(params, document, out); predicted != FilterStatus::ok) status = predicted;
    } else if (name == "LZWDecode" || name == "LZW") {
        status = Lzw(data, document.get(params, "EarlyChange").whole(1) != 0, maximum, out);
        if (status == FilterStatus::ok) status = Predict(params, document, out);
    } else if (name == "ASCII85Decode" || name == "A85") status = Ascii85(data, maximum, out);
    else if (name == "ASCIIHexDecode" || name == "AHx") status = AsciiHex(data, out);
    else if (name == "RunLengthDecode" || name == "RL") status = RunLength(data, maximum, out);
    else if (name == "Crypt") return FilterStatus::ok; // handled with decryption
    // Successful output is charged by the caller; failed work must not be free to repeat.
    if (status == FilterStatus::corrupt) document.spend(std::max(produced, out.size()));
    data = std::move(out);
    return status;
}
} // namespace arken::fmt::pdf::detail
