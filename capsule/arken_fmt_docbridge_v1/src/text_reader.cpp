#include "detail.hpp"

namespace arken::fmt::docbridge {
using namespace detail;

ReadResult ReadText(Bytes source, const TextOptions& options, const Limits& limits) noexcept {
    return Guarded<ReadResult>([&](ReadResult& result) {
        if (!Valid(limits)) Fail(Error::invalid_options);
        if (source.size() > limits.maximumTextBytes) Fail(Error::source_limit);
        const auto byte = [&](std::size_t i) { return i < source.size() ? std::to_integer<unsigned>(source[i]) : 256u; };
        std::string converted;
        std::string_view text(reinterpret_cast<const char*>(source.data()), source.size());
        const bool little = byte(0) == 0xff && byte(1) == 0xfe, big = byte(0) == 0xfe && byte(1) == 0xff;
        if (options.charset == Charset::windows1252) {
            text = converted = Windows1252ToUtf8(source, limits.maximumTextBytes * 3);
            result.report.charset = "windows-1252";
        } else if (options.charset == Charset::automatic && (little || big)) {
            text = converted = Utf16ToUtf8(source.subspan(2), little, limits.maximumTextBytes * 2);
            result.report.charset = little ? "utf-16le" : "utf-16be";
        } else if (byte(0) == 0xef && byte(1) == 0xbb && byte(2) == 0xbf) {
            text.remove_prefix(3);
        }
        if (text.find('\0') != std::string_view::npos) Fail(Error::binary_content);

        Builder builder(result.document, result.report, limits);
        doc::Block paragraph;
        const auto flush = [&] {
            if (paragraph.runs.empty()) return;
            builder.Push(std::move(paragraph));
            paragraph = doc::Block{};
        };
        const auto line = [&](std::string_view content) {
            while (!content.empty() && (content.back() == ' ' || content.back() == '\t')) content.remove_suffix(1);
            if (options.joinLines)
                while (!content.empty() && (content.front() == ' ' || content.front() == '\t')) content.remove_prefix(1);
            if (!HasText(content)) {
                // Validates the bytes of a line that only holds no-break spaces as well.
                flush();
                return;
            }
            if (!paragraph.runs.empty()) builder.Append(paragraph.runs, options.joinLines ? " " : "\n", false, false, nullptr);
            builder.Append(paragraph.runs, content, false, false, nullptr);
        };
        bool any = false;
        for (std::size_t p = 0; p < text.size();) {
            const auto end = std::min(text.find_first_of("\n\r\f", p), text.size());
            line(text.substr(p, end - p));
            any = any || !paragraph.runs.empty();
            if (end == text.size()) break;
            p = end + 1;
            if (text[end] == '\r' && p < text.size() && text[p] == '\n') ++p;
            if (text[end] == '\f') {
                flush();
                doc::Block rule;
                rule.kind = doc::BlockKind::thematic_break;
                builder.Push(std::move(rule));
                ++result.report.pageBreaks;
            }
        }
        flush();
        if (!any) Fail(Error::empty_document);
    });
}
} // namespace arken::fmt::docbridge
