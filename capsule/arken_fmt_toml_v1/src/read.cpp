#include "arken_fmt_toml_v1/toml.hpp"
#include "arken_format_contract_v1/number_text.hpp"
#include "text.hpp"
#include <algorithm>
#include <charconv>
#include <deque>
#include <limits>
#include <map>
#include <new>

namespace arken::fmt::toml {
namespace {
using detail::IsDigit;
using Index = std::uint32_t;
constexpr Index kNone = 0xffffffffu;

enum class NodeKind : std::uint8_t { table, tableArray, array, inlineTable, text, integer, real, boolean, timestamp };
// How a table came to be, which decides who may still add to it.
enum class Defined : std::uint8_t { implicitly, byHeader, byDottedKey };

struct Node {
    std::string name;
    std::string text;
    std::int64_t integer = 0;
    double real = 0;
    Index first = kNone, last = kNone, next = kNone, count = 0;
    std::uint32_t section = 0; // byDottedKey: the header or inline table whose keys made it
    std::uint16_t depth = 0;   // containers: nesting, the root is 1
    NodeKind kind = NodeKind::table;
    Defined defined = Defined::implicitly;
};
using Slot = std::pair<Index, std::string_view>; // (table, name); the name lives in the child node

struct Stop {
    Error error;
    std::size_t at;
};

class Parser {
public:
    Parser(std::string_view text, bool v11, const Limits& limits, ReadStatistics& statistics)
        : text_(text), v11_(v11), limits_(limits), statistics_(statistics),
          maximumNodes_(std::min<std::uint64_t>(limits.maximumNodes, kNone - 1)),
          maximumDepth_(std::min(limits.maximumDepth, arken::file_conversion::v1::models::maximumValueDepth)) {}

    Value run() {
        const auto root = create(kNone, {}, NodeKind::table);
        nodes_[root].defined = Defined::byHeader;
        enter(root, 1);
        Index current = root;
        while (true) {
            skipBlank();
            if (ended()) break;
            const char c = text_[pos_];
            if (c == '\n' || c == '\r') {
                newline();
                continue;
            }
            if (c == '#') {
                comment();
                continue;
            }
            if (c == '[') current = header(root);
            else keyValue(current);
            skipBlank();
            if (!ended() && text_[pos_] == '#') comment();
            if (!ended()) newline();
        }
        index_.clear(); // its keys point into names that build() moves away
        statistics_.values = nodes_.size();
        Value value;
        build(root, value);
        return value;
    }
    [[nodiscard]] std::size_t position() const noexcept { return pos_; }

private:
    [[noreturn]] void stop(Error error) const { throw Stop{error, pos_}; }
    [[noreturn]] void stop(Error error, std::size_t at) const { throw Stop{error, at}; }
    [[nodiscard]] bool ended() const noexcept { return pos_ >= text_.size(); }
    [[nodiscard]] bool starts(std::string_view token) const noexcept { return text_.compare(pos_, token.size(), token) == 0; }

    void charge(std::uint64_t bytes) {
        if (bytes > limits_.maximumModelBytes - used_) stop(Error::model_limit);
        used_ += bytes;
    }
    void chargeText(const std::string& text) {
        if (text.size() > 15) charge(text.capacity() + 1);
    }

