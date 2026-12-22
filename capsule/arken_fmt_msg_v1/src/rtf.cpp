#include "detail.hpp"
#include <algorithm>
#include <map>

namespace arken::fmt::msg::detail {
namespace {
constexpr std::string_view preset =
    "{\\rtf1\\ansi\\mac\\deff0\\deftab720{\\fonttbl;}{\\f0\\fnil \\froman \\fswiss \\fmodern \\fscript \\fdecor "
    "MS Sans SerifSymbolArialTimes New RomanCourier{\\colortbl\\red0\\green0\\blue0\r\n\\par "
    "\\pard\\plain\\f0\\fs20\\b\\i\\u\\tab\\tx";
static_assert(preset.size() == 207);

std::uint32_t Checksum(Bytes in) {
    std::uint32_t crc = 0;
    for (const auto b : in) {
        crc ^= std::to_integer<std::uint32_t>(b);
        for (int k = 0; k < 8; ++k) crc = crc & 1 ? crc >> 1 ^ 0xedb88320u : crc >> 1;
    }
    return crc;
}
std::uint32_t Le32(Bytes in, std::size_t at) {
    std::uint32_t value = 0;
    for (unsigned i = 0; i < 4; ++i) value |= std::to_integer<std::uint32_t>(in[at + i]) << (8 * i);
    return value;
}
}

std::string Decompress(Bytes in, std::uint64_t maximumBytes) {
    constexpr Error truncated{"truncated_rtf", "The compressed RTF body ends early."};
    if (in.size() < 16) throw truncated;
    const auto stored = Le32(in, 0), raw = Le32(in, 4), kind = Le32(in, 8), crc = Le32(in, 12);
    if (stored < 12) throw Error{"corrupt_rtf", "The compressed RTF body has an invalid header."};
    if (stored > in.size() - 4) throw truncated;
    const auto body = in.subspan(16, stored - 12);
    if (raw > maximumBytes) throw Error{"model_limit", "The compressed RTF body expands beyond what this conversion admits."};
    std::string out;
    if (kind == 0x414c454d) { // MELA: stored
        // Some writers count the rest of the header in the raw size as they must in the stored size.
        if (raw > body.size() && raw != stored) throw truncated;
        out.assign(reinterpret_cast<const char*>(body.data()), std::min<std::size_t>(raw, body.size()));
        return out;
    }
    if (kind != 0x75465a4c) throw Error{"unsupported_rtf_compression", "The RTF body uses an unknown compression type."};
    if (Checksum(body) != crc) throw Error{"rtf_checksum_mismatch", "The checksum of the compressed RTF body does not match."};
    // Every token byte yields fewer than nine output bytes.
    if (raw > std::uint64_t(body.size()) * 9 + 16) throw Error{"corrupt_rtf", "The compressed RTF body declares an impossible size."};
    out.reserve(raw);
    std::array<char, 4096> window{};
    preset.copy(window.data(), preset.size());
    std::size_t write = preset.size(), at = 0;
    std::uint64_t produced = 0;
    const auto emit = [&](char c) {
        window[write] = c;
        write = (write + 1) % window.size();
        ++produced;
        if (out.size() < raw) out.push_back(c); // a body without the end marker may pad past the size
    };
    while (at < body.size()) {
        const auto control = std::to_integer<unsigned>(body[at++]);
        for (unsigned bit = 0; bit < 8 && at < body.size(); ++bit) {
            if (!(control >> bit & 1)) {
                emit(static_cast<char>(body[at++]));
                continue;
            }
            if (body.size() - at < 2) throw truncated;
            const auto token = std::to_integer<unsigned>(body[at]) << 8 | std::to_integer<unsigned>(body[at + 1]);
            at += 2;
            std::size_t from = token >> 4;
            if (from == write) { // end marker
                if (produced != raw) throw Error{"corrupt_rtf", "The compressed RTF body does not expand to its declared size."};
                return out;
            }
            for (unsigned n = (token & 15) + 2; n; --n) {
                emit(window[from]);
                from = (from + 1) % window.size();
            }
        }
    }
    if (out.size() != raw) throw Error{"corrupt_rtf", "The compressed RTF body does not expand to its declared size."};
    return out;
}

namespace {
std::uint32_t FontPage(std::int64_t charset, std::uint32_t fallback) {
    switch (charset) {
    case 0: case 2: return 1252; // ANSI, and symbol fonts with no mapping of their own
    case 77: return 10000;
    case 128: return 932;
    case 129: return 949;
    case 134: return 936;
    case 136: return 950;
    case 161: return 1253;
    case 162: return 1254;
    case 163: return 1258;
    case 177: return 1255;
    case 178: return 1256;
    case 186: return 1257;
    case 204: return 1251;
    case 222: return 874;
    case 238: return 1250;
    default: return fallback;
    }
}
bool In(std::string_view word, std::initializer_list<std::string_view> words) {
    for (const auto candidate : words)
        if (candidate == word) return true;
    return false;
}

class RtfReader {
public:
    RtfReader(std::string_view in, Budget& budget, std::uint64_t& replaced, Dropped& dropped)
        : in_(in), budget_(budget), replaced_(replaced), dropped_(dropped) {}

