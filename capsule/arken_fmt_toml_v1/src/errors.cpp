#include "arken_fmt_toml_v1/toml.hpp"

namespace arken::fmt::toml {
std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::source_limit: return "source_limit";
        case Error::truncated: return "truncated";
        case Error::syntax_error: return "syntax_error";
        case Error::invalid_utf8: return "invalid_utf8";
        case Error::unsupported_encoding: return "unsupported_encoding";
        case Error::invalid_character: return "invalid_character";
        case Error::invalid_key: return "invalid_key";
        case Error::invalid_escape: return "invalid_escape";
        case Error::invalid_value: return "invalid_value";
        case Error::invalid_number: return "invalid_number";
        case Error::integer_range: return "integer_range";
        case Error::number_range: return "number_range";
        case Error::invalid_date_time: return "invalid_date_time";
        case Error::duplicate_key: return "duplicate_key";
        case Error::duplicate_table: return "duplicate_table";
        case Error::key_conflict: return "key_conflict";
        case Error::depth_limit: return "depth_limit";
        case Error::item_limit: return "item_limit";
        case Error::model_limit: return "model_limit";
        case Error::output_limit: return "output_limit";
        case Error::null_value: return "null_value";
        case Error::null_in_array: return "null_in_array";
        case Error::unsupported_root: return "unsupported_root";
        case Error::invalid_text: return "invalid_text";
        case Error::duplicate_name: return "duplicate_name";
        case Error::invalid_model: return "invalid_model";
        case Error::allocation_failed: return "allocation_failed";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "TOML converted.";
        case Error::source_limit: return "The TOML file is larger than this conversion admits.";
        case Error::truncated: return "The TOML file ends inside a value, key or table header.";
        case Error::syntax_error: return "The text does not follow the TOML grammar.";
        case Error::invalid_utf8: return "The file is not valid UTF-8, which TOML requires.";
        case Error::unsupported_encoding: return "The file is UTF-16 or UTF-32; TOML files must be UTF-8.";
        case Error::invalid_character: return "A control character or a lone carriage return is not allowed here.";
        case Error::invalid_key: return "A key is missing or holds characters that need quotes.";
        case Error::invalid_escape: return "A string holds an unknown escape or one that is not a Unicode character.";
        case Error::invalid_value: return "A value is missing or is not a TOML value; text needs quotes.";
        case Error::invalid_number: return "A number is not written as TOML requires.";
        case Error::integer_range: return "An integer does not fit the signed 64 bits that TOML integers have.";
        case Error::number_range: return "A number is too large for a double.";
        case Error::invalid_date_time: return "A date or time is malformed or does not exist.";
        case Error::duplicate_key: return "A key is defined more than once.";
        case Error::duplicate_table: return "A table is defined more than once.";
        case Error::key_conflict: return "A key extends something that is not an open table.";
        case Error::depth_limit: return "The data is nested deeper than 256 levels.";
        case Error::item_limit: return "The data holds more values than this conversion admits.";
        case Error::model_limit: return "The data needs more memory than this conversion admits.";
        case Error::output_limit: return "The TOML output is larger than this conversion admits.";
        case Error::null_value: return "The data holds a null, which TOML cannot represent.";
        case Error::null_in_array: return "An array holds a null, which TOML cannot represent; set nulls to drop or empty_text.";
        case Error::unsupported_root: return "A TOML file holds a table of keys, not a single value; set root_key to name the value.";
        case Error::invalid_text: return "The data holds text that is not valid UTF-8.";
        case Error::duplicate_name: return "An object in the data repeats a member name.";
        case Error::invalid_model: return "The data holds a value of an unknown kind.";
        case Error::allocation_failed: return "The conversion ran out of memory.";
    }
    return "TOML conversion failed.";
}
} // namespace arken::fmt::toml