    // ---- Tree ------------------------------------------------------------------------------
    // Named children (parent is a table) also enter the index; array elements pass no name.
    Index create(Index parent, std::string name, NodeKind kind, bool named = false) {
        if (nodes_.size() >= maximumNodes_) stop(Error::item_limit);
        // The node, the member it becomes and, when named, its index entry.
        charge(sizeof(Node) + sizeof(Member) + (named ? sizeof(std::pair<const Slot, Index>) + 4 * sizeof(void*) : 0));
        chargeText(name);
        const auto id = static_cast<Index>(nodes_.size());
        auto& node = nodes_.emplace_back();
        node.name = std::move(name);
        node.kind = kind;
        if (parent != kNone) {
            auto& owner = nodes_[parent];
            if (owner.last == kNone) owner.first = id;
            else nodes_[owner.last].next = id;
            owner.last = id;
            ++owner.count;
        }
        if (named) index_.emplace(Slot{parent, nodes_[id].name}, id);
        return id;
    }
    void enter(Index container, std::uint32_t depth) {
        if (depth > maximumDepth_) stop(Error::depth_limit);
        nodes_[container].depth = static_cast<std::uint16_t>(depth);
        statistics_.depth = std::max(statistics_.depth, depth);
    }
    Index createContainer(Index parent, std::string name, NodeKind kind, bool named) {
        if (nodes_[parent].depth >= maximumDepth_) stop(Error::depth_limit);
        const auto id = create(parent, std::move(name), kind, named);
        enter(id, nodes_[parent].depth + 1u);
        return id;
    }
    [[nodiscard]] Index find(Index table, std::string_view name) const {
        const auto it = index_.find(Slot{table, name});
        return it == index_.end() ? kNone : it->second;
    }
    void build(Index id, Value& out) { // recursion is bounded by maximumDepth_
        auto& node = nodes_[id];
        switch (node.kind) {
            case NodeKind::table:
            case NodeKind::inlineTable:
                out.kind = ValueKind::object;
                out.object.reserve(node.count);
                for (auto child = node.first; child != kNone; child = nodes_[child].next) {
                    auto& member = out.object.emplace_back();
                    member.name = std::move(nodes_[child].name);
                    build(child, member.value);
                }
                return;
            case NodeKind::tableArray:
            case NodeKind::array:
                out.kind = ValueKind::array;
                out.array.reserve(node.count);
                for (auto child = node.first; child != kNone; child = nodes_[child].next) build(child, out.array.emplace_back());
                return;
            case NodeKind::text: out = Value::Text(std::move(node.text)); return;
            case NodeKind::timestamp: out = Value::Timestamp(std::move(node.text)); return;
            case NodeKind::integer: out = Value::Integer(node.integer); return;
            case NodeKind::real: out = Value::Real(node.real); return;
            case NodeKind::boolean: out = Value::Boolean(node.integer != 0); return;
        }
    }

