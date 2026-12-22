#include "arken_fmt_toml_v1/toml.hpp"
#include "arken_format_contract_v1/number_text.hpp"
#include "text.hpp"
#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <new>

namespace arken::fmt::toml {
namespace {
struct Stop { Error error; };
constexpr std::size_t kArrayWidth = 100; // longer arrays of a key are written one element per line

// Where a member goes in its table: nowhere, among the plain values, or behind them.
enum class Place : std::uint8_t { dropped, plain, table, tableArray };

class Writer {
public:
    Writer(const WriteOptions& options, const Limits& limits, WriteResult& result)
        : options_(options), result_(result), out_(result.bytes), maximumBytes_(limits.maximumOutputBytes),
          maximumDepth_(std::min(limits.maximumDepth, arken::file_conversion::v1::models::maximumValueDepth)) {}

    void run(const Value& root) {
        if (maximumDepth_ == 0) throw Stop{Error::depth_limit};
        if (root.kind == ValueKind::object) table(root, 1);
        else {
            if (options_.rootKey.empty() && root.kind != ValueKind::array) throw Stop{Error::unsupported_root};
            result_.rootKey = options_.rootKey.empty() ? "items" : options_.rootKey;
            checkText(result_.rootKey);
            member(result_.rootKey, root, place(root), 1);
        }
        if (out_.empty()) put('\n'); // an empty table; a zero-byte file would look like a failed one
    }

private:
    // ---- Output ----------------------------------------------------------------------------
    void put(std::string_view text) {
        if (text.size() > maximumBytes_ - out_.size()) throw Stop{Error::output_limit};
        const auto* bytes = reinterpret_cast<const std::byte*>(text.data());
        out_.insert(out_.end(), bytes, bytes + text.size());
    }
    void put(char c) { put(std::string_view(&c, 1)); }
    static void checkText(std::string_view text) {
        if (detail::FindInvalidUtf8(text) != std::string_view::npos) throw Stop{Error::invalid_text};
    }

    // ---- Structure -------------------------------------------------------------------------
    [[nodiscard]] bool droppedElement(const Value& v) const noexcept {
        return v.kind == ValueKind::null && options_.nulls == Nulls::drop;
    }
    [[nodiscard]] Place place(const Value& v) const noexcept {
        if (v.kind == ValueKind::object) return Place::table;
        if (v.kind == ValueKind::null)
            return options_.nulls == Nulls::dropMembers || options_.nulls == Nulls::drop ? Place::dropped : Place::plain;
        if (v.kind != ValueKind::array) return Place::plain;
        bool any = false;
        for (const auto& element : v.array) {
            if (droppedElement(element)) continue;
            if (element.kind != ValueKind::object) return Place::plain;
            any = true;
        }
        return any ? Place::tableArray : Place::plain;
    }
    // Member order of an object, after checking that no name repeats.
    [[nodiscard]] std::vector<const Member*> order(const Value& object) const {
        std::vector<const Member*> members;
        members.reserve(object.object.size());
        for (const auto& entry : object.object) {
            checkText(entry.name);
            members.push_back(&entry);
        }
        const auto byName = [](const Member* a, const Member* b) { return a->name < b->name; };
        auto sorted = members;
        std::sort(sorted.begin(), sorted.end(), byName);
        for (std::size_t i = 1; i < sorted.size(); ++i)
            if (sorted[i]->name == sorted[i - 1]->name) throw Stop{Error::duplicate_name};
        return options_.sortKeys ? sorted : members;
    }
    void header(bool array) {
        if (!out_.empty()) put('\n');
        put(array ? "[[" : "[");
        put(path_);
        put(array ? "]]\n" : "]\n");
    }
    // The members of one table: plain values first, then nested tables, because a header ends
    // the table before it. Recursion is bounded by maximumDepth_.
    void table(const Value& object, std::uint32_t depth) {
        if (depth > maximumDepth_) throw Stop{Error::depth_limit};
        const auto members = order(object);
        bool nested = false, moved = false;
        for (const auto* entry : members) {
            const auto where = place(entry->value);
            if (where == Place::plain) {
                moved = moved || nested;
                member(entry->name, entry->value, where, depth);
            } else if (where == Place::dropped) ++result_.nullsDropped;
            else nested = true;
        }
        if (moved) ++result_.tablesReordered;
        if (!nested) return;
        for (const auto* entry : members) {
            const auto where = place(entry->value);
            if (where == Place::table || where == Place::tableArray) member(entry->name, entry->value, where, depth);
        }
    }
    // A table needs its own header unless the headers of its nested tables imply it.
    [[nodiscard]] bool needsHeader(const Value& object) const noexcept {
        bool nested = false;
        for (const auto& entry : object.object) {
            const auto where = place(entry.value);
            if (where == Place::plain) return true;
            nested = nested || where != Place::dropped;
        }
        return !nested;
    }
    void member(const std::string& name, const Value& v, Place where, std::uint32_t depth) {
        if (where == Place::dropped) {
            ++result_.nullsDropped;
            return;
        }
        if (where == Place::plain) {
            key(name);
            put(" = ");
            if (v.kind == ValueKind::array) wideArray(v, depth + 1);
            else if (v.kind == ValueKind::text && options_.multilineStrings && v.text.find('\n') != std::string::npos)
                multiLine(v.text);
            else scalar(v);
            put('\n');
            return;
        }
        const auto length = path_.size();
        if (length) path_.push_back('.');
        appendKey(path_, name);
        if (path_.size() > maximumBytes_) throw Stop{Error::output_limit};
        if (where == Place::table) {
            if (depth + 1 > maximumDepth_) throw Stop{Error::depth_limit};
            if (needsHeader(v)) header(false);
            table(v, depth + 1);
        } else {
            for (const auto& element : v.array) {
                if (element.kind == ValueKind::null) {
                    ++result_.nullsDropped;
                    continue;
                }
                header(true);
                table(element, depth + 2);
            }
        }
        path_.resize(length);
    }

