#include "scalar.hpp"
#include <yaml.h>
#include <algorithm>
#include <cstring>
#include <deque>

namespace arken::fmt::yaml {
namespace {
using namespace detail;
using arken::file_conversion::v1::models::Member;
using Kind = arken::file_conversion::v1::models::ValueKind;
using Index = std::uint32_t;

struct Failed { // internal only; Decode converts it to a typed result
    Error error;
    std::uint64_t line;
    std::string_view detail{};
};
[[noreturn]] void Fail(Error error, std::uint64_t line = 0, std::string_view detail = {}) { throw Failed{error, line, detail}; }

// ---- Source bytes -> UTF-8 without a byte order mark -------------------------------------

void AppendUtf8(std::string& out, char32_t c) {
    const auto put = [&](char32_t v) { out += static_cast<char>(static_cast<unsigned char>(v)); };
    if (c < 0x80) put(c);
    else if (c < 0x800) { put(0xc0 | (c >> 6)); put(0x80 | (c & 63)); }
    else if (c < 0x10000) { put(0xe0 | (c >> 12)); put(0x80 | ((c >> 6) & 63)); put(0x80 | (c & 63)); }
    else { put(0xf0 | (c >> 18)); put(0x80 | ((c >> 12) & 63)); put(0x80 | ((c >> 6) & 63)); put(0x80 | (c & 63)); }
}
std::string TranscodeWide(std::string_view s, std::size_t width, bool big) {
    if (s.size() % width) Fail(Error::invalid_encoding);
    const auto unit = [&](std::size_t at) {
        char32_t value = 0;
        for (std::size_t i = 0; i < width; ++i)
            value = (value << 8) | static_cast<unsigned char>(s[big ? at + i : at + width - 1 - i]);
        return value;
    };
    std::string out;
    out.reserve(s.size() / width + s.size() / 2);
    for (std::size_t at = 0; at < s.size(); at += width) {
        char32_t c = unit(at);
        if (width == 2 && c >= 0xd800 && c <= 0xdbff && at + 4 <= s.size()) {
            const auto low = unit(at + 2);
            if (low < 0xdc00 || low > 0xdfff) Fail(Error::invalid_encoding);
            c = 0x10000 + ((c - 0xd800) << 10) + (low - 0xdc00);
            at += 2;
        }
        if (c > 0x10ffff || (c >= 0xd800 && c <= 0xdfff)) Fail(Error::invalid_encoding);
        if (at == 0 && c == 0xfeff) continue;
        AppendUtf8(out, c);
    }
    return out;
}
// The encoding detection table of YAML 1.2 (byte order mark, or the zero bytes around an ASCII first character).
std::string ToUtf8(std::string_view s) {
    const auto at = [&](std::size_t i) { return i < s.size() ? static_cast<int>(static_cast<unsigned char>(s[i])) : -1; };
    if (at(0) == 0 && at(1) == 0 && ((at(2) == 0xfe && at(3) == 0xff) || (at(2) == 0 && at(3) > 0))) return TranscodeWide(s, 4, true);
    if (at(2) == 0 && at(3) == 0 && ((at(0) == 0xff && at(1) == 0xfe) || (at(0) > 0 && at(1) == 0))) return TranscodeWide(s, 4, false);
    if ((at(0) == 0xfe && at(1) == 0xff) || (at(0) == 0 && at(1) > 0)) return TranscodeWide(s, 2, true);
    if ((at(0) == 0xff && at(1) == 0xfe) || (at(0) > 0 && at(1) == 0)) return TranscodeWide(s, 2, false);
    if (at(0) == 0xef && at(1) == 0xbb && at(2) == 0xbf) s.remove_prefix(3);
    std::uint64_t line = 1;
    for (std::size_t i = 0; i < s.size();) {
        char32_t c = 0;
        const auto length = DecodeUtf8(s, i, c);
        if (length == 0) Fail(Error::invalid_encoding, line);
        if (c == '\n') ++line;
        i += length;
    }
    return std::string(s);
}
// libyaml compares every %TAG directive with all earlier ones and copies its prefix into every tag
// that uses it: bound a directive block and each directive line first. Other lines starting with
// '%' are ignored directives or text. The scanner skips a byte order mark at the start of a line.
constexpr std::size_t maximumDirectiveBytes = 4096;
void BoundDirectives(std::string_view s, std::uint32_t maximum) {
    std::uint32_t run = 0;
    std::uint64_t line = 1;
    for (std::size_t at = 0; at < s.size(); ++line) {
        while (s.substr(at, 3) == "\xef\xbb\xbf") at += 3;
        const auto end = s.find_first_of("\r\n", at);
        const auto text = s.substr(at, end == std::string_view::npos ? end : end - at);
        if (text.starts_with("%TAG") || text.starts_with("%YAML")) {
            if (++run > maximum || text.size() > maximumDirectiveBytes) Fail(Error::directive_limit, line);
        } else if (text.starts_with("---")) run = 0;
        if (end == std::string_view::npos) break;
        at = end + (s.substr(end, 2) == "\r\n" ? 2 : 1);
    }
}

// ---- Node graph of one document ------------------------------------------------------------

enum class Shape : std::uint8_t { scalar, sequence, mapping };
struct Node {
    Shape shape = Shape::scalar;
    bool open = false;     // collection still being read: an alias to it is a cycle
    bool mergeKey = false; // plain "<<" or !!merge
    std::uint64_t line = 0;
    Scalar scalar;
    std::string text; // source text; decoded bytes for !!binary; RFC 3339 for timestamps
    std::vector<Index> children; // sequence items, or alternating keys and values
};
struct Document {
    std::vector<Node> nodes;
    std::map<std::string, Index, std::less<>> anchors;
    Index root = 0;
    bool hasRoot = false;
    DecodeCounts counts;
};

struct Event {
    yaml_event_t raw{};
    bool filled = false;
    ~Event() { clear(); }
    Event() = default;
    Event(const Event&) = delete;
    Event& operator=(const Event&) = delete;
    void clear() { if (filled) yaml_event_delete(&raw); filled = false; }
};
struct Parser {
    yaml_parser_t raw{};
    std::string_view source;
    explicit Parser(std::string_view text) : source(text) {
        if (!yaml_parser_initialize(&raw)) Fail(Error::allocation_failed);
        yaml_parser_set_input_string(&raw, reinterpret_cast<const unsigned char*>(text.data()), text.size());
        yaml_parser_set_encoding(&raw, YAML_UTF8_ENCODING);
    }
    ~Parser() { yaml_parser_delete(&raw); }
    Parser(const Parser&) = delete;
    Parser& operator=(const Parser&) = delete;
    void next(Event& event) {
        event.clear();
        if (!yaml_parser_parse(&raw, &event.raw)) {
            if (raw.error == YAML_MEMORY_ERROR) Fail(Error::allocation_failed);
            if (raw.error == YAML_READER_ERROR) { // only the byte offset is set
                std::uint64_t line = 1;
                const auto before = source.substr(0, std::min(raw.problem_offset, source.size()));
                for (std::size_t i = 0; i < before.size(); ++i)
                    if (before[i] == '\n' || (before[i] == '\r' && source.substr(i + 1, 1) != "\n")) ++line;
                Fail(Error::syntax_error, line, raw.problem ? std::string_view(raw.problem) : std::string_view());
            }
            Fail(Error::syntax_error, raw.problem_mark.line + 1, raw.problem ? std::string_view(raw.problem) : std::string_view());
        }
        event.filled = true;
    }
};

// Follows the parser's character marks through the source to count the comments between
// tokens and to look at the exact spelling of a node.
class Cursor {
public:
    explicit Cursor(std::string_view text) : text_(text) {}
    std::uint64_t comments = 0;
    std::string_view take(std::size_t character) { // consumes up to the character index
        const auto start = byte_;
        while (character_ < character && byte_ < text_.size()) step();
        return text_.substr(start, byte_ - start);
    }
    void gap(std::size_t character) { // consumes and counts comments
        while (character_ < character && byte_ < text_.size()) {
            if (text_[byte_] == '#' && (byte_ == 0 || Blank(text_[byte_ - 1]))) {
                ++comments;
                while (character_ < character && byte_ < text_.size() && text_[byte_] != '\n' && text_[byte_] != '\r') step();
            } else step();
        }
    }
    static bool Blank(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
private:
    void step() {
        ++byte_;
        while (byte_ < text_.size() && (static_cast<unsigned char>(text_[byte_]) & 0xc0) == 0x80) ++byte_;
        ++character_;
    }
    std::string_view text_;
    std::size_t byte_ = 0, character_ = 0;
};

constexpr std::string_view coreTagPrefix = "tag:yaml.org,2002:";

class Reader {
public:
    Reader(std::string_view text, const DecodeOptions& options, const Limits& limits)
        : options_(options), limits_(limits), parser_(text), cursor_(text) {}