    // ---- Lexical ---------------------------------------------------------------------------
    void skipBlank() noexcept {
        while (!ended() && (text_[pos_] == ' ' || text_[pos_] == '\t')) ++pos_;
    }
    void newline() {
        if (text_[pos_] == '\n') {
            ++pos_;
            return;
        }
        if (text_[pos_] != '\r') stop(Error::syntax_error);
        if (pos_ + 1 >= text_.size() || text_[pos_ + 1] != '\n') stop(Error::invalid_character);
        pos_ += 2;
    }
    [[nodiscard]] static bool control(char c) noexcept {
        const auto b = static_cast<unsigned char>(c);
        return (b < 0x20 && c != '\t') || b == 0x7f;
    }
    void comment() {
        ++statistics_.comments;
        for (++pos_; !ended() && text_[pos_] != '\n'; ++pos_) {
            if (text_[pos_] == '\r' && pos_ + 1 < text_.size() && text_[pos_ + 1] == '\n') return;
            if (control(text_[pos_])) stop(Error::invalid_character);
        }
    }
    void skipLines() { // blanks, line breaks and comments
        while (true) {
            skipBlank();
            if (ended()) return;
            if (text_[pos_] == '#') comment();
            else if (text_[pos_] == '\n' || text_[pos_] == '\r') newline();
            else return;
        }
    }
    std::uint32_t hexadecimal(std::size_t digits) { // pos_ is on the first digit
        std::uint32_t value = 0;
        for (std::size_t i = 0; i < digits; ++i, ++pos_) {
            if (ended()) stop(Error::truncated);
            const char c = text_[pos_];
            std::uint32_t digit = 0;
            if (IsDigit(c)) digit = static_cast<std::uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') digit = static_cast<std::uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') digit = static_cast<std::uint32_t>(c - 'A' + 10);
            else stop(Error::invalid_escape);
            value = (value << 4) | digit;
        }
        return value;
    }
    void escape(std::string& out) { // pos_ is on the backslash
        const auto start = pos_++;
        if (ended()) stop(Error::truncated);
        const char c = text_[pos_++];
        std::uint32_t point = 0;
        switch (c) {
            case 'b': out.push_back('\b'); return;
            case 't': out.push_back('\t'); return;
            case 'n': out.push_back('\n'); return;
            case 'f': out.push_back('\f'); return;
            case 'r': out.push_back('\r'); return;
            case '"': out.push_back('"'); return;
            case '\\': out.push_back('\\'); return;
            case 'u': point = hexadecimal(4); break;
            case 'U': point = hexadecimal(8); break;
            case 'e':
                if (!v11_) stop(Error::invalid_escape, start);
                out.push_back('\x1b');
                return;
            case 'x':
                if (!v11_) stop(Error::invalid_escape, start);
                point = hexadecimal(2);
                break;
            default: stop(Error::invalid_escape, start);
        }
        if (point > 0x10ffff || (point >= 0xd800 && point <= 0xdfff)) stop(Error::invalid_escape, start);
        if (point < 0x80) out.push_back(static_cast<char>(point));
        else if (point < 0x800) {
            out.push_back(static_cast<char>(0xc0 | (point >> 6)));
            out.push_back(static_cast<char>(0x80 | (point & 0x3f)));
        } else {
            if (point < 0x10000) out.push_back(static_cast<char>(0xe0 | (point >> 12)));
            else {
                out.push_back(static_cast<char>(0xf0 | (point >> 18)));
                out.push_back(static_cast<char>(0x80 | ((point >> 12) & 0x3f)));
            }
            out.push_back(static_cast<char>(0x80 | ((point >> 6) & 0x3f)));
            out.push_back(static_cast<char>(0x80 | (point & 0x3f)));
        }
    }
    std::string singleLine() { // pos_ is on the opening quote
        const char quote = text_[pos_++];
        std::string out;
        while (true) {
            const auto start = pos_;
            while (!ended() && text_[pos_] != quote && !control(text_[pos_]) && (quote == '\'' || text_[pos_] != '\\')) ++pos_;
            out.append(text_.substr(start, pos_ - start));
            if (ended()) stop(Error::truncated);
            if (text_[pos_] == quote) {
                ++pos_;
                return out;
            }
            if (text_[pos_] == '\n' || text_[pos_] == '\r') stop(Error::syntax_error);
            if (text_[pos_] != '\\') stop(Error::invalid_character);
            escape(out);
        }
    }
    // A backslash before a line break removes it and all white space up to the next text.
    [[nodiscard]] bool lineContinuation() {
        auto at = pos_ + 1;
        while (at < text_.size() && (text_[at] == ' ' || text_[at] == '\t')) ++at;
        if (at < text_.size() && text_[at] != '\n' && text_[at] != '\r') return false;
        pos_ = at;
        while (!ended() && (text_[pos_] == ' ' || text_[pos_] == '\t' || text_[pos_] == '\n' || text_[pos_] == '\r')) {
            if (text_[pos_] == '\n' || text_[pos_] == '\r') newline();
            else ++pos_;
        }
        if (ended()) stop(Error::truncated);
        return true;
    }
    std::string multiLine() { // pos_ is on the first of three quotes
        const char quote = text_[pos_];
        pos_ += 3;
        if (!ended() && (text_[pos_] == '\n' || text_[pos_] == '\r')) newline();
        std::string out;
        while (true) {
            const auto start = pos_;
            while (!ended() && text_[pos_] != quote && (!control(text_[pos_]) || text_[pos_] == '\n')
                   && (quote == '\'' || text_[pos_] != '\\'))
                ++pos_;
            out.append(text_.substr(start, pos_ - start));
            if (ended()) stop(Error::truncated);
            const char c = text_[pos_];
            if (c == quote) {
                // Up to two quotes may stand directly before the closing three.
                std::size_t run = 0;
                while (run < 5 && pos_ + run < text_.size() && text_[pos_ + run] == quote) ++run;
                pos_ += run;
                out.append(run < 3 ? run : run - 3, quote);
                if (run >= 3) return out;
            } else if (c == '\r') {
                newline();
                out.push_back('\n');
                ++statistics_.lineEndingsNormalized;
            } else if (c != '\\') stop(Error::invalid_character);
            else if (!lineContinuation()) escape(out);
        }
    }