    // ---- Values ----------------------------------------------------------------------------
    // The array of a key: on one line when it is short, else one element per line.
    void wideArray(const Value& array, std::uint32_t depth) {
        if (depth > maximumDepth_) throw Stop{Error::depth_limit};
        const auto start = out_.size();
        std::vector<std::size_t> ends;
        put('[');
        for (const auto& element : array.array) {
            if (skipNull(element)) continue;
            if (!ends.empty()) put(", ");
            value(element, depth);
            ends.push_back(out_.size());
        }
        put(']');
        if (ends.empty() || out_.size() - start <= kArrayWidth) return;
        const std::vector<std::byte> line(out_.begin() + static_cast<std::ptrdiff_t>(start), out_.end());
        out_.resize(start);
        put("[\n");
        std::size_t from = 1; // behind the bracket
        for (const auto end : ends) {
            const auto to = end - start;
            put("    ");
            put(std::string_view(reinterpret_cast<const char*>(line.data()) + from, to - from));
            put(",\n");
            from = to + 2; // behind the comma and space
        }
        put(']');
    }
    [[nodiscard]] bool skipNull(const Value& element) {
        if (element.kind != ValueKind::null) return false;
        if (options_.nulls == Nulls::dropMembers) throw Stop{Error::null_in_array};
        if (options_.nulls != Nulls::drop) return false;
        ++result_.nullsDropped;
        return true;
    }
    // `depth` is that of the container around the value. Recursion is bounded by maximumDepth_.
    void value(const Value& v, std::uint32_t depth) {
        if (v.kind != ValueKind::array && v.kind != ValueKind::object) return scalar(v);
        if (++depth > maximumDepth_) throw Stop{Error::depth_limit};
        bool first = true;
        if (v.kind == ValueKind::array) {
            put('[');
            for (const auto& element : v.array) {
                if (skipNull(element)) continue;
                if (!first) put(", ");
                first = false;
                value(element, depth);
            }
            put(']');
            return;
        }
        put('{');
        for (const auto* entry : order(v)) {
            if (place(entry->value) == Place::dropped) {
                ++result_.nullsDropped;
                continue;
            }
            put(first ? " " : ", ");
            first = false;
            key(entry->name);
            put(" = ");
            value(entry->value, depth);
        }
        put(first ? "}" : " }");
    }
    void scalar(const Value& v) {
        switch (v.kind) {
            case ValueKind::null:
                if (options_.nulls != Nulls::emptyText) throw Stop{Error::null_value};
                ++result_.nullsAsText;
                return put("\"\"");
            case ValueKind::boolean: return put(v.boolean ? "true" : "false");
            case ValueKind::integer: return number(v.integer);
            case ValueKind::unsignedInteger: return unsignedInteger(v.unsignedInteger);
            case ValueKind::real: return real(v.real);
            case ValueKind::text: return string(v.text);
            case ValueKind::bytes: return base64(v.bytes);
            case ValueKind::timestamp:
                if (const auto literal = detail::NormalizeTimestamp(v.text, true)) return put(*literal);
                ++result_.timestampsAsText;
                return string(v.text);
            case ValueKind::array:
            case ValueKind::object: break;
        }
        throw Stop{Error::invalid_model};
    }
    template <class T> void number(T v) {
        char buffer[32];
        const auto end = std::to_chars(buffer, buffer + sizeof buffer, v).ptr;
        put(std::string_view(buffer, static_cast<std::size_t>(end - buffer)));
    }
    void unsignedInteger(std::uint64_t v) {
        if (v <= static_cast<std::uint64_t>(INT64_MAX)) return number(v);
        if (options_.largeIntegers == LargeIntegers::reject) throw Stop{Error::integer_range};
        if (options_.largeIntegers == LargeIntegers::real) {
            ++result_.largeIntegersAsReal;
            return real(static_cast<double>(v));
        }
        ++result_.largeIntegersAsText;
        put('"');
        number(v);
        put('"');
    }
    void real(double v) {
        if (std::isnan(v)) {
            constexpr std::uint64_t signless = 0x7fffffffffffffffull, quiet = 0x7ff8000000000000ull;
            if ((std::bit_cast<std::uint64_t>(v) & signless) != quiet) ++result_.nanPayloadsDropped;
            return put(std::signbit(v) ? "-nan" : "nan");
        }
        if (std::isinf(v)) return put(v < 0 ? "-inf" : "inf");
        // The shortest digits that read back to the same double, with a point or an exponent.
        const double size = std::fabs(v);
        const auto style = size != 0 && (size < 1e-5 || size >= 1e16) ? std::chars_format::scientific : std::chars_format::fixed;
        char buffer[64];
        const auto end = arken::number_text::ToChars(buffer, buffer + sizeof buffer, v, style).ptr;
        const std::string_view text(buffer, static_cast<std::size_t>(end - buffer));
        put(text);
        if (text.find_first_of(".e") == std::string_view::npos) put(".0");
    }
    void base64(const std::vector<std::byte>& bytes) {
        static constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        ++result_.bytesAsBase64;
        put('"');
        for (std::size_t i = 0; i < bytes.size(); i += 3) {
            const auto count = std::min<std::size_t>(3, bytes.size() - i);
            std::uint32_t group = 0;
            for (std::size_t k = 0; k < 3; ++k)
                group = (group << 8) | (k < count ? std::to_integer<std::uint32_t>(bytes[i + k]) : 0u);
            char four[4];
            for (std::size_t k = 0; k < 4; ++k) four[k] = k <= count ? alphabet[(group >> (18 - 6 * k)) & 63] : '=';
            put(std::string_view(four, 4));
        }
        put('"');
    }

