#include "rewriter.hpp"
#include <algorithm>
#include <new>

namespace arken::fmt::pdfx {
bool ParsePages(std::string_view text, std::vector<PageRange>& out) {
    constexpr std::size_t maximumRanges = 100'000;
    out.clear();
    const auto spaces = [&] { while (!text.empty() && text.front() == ' ') text.remove_prefix(1); };
    const auto number = [&](std::uint32_t& value) {
        std::size_t n = 0;
        value = 0;
        while (n < text.size() && n < 9 && text[n] >= '0' && text[n] <= '9') value = value * 10 + static_cast<std::uint32_t>(text[n++] - '0');
        text.remove_prefix(n);
        return n > 0 && value > 0 && (text.empty() || text.front() < '0' || text.front() > '9');
    };
    for (;;) {
        PageRange range;
        spaces();
        if (out.size() >= maximumRanges || !number(range.first)) return false;
        range.last = range.first;
        spaces();
        if (!text.empty() && text.front() == '-') {
            text.remove_prefix(1);
            spaces();
            if (text.empty() || text.front() == ',') range.last = 0;
            else if (!number(range.last)) return false;
            spaces();
        }
        out.push_back(range);
        if (text.empty()) return true;
        if (text.front() != ',') return false;
        text.remove_prefix(1);
    }
}
Result Rewrite(std::span<const std::byte> source, const Operations& operations, const Limits& limits) noexcept {
    Result result;
    const auto refuse = [&](std::string_view code, std::string_view message) {
        Result failed;
        failed.code = code;
        failed.message = message;
        return failed;
    };
    try {
        if (operations.pages.empty() && operations.rotate == 0 && !operations.removeMetadata)
            return refuse("operation_required", "Choose at least one operation: pages, rotate or remove_metadata (pages \"1-\" keeps every page and only removes encryption).");
        if (operations.rotate % 90 != 0 || operations.rotate > 270) return refuse("invalid_options", "rotate must be 90, 180 or 270.");
        if (std::any_of(operations.pages.begin(), operations.pages.end(), [](const PageRange& range) { return range.first == 0; }))
            return refuse("invalid_options", "Pages are counted from 1.");
        if (source.size() > limits.maximumSourceBytes) return refuse("source_limit", "The PDF is larger than this conversion admits.");
        const std::string_view text(reinterpret_cast<const char*>(source.data()), source.size());
        pdf::Limits reading;
        reading.maximumSourceBytes = limits.maximumSourceBytes;
        reading.maximumObjects = limits.maximumObjects;
        reading.maximumExpandedBytes = limits.maximumExpandedBytes;
        reading.maximumStreamBytes = std::min(reading.maximumStreamBytes, limits.maximumExpandedBytes);
        reading.maximumParsedBytes = limits.maximumWorkBytes;
        pdf::Statistics observed;
        pdf::detail::Document document(text, reading, observed);
        document.open();
        // A wrong offset met while copying makes the reader rebuild its cross-reference once;
        // what was read before may then be stale, so the pass starts again.
        for (int attempt = 0;; ++attempt) {
            const bool rebuilt = observed.repaired;
            result.statistics = {};
            try {
                detail::Rewriter rewriter(document, text, operations, limits, result.statistics);
                const auto output = rewriter.run();
                if (attempt == 0 && observed.repaired != rebuilt) continue;
                const auto bytes = std::as_bytes(std::span(output));
                result.bytes.assign(bytes.begin(), bytes.end());
                return result;
            } catch (const detail::Refusal& refusal) {
                if (attempt > 0 || observed.repaired == rebuilt) return refuse(refusal.code, refusal.message);
            }
        }
    } catch (const pdf::detail::PdfError& failure) {
        return refuse(pdf::ErrorCode(failure.error), pdf::ErrorMessage(failure.error));
    } catch (const std::bad_alloc&) {
        return refuse("allocation_failed", "The PDF conversion ran out of memory.");
    } catch (...) {
        return refuse("damaged_structure", "The PDF is damaged.");
    }
}
} // namespace arken::fmt::pdfx
