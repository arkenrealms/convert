#include "text.hpp"
#include "arken_format_contract_v1/number_text.hpp"
#include <charconv>
#include <cmath>
#include <set>

namespace arken::fmt::ini {
namespace {
using namespace detail;

bool Control(char c) noexcept { return static_cast<unsigned char>(c) < 0x20; }

// Common traversal: named scalars out of a value tree, under the flatten, array and null policies.
class Writer {
public:
    Writer(const WriteOptions& options, const Limits& limits) : options_(options), limits_(limits) {}
    virtual ~Writer() = default;
    Writer(const Writer&) = delete;
    Writer& operator=(const Writer&) = delete;

    void run(const Value& root, EncodeResult& result) {
        if (root.kind != ValueKind::object) throw Rejected{Error::unsupported_root};
        document(root);
        if (out_.empty()) throw Rejected{Error::empty_output};
        result.text = std::move(out_);
        auto& report = result.report;
        report.emplace_back("keys", std::to_string(keys_));
        const std::uint64_t changes = flattened_ + indexed_ + repeated_ + typed_ + bytes_ + nulls_ + omitted_ + empty_ + moved_;
        Count(report, "flattened_keys", flattened_);
        Count(report, "array_items_indexed", indexed_);
        Count(report, "array_items_repeated", repeated_);
        Count(report, "typed_values_as_text", typed_);
        Count(report, "bytes_as_base64", bytes_);
        Count(report, "null_values_as_empty", nulls_);
        Count(report, "null_values_dropped", omitted_);
        Count(report, "empty_containers_dropped", empty_);
        Count(report, "root_keys_moved_first", moved_);
        Count(report, "quoted_names", quotedNames_);
        Count(report, "names_not_shell_identifiers", unusual_);
        if (changes) report.emplace_back("lossy_output", "true");
    }

protected:
    virtual void document(const Value& root) {
        for (const auto& member : root.object) member_(member);
    }
    virtual void pair(std::string_view key, std::string_view text) = 0;
    virtual void bare(std::string_view) { throw Rejected{Error::null_unsupported}; }

    void put(std::string_view text) {
        if (text.size() > limits_.maximumOutputBytes - out_.size()) throw Rejected{Error::output_limit};
        out_.append(text);
    }
    void put(char c) { put(std::string_view(&c, 1)); }
    void hex(std::uint32_t code, int digits) {
        for (int shift = (digits - 1) * 4; shift >= 0; shift -= 4) put("0123456789ABCDEF"[code >> shift & 15]);
    }
    void member_(const Member& member) {
        key_ = member.name;
        checkName(member.name);
        walk(member.value, 1, false);
    }
    // A name that starts the file with U+FEFF would be read back as a byte order mark and lost.
    [[nodiscard]] bool readsAsMark(std::string_view name) const noexcept { return out_.empty() && name.starts_with("\xEF\xBB\xBF"); }
    static void checkName(std::string_view name) {
        if (!ValidUtf8(name)) throw Rejected{Error::invalid_model};
    }
    void unique(std::string_view name) {
        if (!names_.emplace(name).second) throw Rejected{Error::name_conflict};
    }
    // Writes the value named key_; nested containers extend key_ and restore it.
    void walk(const Value& value, std::uint32_t depth, bool nested) {
        if (depth > arken::file_conversion::v1::models::maximumValueDepth) throw Rejected{Error::depth_limit};
        const auto length = key_.size();
        const auto child = [&](std::string_view name, const Value& item) {
            if (key_.size() + name.size() > limits_.maximumOutputBytes) throw Rejected{Error::output_limit};
            key_ += options_.separator;
            key_ += name;
            walk(item, depth + 1, true);
            key_.resize(length);
        };
        if (value.kind == ValueKind::object) {
            if (!options_.flatten) throw Rejected{Error::nesting_unsupported};
            empty_ += value.object.empty();
            for (const auto& item : value.object) {
                checkName(item.name);
                child(item.name, item.value);
            }
        } else if (value.kind == ValueKind::array) {
            if (options_.arrays == Arrays::error) throw Rejected{Error::array_unsupported};
            empty_ += value.array.empty();
            if (options_.arrays == Arrays::index) {
                if (!options_.flatten && !value.array.empty()) throw Rejected{Error::nesting_unsupported};
                indexed_ += value.array.size();
                for (std::size_t i = 0; i < value.array.size(); ++i) child(std::to_string(i), value.array[i]);
            } else if (!value.array.empty()) {
                unique(key_);
                for (const auto& item : value.array) {
                    if (item.kind == ValueKind::object || item.kind == ValueKind::array) throw Rejected{Error::nesting_unsupported};
                    ++repeated_;
                    scalar(item, true);
                }
            }
        } else {
            flattened_ += nested;
            scalar(value, false);
        }
    }