    // ---- Text ------------------------------------------------------------------------------
    // Calls emit(text) for runs that need no escape and for escape sequences.
    template <class Emit> static void escaped(std::string_view text, bool multiLine, Emit emit) {
        static constexpr char hex[] = "0123456789ABCDEF";
        std::size_t start = 0;
        unsigned quotes = 0;
        for (std::size_t i = 0; i < text.size(); ++i) {
            const auto c = static_cast<unsigned char>(text[i]);
            if (multiLine && c == '"' && ++quotes < 3 && i + 1 < text.size()) continue; // never three in a row, nor the last
            if (c != '"') quotes = 0;
            if ((c >= 0x20 && c != 0x7f && c != '"' && c != '\\') || (multiLine && c == '\n')) continue;
            emit(text.substr(start, i - start));
            start = i + 1;
            quotes = 0;
            switch (c) {
                case '\b': emit("\\b"); break;
                case '\t': emit("\\t"); break;
                case '\n': emit("\\n"); break;
                case '\f': emit("\\f"); break;
                case '\r': emit("\\r"); break;
                case '"': emit("\\\""); break;
                case '\\': emit("\\\\"); break;
                default: {
                    const char code[] = {'\\', 'u', '0', '0', hex[c >> 4], hex[c & 15]};
                    emit(std::string_view(code, sizeof code));
                }
            }
        }
        emit(text.substr(start));
    }
    void string(std::string_view text) {
        checkText(text);
        put('"');
        escaped(text, false, [this](std::string_view part) { put(part); });
        put('"');
    }
    void multiLine(std::string_view text) {
        checkText(text);
        put("\"\"\"\n");
        escaped(text, true, [this](std::string_view part) { put(part); });
        put("\"\"\"");
    }
    static void appendKey(std::string& out, std::string_view name) {
        if (!name.empty() && std::all_of(name.begin(), name.end(), detail::IsBareKey)) {
            out.append(name);
            return;
        }
        out.push_back('"');
        escaped(name, false, [&out](std::string_view part) { out.append(part); });
        out.push_back('"');
    }
    void key(std::string_view name) {
        std::string text;
        appendKey(text, name);
        put(text);
    }

    const WriteOptions& options_;
    WriteResult& result_;
    std::vector<std::byte>& out_;
    std::uint64_t maximumBytes_;
    std::uint32_t maximumDepth_;
    std::string path_; // rendered header path of the table being written
};
} // namespace

WriteResult Write(const Value& root, const WriteOptions& options, const Limits& limits) noexcept {
    const auto fail = [](Error error) {
        WriteResult failed;
        failed.error = error;
        return failed;
    };
    try {
        WriteResult result;
        Writer(options, limits, result).run(root);
        return result;
    } catch (const Stop& stopped) {
        return fail(stopped.error);
    } catch (...) {
        return fail(Error::allocation_failed);
    }
}
} // namespace arken::fmt::toml