    // ---- Keys and tables -------------------------------------------------------------------
    std::string simpleKey() {
        skipBlank();
        if (ended()) stop(Error::truncated);
        if (text_[pos_] == '"' || text_[pos_] == '\'') return singleLine();
        const auto start = pos_;
        while (!ended() && detail::IsBareKey(text_[pos_])) ++pos_;
        if (pos_ == start) stop(Error::invalid_key);
        return std::string(text_.substr(start, pos_ - start));
    }
    // After a key part: true when a dot announces another one.
    bool anotherPart() {
        skipBlank();
        if (ended()) stop(Error::truncated);
        if (text_[pos_] != '.') return false;
        ++pos_;
        return true;
    }
    Index header(Index root) {
        const auto start = pos_++;
        const bool array = !ended() && text_[pos_] == '[';
        if (array) ++pos_;
        Index table = root;
        auto name = simpleKey();
        while (anotherPart()) {
            auto child = find(table, name);
            if (child == kNone) child = createContainer(table, std::move(name), NodeKind::table, true);
            else if (nodes_[child].kind == NodeKind::tableArray) child = nodes_[child].last;
            else if (nodes_[child].kind != NodeKind::table) stop(Error::key_conflict, start);
            table = child;
            name = simpleKey();
        }
        if (text_[pos_] != ']') stop(Error::invalid_key);
        ++pos_;
        if (array) {
            if (ended()) stop(Error::truncated);
            if (text_[pos_] != ']') stop(Error::syntax_error);
            ++pos_;
        }
        ++section_;
        activeSection_ = section_;
        auto child = find(table, name);
        if (array) {
            if (child == kNone) child = createContainer(table, std::move(name), NodeKind::tableArray, true);
            else if (nodes_[child].kind == NodeKind::table) stop(Error::duplicate_table, start);
            else if (nodes_[child].kind != NodeKind::tableArray) stop(Error::key_conflict, start);
            child = createContainer(child, {}, NodeKind::table, false);
        } else if (child == kNone) child = createContainer(table, std::move(name), NodeKind::table, true);
        else if (nodes_[child].kind != NodeKind::table)
            stop(nodes_[child].kind == NodeKind::tableArray ? Error::duplicate_table : Error::key_conflict, start);
        else if (nodes_[child].defined != Defined::implicitly) stop(Error::duplicate_table, start);
        nodes_[child].defined = Defined::byHeader;
        return child;
    }
    void keyValue(Index table) {
        const auto start = pos_;
        auto name = simpleKey();
        while (anotherPart()) {
            auto child = find(table, name);
            if (child == kNone) child = createContainer(table, std::move(name), NodeKind::table, true);
            else {
                const auto& node = nodes_[child];
                if (node.kind != NodeKind::table) stop(Error::key_conflict, start);
                // Dotted keys may not reach into a table that a header or another section defined.
                if (node.defined == Defined::byHeader || (node.defined == Defined::byDottedKey && node.section != activeSection_))
                    stop(Error::duplicate_table, start);
            }
            nodes_[child].defined = Defined::byDottedKey;
            nodes_[child].section = activeSection_;
            table = child;
            name = simpleKey();
        }
        if (text_[pos_] != '=') stop(Error::invalid_key);
        ++pos_;
        if (find(table, name) != kNone) stop(Error::duplicate_key, start);
        value(table, std::move(name), true);
    }