    RtfText run() {
        std::size_t i = in_.find("{\\rtf");
        if (i == in_.npos || !Blank(in_.substr(0, i))) throw Error{"corrupt_rtf", "The RTF body does not start with an RTF header."};
        groups_.push_back(Group{});
        while (i < in_.size()) {
            const char c = in_[i];
            if (c == '{') {
                if (groups_.size() >= 1024) throw Error{"depth_limit", "The RTF body nests groups too deeply."};
                flush();
                groups_.push_back(groups_.back());
                fallback_ = 0;
                ++i;
            } else if (c == '}') {
                flush();
                fallback_ = 0;
                if (groups_.size() == 1) break;
                groups_.pop_back();
                if (groups_.size() == 1) break; // end of the outermost group
                ++i;
            } else if (c == '\\') {
                i = control(i + 1);
            } else {
                ++i;
                if (c != '\r' && c != '\n' && c != '\0') byte(c);
            }
        }
        flush();
        endSurrogate();
        return std::move(result_);
    }

private:
    struct Group {
        bool skip = false, fontTable = false, htmlTag = false, htmlRtf = false;
        std::uint32_t page = 0; // 0 = the document page
        std::int32_t font = -1, uc = 1;
    };

    [[nodiscard]] std::uint32_t page() const { return groups_.back().page ? groups_.back().page : page_; }
    [[nodiscard]] bool silent() const {
        const auto& g = groups_.back();
        return g.skip || g.fontTable || (result_.html && g.htmlRtf && !g.htmlTag);
    }
    void byte(char c) {
        if (fallback_ > 0) {
            --fallback_;
            return;
        }
        if (!silent()) pending_.push_back(c);
    }
    void flush() {
        if (!pending_.empty()) {
            auto text = DecodeText(AsBytes(pending_), page(), replaced_);
            pending_.clear();
            endSurrogate();
            add(text);
        }
    }
    void endSurrogate() {
        if (!surrogate_) return;
        surrogate_ = 0;
        ++replaced_;
        add("\xEF\xBF\xBD");
    }
    void add(std::string_view text) {
        budget_.charge(text.size());
        result_.text += text;
    }
    void put(std::string_view text) {
        flush();
        endSurrogate();
        if (!silent()) add(text);
    }
    void unicode(std::int64_t value) {
        flush();
        if (value < 0) value += 65536;
        fallback_ = groups_.back().uc;
        if (silent() || value < 0 || value > 0xffff) return;
        const auto unit = static_cast<std::uint32_t>(value);
        if (unit >= 0xdc00 && unit < 0xe000 && surrogate_) {
            std::string out;
            AppendUtf8(out, 0x10000 + ((surrogate_ - 0xd800) << 10) + (unit - 0xdc00));
            surrogate_ = 0;
            add(out);
            return;
        }
        endSurrogate();
        if (unit >= 0xd800 && unit < 0xdc00) {
            surrogate_ = unit;
            return;
        }
        std::string out;
        const bool lone = unit >= 0xdc00 && unit < 0xe000;
        // Symbol fonts store characters at U+F000 + the byte.
        AppendUtf8(out, lone || unit == 0 ? 0xfffd : unit >= 0xf020 && unit <= 0xf07e ? unit - 0xf000 : unit);
        replaced_ += lone || unit == 0;
        add(out);
    }
    std::size_t control(std::size_t i) {
        if (i >= in_.size()) return i;
        const char c = in_[i];
        const auto hex = [](char h) { return h >= '0' && h <= '9' ? h - '0' : h >= 'a' && h <= 'f' ? h - 'a' + 10 : h >= 'A' && h <= 'F' ? h - 'A' + 10 : -1; };
        if (c == '\'') {
            if (i + 2 >= in_.size() || hex(in_[i + 1]) < 0 || hex(in_[i + 2]) < 0) return i + 1;
            byte(static_cast<char>(hex(in_[i + 1]) * 16 + hex(in_[i + 2])));
            return i + 3;
        }
        const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        if (!letter) {
            if (c == '\\' || c == '{' || c == '}') byte(c);
            else if (c == '~') put(result_.html ? "&nbsp;" : " ");
            else if (c == '_') put("-");
            else if (c == '\n' || c == '\r') put("\n");
            else if (c == '*') ignorable_ = i + 1;
            return i + 1;
        }
        const auto from = i;
        while (i < in_.size() && ((in_[i] >= 'a' && in_[i] <= 'z') || (in_[i] >= 'A' && in_[i] <= 'Z'))) ++i;
        const auto name = in_.substr(from, i - from);
        bool negative = false, numeric = false;
        std::int64_t value = 0;
        if (i + 1 < in_.size() && in_[i] == '-' && in_[i + 1] >= '0' && in_[i + 1] <= '9') {
            negative = true;
            ++i;
        }
        while (i < in_.size() && in_[i] >= '0' && in_[i] <= '9') {
            numeric = true;
            if (value < 0x7fffffff) value = value * 10 + (in_[i] - '0');
            ++i;
        }
        if (negative) value = -value;
        if (i < in_.size() && in_[i] == ' ') ++i;
        const bool ignorable = ignorable_ && ignorable_ + 1 == from;
        ignorable_ = 0;
        if (name == "bin") {
            if (value < 0 || static_cast<std::uint64_t>(value) > in_.size() - i)
                throw Error{"corrupt_rtf", "Binary data in the RTF body runs past its end."};
            return i + static_cast<std::size_t>(value);
        }
        if (name == "u") {
            unicode(value);
            return i;
        }
        if (fallback_ > 0) { // a control word stands for one fallback character
            --fallback_;
            return i;
        }
        word(name, value, numeric, ignorable);
        return i;
    }
    void word(std::string_view name, std::int64_t value, bool numeric, bool ignorable) {
        auto& g = groups_.back();
        if (name == "htmltag") {
            flush();
            g.htmlTag = result_.html;
            g.skip = g.skip || !result_.html;
        } else if (ignorable) {
            flush();
            if (!In(name, {"fldinst"}) && !g.skip && In(name, {"shppict", "objdata"})) ++dropped_.objects;
            g.skip = true;
        } else if (In(name, {"colortbl", "stylesheet", "info", "header", "headerl", "headerr", "headerf", "footer", "footerl",
                             "footerr", "footerf", "fldinst", "listtable", "listoverridetable", "revtbl", "filetbl", "xe", "tc",
                             "nonshppict", "pntext", "pntxtb", "pntxta", "bkmkstart", "bkmkend"})) {
            flush();
            // The rendered bullet or number of a list paragraph is text; its definition is not.
            if (name != "pntext") g.skip = true;
        } else if (name == "pict") {
            flush();
            if (!g.skip) ++dropped_.images;
            g.skip = true;
        } else if (name == "fonttbl") {
            flush();
            g.fontTable = true;
        } else if (name == "ansicpg") {
            if (value > 0) page_ = static_cast<std::uint32_t>(value);
        } else if (name == "mac") {
            page_ = 10000;
        } else if (name == "pc") {
            page_ = 437;
        } else if (name == "pca") {
            page_ = 850;
        } else if (name == "fromhtml") {
            if (value) result_.html = true;
        } else if (name == "htmlrtf") {
            flush();
            g.htmlRtf = !numeric || value;
        } else if (name == "f") {
            flush();
            g.font = static_cast<std::int32_t>(value);
            if (!g.fontTable) {
                const auto found = fonts_.find(g.font);
                g.page = found == fonts_.end() ? 0 : found->second;
            } else {
                font_ = g.font;
            }
        } else if (name == "fcharset") {
            if (g.fontTable && fonts_.size() < 65536) fonts_[font_] = FontPage(value, 0);
        } else if (name == "cpg") {
            if (g.fontTable && value > 0 && fonts_.size() < 65536) fonts_[font_] = static_cast<std::uint32_t>(value);
        } else if (name == "plain") {
            flush();
            g.page = 0;
        } else if (name == "uc") {
            g.uc = static_cast<std::int32_t>(value < 0 ? 0 : value > 16 ? 16 : value);
        } else if (name == "par" || name == "line" || name == "sect" || name == "page" || name == "row") {
            put("\n");
        } else if (name == "tab" || name == "cell") {
            put("\t");
        } else if (name == "emdash") {
            put("\xE2\x80\x94");
        } else if (name == "endash") {
            put("\xE2\x80\x93");
        } else if (name == "bullet") {
            put("\xE2\x80\xA2");
        } else if (name == "lquote") {
            put("\xE2\x80\x98");
        } else if (name == "rquote") {
            put("\xE2\x80\x99");
        } else if (name == "ldblquote") {
            put("\xE2\x80\x9C");
        } else if (name == "rdblquote") {
            put("\xE2\x80\x9D");
        } else if (name == "emspace" || name == "enspace" || name == "qmspace") {
            put(" ");
        }
    }

    std::string_view in_;
    Budget& budget_;
    std::uint64_t& replaced_;
    Dropped& dropped_;
    RtfText result_;
    std::vector<Group> groups_;
    std::map<std::int32_t, std::uint32_t> fonts_;
    std::string pending_;
    std::uint32_t page_ = 1252, surrogate_ = 0;
    std::int32_t font_ = 0, fallback_ = 0;
    std::size_t ignorable_ = 0;
};
}

RtfText RtfToText(std::string_view rtf, Budget& budget, std::uint64_t& replaced, Dropped& dropped) {
    return RtfReader(rtf, budget, replaced, dropped).run();
}
} // namespace arken::fmt::msg::detail