    Value run(DecodeCounts& counts);

private:
    void readDocument(Document&);
    void readScalar(Document&, const yaml_event_t&, std::string_view source);
    void resolveTagged(Node&, std::string_view tag, bool plain);
    void collectionTag(const char* tag, Node&, DecodeCounts&);
    Index addNode(Document&, Node&&, const yaml_char_t* anchor);
    void attach(Document&, Index);
    void step(Event& event) {
        parser_.next(event);
        cursor_.gap(event.raw.start_mark.index);
        if (event.raw.type != YAML_SCALAR_EVENT) cursor_.gap(event.raw.end_mark.index);
    }

    const DecodeOptions& options_;
    const Limits& limits_;
    Parser parser_;
    Cursor cursor_;
    std::vector<Index> stack_;
    std::uint64_t nodes_ = 0; // whole stream
};

// Expands the node graph into the value tree: aliases copy, merge keys flatten.
class Expander {
public:
    Expander(const DecodeOptions& options, const Limits& limits) : options_(options), limits_(limits) {}
    Value document(const Document& document, std::uint32_t depth) {
        document_ = &document;
        stringified_.clear();
        keyNames_.clear();
        if (!document.hasRoot) { charge(1, sizeof(Value), 0); return Value::Null(); }
        charge(1, sizeof(Value), 0);
        return expand(document.root, depth);
    }
    void charge(std::uint64_t items, std::uint64_t bytes, std::uint64_t line) {
        if (items > limits_.maximumItems - items_) Fail(Error::item_limit, line);
        if (bytes > limits_.maximumModelBytes - bytes_) Fail(Error::model_limit, line);
        items_ += items;
        bytes_ += bytes;
    }
private:
    struct Entry {
        std::string_view name;
        Index value;
        std::uint64_t priority; // 0 for the mapping's own keys, then merged sources, strongest first
    };
    Value expand(Index, std::uint32_t depth);
    std::string_view keyName(Index);
    std::vector<Entry> flatten(const Node&, std::uint32_t depth);