    // ---- Values ----------------------------------------------------------------------------
    void value(Index parent, std::string name, bool named) { // recursion is bounded by maximumDepth_
        skipBlank();
        if (ended()) stop(Error::truncated);
        const char c = text_[pos_];
        if (c == '[') return array(createContainer(parent, std::move(name), NodeKind::array, named));
        if (c == '{') return inlineTable(createContainer(parent, std::move(name), NodeKind::inlineTable, named));
        const auto id = create(parent, std::move(name), NodeKind::text, named);
        auto& node = nodes_[id];
        if (c == '"' || c == '\'') {
            node.text = starts(c == '"' ? "\"\"\"" : "'''") ? multiLine() : singleLine();
            chargeText(node.text);
            return;
        }
        plain(node);
    }
    void array(Index id) {
        ++pos_;
        while (true) {
            skipLines();
            if (ended()) stop(Error::truncated);
            if (text_[pos_] == ']') break;
            value(id, {}, false);
            skipLines();
            if (ended()) stop(Error::truncated);
            if (text_[pos_] == ']') break;
            if (text_[pos_] != ',') stop(Error::syntax_error);
            ++pos_;
        }
        ++pos_;
    }
    void inlineTable(Index id) {
        ++pos_;
        const auto outer = activeSection_;
        activeSection_ = ++section_;
        bool first = true;
        while (true) {
            if (v11_) skipLines();
            else skipBlank();
            if (ended()) stop(Error::truncated);
            if (text_[pos_] == '}' && (first || v11_)) break; // 1.0 has no trailing comma
            if (text_[pos_] == '\n' || text_[pos_] == '\r' || text_[pos_] == '#') stop(Error::syntax_error);
            first = false;
            keyValue(id);
            if (v11_) skipLines();
            else skipBlank();
            if (ended()) stop(Error::truncated);
            if (text_[pos_] == '}') break;
            if (text_[pos_] != ',') stop(Error::syntax_error);
            ++pos_;
        }
        ++pos_;
        activeSection_ = outer;
    }
    [[nodiscard]] static bool delimiter(char c) noexcept {
        return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == ',' || c == ']' || c == '}' || c == '#';
    }
    void plain(Node& node) { // booleans, numbers, dates and times
        const auto start = pos_;
        while (!ended() && !delimiter(text_[pos_])) ++pos_;
        auto token = text_.substr(start, pos_ - start);
        const auto bad = [&](Error error) { stop(error, start); };
        if (token.empty()) bad(Error::invalid_value);
        if (token == "true" || token == "false") {
            node.kind = NodeKind::boolean;
            node.integer = token == "true";
            return;
        }
        const bool dated = token.size() >= 5 && token[4] == '-' && IsDigit(token[0]) && IsDigit(token[1])
            && IsDigit(token[2]) && IsDigit(token[3]);
        const bool timed = token.size() >= 3 && token[2] == ':' && IsDigit(token[0]) && IsDigit(token[1]);
        if (dated || timed) {
            if (dated && token.size() == 10 && pos_ + 1 < text_.size() && text_[pos_] == ' ' && IsDigit(text_[pos_ + 1])) {
                ++pos_; // a space instead of 'T'
                while (!ended() && !delimiter(text_[pos_])) ++pos_;
                token = text_.substr(start, pos_ - start);
            }
            auto normalized = detail::NormalizeTimestamp(token, v11_);
            if (!normalized) bad(Error::invalid_date_time);
            node.kind = NodeKind::timestamp;
            node.text = std::move(*normalized);
            chargeText(node.text);
            return;
        }
        const bool negative = token[0] == '-', isSigned = negative || token[0] == '+';
        const auto magnitude = token.substr(isSigned ? 1 : 0);
        if (magnitude == "inf" || magnitude == "nan") {
            node.kind = NodeKind::real;
            node.real = magnitude == "inf" ? std::numeric_limits<double>::infinity() : std::numeric_limits<double>::quiet_NaN();
            if (negative) node.real = -node.real;
            return;
        }
        if (magnitude.empty() || !(IsDigit(magnitude[0]) || (isSigned && magnitude[0] == '.')))
            bad(magnitude.empty() || magnitude[0] == '.' || magnitude[0] == '_' || isSigned ? Error::invalid_number : Error::invalid_value);
        if (magnitude.size() >= 2 && magnitude[0] == '0' && (magnitude[1] == 'x' || magnitude[1] == 'o' || magnitude[1] == 'b')) {
            if (isSigned) bad(Error::invalid_number);
            integer(node, magnitude.substr(2), magnitude[1] == 'x' ? 16 : magnitude[1] == 'o' ? 8 : 2, false, start);
            return;
        }
        if (magnitude.find_first_of(".eE") != std::string_view::npos) {
            real(node, magnitude, negative, start);
            return;
        }
        if (magnitude.size() > 1 && magnitude[0] == '0') bad(Error::invalid_number);
        integer(node, magnitude, 10, negative, start);
    }
    void integer(Node& node, std::string_view digits, std::uint32_t base, bool negative, std::size_t start) {
        node.kind = NodeKind::integer;
        std::uint64_t value = 0;
        bool afterDigit = false, overflow = false;
        const std::uint64_t maximum = static_cast<std::uint64_t>(INT64_MAX) + (negative ? 1 : 0);
        for (const char c : digits) {
            if (c == '_') {
                if (!afterDigit) stop(Error::invalid_number, start);
                afterDigit = false;
                continue;
            }
            std::uint32_t digit = 99;
            if (IsDigit(c)) digit = static_cast<std::uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') digit = static_cast<std::uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') digit = static_cast<std::uint32_t>(c - 'A' + 10);
            if (digit >= base) stop(Error::invalid_number, start);
            afterDigit = true;
            if (overflow || value > (maximum - digit) / base) overflow = true; // keep checking the syntax
            else value = value * base + digit;
        }
        if (!afterDigit) stop(Error::invalid_number, start);
        if (overflow) stop(Error::integer_range, start);
        node.integer = negative ? static_cast<std::int64_t>(0 - value) : static_cast<std::int64_t>(value);
    }
    void real(Node& node, std::string_view literal, bool negative, std::size_t start) {
        node.kind = NodeKind::real;
        std::string clean;
        std::size_t p = 0;
        std::uint64_t significant = 0;    // digits from the first nonzero one to the last nonzero one
        std::uint64_t pendingZeros = 0;
        std::int64_t magnitude = 0;       // decimal exponent just above the first nonzero digit
        bool nonzero = false;
        // DIGIT *( [ _ ] DIGIT ), appended to clean without the underscores.
        const auto digits = [&](int part) { // 0 whole, 1 fraction, 2 exponent
            bool afterDigit = false;
            const auto first = p;
            for (; p < literal.size() && (IsDigit(literal[p]) || literal[p] == '_'); ++p) {
                const char c = literal[p];
                if (c == '_') {
                    if (!afterDigit) stop(Error::invalid_number, start);
                    afterDigit = false;
                    continue;
                }
                afterDigit = true;
                clean.push_back(c);
                if (part == 2) continue;
                if (c != '0') {
                    significant += pendingZeros + 1;
                    pendingZeros = 0;
                    nonzero = true;
                } else if (nonzero) ++pendingZeros;
                if (part == 0 && nonzero) ++magnitude;
                if (part == 1 && !nonzero) --magnitude;
            }
            if (!afterDigit) stop(Error::invalid_number, start);
            if (part == 0 && literal[first] == '0' && p - first > 1) stop(Error::invalid_number, start);
        };
        digits(0);
        if (p < literal.size() && literal[p] == '.') {
            clean.push_back(literal[p++]);
            digits(1);
        }
        if (p < literal.size() && (literal[p] == 'e' || literal[p] == 'E')) {
            clean.push_back('e');
            ++p;
            const bool down = p < literal.size() && literal[p] == '-';
            if (p < literal.size() && (literal[p] == '-' || literal[p] == '+')) clean.push_back(literal[p++]);
            const auto exponentAt = clean.size();
            digits(2);
            // Clamped: the source is far shorter than 10^12 characters, so the sign survives.
            std::int64_t exponent = 0;
            for (std::size_t i = exponentAt; i < clean.size(); ++i)
                exponent = std::min<std::int64_t>(exponent * 10 + (clean[i] - '0'), 1'000'000'000'000);
            magnitude += down ? -exponent : exponent;
        }
        if (p != literal.size()) stop(Error::invalid_number, start);
        double value = 0;
        if (nonzero) {
            // Beyond these magnitudes the result is certain, and from_chars never sees a huge exponent.
            if (magnitude > 400) stop(Error::number_range, start);
            if (magnitude >= -400) {
                const auto* from = clean.data();
                const auto parsed = arken::number_text::FromChars(from, from + clean.size(), value);
                if (parsed.ec == std::errc::result_out_of_range) {
                    if (magnitude > 0) stop(Error::number_range, start);
                    value = 0;
                } else if (parsed.ec != std::errc{} || parsed.ptr != from + clean.size()) stop(Error::invalid_number, start);
                if (value > std::numeric_limits<double>::max()) stop(Error::number_range, start);
            }
            if (value == 0) ++statistics_.numbersUnderflowed;
            else if (significant > 17) ++statistics_.numbersRounded;
        }
        node.real = negative ? -value : value;
    }

