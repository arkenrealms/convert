#include "arken_fmt_json_v1/json.hpp"
#include "arken_file_conversion_v1/number_text.hpp"
#include "unicode.hpp"
#include <algorithm>
#include <cmath>
#include <new>

namespace arken::fmt::json {
namespace {
class Writer {
public:
    Writer(const WriteOptions& options, const Limits& limits, WriteResult& result)
        : options_(options), limits_(limits), result_(result),
          maximumDepth_(std::min<std::uint32_t>(limits.maximumDepth, arken::file_conversion::v1::models::maximumValueDepth)),
          indent_(options.dialect == Dialect::ndjson ? 0 : options.indent) {}

    bool run(const Value& root) {
        if (options_.dialect != Dialect::ndjson) {
            if (!value(root, 0)) return false;
            return !indent_ || put("\n");
        }
        if (root.kind != ValueKind::array) {
            ++result_.records;
            return value(root, 0) && put("\n");
        }
        if (root.array.empty()) return fail(Error::empty_output);
        for (const auto& item : root.array) {
            if (!value(item, 0) || !put("\n")) return false;
            ++result_.records;
        }
        return true;
    }

private:
    bool fail(Error error) {
        result_.error = error;
        return false;
    }
    bool room(std::uint64_t bytes) {
        return bytes <= limits_.maximumOutputBytes - result_.bytes.size() || fail(Error::output_limit);
    }
    bool put(std::string_view text) {
        if (!room(text.size())) return false;
        const auto* first = reinterpret_cast<const std::byte*>(text.data());
        result_.bytes.insert(result_.bytes.end(), first, first + text.size());
        return true;
    }
    bool newline(std::uint32_t depth) {
        if (!indent_) return true;
        const std::uint64_t spaces = std::uint64_t(depth) * indent_;
        if (!room(spaces + 1)) return false;
        result_.bytes.push_back(std::byte{'\n'});
        result_.bytes.insert(result_.bytes.end(), static_cast<std::size_t>(spaces), std::byte{' '});
        return true;
    }
    // Recursion is bounded by maximumDepth_ (at most 256).
    bool value(const Value& v, std::uint32_t depth) {
        switch (v.kind) {
            case ValueKind::null: return put("null");
            case ValueKind::boolean: return put(v.boolean ? "true" : "false");
            case ValueKind::integer: return integer(v.integer);
            case ValueKind::unsignedInteger: return integer(v.unsignedInteger);
            case ValueKind::real: return real(v);
            case ValueKind::text: return string(v.text);
            case ValueKind::timestamp: ++result_.timestampsAsText; return string(v.text);
            case ValueKind::bytes: ++result_.bytesAsBase64; return base64(v.bytes);
            case ValueKind::array: return array(v, depth);
            case ValueKind::object: return object(v, depth);
        }
        return fail(Error::invalid_model);
    }
    bool array(const Value& v, std::uint32_t depth) {
        if (depth >= maximumDepth_) return fail(Error::depth_limit);
        if (v.array.empty()) return put("[]");
        if (!put("[")) return false;
        bool first = true;
        for (const auto& item : v.array) {
            if (!first && !put(",")) return false;
            first = false;
            if (!newline(depth + 1) || !value(item, depth + 1)) return false;
        }
        return newline(depth) && put("]");
    }
    bool object(const Value& v, std::uint32_t depth) {
        if (depth >= maximumDepth_) return fail(Error::depth_limit);
        const auto& members = v.object;
        if (members.empty()) return put("{}");
        // UTF-8 byte order is code point order. The sorted index also proves the names unique.
        std::vector<std::size_t> order(members.size());
        for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
        std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return members[a].name < members[b].name; });
        for (std::size_t i = 1; i < order.size(); ++i)
            if (members[order[i]].name == members[order[i - 1]].name) return fail(Error::duplicate_name);
        if (!options_.sortKeys)
            for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
        if (!put("{")) return false;
        bool first = true;
        for (const auto index : order) {
            if (!first && !put(",")) return false;
            first = false;
            if (!newline(depth + 1) || !string(members[index].name) || !put(indent_ ? ": " : ":")) return false;
            if (!value(members[index].value, depth + 1)) return false;
        }
        return newline(depth) && put("}");
    }
    template <class T> bool integer(T number) {
        char buffer[24];
        const auto written = std::to_chars(buffer, buffer + sizeof buffer, number);
        return put(std::string_view(buffer, static_cast<std::size_t>(written.ptr - buffer)));
    }
    bool real(const Value& v) {
        if (options_.literalNumbers && !v.text.empty()) return IsNumber(v.text) ? put(v.text) : fail(Error::invalid_model);
        if (!std::isfinite(v.real)) {
            if (options_.dialect != Dialect::json5) return fail(Error::non_finite_number);
            ++result_.nonFiniteNumbers;
            return put(std::isnan(v.real) ? "NaN" : v.real < 0 ? "-Infinity" : "Infinity");
        }
        char buffer[40]; // the shortest round-trip form needs at most 24 characters
        const auto written = number_text::ToChars(buffer, buffer + sizeof buffer, v.real);
        if (written.ec != std::errc{}) return fail(Error::invalid_model);
        const std::string_view text(buffer, static_cast<std::size_t>(written.ptr - buffer));
        // Keep a whole number a real number for the next reader.
        return put(text) && (text.find_first_of(".e") != std::string_view::npos || put(".0"));
    }
    bool unit(std::uint32_t code) {
        constexpr char digits[] = "0123456789abcdef";
        const char escape[] = {'\\', 'u', digits[(code >> 12) & 15], digits[(code >> 8) & 15], digits[(code >> 4) & 15], digits[code & 15]};
        return put(std::string_view(escape, sizeof escape));
    }
    bool string(std::string_view text) {
        if (!put("\"")) return false;
        std::size_t plain = 0, at = 0;
        const auto flush = [&] { return at == plain || put(text.substr(plain, at - plain)); };
        while (at < text.size()) {
            const auto length = detail::SequenceLength(text, at);
            if (!length) return fail(Error::invalid_text);
            const char c = text[at];
            const bool wide = length > 1;
            const bool escaped = wide ? options_.asciiOnly
                : c == '"' || c == '\\' || static_cast<unsigned char>(c) < 0x20 || (c == '\x7f' && options_.asciiOnly);
            if (escaped) {
                if (!flush() || !escape(text, at, length)) return false;
                plain = at + length;
            }
            at += length;
        }
        return flush() && put("\"");
    }
    bool escape(std::string_view text, std::size_t at, std::size_t length) {
        const auto code = detail::CodePoint(text, at, length);
        switch (code) {
            case '"': return put("\\\"");
            case '\\': return put("\\\\");
            case '\b': return put("\\b");
            case '\f': return put("\\f");
            case '\n': return put("\\n");
            case '\r': return put("\\r");
            case '\t': return put("\\t");
            default: break;
        }
        if (code < 0x10000) return unit(code);
        return unit(0xd800 + ((code - 0x10000) >> 10)) && unit(0xdc00 + ((code - 0x10000) & 0x3ff));
    }
    bool base64(const std::vector<std::byte>& bytes) {
        constexpr char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        const std::uint64_t groups = bytes.size() / 3 + (bytes.size() % 3 != 0);
        if (!room(groups * 4 + 2) || !put("\"")) return false;
        for (std::size_t i = 0; i < bytes.size(); i += 3) {
            const std::size_t left = std::min<std::size_t>(3, bytes.size() - i);
            std::uint32_t group = 0;
            for (std::size_t j = 0; j < 3; ++j) group = (group << 8) | (j < left ? std::to_integer<std::uint32_t>(bytes[i + j]) : 0u);
            const char encoded[] = {digits[(group >> 18) & 63], digits[(group >> 12) & 63],
                left > 1 ? digits[(group >> 6) & 63] : '=', left > 2 ? digits[group & 63] : '='};
            if (!put(std::string_view(encoded, sizeof encoded))) return false;
        }
        return put("\"");
    }

    const WriteOptions& options_;
    const Limits& limits_;
    WriteResult& result_;
    const std::uint32_t maximumDepth_;
    const std::uint32_t indent_;
};
}

WriteResult Write(const Value& root, const WriteOptions& options, const Limits& limits) noexcept {
    WriteResult result;
    WriteOptions bounded = options;
    bounded.indent = std::min(bounded.indent, 8u);
    try {
        Writer writer(bounded, limits, result);
        if (!writer.run(root)) result.bytes = {};
    } catch (const std::bad_alloc&) {
        result.error = Error::allocation_failed;
        result.bytes = {};
    }
    return result;
}
} // namespace arken::fmt::json
