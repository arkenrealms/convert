#include "document.hpp"
#include <algorithm>
#include <array>
#include <map>

namespace arken::fmt::xml::detail {
bool IsWhitespace(std::string_view text) noexcept { return std::ranges::all_of(text, IsSpace); }
bool IsChar(char32_t c) noexcept {
    return c == 0x9 || c == 0xA || c == 0xD || (c >= 0x20 && c <= 0xD7FF) || (c >= 0xE000 && c <= 0xFFFD)
        || (c >= 0x10000 && c <= 0x10FFFF);
}
// XML 1.0 fifth edition, productions [4] and [4a].
bool IsNameStart(char32_t c) noexcept {
    if (c < 0x80) return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == ':';
    return (c >= 0xC0 && c <= 0xD6) || (c >= 0xD8 && c <= 0xF6) || (c >= 0xF8 && c <= 0x2FF) || (c >= 0x370 && c <= 0x37D)
        || (c >= 0x37F && c <= 0x1FFF) || (c >= 0x200C && c <= 0x200D) || (c >= 0x2070 && c <= 0x218F)
        || (c >= 0x2C00 && c <= 0x2FEF) || (c >= 0x3001 && c <= 0xD7FF) || (c >= 0xF900 && c <= 0xFDCF)
        || (c >= 0xFDF0 && c <= 0xFFFD) || (c >= 0x10000 && c <= 0xEFFFF);
}
bool IsNameChar(char32_t c) noexcept {
    return IsNameStart(c) || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == 0xB7 || (c >= 0x300 && c <= 0x36F)
        || (c >= 0x203F && c <= 0x2040);
}
bool NextScalar(std::string_view text, std::size_t& at, char32_t& out) noexcept {
    const auto byte = [&](std::size_t i) { return static_cast<unsigned char>(text[i]); };
    if (at >= text.size()) return false;
    const unsigned lead = byte(at);
    if (lead < 0x80) {
        out = lead;
        ++at;
        return true;
    }
    const std::size_t length = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : 2;
    if (lead < 0xC2 || lead > 0xF4 || text.size() - at < length) return false;
    char32_t value = lead & (0x7Fu >> length);
    for (std::size_t i = 1; i < length; ++i) {
        const unsigned next = byte(at + i);
        if ((next & 0xC0) != 0x80) return false;
        value = (value << 6) | (next & 0x3F);
    }
    if ((length == 3 && value < 0x800) || (length == 4 && value < 0x10000) || value > 0x10FFFF
        || (value >= 0xD800 && value <= 0xDFFF))
        return false;
    at += length;
    out = value;
    return true;
}
void PutScalar(std::string& out, char32_t c) {
    const auto put = [&](char32_t b) { out.push_back(static_cast<char>(static_cast<unsigned char>(b))); };
    if (c < 0x80) put(c);
    else if (c < 0x800) {
        put(0xC0 | (c >> 6));
        put(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
        put(0xE0 | (c >> 12));
        put(0x80 | ((c >> 6) & 0x3F));
        put(0x80 | (c & 0x3F));
    } else {
        put(0xF0 | (c >> 18));
        put(0x80 | ((c >> 12) & 0x3F));
        put(0x80 | ((c >> 6) & 0x3F));
        put(0x80 | (c & 0x3F));
    }
}
bool IsName(std::string_view name) noexcept {
    std::size_t at = 0;
    char32_t c = 0;
    if (!NextScalar(name, at, c) || !IsNameStart(c)) return false;
    while (at < name.size())
        if (!NextScalar(name, at, c) || !IsNameChar(c)) return false;
    return true;
}

namespace {
std::string Lower(std::string_view text) {
    std::string out(text);
    for (auto& c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return out;
}

class Parser {
public:
    Parser(std::string_view source, const Limits& limits, Statistics& statistics)
        : s_(source), limits_(limits), statistics_(statistics) {}

    [[noreturn]] void fail(Error error) const {
        std::uint64_t line = 1;
        const auto end = std::min(at_, s_.size());
        for (std::size_t i = 0; i < end; ++i)
            if (s_[i] == '\n' || (s_[i] == '\r' && (i + 1 >= s_.size() || s_[i + 1] != '\n'))) ++line;
        throw Fail{error, line};
    }
    // Scans once so that everything after it may copy bytes without looking at them again.
    void validateCharacters() {
        while (at_ < s_.size()) {
            const auto b = static_cast<unsigned char>(s_[at_]);
            if (b >= 0x20 && b < 0x80) {
                ++at_;
                continue;
            }
            char32_t c = 0;
            const auto start = at_;
            if (!NextScalar(s_, at_, c)) fail(Error::invalid_encoding);
            if (!IsChar(c)) {
                at_ = start;
                fail(Error::invalid_character);
            }
        }
        at_ = 0;
    }
    // The XML declaration, when present. Leaves the encoding name in `encoding`.
    void declaration(std::string& encoding, std::string& standalone) {
        if (!starts("<?xml") || (at_ + 5 < s_.size() && !IsSpace(s_[at_ + 5]))) return;
        at_ += 5;
        const auto value = [&](std::string_view name) -> std::optional<std::string_view> {
            const auto before = at_;
            const bool spaced = skipSpace();
            if (!starts(name)) {
                at_ = before;
                return std::nullopt;
            }
            if (!spaced) fail(Error::malformed);
            at_ += name.size();
            equals();
            const char quote = peek();
            if (quote != '"' && quote != '\'') fail(Error::malformed);
            const auto end = s_.find(quote, ++at_);
            if (end == std::string_view::npos) truncated();
            const auto found = s_.substr(at_, end - at_);
            at_ = end + 1;
            return found;
        };
        const auto version = value("version");
        if (!version) fail(at_ >= s_.size() ? Error::truncated : Error::malformed);
        if (version->size() < 3 || version->size() > 8 || !version->starts_with("1.")
            || !std::ranges::all_of(version->substr(2), [](char c) { return c >= '0' && c <= '9'; }))
            fail(Error::unsupported_version);
        statistics_.version = std::string(*version);
        if (const auto name = value("encoding")) {
            const bool ok = !name->empty() && name->size() <= 64 && ((name->front() | 0x20) >= 'a' && (name->front() | 0x20) <= 'z')
                && std::ranges::all_of(*name, [](char c) {
                    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
                });
            if (!ok) fail(Error::malformed);
            encoding = std::string(*name);
        }
        if (const auto flag = value("standalone")) {
            if (*flag != "yes" && *flag != "no") fail(Error::malformed);
            standalone = std::string(*flag);
        }
        skipSpace();
        expect("?>");
    }

    Document run(std::uint64_t& used) {
        used_ = used;
        document_.pool.reserve(s_.size());
        statistics_.version = "1.0";
        std::string encoding;
        declaration(encoding, document_.standalone);
        bool rooted = false;
        while (at_ < s_.size()) {
            if (!open_.empty()) {
                if (s_[at_] != '<') text();
                else if (starts("</")) endTag();
                else if (starts("<!--")) comment();
                else if (starts("<![CDATA[")) cdata();
                else if (starts("<?")) instruction();
                else if (starts("<!")) unknownDeclaration({"<!--", "<![CDATA["});
                else startTag();
                continue;
            }
            if (skipSpace()) continue;
            if (s_[at_] != '<') fail(rooted || !document_.events.empty() || at_ > 0 ? Error::malformed : Error::not_xml);
            if (starts("<!--")) comment();
            else if (starts("<?")) instruction();
            else if (starts("<!DOCTYPE") && !rooted && !statistics_.doctype) doctype();
            else if (starts("<!")) unknownDeclaration({"<!--", "<!DOCTYPE"});
            else if (rooted) fail(Error::malformed);
            else {
                startTag();
                rooted = true;
            }
        }
        if (!open_.empty() || !rooted) truncated();
        used = used_;
        return std::move(document_);
    }

private:
    [[noreturn]] void truncated() {
        at_ = s_.size();
        fail(Error::truncated);
    }
    [[nodiscard]] bool starts(std::string_view what) const { return s_.substr(at_).starts_with(what); }
    // "<!" that is none of the allowed constructs: cut short, or simply wrong.
    [[noreturn]] void unknownDeclaration(std::initializer_list<std::string_view> allowed) {
        for (const auto item : allowed)
            if (item.starts_with(s_.substr(at_))) truncated();
        fail(Error::malformed);
    }
    [[nodiscard]] char peek() {
        if (at_ >= s_.size()) truncated();
        return s_[at_];
    }
    void expect(std::string_view what) {
        if (starts(what)) {
            at_ += what.size();
            return;
        }
        if (what.starts_with(s_.substr(at_))) truncated();
        fail(Error::malformed);
    }
    bool skipSpace() {
        const auto before = at_;
        while (at_ < s_.size() && IsSpace(s_[at_])) ++at_;
        return at_ != before;
    }
    void equals() {
        skipSpace();
        if (peek() != '=') fail(Error::malformed);
        ++at_;
        skipSpace();
    }
    void charge(std::uint64_t bytes, bool item = true) {
        if (item && ++items_ > limits_.maximumItems) fail(Error::item_limit);
        used_ += bytes;
        if (used_ > limits_.maximumModelBytes) fail(Error::model_limit);
    }
    Event& push(EventKind kind) {
        charge(eventCost, kind != EventKind::end); // an element is one item, not two
        document_.events.push_back({});
        document_.events.back().kind = kind;
        return document_.events.back();
    }
    [[nodiscard]] std::string_view name() {
        const auto start = at_;
        char32_t c = 0;
        if (at_ >= s_.size()) truncated();
        while (at_ < s_.size()) {
            auto next = at_;
            if (!NextScalar(s_, next, c)) fail(Error::invalid_encoding);
            if (!(at_ == start ? IsNameStart(c) : IsNameChar(c))) break;
            at_ = next;
            if (at_ - start > limits_.maximumNameBytes) fail(Error::name_limit);
        }
        if (at_ == start) fail(Error::invalid_name);
        return s_.substr(start, at_ - start);
    }
    Slice store(std::string_view text) {
        const Slice slice{static_cast<std::uint32_t>(document_.pool.size()), static_cast<std::uint32_t>(text.size())};
        document_.pool.append(text);
        return slice;
    }
    // Copies with line-end normalization (XML 1.0 section 2.11).
    void append(std::string_view text) {
        for (;;) {
            const auto cr = text.find('\r');
            document_.pool.append(text.substr(0, cr));
            if (cr == std::string_view::npos) return;
            document_.pool.push_back('\n');
            text.remove_prefix(cr + 1);
            if (text.starts_with('\n')) text.remove_prefix(1);
        }
    }
    Slice storeNormalized(std::string_view text) {
        const auto start = document_.pool.size();
        append(text);
        return since(start);
    }
    [[nodiscard]] Slice since(std::size_t start) const {
        return {static_cast<std::uint32_t>(start), static_cast<std::uint32_t>(document_.pool.size() - start)};
    }
    void reference() {
        const auto start = at_;
        ++at_; // '&'
        if (peek() == '#') {
            ++at_;
            const bool hex = peek() == 'x';
            if (hex) ++at_;
            const auto digits = at_;
            char32_t value = 0;
            for (;; ++at_) {
                const char c = peek();
                unsigned digit = 0;
                if (c >= '0' && c <= '9') digit = static_cast<unsigned>(c - '0');
                else if (hex && c >= 'a' && c <= 'f') digit = static_cast<unsigned>(c - 'a' + 10);
                else if (hex && c >= 'A' && c <= 'F') digit = static_cast<unsigned>(c - 'A' + 10);
                else break;
                if (value <= 0x10FFFF) value = value * (hex ? 16 : 10) + digit; // saturates far above any scalar
            }
            if (at_ == digits || s_[at_] != ';') fail(Error::malformed);
            if (!IsChar(value)) {
                at_ = start;
                fail(Error::invalid_character);
            }
            ++at_;
            PutScalar(document_.pool, value);
            return;
        }
        char32_t first = 0;
        auto next = at_;
        if (!NextScalar(s_, next, first) || !IsNameStart(first)) fail(Error::malformed);
        const auto entity = name();
        if (peek() != ';') fail(Error::malformed);
        ++at_;
        static constexpr std::array<std::pair<std::string_view, char>, 5> predefined{
            {{"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}}};
        for (const auto& [known, character] : predefined)
            if (known == entity) {
                document_.pool.push_back(character);
                return;
            }
        at_ = start;
        fail(Error::undefined_entity);
    }
    void text() {
        push(EventKind::text);
        const auto start = document_.pool.size();
        std::uint8_t flags = 0;
        while (at_ < s_.size() && s_[at_] != '<') {
            if (s_[at_] == '&') {
                reference();
                flags = explicitText;
                continue;
            }
            const auto end = std::min(s_.find_first_of("<&", at_), s_.size());
            const auto run = s_.substr(at_, end - at_);
            if (const auto bad = run.find("]]>"); bad != std::string_view::npos) {
                at_ += bad;
                fail(Error::malformed);
            }
            append(run);
            at_ = end;
        }
        document_.events.back().content = since(start);
        document_.events.back().flags = flags;
    }
    void startTag() {
        ++at_;
        if (open_.size() >= limits_.maximumDepth) fail(Error::depth_limit);
        const auto index = document_.events.size();
        push(EventKind::start);
        ++statistics_.elements;
        const auto tag = store(name());
        const auto first = document_.attributes.size();
        std::size_t count = 0;
        bool empty = false;
        for (;;) {
            const bool spaced = skipSpace();
            const char c = peek();
            if (c == '>') {
                ++at_;
                break;
            }
            if (c == '/') {
                expect("/>");
                empty = true;
                break;
            }
            if (!spaced) fail(Error::malformed);
            if (++count > std::min<std::uint32_t>(limits_.maximumAttributes, 0xFFFF)) fail(Error::attribute_limit);
            attribute();
        }
        checkDuplicates(first);
        auto& event = document_.events[index];
        event.name = tag;
        event.firstAttribute = static_cast<std::uint32_t>(first);
        event.attributeCount = static_cast<std::uint16_t>(count);
        if (empty) {
            push(EventKind::end).name = tag;
            return;
        }
        open_.push_back(tag);
    }
    void attribute() {
        charge(attributeCost);
        ++statistics_.attributes;
        Attribute item;
        item.name = store(name());
        equals();
        const char quote = peek();
        if (quote != '"' && quote != '\'') fail(Error::malformed);
        ++at_;
        const auto start = document_.pool.size();
        for (;;) {
            const char c = peek();
            if (c == quote) break;
            if (c == '<') fail(Error::malformed);
            if (c == '&') {
                reference();
                continue;
            }
            if (IsSpace(c)) { // attribute-value normalization of a CDATA attribute (section 3.3.3)
                document_.pool.push_back(' ');
                at_ += starts("\r\n") ? 2 : 1;
                continue;
            }
            const auto begin = at_;
            while (at_ < s_.size() && s_[at_] != quote && s_[at_] != '<' && s_[at_] != '&' && !IsSpace(s_[at_])) ++at_;
            document_.pool.append(s_.substr(begin, at_ - begin));
        }
        ++at_;
        item.value = since(start);
        document_.attributes.push_back(item);
    }
    void checkDuplicates(std::size_t first) {
        const auto count = document_.attributes.size() - first;
        if (count < 2) return;
        names_.clear();
        for (std::size_t i = first; i < document_.attributes.size(); ++i) names_.push_back(document_.view(document_.attributes[i].name));
        std::ranges::sort(names_);
        if (std::ranges::adjacent_find(names_) != names_.end()) fail(Error::duplicate_attribute);
    }
    void endTag() {
        const auto start = at_;
        at_ += 2;
        const auto tag = name();
        skipSpace();
        if (peek() != '>') fail(Error::malformed);
        if (document_.view(open_.back()) != tag) {
            at_ = start;
            fail(Error::mismatched_tag);
        }
        ++at_;
        push(EventKind::end).name = open_.back();
        open_.pop_back();
    }
    void comment() {
        at_ += 4;
        const auto end = s_.find("--", at_);
        if (end == std::string_view::npos || end + 2 >= s_.size()) truncated();
        const auto body = s_.substr(at_, end - at_);
        if (s_[end + 2] != '>') {
            at_ = end;
            fail(Error::malformed);
        }
        push(EventKind::comment).content = storeNormalized(body);
        ++statistics_.comments;
        at_ = end + 3;
    }
    void cdata() {
        at_ += 9;
        const auto end = s_.find("]]>", at_);
        if (end == std::string_view::npos) truncated();
        ++statistics_.cdataSections;
        if (end != at_) push(EventKind::cdata).content = storeNormalized(s_.substr(at_, end - at_));
        at_ = end + 3;
    }
    void instruction() {
        const auto start = at_;
        at_ += 2;
        const auto target = name();
        if (Lower(target) == "xml") { // a second or a displaced XML declaration
            at_ = start;
            fail(Error::malformed);
        }
        const bool spaced = skipSpace();
        const auto end = s_.find("?>", at_);
        if (end == std::string_view::npos) truncated();
        if (!spaced && end != at_) fail(Error::malformed);
        const auto name = store(target);
        const auto data = storeNormalized(s_.substr(at_, end - at_));
        auto& event = push(EventKind::instruction);
        event.name = name;
        event.content = data;
        ++statistics_.instructions;
        at_ = end + 2;
    }
    void literal(bool isPublic) {
        const char quote = peek();
        if (quote != '"' && quote != '\'') fail(Error::malformed);
        const auto end = s_.find(quote, at_ + 1);
        if (end == std::string_view::npos) truncated();
        const auto body = s_.substr(at_ + 1, end - at_ - 1);
        if (isPublic && !std::ranges::all_of(body, [](char c) {
                return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '\r'
                    || c == '\n' || std::string_view("-'()+,./:=?;!*#@$_%").find(c) != std::string_view::npos;
            }))
            fail(Error::malformed);
        document_.pool.push_back(' ');
        document_.pool.push_back(quote);
        append(body);
        document_.pool.push_back(quote);
        at_ = end + 1;
    }
    void doctype() {
        at_ += 9;
        if (!skipSpace()) fail(at_ >= s_.size() ? Error::truncated : Error::malformed);
        const auto root = store(name());
        const auto start = document_.pool.size();
        const bool spaced = skipSpace();
        if (starts("SYSTEM") || starts("PUBLIC")) {
            if (!spaced) fail(Error::malformed);
            const bool isPublic = starts("PUBLIC");
            document_.pool.push_back(' ');
            document_.pool.append(s_.substr(at_, 6));
            at_ += 6;
            if (!skipSpace()) fail(at_ >= s_.size() ? Error::truncated : Error::malformed);
            if (isPublic) {
                literal(true);
                if (!skipSpace()) fail(at_ >= s_.size() ? Error::truncated : Error::malformed);
            }
            literal(false);
            skipSpace();
        }
        const char next = peek();
        if (next == '[') fail(Error::dtd_internal_subset);
        if (next != '>') fail(Error::malformed);
        ++at_;
        const auto external = since(start);
        auto& event = push(EventKind::doctype);
        event.name = root;
        event.content = external;
        statistics_.doctype = true;
    }

    std::string_view s_;
    std::size_t at_ = 0;
    const Limits& limits_;
    Statistics& statistics_;
    Document document_;
    std::vector<Slice> open_;
    std::vector<std::string_view> names_;
    std::uint64_t items_ = 0, used_ = 0;
};

enum class Encoding { utf8, utf16le, utf16be, ascii, latin1, windows1252 };

std::string FromUtf16(std::string_view raw, bool little) {
    if (raw.size() % 2) throw Fail{Error::truncated};
    std::string out;
    out.reserve(raw.size() / 2 * 3);
    std::uint64_t line = 1;
    const auto unit = [&](std::size_t i) {
        const auto a = static_cast<unsigned char>(raw[i]), b = static_cast<unsigned char>(raw[i + 1]);
        return static_cast<char32_t>(little ? a | (b << 8) : (a << 8) | b);
    };
    for (std::size_t i = 0; i < raw.size(); i += 2) {
        char32_t c = unit(i);
        if (c == '\n') ++line;
        if (c >= 0xD800 && c <= 0xDFFF) {
            if (c >= 0xDC00) throw Fail{Error::invalid_encoding, line};
            if (i + 2 >= raw.size()) throw Fail{Error::truncated, line};
            const char32_t low = unit(i + 2);
            if (low < 0xDC00 || low > 0xDFFF) throw Fail{Error::invalid_encoding, line};
            c = 0x10000 + ((c - 0xD800) << 10) + (low - 0xDC00);
            i += 2;
        }
        PutScalar(out, c);
    }
    return out;
}
std::string FromSingleByte(std::string_view raw, Encoding encoding) {
    static constexpr std::array<char16_t, 32> high{0x20AC, 0, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030,
        0x0160, 0x2039, 0x0152, 0, 0x017D, 0, 0, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122,
        0x0161, 0x203A, 0x0153, 0, 0x017E, 0x0178};
    std::string out;
    out.reserve(raw.size());
    std::uint64_t line = 1;
    for (const char byte : raw) {
        char32_t c = static_cast<unsigned char>(byte);
        if (c == '\n') ++line;
        if (c >= 0x80 && encoding == Encoding::ascii) throw Fail{Error::invalid_encoding, line};
        if (c >= 0x80 && c < 0xA0 && encoding == Encoding::windows1252) {
            c = high[c - 0x80];
            if (!c) throw Fail{Error::invalid_encoding, line};
        }
        PutScalar(out, c);
    }
    return out;
}
} // namespace

Document Parse(Bytes source, const Limits& given, bool preserveWhitespace, Statistics& statistics, std::uint64_t& used) {
    Limits limits = given;
    limits.maximumDepth = std::min(limits.maximumDepth, models::maximumValueDepth);
    if (source.size() > std::min<std::uint64_t>(limits.maximumSourceBytes, 512ull * 1024 * 1024)) throw Fail{Error::source_limit};
    std::string_view raw(reinterpret_cast<const char*>(source.data()), source.size());
    const auto begins = [&](std::string_view what) { return raw.starts_with(what); };
    using namespace std::string_view_literals;
    // UTF-32 (its little-endian mark starts like UTF-16's) and EBCDIC.
    if (begins("\xFF\xFE\0\0"sv) || begins("\0\0\xFE\xFF"sv) || begins("<\0\0\0"sv) || begins("\0\0\0<"sv) || begins("\x4C\x6F\xA7\x94"sv))
        throw Fail{Error::unsupported_encoding};
    Encoding encoding = Encoding::utf8;
    bool marked = true;
    if (begins("\xEF\xBB\xBF"sv)) raw.remove_prefix(3);
    else if (begins("\xFF\xFE"sv) || begins("\xFE\xFF"sv)) {
        encoding = begins("\xFF\xFE"sv) ? Encoding::utf16le : Encoding::utf16be;
        raw.remove_prefix(2);
    } else {
        marked = false;
        if (begins("<\0"sv)) encoding = Encoding::utf16le;
        else if (begins("\0<"sv)) encoding = Encoding::utf16be;
    }
    const bool wide = encoding != Encoding::utf8;
    std::string converted, declared, standalone;
    // The pool never outgrows the decoded text; a conversion holds a second copy.
    const auto reserve = [&](std::uint64_t bytes) {
        used += bytes;
        if (used > limits.maximumModelBytes) throw Fail{Error::model_limit};
    };
    if (wide) {
        reserve(raw.size() / 2 * 3);
        converted = FromUtf16(raw, encoding == Encoding::utf16le);
        raw = converted;
    }
    {
        Statistics ignored;
        Parser(raw, limits, ignored).declaration(declared, standalone);
    }
    declared = Lower(declared);
    if (!declared.empty()) {
        const bool declaresWide = declared.starts_with("utf-16") || declared.starts_with("utf16");
        if (wide) {
            const bool same = declared == "utf-16" || declared == "utf16"
                || declared == (encoding == Encoding::utf16le ? "utf-16le" : "utf-16be");
            if (!same) throw Fail{Error::encoding_mismatch, 1};
        } else if (declaresWide) {
            throw Fail{Error::encoding_mismatch, 1};
        } else if (declared == "us-ascii" || declared == "ascii") {
            encoding = Encoding::ascii;
        } else if (declared == "iso-8859-1" || declared == "iso8859-1" || declared == "iso_8859-1" || declared == "latin1" || declared == "latin-1") {
            encoding = Encoding::latin1;
        } else if (declared == "windows-1252" || declared == "cp1252" || declared == "cp-1252") {
            encoding = Encoding::windows1252;
        } else if (declared != "utf-8" && declared != "utf8") {
            throw Fail{Error::unsupported_encoding, 1};
        }
        if (marked && !wide && encoding != Encoding::utf8) throw Fail{Error::encoding_mismatch, 1};
        if (!wide && encoding != Encoding::utf8) {
            reserve(std::uint64_t(raw.size()) * 6); // up to 3 bytes each, doubled while growing
            converted = FromSingleByte(raw, encoding);
            raw = converted;
        }
    }
    static constexpr std::array<std::string_view, 6> names{"UTF-8", "UTF-16LE", "UTF-16BE", "US-ASCII", "ISO-8859-1", "windows-1252"};
    statistics.encoding = std::string(names[static_cast<std::size_t>(encoding)]);
    reserve(raw.size());
    Parser parser(raw, limits, statistics);
    parser.validateCharacters();
    auto document = parser.run(used);
    Classify(document, preserveWhitespace);
    CountUndeclaredPrefixes(document, statistics);
    return document;
}

void Classify(Document& document, bool preserveWhitespace) {
    struct Open {
        std::size_t start;
        bool anyText = false, significant = false, markup = false, elements = false, preserve = false;
    };
    std::vector<Open> open;
    for (std::size_t i = 0; i < document.events.size(); ++i) {
        const auto& event = document.events[i];
        if (event.kind == EventKind::start) {
            bool preserve = false;
            if (!open.empty()) {
                open.back().markup = open.back().elements = true;
                preserve = open.back().preserve;
            }
            for (std::size_t a = 0; a < event.attributeCount; ++a) {
                const auto& attribute = document.attributes[event.firstAttribute + a];
                if (document.view(attribute.name) != "xml:space") continue;
                const auto value = document.view(attribute.value);
                if (value == "preserve") preserve = true;
                else if (value == "default") preserve = false;
            }
            Open next{};
            next.start = i;
            next.preserve = preserve;
            open.push_back(next);
            continue;
        }
        if (open.empty()) continue;
        auto& top = open.back();
        switch (event.kind) {
            case EventKind::text:
            case EventKind::cdata:
                top.anyText = true;
                if (event.kind == EventKind::cdata || (event.flags & explicitText) || !IsWhitespace(document.view(event.content)))
                    top.significant = true;
                break;
            case EventKind::comment:
            case EventKind::instruction: top.markup = true; break;
            case EventKind::end: {
                auto& flags = document.events[top.start].flags;
                flags = 0;
                const bool keep = top.anyText && (top.significant || !top.markup || top.preserve || preserveWhitespace);
                if (keep) flags |= keepText;
                if (top.markup && !keep && !top.preserve) flags |= indentable;
                if (top.elements) flags |= hasElements;
                open.pop_back();
                break;
            }
            case EventKind::start:
            case EventKind::doctype: break;
        }
    }
}

void CountUndeclaredPrefixes(const Document& document, Statistics& statistics) {
    std::map<std::string_view, std::uint32_t> scope{{"xml", 1}, {"xmlns", 1}};
    std::vector<std::pair<std::string_view, std::size_t>> declared; // prefix, depth
    std::size_t depth = 0;
    const auto check = [&](std::string_view name) {
        const auto colon = name.find(':');
        if (colon == std::string_view::npos) return;
        const auto found = scope.find(name.substr(0, colon));
        if (found == scope.end() || found->second == 0) ++statistics.undeclaredPrefixes;
    };
    for (const auto& event : document.events) {
        if (event.kind == EventKind::end) {
            while (!declared.empty() && declared.back().second == depth) {
                --scope[declared.back().first];
                declared.pop_back();
            }
            --depth;
        }
        if (event.kind != EventKind::start) continue;
        ++depth;
        const auto attributes = std::span(document.attributes).subspan(event.firstAttribute, event.attributeCount);
        for (const auto& attribute : attributes) {
            const auto name = document.view(attribute.name);
            if (!name.starts_with("xmlns:")) continue;
            ++scope[name.substr(6)];
            declared.emplace_back(name.substr(6), depth);
        }
        check(document.view(event.name));
        for (const auto& attribute : attributes) check(document.view(attribute.name));
    }
}
} // namespace arken::fmt::xml::detail
