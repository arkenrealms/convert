#include "text.hpp"

namespace arken::fmt::ini {
namespace {
using namespace detail;
constexpr bool Space(char c) noexcept { return c == ' ' || c == '\t' || c == '\f'; }

std::string_view SkipSpace(std::string_view s) noexcept {
    while (!s.empty() && Space(s.front())) s.remove_prefix(1);
    return s;
}
bool EndsInOddBackslashes(std::string_view line) noexcept {
    std::size_t count = 0;
    while (count < line.size() && line[line.size() - 1 - count] == '\\') ++count;
    return count % 2 == 1;
}
std::uint32_t Hex4(std::string_view in, std::size_t at, std::uint64_t line) {
    std::uint32_t code = 0;
    for (std::size_t d = 0; d < 4; ++d) {
        const int digit = at + d < in.size() ? HexDigit(in[at + d]) : -1;
        if (digit < 0) throw Rejected{Error::invalid_escape, line};
        code = code << 4 | static_cast<std::uint32_t>(digit);
    }
    return code;
}
std::string Unescape(std::string_view in, std::uint64_t line) {
    std::string out;
    for (std::size_t i = 0; i < in.size(); ++i) {
        if (in[i] != '\\') {
            out.push_back(in[i]);
            continue;
        }
        if (++i == in.size()) break; // unreachable: a logical line never ends in an open escape
        switch (in[i]) {
            case 't': out.push_back('\t'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 'f': out.push_back('\f'); break;
            case 'u': {
                auto code = Hex4(in, i + 1, line);
                i += 4;
                if (code >= 0xDC00 && code <= 0xDFFF) throw Rejected{Error::invalid_unicode, line};
                if (code >= 0xD800 && code <= 0xDBFF) {
                    if (in.substr(i + 1, 2) != "\\u") throw Rejected{Error::invalid_unicode, line};
                    const auto low = Hex4(in, i + 3, line);
                    if (low < 0xDC00 || low > 0xDFFF) throw Rejected{Error::invalid_unicode, line};
                    code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
                    i += 6;
                }
                AppendUtf8(out, code);
                break;
            }
            default: out.push_back(in[i]); break; // Java drops the backslash; UTF-8 trail bytes follow as text
        }
    }
    return out;
}
}

// java.util.Properties.load, line by line.
DecodeResult DecodeProperties(Bytes bytes, const TextReadOptions& options, const Limits& limits) noexcept {
    return Reading([&](DecodeResult& result) {
        Source source;
        LoadSource(bytes, options.encoding, true, limits, source);
        Builder builder(limits, options.duplicates);
        Builder::Scope scope;
        result.value = Value::Object();
        Lines lines(source.text);
        std::uint64_t comments = 0, keys = 0, continued = 0;
        std::string logical;
        std::string_view physical;
        while (lines.next(physical)) {
            const auto start = lines.number();
            auto part = SkipSpace(physical);
            if (part.empty()) continue;
            if (part.front() == '#' || part.front() == '!') {
                ++comments;
                continue;
            }
            logical.clear();
            for (;;) {
                const bool open = EndsInOddBackslashes(part);
                logical.append(part.substr(0, part.size() - open));
                if (!open || !lines.next(physical)) break;
                ++continued;
                part = SkipSpace(physical);
                // Nothing collected yet: the next line starts afresh and may be a comment.
                if (logical.empty() && !part.empty() && (part.front() == '#' || part.front() == '!')) {
                    ++comments;
                    break;
                }
            }
            if (logical.empty()) continue;
            const std::string_view line = logical;
            std::size_t at = 0;
            while (at < line.size() && line[at] != '=' && line[at] != ':' && !Space(line[at])) at += line[at] == '\\' ? 2 : 1;
            if (at > line.size()) at = line.size();
            auto value = SkipSpace(line.substr(at));
            if (!value.empty() && (value.front() == '=' || value.front() == ':')) value = SkipSpace(value.substr(1));
            ++keys;
            builder.add(result.value, scope, Unescape(line.substr(0, at), start), Value::Text(Unescape(value, start)), false, start);
        }
        result.report.emplace_back("source_encoding", std::string(source.encoding));
        result.report.emplace_back("keys", std::to_string(keys));
        Count(result.report, "comments_dropped", comments);
        Count(result.report, "continuation_lines", continued);
        Count(result.report, "duplicate_values_dropped", builder.replaced);
        Count(result.report, "duplicate_keys_as_arrays", builder.arrays);
    });
}
} // namespace arken::fmt::ini
