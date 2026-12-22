#include "arken_fmt_json_v1/json.hpp"

namespace arken::fmt::json {
std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::source_limit: return "source_limit";
        case Error::empty_document: return "empty_document";
        case Error::truncated: return "truncated";
        case Error::syntax_error: return "syntax_error";
        case Error::trailing_content: return "trailing_content";
        case Error::invalid_utf8: return "invalid_utf8";
        case Error::unsupported_encoding: return "unsupported_encoding";
        case Error::invalid_string: return "invalid_string";
        case Error::invalid_escape: return "invalid_escape";
        case Error::lone_surrogate: return "lone_surrogate";
        case Error::invalid_number: return "invalid_number";
        case Error::number_range: return "number_range";
        case Error::integer_range: return "integer_range";
        case Error::duplicate_name: return "duplicate_name";
        case Error::unterminated_comment: return "unterminated_comment";
        case Error::value_spans_lines: return "value_spans_lines";
        case Error::depth_limit: return "depth_limit";
        case Error::item_limit: return "item_limit";
        case Error::model_limit: return "model_limit";
        case Error::output_limit: return "output_limit";
        case Error::non_finite_number: return "non_finite_number";
        case Error::invalid_text: return "invalid_text";
        case Error::invalid_model: return "invalid_model";
        case Error::empty_output: return "empty_output";
        case Error::allocation_failed: return "allocation_failed";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "The JSON was converted.";
        case Error::source_limit: return "The JSON source is larger than this conversion admits.";
        case Error::empty_document: return "The file holds no JSON value.";
        case Error::truncated: return "The JSON ends before its value is complete.";
        case Error::syntax_error: return "The JSON has an unexpected character.";
        case Error::trailing_content: return "There is content after the end of the JSON value.";
        case Error::invalid_utf8: return "The text is not validly encoded Unicode.";
        case Error::unsupported_encoding: return "The text looks like UTF-16 or UTF-32 without a byte order mark; save it as UTF-8.";
        case Error::invalid_string: return "A string holds an unescaped control character or line break.";
        case Error::invalid_escape: return "A string or name holds an invalid escape sequence.";
        case Error::lone_surrogate: return "A string holds half of a surrogate pair; set lone_surrogates to replace to accept it.";
        case Error::invalid_number: return "A number is not written in the grammar of this format.";
        case Error::number_range: return "A number is too large for a double-precision value.";
        case Error::integer_range: return "An integer does not fit in 64 bits.";
        case Error::duplicate_name: return "An object repeats a member name; set duplicate_keys to first or last to accept it.";
        case Error::unterminated_comment: return "A block comment is not closed.";
        case Error::value_spans_lines: return "Every NDJSON value must be complete on its own line.";
        case Error::depth_limit: return "The value is nested more deeply than this conversion admits.";
        case Error::item_limit: return "The document holds more values than this conversion admits.";
        case Error::model_limit: return "The document needs more memory than this conversion admits.";
        case Error::output_limit: return "The JSON output is larger than this conversion admits.";
        case Error::non_finite_number: return "JSON cannot represent NaN or an infinity.";
        case Error::invalid_text: return "The data holds text that is not valid UTF-8.";
        case Error::invalid_model: return "The data is not a well-formed value tree.";
        case Error::empty_output: return "An empty array has no NDJSON lines to write.";
        case Error::allocation_failed: return "The conversion ran out of memory.";
    }
    return "The JSON conversion failed.";
}
} // namespace arken::fmt::json
