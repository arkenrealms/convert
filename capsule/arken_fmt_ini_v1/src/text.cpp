#include "text.hpp"

namespace arken::fmt::ini {
namespace detail {
bool NextCodePoint(std::string_view text, std::size_t& at, std::uint32_t& code) noexcept {
    const auto byte = [&](std::size_t i) { return static_cast<std::uint32_t>(static_cast<unsigned char>(text[i])); };
    if (at >= text.size()) return false;
    const auto lead = byte(at);
    if (lead < 0x80) {
        code = lead;
        ++at;
        return true;
    }
    std::size_t length = 0;
    std::uint32_t minimum = 0;
    if (lead >= 0xC2 && lead <= 0xDF) { length = 2; minimum = 0x80; code = lead & 0x1F; }
    else if (lead >= 0xE0 && lead <= 0xEF) { length = 3; minimum = 0x800; code = lead & 0x0F; }
    else if (lead >= 0xF0 && lead <= 0xF4) { length = 4; minimum = 0x10000; code = lead & 0x07; }
    else return false;
    if (text.size() - at < length) return false;
    for (std::size_t i = 1; i < length; ++i) {
        if ((byte(at + i) & 0xC0) != 0x80) return false;
        code = code << 6 | (byte(at + i) & 0x3F);
    }
    if (code < minimum || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) return false;
    at += length;
    return true;
}
bool ValidUtf8(std::string_view text) noexcept {
    std::uint32_t code = 0;
    for (std::size_t at = 0; at < text.size();)
        if (!NextCodePoint(text, at, code)) return false;
    return true;
}
void AppendUtf8(std::string& out, std::uint32_t code) {
    const auto put = [&](std::uint32_t v) { out.push_back(static_cast<char>(static_cast<unsigned char>(v))); };
    if (code < 0x80) {
        put(code);
    } else if (code < 0x800) {
        put(0xC0 | code >> 6);
        put(0x80 | (code & 0x3F));
    } else if (code < 0x10000) {
        put(0xE0 | code >> 12);
        put(0x80 | (code >> 6 & 0x3F));
        put(0x80 | (code & 0x3F));
    } else {
        put(0xF0 | code >> 18);
        put(0x80 | (code >> 12 & 0x3F));
        put(0x80 | (code >> 6 & 0x3F));
        put(0x80 | (code & 0x3F));
    }
}
int HexDigit(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
std::string_view TrimLeft(std::string_view s) noexcept {
    while (!s.empty() && Blank(s.front())) s.remove_prefix(1);
    return s;
}
std::string_view TrimRight(std::string_view s) noexcept {
    while (!s.empty() && Blank(s.back())) s.remove_suffix(1);
    return s;
}

bool Lines::next(std::string_view& line) noexcept {
    if (text_.empty()) return false;
    const auto end = text_.find_first_of("\r\n");
    line = text_.substr(0, end);
    if (end == std::string_view::npos) text_ = {};
    else text_.remove_prefix(end + (text_.substr(end, 2) == "\r\n" ? 2 : 1));
    ++number_;
    return true;
}

bool SectionName(std::string_view line, std::string_view& name, bool& comment) noexcept {
    // The first ']' that ends the header: nothing but a comment may follow it.
    for (auto at = line.find(']'); at != std::string_view::npos; at = line.find(']', at + 1)) {
        std::size_t next = at + 1;
        while (next < line.size() && Blank(line[next])) ++next;
        if (next < line.size() && line[next] != ';' && line[next] != '#') continue;
        name = line.substr(1, at - 1);
        comment = next < line.size();
        return !name.empty();
    }
    return false;
}

namespace {
void Utf16(Bytes source, bool bigEndian, std::uint64_t limit, std::string& out) {
    if (source.size() % 2) throw Rejected{Error::invalid_encoding};
    const auto unit = [&](std::size_t at) {
        const auto a = std::to_integer<std::uint32_t>(source[at]), b = std::to_integer<std::uint32_t>(source[at + 1]);
        return bigEndian ? a << 8 | b : b << 8 | a;
    };
    for (std::size_t at = 2; at < source.size(); at += 2) {
        auto code = unit(at);
        if (code >= 0xDC00 && code <= 0xDFFF) throw Rejected{Error::invalid_encoding};
        if (code >= 0xD800 && code <= 0xDBFF) {
            at += 2;
            const auto low = at < source.size() ? unit(at) : 0;
            if (low < 0xDC00 || low > 0xDFFF) throw Rejected{Error::invalid_encoding};
            code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
        }
        if (out.size() + 4 > limit) throw Rejected{Error::model_limit};
        AppendUtf8(out, code);
    }
}
}
void LoadSource(Bytes source, Encoding encoding, bool latin1Fallback, const Limits& limits, Source& out) {
    if (source.size() > limits.maximumSourceBytes) throw Rejected{Error::source_limit};
    std::string_view raw(reinterpret_cast<const char*>(source.data()), source.size());
    if (encoding == Encoding::automatic && raw.size() >= 2 && (raw.starts_with("\xFF\xFE") || raw.starts_with("\xFE\xFF"))) {
        const bool big = raw.starts_with("\xFE\xFF");
        Utf16(source, big, limits.maximumModelBytes, out.storage);
        out.text = out.storage;
        out.encoding = big ? "utf-16be" : "utf-16le";
    } else {
        bool latin1 = encoding == Encoding::latin1;
        if (!latin1 && raw.starts_with("\xEF\xBB\xBF")) raw.remove_prefix(3);
        if (!latin1 && !ValidUtf8(raw)) {
            if (encoding != Encoding::automatic || !latin1Fallback) throw Rejected{Error::invalid_encoding};
            latin1 = true;
            raw = std::string_view(reinterpret_cast<const char*>(source.data()), source.size());
        }
        out.text = raw;
        out.encoding = latin1 ? "iso-8859-1" : "utf-8";
        if (latin1) {
            std::uint64_t size = raw.size();
            for (const char c : raw) size += static_cast<unsigned char>(c) >= 0x80;
            if (size > limits.maximumModelBytes) throw Rejected{Error::model_limit};
            out.storage.reserve(static_cast<std::size_t>(size));
            for (const char c : raw) AppendUtf8(out.storage, static_cast<unsigned char>(c));
            out.text = out.storage;
        }
    }
    if (out.text.find('\0') != std::string_view::npos) throw Rejected{Error::invalid_character};
}

void Builder::spend(std::uint64_t textBytes, std::uint64_t line) {
    if (++items_ > limits_.maximumItems) throw Rejected{Error::item_limit, line};
    bytes_ += textBytes + sizeof(Member);
    if (bytes_ > limits_.maximumModelBytes) throw Rejected{Error::model_limit, line};
}
void Builder::add(Value& object, Scope& scope, std::string name, Value value, bool append, std::uint64_t line) {
    spend(name.size() + value.text.size(), line);
    const auto found = scope.names.find(name);
    if (found == scope.names.end()) {
        if (append) {
            spend(0, line);
            auto list = Value::Array();
            list.array.push_back(std::move(value));
            value = std::move(list);
        }
        scope.names.emplace(name, object.object.size());
        object.object.push_back(Member{std::move(name), std::move(value)});
        return;
    }
    auto& existing = object.object[found->second].value;
    if (existing.kind == ValueKind::object) throw Rejected{Error::name_conflict, line};
    if (append) {
        if (existing.kind != ValueKind::array) throw Rejected{Error::name_conflict, line};
        existing.array.push_back(std::move(value));
        return;
    }
    if (duplicates_ == Duplicates::error) throw Rejected{Error::duplicate_key, line};
    if (duplicates_ == Duplicates::last) {
        replaced += existing.kind == ValueKind::array ? existing.array.size() : 1; // key[] items go together
        existing = std::move(value);
        return;
    }
    if (existing.kind != ValueKind::array) {
        spend(0, line);
        ++arrays;
        auto list = Value::Array();
        list.array.push_back(std::move(existing));
        existing = std::move(list);
    }
    existing.array.push_back(std::move(value));
}
} // namespace detail

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::source_limit: return "source_limit";
        case Error::item_limit: return "item_limit";
        case Error::model_limit: return "model_limit";
        case Error::output_limit: return "output_limit";
        case Error::depth_limit: return "depth_limit";
        case Error::invalid_encoding: return "invalid_encoding";
        case Error::invalid_character: return "invalid_character";
        case Error::invalid_section: return "invalid_section";
        case Error::missing_key: return "missing_key";
        case Error::missing_value: return "missing_value";
        case Error::duplicate_key: return "duplicate_key";
        case Error::duplicate_section: return "duplicate_section";
        case Error::name_conflict: return "name_conflict";
        case Error::invalid_continuation: return "invalid_continuation";
        case Error::invalid_escape: return "invalid_escape";
        case Error::invalid_unicode: return "invalid_unicode";
        case Error::unterminated_quote: return "unterminated_quote";
        case Error::unexpected_text: return "unexpected_text";
        case Error::unsupported_root: return "unsupported_root";
        case Error::nesting_unsupported: return "nesting_unsupported";
        case Error::array_unsupported: return "array_unsupported";
        case Error::null_unsupported: return "null_unsupported";
        case Error::non_finite_number: return "non_finite_number";
        case Error::unsupported_name: return "unsupported_name";
        case Error::unsupported_value: return "unsupported_value";
        case Error::invalid_model: return "invalid_model";
        case Error::empty_output: return "empty_output";
        case Error::allocation_failed: return "allocation_failed";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "The configuration file was converted.";
        case Error::source_limit: return "The configuration file is larger than this conversion admits.";
        case Error::item_limit: return "The configuration file has more keys and sections than this conversion admits.";
        case Error::model_limit: return "The configuration file needs more memory than this conversion admits.";
        case Error::output_limit: return "The configuration output is larger than this conversion admits.";
        case Error::depth_limit: return "The data is nested more deeply than this conversion admits.";
        case Error::invalid_encoding: return "The text is not valid in the selected encoding; try the encoding option iso-8859-1.";
        case Error::invalid_character: return "The file contains a NUL character and is not configuration text.";
        case Error::invalid_section: return "A section header is empty, not closed or followed by other text.";
        case Error::missing_key: return "A line has a value but no key.";
        case Error::missing_value: return "A line has neither '=' nor ':' and keys without a value are not allowed.";
        case Error::duplicate_key: return "A key appears more than once; set duplicate_keys to last or array.";
        case Error::duplicate_section: return "A section appears more than once; set duplicate_keys to last or array to merge it.";
        case Error::name_conflict: return "The same name is used for different kinds of entry, or two flattened keys are equal.";
        case Error::invalid_continuation: return "An indented line follows a key that has no value.";
        case Error::invalid_escape: return "A \\u escape is not followed by four hexadecimal digits.";
        case Error::invalid_unicode: return "A \\u escape names an unpaired surrogate.";
        case Error::unterminated_quote: return "A quoted key or value is not closed.";
        case Error::unexpected_text: return "Unexpected text follows a key or a quoted value.";
        case Error::unsupported_root: return "Configuration output needs an object of named values at the top.";
        case Error::nesting_unsupported: return "The data is nested more deeply than the format allows; set flatten to true and arrays to index.";
        case Error::array_unsupported: return "The data contains an array; set arrays to index or repeat.";
        case Error::null_unsupported: return "The data contains a null value; set null_values to empty or omit.";
        case Error::non_finite_number: return "The data contains NaN or an infinite number, which the format cannot represent.";
        case Error::unsupported_name: return "A key or section name cannot be written in this format.";
        case Error::unsupported_value: return "A value contains a NUL character, which the format cannot represent.";
        case Error::invalid_model: return "The data contains text that is not valid UTF-8.";
        case Error::empty_output: return "The data has no values to write.";
        case Error::allocation_failed: return "The conversion ran out of memory.";
    }
    return "The configuration conversion failed.";
}
} // namespace arken::fmt::ini