    std::string_view text_;
    bool v11_;
    const Limits& limits_;
    ReadStatistics& statistics_;
    std::uint64_t maximumNodes_;
    std::uint32_t maximumDepth_;
    std::size_t pos_ = 0;
    std::uint64_t used_ = 0;
    std::uint32_t section_ = 0, activeSection_ = 0; // one per header and inline table
    std::deque<Node> nodes_;                        // stable addresses: index_ views the names
    std::map<Slot, Index> index_;                   // ordered, so no choice of names degrades it
};
} // namespace

ReadResult Read(std::span<const std::byte> source, const ReadOptions& options, const Limits& limits) noexcept {
    ReadResult result;
    const auto fail = [&](Error error) {
        result.error = error;
        result.value = Value::Null();
        return std::move(result);
    };
    if (source.size() > limits.maximumSourceBytes || source.size() >= kNone) return fail(Error::source_limit);
    std::string_view text(reinterpret_cast<const char*>(source.data()), source.size());
    if (text.starts_with("\xff\xfe") || text.starts_with("\xfe\xff") || text.starts_with(std::string_view("\0\0\xfe\xff", 4)))
        return fail(Error::unsupported_encoding);
    if (text.starts_with("\xef\xbb\xbf")) {
        text.remove_prefix(3);
        result.statistics.byteOrderMark = true;
    }
    const auto locate = [&](std::size_t at) {
        const auto before = text.substr(0, std::min(at, text.size()));
        const auto lineStart = before.rfind('\n') == std::string_view::npos ? 0 : before.rfind('\n') + 1;
        result.line = static_cast<std::uint64_t>(std::count(before.begin(), before.end(), '\n')) + 1;
        result.column = 1;
        for (const char c : before.substr(lineStart))
            if ((static_cast<unsigned char>(c) & 0xc0) != 0x80) ++result.column;
    };
    if (const auto bad = detail::FindInvalidUtf8(text); bad != std::string_view::npos) {
        locate(bad);
        return fail(Error::invalid_utf8);
    }
    try {
        Parser parser(text, options.version == Version::v1_1, limits, result.statistics);
        result.value = parser.run();
        return result;
    } catch (const Stop& stopped) {
        locate(stopped.at);
        return fail(stopped.error);
    } catch (...) {
        return fail(Error::allocation_failed);
    }
}
} // namespace arken::fmt::toml
