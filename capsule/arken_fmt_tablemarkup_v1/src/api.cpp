#include "detail.hpp"
#include <new>

namespace arken::fmt::tablemarkup {
namespace {
using Reader = void (*)(std::string_view, const ReadOptions&, const Limits&, ReadResult&);
ReadResult Read(std::span<const std::byte> bytes, const ReadOptions& options, const Limits& limits, bool html, Reader reader) noexcept {
    ReadResult result;
    try {
        if (bytes.size() > limits.maximumSourceBytes) detail::Fail(Error::source_limit);
        std::string_view charset;
        const auto text = detail::DecodeSource(bytes, options.charset, html, charset);
        reader(text, options, limits, result);
        result.report.emplace_back("charset", std::string(charset));
        return result;
    } catch (const detail::Failure& failure) {
        result.error = failure.error;
    } catch (...) {
        result.error = Error::allocation_failed;
    }
    result.table = {};
    result.report.clear();
    return result;
}
} // namespace

ReadResult ReadHtml(std::span<const std::byte> bytes, const ReadOptions& options, const Limits& limits) noexcept {
    return Read(bytes, options, limits, true, detail::ReadHtmlText);
}
ReadResult ReadMarkdown(std::span<const std::byte> bytes, const ReadOptions& options, const Limits& limits) noexcept {
    return Read(bytes, options, limits, false, detail::ReadMarkdownText);
}

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
    case Error::none: return "none";
    case Error::invalid_model: return "invalid_model";
    case Error::invalid_text: return "invalid_text";
    case Error::source_limit: return "source_limit";
    case Error::output_limit: return "output_limit";
    case Error::row_limit: return "row_limit";
    case Error::column_limit: return "column_limit";
    case Error::cell_limit: return "cell_limit";
    case Error::cell_size_limit: return "cell_size_limit";
    case Error::model_limit: return "model_limit";
    case Error::depth_limit: return "depth_limit";
    case Error::invalid_encoding: return "invalid_encoding";
    case Error::unsupported_charset: return "unsupported_charset";
    case Error::no_table: return "no_table";
    case Error::table_not_found: return "table_not_found";
    case Error::empty_table: return "empty_table";
    case Error::truncated_table: return "truncated_table";
    case Error::allocation_failed: return "allocation_failed";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
    case Error::none: return "No error.";
    case Error::invalid_model: return "The table to write is not rectangular.";
    case Error::invalid_text: return "A cell of the table is not valid UTF-8 text.";
    case Error::source_limit: return "The source is larger than this conversion admits.";
    case Error::output_limit: return "The written table is larger than this conversion admits.";
    case Error::row_limit: return "The table has more rows than this conversion admits.";
    case Error::column_limit: return "The table has more columns than this conversion admits.";
    case Error::cell_limit: return "The table, with its spans expanded, has more cells than this conversion admits.";
    case Error::cell_size_limit: return "One cell of the table holds more text than this conversion admits.";
    case Error::model_limit: return "The table, with its spans expanded, needs more memory than this conversion admits.";
    case Error::depth_limit: return "Tables, block quotes or lists are nested more deeply than this conversion admits.";
    case Error::invalid_encoding: return "The source is not valid text in its encoding; set the charset option if it is Windows-1252 or Latin-1.";
    case Error::unsupported_charset: return "The page declares a character encoding other than UTF-8, UTF-16 with a byte order mark, Windows-1252 or Latin-1.";
    case Error::no_table: return "The source holds no table.";
    case Error::table_not_found: return "The source holds fewer tables than table_index asks for; table_index counts from 0.";
    case Error::empty_table: return "The selected table has no cells; set table_index to choose another table.";
    case Error::truncated_table: return "The source ends before the selected table does.";
    case Error::allocation_failed: return "The conversion ran out of memory.";
    }
    return "Unknown error.";
}
} // namespace arken::fmt::tablemarkup