    const DecodeOptions& options_;
    const Limits& limits_;
    const Document* document_ = nullptr;
    std::map<Index, std::string_view> keyNames_; // names that are not the key's own text
    std::deque<std::string> stringified_;
    std::uint64_t items_ = 0, bytes_ = 0, mergeWork_ = 0;
};

std::string_view Text(const yaml_char_t* text) { return text ? std::string_view(reinterpret_cast<const char*>(text)) : std::string_view(); }

void Reader::attach(Document& document, Index child) {
    if (stack_.empty()) { document.root = child; document.hasRoot = true; return; }
    auto& parent = document.nodes[stack_.back()];
    if (parent.shape == Shape::mapping && parent.children.size() % 2 == 0) {
        const auto& key = document.nodes[child];
        if (key.shape != Shape::scalar) Fail(Error::complex_key, key.line);
        if (key.scalar.kind != Kind::text && !key.mergeKey) ++document.counts.nonStringKeys;
        if (key.mergeKey) ++document.counts.merges;
    }
    parent.children.push_back(child);
}

Index Reader::addNode(Document& document, Node&& node, const yaml_char_t* anchor) {
    if (++nodes_ > limits_.maximumItems) Fail(Error::item_limit, node.line);
    const auto index = static_cast<Index>(document.nodes.size());
    document.nodes.push_back(std::move(node));
    if (anchor) document.anchors.insert_or_assign(std::string(Text(anchor)), index);
    attach(document, index);
    return index;
}

void Reader::collectionTag(const char* tag, Node& node, DecodeCounts& counts) {
    const std::string_view name = tag ? std::string_view(tag) : std::string_view();
    if (name.empty() || name == "!") return;
    if (name.starts_with(coreTagPrefix)) {
        const auto kind = name.substr(coreTagPrefix.size());
        const bool mapping = kind == "map" || kind == "set", sequence = kind == "seq" || kind == "omap" || kind == "pairs";
        if (mapping || sequence) {
            if (mapping != (node.shape == Shape::mapping)) Fail(Error::invalid_tagged_value, node.line);
            return;
        }
        for (const std::string_view scalar : {"str", "int", "float", "bool", "null", "binary", "timestamp", "merge", "value"})
            if (kind == scalar) Fail(Error::invalid_tagged_value, node.line);
    }
    if (options_.rejectUnknownTags) Fail(Error::unsupported_tag, node.line);
    ++counts.unknownTags;
}

// `tag` is the part after tag:yaml.org,2002: of a known scalar tag.
void Reader::resolveTagged(Node& node, std::string_view tag, bool plain) {
    auto& scalar = node.scalar;
    const auto invalid = [&] { Fail(Error::invalid_tagged_value, node.line); };
    if (tag == "str" || tag == "value") return;
    if (tag == "merge") { node.mergeKey = options_.mergeKeys; return; }
    if (tag == "null") {
        scalar = ResolveCore(node.text);
        if (scalar.kind != Kind::null) invalid();
    } else if (tag == "bool") {
        bool value = false;
        if (ParseYaml11Boolean(node.text, value)) { scalar.kind = Kind::boolean; scalar.boolean = value; return; }
        scalar = ResolveCore(node.text);
        if (scalar.kind != Kind::boolean) invalid();
    } else if (tag == "int") {
        if (!ParseInteger(node.text, scalar)) invalid();
    } else if (tag == "float") {
        if (!ParseReal(node.text, scalar)) invalid();
    } else if (tag == "binary") {
        std::string bytes;
        if (!DecodeBase64(node.text, bytes)) invalid();
        node.text = std::move(bytes);
        scalar.kind = Kind::bytes;
    } else if (tag == "timestamp") {
        std::string normalized;
        if (!ParseTimestamp(node.text, normalized)) invalid();
        node.text = std::move(normalized);
        scalar.kind = Kind::timestamp;
    } else {
        (void)plain;
        invalid(); // !!map, !!seq, !!set, !!omap or !!pairs on a scalar
    }
}

// The anchor and tag written before a scalar, up to its content.
struct Properties {
    std::size_t end = 0;
    std::uint64_t comments = 0;
    bool nonSpecificTag = false; // "! text": libyaml reports it like an untagged plain scalar
};
Properties ReadProperties(std::string_view source) {
    Properties out;
    auto& at = out.end;
    while (at < source.size()) {
        if (source[at] == '#') {
            ++out.comments;
            while (at < source.size() && source[at] != '\n' && source[at] != '\r') ++at;
        } else if (source[at] == '&' || source[at] == '!') {
            const auto start = at;
            while (at < source.size() && !Cursor::Blank(source[at])) ++at;
            if (source[start] == '!' && at == start + 1) out.nonSpecificTag = true;
        } else if (Cursor::Blank(source[at])) ++at;
        else break;
    }
    return out;
}

void Reader::readScalar(Document& document, const yaml_event_t& event, std::string_view source) {
    const auto& data = event.data.scalar;
    Node node;
    node.line = event.start_mark.line + 1;
    node.text.assign(reinterpret_cast<const char*>(data.value), data.length);
    const bool plain = data.style == YAML_PLAIN_SCALAR_STYLE;
    const auto properties = ReadProperties(source);
    cursor_.comments += properties.comments;
    if (data.style == YAML_LITERAL_SCALAR_STYLE || data.style == YAML_FOLDED_SCALAR_STYLE) {
        // A comment may follow the block scalar indicator on the header line.
        auto at = properties.end;
        while (at < source.size() && source[at] != '#' && source[at] != '\n' && source[at] != '\r') ++at;
        if (at < source.size() && source[at] == '#') ++cursor_.comments;
    }
    const auto tag = Text(data.tag);
    if (tag.empty() || tag == "!") {
        if (plain && tag.empty() && !properties.nonSpecificTag) {
            bool value = false;
            std::string normalized;
            if (options_.mergeKeys && node.text == "<<") node.mergeKey = true;
            else if (options_.yaml11Booleans && ParseYaml11Boolean(node.text, value)) {
                node.scalar.kind = Kind::boolean;
                node.scalar.boolean = value;
            } else if (options_.timestamps && ParseTimestamp(node.text, normalized)) {
                node.scalar.kind = Kind::timestamp;
                node.text = std::move(normalized);
            } else node.scalar = ResolveCore(node.text);
        }
    } else {
        const auto name = tag.starts_with(coreTagPrefix) ? tag.substr(coreTagPrefix.size()) : std::string_view();
        bool known = false;
        for (const std::string_view candidate : {"str", "int", "float", "bool", "null", "binary", "timestamp", "merge", "value",
                                                 "map", "seq", "set", "omap", "pairs"})
            known = known || name == candidate;
        if (known) resolveTagged(node, name, plain);
        else {
            if (options_.rejectUnknownTags) Fail(Error::unsupported_tag, node.line);
            ++document.counts.unknownTags; // the content is kept as text
        }
    }
    if (node.scalar.approximated) ++document.counts.approximatedNumbers;
    addNode(document, std::move(node), data.anchor);
}

void Reader::readDocument(Document& document) {
    stack_.clear();
    Event event;
    for (;;) {
        step(event);
        const auto& raw = event.raw;
        const std::uint64_t line = raw.start_mark.line + 1;
        switch (raw.type) {
            case YAML_SCALAR_EVENT: {
                const auto source = cursor_.take(raw.end_mark.index);
                readScalar(document, raw, source);
                break;
            }
            case YAML_ALIAS_EVENT: {
                const auto found = document.anchors.find(Text(raw.data.alias.anchor));
                if (found == document.anchors.end()) Fail(Error::undefined_alias, line);
                if (document.nodes[found->second].open) Fail(Error::recursive_alias, line);
                if (++nodes_ > limits_.maximumItems) Fail(Error::item_limit, line);
                ++document.counts.aliases;
                attach(document, found->second);
                break;
            }
            case YAML_SEQUENCE_START_EVENT:
            case YAML_MAPPING_START_EVENT: {
                const bool mapping = raw.type == YAML_MAPPING_START_EVENT;
                if (stack_.size() >= limits_.maximumDepth) Fail(Error::nesting_limit, line);
                Node node;
                node.shape = mapping ? Shape::mapping : Shape::sequence;
                node.open = true;
                node.line = line;
                collectionTag(reinterpret_cast<const char*>(mapping ? raw.data.mapping_start.tag : raw.data.sequence_start.tag),
                              node, document.counts);
                stack_.push_back(addNode(document, std::move(node),
                                         mapping ? raw.data.mapping_start.anchor : raw.data.sequence_start.anchor));
                break;
            }
            case YAML_SEQUENCE_END_EVENT:
            case YAML_MAPPING_END_EVENT:
                document.nodes[stack_.back()].open = false;
                stack_.pop_back();
                break;
            case YAML_DOCUMENT_END_EVENT: return;
            default: Fail(Error::syntax_error, line);
        }
    }
}

Value Reader::run(DecodeCounts& counts) {
    Event event;
    step(event); // stream start
    Expander expander(options_, limits_);
    Value result;
    if (options_.allDocuments) { result = Value::Array(); expander.charge(1, sizeof(Value), 0); }
    std::uint64_t documents = 0;
    bool found = false;
    for (;;) {
        step(event);
        if (event.raw.type == YAML_STREAM_END_EVENT) break;
        if (event.raw.type != YAML_DOCUMENT_START_EVENT) Fail(Error::syntax_error, event.raw.start_mark.line + 1);
        Document document;
        readDocument(document);
        if (options_.allDocuments || documents == options_.document) {
            found = true;
            auto value = expander.document(document, options_.allDocuments ? 1 : 0);
            if (options_.allDocuments) result.array.push_back(std::move(value));
            else result = std::move(value);
            counts.aliases += document.counts.aliases;
            counts.merges += document.counts.merges;
            counts.nonStringKeys += document.counts.nonStringKeys;
            counts.unknownTags += document.counts.unknownTags;
            counts.approximatedNumbers += document.counts.approximatedNumbers;
        }
        ++documents;
    }
    // A stream without documents (blank or comments only) reads as null, like an empty document.
    if (!found && !options_.allDocuments && (documents > 0 || options_.document > 0)) Fail(Error::document_missing);
    counts.documents = documents;
    counts.comments = cursor_.comments;
    return result;
}

std::string_view Expander::keyName(Index index) {
    const auto& key = document_->nodes[index];
    if (key.scalar.kind != Kind::null && key.scalar.kind != Kind::bytes) return key.text;
    if (key.scalar.kind == Kind::null) return "null";
    const auto found = keyNames_.find(index);
    if (found != keyNames_.end()) return found->second;
    stringified_.emplace_back();
    AppendBase64(key.text, stringified_.back());
    return keyNames_.emplace(index, stringified_.back()).first->second;
}

std::vector<Expander::Entry> Expander::flatten(const Node& mapping, std::uint32_t depth) {
    if (depth > limits_.maximumDepth) Fail(Error::nesting_limit, mapping.line);
    std::vector<Entry> entries;
    bool merged = false;
    entries.reserve(mapping.children.size() / 2);
    // Later "<<" keys win over earlier ones; inside one list the first mapping wins.
    std::uint64_t priority = std::uint64_t(1) << 62;
    for (std::size_t at = 0; at + 1 < mapping.children.size(); at += 2) {
        const auto& key = document_->nodes[mapping.children[at]];
        const auto valueIndex = mapping.children[at + 1];
        if (!key.mergeKey) { entries.push_back({keyName(mapping.children[at]), valueIndex, 0}); continue; }
        merged = true;
        const auto& source = document_->nodes[valueIndex];
        const std::size_t count = source.shape == Shape::sequence ? source.children.size() : 1;
        priority -= count + 1;
        for (std::size_t i = 0; i < count; ++i) {
            const auto& from = source.shape == Shape::sequence ? document_->nodes[source.children[i]] : source;
            if (from.shape != Shape::mapping) Fail(Error::invalid_merge, key.line);
            if (++mergeWork_ > limits_.maximumItems) Fail(Error::item_limit, key.line);
            auto inherited = flatten(from, depth + 1);
            if (inherited.size() > limits_.maximumItems - mergeWork_) Fail(Error::item_limit, key.line);
            mergeWork_ += inherited.size();
            for (auto& entry : inherited) {
                entry.priority = priority + i;
                entries.push_back(entry);
            }
        }
    }
    if (entries.size() < 2) return entries;
    if (!merged && entries.size() <= 8) {
        for (std::size_t i = 1; i < entries.size(); ++i)
            for (std::size_t j = 0; j < i; ++j)
                if (entries[i].name == entries[j].name) Fail(Error::duplicate_key, document_->nodes[mapping.children[i * 2]].line);
        return entries;
    }
    std::vector<Index> order(entries.size());
    for (std::size_t i = 0; i < order.size(); ++i) order[i] = static_cast<Index>(i);
    std::sort(order.begin(), order.end(), [&](Index a, Index b) {
        if (const int c = entries[a].name.compare(entries[b].name); c != 0) return c < 0;
        if (entries[a].priority != entries[b].priority) return entries[a].priority < entries[b].priority;
        return a < b;
    });
    // One entry per name: it stays where the name first appears and takes the strongest value.
    std::vector<bool> drop(entries.size(), false);
    bool dropped = false;
    for (std::size_t begin = 0; begin < order.size();) {
        std::size_t end = begin + 1;
        Index first = order[begin];
        const Entry winner = entries[order[begin]];
        for (; end < order.size() && entries[order[end]].name == winner.name; ++end) {
            if (entries[order[end]].priority == 0) Fail(Error::duplicate_key, merged ? mapping.line : document_->nodes[mapping.children[order[end] * 2]].line);
            first = std::min(first, order[end]);
        }
        for (std::size_t i = begin; end - begin > 1 && i < end; ++i)
            if (order[i] != first) { drop[order[i]] = true; dropped = true; }
        entries[first].value = winner.value;
        begin = end;
    }
    if (dropped) {
        std::size_t kept = 0;
        for (std::size_t i = 0; i < entries.size(); ++i)
            if (!drop[i]) entries[kept++] = entries[i];
        entries.resize(kept);
    }
    return entries;
}

// The caller has charged this value's own container slot; children are charged before they are allocated.
Value Expander::expand(Index index, std::uint32_t depth) {
    const auto& node = document_->nodes[index];
    if (node.shape != Shape::scalar && depth >= limits_.maximumDepth) Fail(Error::nesting_limit, node.line);
    if (node.shape == Shape::sequence) {
        auto out = Value::Array();
        charge(node.children.size(), node.children.size() * sizeof(Value), node.line);
        out.array.reserve(node.children.size());
        for (const auto child : node.children) out.array.push_back(expand(child, depth + 1));
        return out;
    }
    if (node.shape == Shape::mapping) {
        auto out = Value::Object();
        const auto entries = flatten(node, 0);
        charge(entries.size(), entries.size() * sizeof(Member), node.line);
        out.object.reserve(entries.size());
        for (const auto& entry : entries) {
            charge(0, entry.name.size(), node.line);
            out.object.push_back(Member{std::string(entry.name), expand(entry.value, depth + 1)});
        }
        return out;
    }
    const auto& scalar = node.scalar;
    switch (scalar.kind) {
        case Kind::null: return Value::Null();
        case Kind::boolean: return Value::Boolean(scalar.boolean);
        case Kind::integer: return Value::Integer(scalar.integer);
        case Kind::unsignedInteger: return Value::Unsigned(scalar.unsignedInteger);
        case Kind::real: return Value::Real(scalar.real);
        case Kind::timestamp: charge(0, node.text.size(), node.line); return Value::Timestamp(node.text);
        case Kind::bytes: {
            charge(0, node.text.size(), node.line);
            const auto* data = reinterpret_cast<const std::byte*>(node.text.data());
            return Value::Bytes(std::vector<std::byte>(data, data + node.text.size()));
        }
        default: charge(0, node.text.size(), node.line); return Value::Text(node.text);
    }
}
} // namespace

DecodeResult Decode(std::span<const std::byte> source, const DecodeOptions& options, const Limits& limits) noexcept {
    DecodeResult result;
    const auto fail = [&](Error error, std::uint64_t line, std::string_view detail) {
        DecodeResult failed;
        failed.error = error;
        failed.line = line;
        failed.detail = detail;
        return failed;
    };
    try {
        if (source.size() > limits.maximumSourceBytes) return fail(Error::source_limit, 0, {});
        const auto text = ToUtf8(std::string_view(reinterpret_cast<const char*>(source.data()), source.size()));
        BoundDirectives(text, limits.maximumDirectives);
        Reader reader(text, options, limits);
        result.value = reader.run(result.counts);
        return result;
    } catch (const Failed& failure) {
        return fail(failure.error, failure.line, failure.detail);
    } catch (...) { // only allocation can fail here
        return fail(Error::allocation_failed, 0, {});
    }
}
} // namespace arken::fmt::yaml