    const WriteOptions& options_;
    const Limits& limits_;
    std::string out_;
    std::string key_;
    std::set<std::string, std::less<>> names_;
    std::uint64_t keys_ = 0, flattened_ = 0, indexed_ = 0, repeated_ = 0, typed_ = 0, bytes_ = 0, nulls_ = 0,
                  omitted_ = 0, empty_ = 0, moved_ = 0, quotedNames_ = 0, unusual_ = 0;

private:
    void scalar(const Value& value, bool repeated) {
        if (value.kind == ValueKind::null) {
            if (options_.nulls == Nulls::error) throw Rejected{Error::null_unsupported};
            if (options_.nulls == Nulls::omit) {
                ++omitted_;
                return;
            }
        }
        if (++keys_ > limits_.maximumItems) throw Rejected{Error::item_limit};
        if (!repeated) unique(key_);
        char number[64];
        const auto digits = [&](auto v) { return std::string_view(number, static_cast<std::size_t>(arken::number_text::ToChars(number, number + sizeof number - 2, v).ptr - number)); };
        switch (value.kind) {
            case ValueKind::null:
                if (options_.nulls == Nulls::bare) return bare(key_);
                ++nulls_;
                return pair(key_, "");
            case ValueKind::boolean: ++typed_; return pair(key_, value.boolean ? "true" : "false");
            case ValueKind::integer: ++typed_; return pair(key_, digits(value.integer));
            case ValueKind::unsignedInteger: ++typed_; return pair(key_, digits(value.unsignedInteger));
            case ValueKind::real: {
                if (!std::isfinite(value.real)) throw Rejected{Error::non_finite_number};
                ++typed_;
                std::string text(digits(value.real));
                if (text.find_first_of(".e") == std::string::npos) text += ".0";
                return pair(key_, text);
            }
            case ValueKind::timestamp: ++typed_; [[fallthrough]];
            case ValueKind::text:
                if (!ValidUtf8(value.text)) throw Rejected{Error::invalid_model};
                return pair(key_, value.text);
            case ValueKind::bytes: ++bytes_; return pair(key_, base64(value.bytes));
            case ValueKind::array: case ValueKind::object: break;
        }
        throw Rejected{Error::invalid_model};
    }
    [[nodiscard]] std::string base64(const std::vector<std::byte>& in) const {
        if (in.size() / 3 * 4 > limits_.maximumOutputBytes) throw Rejected{Error::output_limit};
        constexpr std::string_view digits = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string out;
        for (std::size_t i = 0; i < in.size(); i += 3) {
            const auto at = [&](std::size_t p) { return p < in.size() ? std::to_integer<std::uint32_t>(in[p]) : 0u; };
            const auto bits = at(i) << 16 | at(i + 1) << 8 | at(i + 2);
            out.push_back(digits[bits >> 18]);
            out.push_back(digits[bits >> 12 & 63]);
            out.push_back(i + 1 < in.size() ? digits[bits >> 6 & 63] : '=');
            out.push_back(i + 2 < in.size() ? digits[bits & 63] : '=');
        }
        return out;
    }
};

class IniWriter final : public Writer {
public:
    using Writer::Writer;

private:
    void document(const Value& root) override {
        bool sectionSeen = false;
        const auto pass = [&](bool sections) {
            for (const auto& member : root.object) {
                checkName(member.name);
                key_ = member.name;
                rootMember(member.value, 1, sections, sectionSeen);
            }
        };
        pass(false);
        sectionNames_.swap(names_); // root keys and sections share one name space
        pass(true);
    }
    // First pass: keys before any section. Second pass: one section per object at the top, or per
    // element of a top-level array that holds objects. The member's name is in key_, extended in
    // place: an array of many elements never copies a long name per element.
    void rootMember(const Value& value, std::uint32_t depth, bool sections, bool& sectionSeen) {
        if (depth > arken::file_conversion::v1::models::maximumValueDepth) throw Rejected{Error::depth_limit};
        if (value.kind == ValueKind::object) {
            sectionSeen = true;
            if (sections) section(value);
            return;
        }
        if (value.kind == ValueKind::array && options_.arrays == Arrays::index && holdsObject(value)) {
            if (!options_.flatten) throw Rejected{Error::nesting_unsupported};
            if (sections) indexed_ += value.array.size();
            const auto length = key_.size();
            for (std::size_t i = 0; i < value.array.size(); ++i) {
                if (length > limits_.maximumOutputBytes) throw Rejected{Error::output_limit};
                key_ += options_.separator;
                key_ += std::to_string(i);
                rootMember(value.array[i], depth + 1, sections, sectionSeen);
                key_.resize(length);
            }
            return;
        }
        if (sections) return;
        const auto before = keys_;
        walk(value, depth, false);
        if (sectionSeen) moved_ += keys_ - before;
    }
    [[nodiscard]] static bool holdsObject(const Value& value) noexcept {
        for (const auto& item : value.array)
            if (item.kind == ValueKind::object) return true;
        return false;
    }
    void section(const Value& value) {
        const std::string name = key_; // the members reuse key_
        if (!sectionNames_.emplace(name).second) throw Rejected{Error::name_conflict};
        for (const char c : name)
            if (Control(c)) throw Rejected{Error::unsupported_name};
        const std::string header = "[" + name + "]";
        std::string_view read;
        bool comment = false;
        if (!SectionName(header, read, comment) || read != name) throw Rejected{Error::unsupported_name};
        if (!out_.empty()) put('\n');
        put(header);
        put('\n');
        names_.clear();
        for (const auto& member : value.object) member_(member);
        key_ = name;
    }
    void quoted(std::string_view text) {
        put('"');
        for (const char c : text) {
            switch (c) {
                case '"': put("\\\""); break;
                case '\\': put("\\\\"); break;
                case '\n': put("\\n"); break;
                case '\r': put("\\r"); break;
                case '\t': put("\\t"); break;
                default:
                    if (Control(c)) {
                        put("\\x");
                        hex(static_cast<unsigned char>(c), 2);
                    } else {
                        put(c);
                    }
            }
        }
        put('"');
    }
    void name(std::string_view key) {
        bool plain = !key.empty() && Trim(key).size() == key.size() && key.front() != ';' && key.front() != '#'
            && key.front() != '[' && key.front() != '"' && !readsAsMark(key) && key.find_first_of("=:") == std::string_view::npos;
        for (const char c : key) plain = plain && !Control(c);
        if (plain) return put(key);
        ++quotedNames_;
        quoted(key);
    }
    void bare(std::string_view key) override {
        name(key);
        put('\n');
    }
    // Text that reads back exactly from lines indented under the key.
    [[nodiscard]] static bool indentable(std::string_view text) noexcept {
        for (const char c : text)
            if (Control(c) && c != '\n' && c != '\t') return false;
        for (bool first = true;; first = false) {
            const auto end = text.find('\n');
            const auto line = text.substr(0, end);
            if (Trim(line).size() != line.size()) return false;
            if (!first && !line.empty() && (line.front() == ';' || line.front() == '#')) return false;
            if (end == std::string_view::npos) return !line.empty();
            text.remove_prefix(end + 1);
        }
    }
    void pair(std::string_view key, std::string_view text) override {
        name(key);
        put(options_.compact ? "=" : text.empty() && !options_.quoteAll ? " =" : " = ");
        bool quote = options_.quoteAll || Trim(text).size() != text.size() || text.starts_with('"') || text.starts_with('\'');
        bool lines = false;
        for (const char c : text) {
            lines = lines || c == '\n';
            quote = quote || (Control(c) && c != '\t');
        }
        if (lines && options_.indentedLines && !options_.quoteAll && indentable(text)) {
            if (text.front() == '\n' && !options_.compact) out_.pop_back(); // no trailing space after '='
            for (const char c : text) {
                if (pendingIndent_ && c != '\n') put('\t');
                pendingIndent_ = c == '\n';
                put(c);
            }
            pendingIndent_ = false;
        } else if (quote) {
            quoted(text);
        } else {
            put(text);
        }
        put('\n');
    }
    std::set<std::string, std::less<>> sectionNames_;
    bool pendingIndent_ = false;
};

// java.util.Properties.store without the date comment.
class PropertiesWriter final : public Writer {
public:
    using Writer::Writer;

private:
    void bare(std::string_view key) override {
        ++nulls_;
        pair(key, "");
    }
    void escaped(std::string_view text, bool isKey) {
        const bool mark = isKey && readsAsMark(text);
        std::uint32_t code = 0;
        for (std::size_t at = 0; at < text.size();) {
            const auto start = at;
            if (!NextCodePoint(text, at, code)) throw Rejected{Error::invalid_model};
            switch (code) {
                case ' ': put(isKey || start == 0 ? "\\ " : " "); break;
                case '\t': put("\\t"); break;
                case '\n': put("\\n"); break;
                case '\r': put("\\r"); break;
                case '\f': put("\\f"); break;
                case '\\': case '=': case ':': case '#': case '!':
                    put('\\');
                    put(static_cast<char>(code));
                    break;
                default:
                    if (code >= 0x20 && (code < 0x7F || (code > 0x7F && !options_.ascii && !(mark && start == 0)))) {
                        put(text.substr(start, at - start));
                    } else if (code < 0x10000) {
                        put("\\u");
                        hex(code, 4);
                    } else {
                        put("\\u");
                        hex(0xD800 + ((code - 0x10000) >> 10), 4);
                        put("\\u");
                        hex(0xDC00 + ((code - 0x10000) & 0x3FF), 4);
                    }
            }
        }
    }
    void pair(std::string_view key, std::string_view text) override {
        escaped(key, true);
        put('=');
        escaped(text, false);
        put('\n');
    }
};

class EnvWriter final : public Writer {
public:
    using Writer::Writer;

private:
    static bool alphanumeric(char c) noexcept {
        return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
    }
    void name(std::string_view key) {
        bool identifier = !key.empty() && !(key.front() >= '0' && key.front() <= '9'), plain = !key.empty() && key.front() != '\'';
        bool quotable = !key.empty();
        for (const char c : key) {
            identifier = identifier && (alphanumeric(c) || c == '_');
            plain = plain && !Control(c) && c != ' ' && c != '=' && c != '#';
            quotable = quotable && !Control(c) && c != '\'';
        }
        plain = plain && (options_.exported || !readsAsMark(key));
        if (!plain && !quotable) throw Rejected{Error::unsupported_name};
        unusual_ += !identifier;
        if (options_.exported) put("export ");
        if (plain) return put(key);
        ++quotedNames_;
        put('\'');
        put(key);
        put('\'');
    }
    void bare(std::string_view key) override {
        name(key);
        put('\n');
    }
    void pair(std::string_view key, std::string_view text) override {
        name(key);
        put('=');
        bool plain = !options_.quoteAll, single = true;
        for (const char c : text) {
            if (c == '\0') throw Rejected{Error::unsupported_value};
            plain = plain && (alphanumeric(c) || std::string_view("_./:@%+,-=").find(c) != std::string_view::npos);
            single = single && c != '\'' && c != '\\' && c != '\r';
        }
        if (plain) {
            put(text);
        } else if (single) { // no reader expands references or escapes here; line breaks are literal
            put('\'');
            put(text);
            put('\'');
        } else {
            put('"');
            for (const char c : text) {
                if (c == '"' || c == '\\') put('\\');
                if (c == '\n') put("\\n");
                else if (c == '\r') put("\\r");
                else put(c);
            }
            put('"');
        }
        put('\n');
    }
};

template <class Format> EncodeResult Encode(const Value& value, const WriteOptions& options, const Limits& limits) noexcept {
    EncodeResult result;
    try {
        Format(options, limits).run(value, result);
        return result;
    } catch (const Rejected& rejected) {
        result = {};
        result.error = rejected.error;
    } catch (...) {
        result = {};
        result.error = Error::allocation_failed;
    }
    return result;
}
}

EncodeResult EncodeIni(const Value& value, const WriteOptions& options, const Limits& limits) noexcept {
    return Encode<IniWriter>(value, options, limits);
}
EncodeResult EncodeProperties(const Value& value, const WriteOptions& options, const Limits& limits) noexcept {
    return Encode<PropertiesWriter>(value, options, limits);
}
EncodeResult EncodeEnv(const Value& value, const WriteOptions& options, const Limits& limits) noexcept {
    return Encode<EnvWriter>(value, options, limits);
}
} // namespace arken::fmt::ini
