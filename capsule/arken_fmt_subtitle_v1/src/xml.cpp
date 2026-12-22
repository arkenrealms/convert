#include "xml.hpp"

namespace arken::fmt::subtitle::detail::xml {
namespace {
[[noreturn]] void Bad(const char* what) { Fail("invalid_xml", std::string("The file is not well-formed XML: ") + what + "."); }
bool NameByte(char c) { return Alpha(c) || Digit(c) || c == '_' || c == '-' || c == '.' || c == ':' || static_cast<unsigned char>(c) >= 0x80; }

class Parser {
public:
    Parser(View text, const registry::Limits& limits)
        : text_(text), maximumNodes_(std::min<std::uint64_t>(limits.maximumItems, 1'000'000)) {}
    Document run() {
        prolog();
        while (true) {
            if (at_ >= text_.size()) { if (open_.empty() && !document_.nodes.empty()) break; truncated(); }
            if (text_[at_] != '<') { characters(); continue; }
            if (starts("<!--")) { until("-->"); continue; }
            if (starts("<?")) { until("?>"); continue; }
            if (starts("<![CDATA[")) {
                if (open_.empty()) Bad("character data outside the root element");
                const auto from = at_ + 9;
                until("]]>");
                text(text_.substr(from, at_ - 3 - from));
                continue;
            }
            if (starts("<!")) Bad("a declaration inside the document");
            if (starts("</")) close();
            else element();
        }
        return std::move(document_);
    }

private:
    struct Binding { View prefix; std::uint32_t space; std::size_t depth; };
    [[noreturn]] static void truncated() { Fail("truncated", "The XML document ends before its root element is closed."); }
    [[nodiscard]] bool starts(View word) const { return text_.substr(at_, word.size()) == word; }
    void blanks() { while (at_ < text_.size() && White(text_[at_])) ++at_; }
    void until(View end) {
        const auto found = text_.find(end, at_ + 2);
        if (found == View::npos) truncated();
        at_ = found + end.size();
    }
    void prolog() {
        blanks();
        for (;;) {
            blanks();
            if (at_ >= text_.size()) truncated();
            if (starts("<!--")) until("-->");
            else if (starts("<?")) until("?>");
            else if (starts("<!DOCTYPE")) {
                const auto end = text_.find_first_of("[>", at_);
                if (end == View::npos) truncated();
                if (text_[end] == '[') Fail("unsupported_variant", "XML with an internal DTD subset is not read.");
                at_ = end + 1;
            } else return;
        }
    }
    View name() {
        const auto start = at_;
        while (at_ < text_.size() && NameByte(text_[at_])) ++at_;
        if (at_ >= text_.size()) truncated();
        const auto found = text_.substr(start, at_ - start);
        if (found.empty() || Digit(found[0]) || found[0] == '-' || found[0] == '.') Bad("a name is missing");
        return found;
    }
    static void split(View qualified, View& prefix, View& local) {
        const auto colon = qualified.find(':');
        if (colon == View::npos) { prefix = {}; local = qualified; return; }
        prefix = qualified.substr(0, colon); local = qualified.substr(colon + 1);
        if (prefix.empty() || local.empty()) Bad("a qualified name is malformed");
    }
    std::string decode(View raw) {
        std::string out;
        out.reserve(raw.size());
        for (std::size_t i = 0; i < raw.size();) {
            const auto stop = std::min(raw.find('&', i), raw.size());
            out.append(raw.substr(i, stop - i));
            i = stop;
            if (i == raw.size()) break;
            const auto end = raw.substr(i, 16).find(';');
            if (end == View::npos) Bad("an entity reference is malformed");
            auto entity = raw.substr(i + 1, end - 1);
            i += end + 1;
            if (entity == "amp") out.push_back('&');
            else if (entity == "lt") out.push_back('<');
            else if (entity == "gt") out.push_back('>');
            else if (entity == "quot") out.push_back('"');
            else if (entity == "apos") out.push_back('\'');
            else if (entity.starts_with('#')) {
                entity.remove_prefix(1);
                const bool hex = entity.starts_with('x');
                if (hex) entity.remove_prefix(1);
                std::uint32_t code = 0;
                const auto parsed = std::from_chars(entity.data(), entity.data() + entity.size(), code, hex ? 16 : 10);
                if (entity.empty() || parsed.ec != std::errc{} || parsed.ptr != entity.data() + entity.size() || !code || code > 0x10FFFF
                    || (code >= 0xD800 && code <= 0xDFFF)) Bad("a character reference is invalid");
                AppendUtf8(out, code);
            } else Bad("an entity is not declared");
        }
        return out;
    }
    std::uint32_t node(View prefix, View local) {
        auto& nodes = document_.nodes;
        if (nodes.size() >= maximumNodes_) Fail("item_limit", "The XML document holds more elements than this conversion admits.");
        const auto index = static_cast<std::uint32_t>(nodes.size());
        Node created;
        created.prefix = prefix; created.name = local;
        if (!open_.empty()) {
            const auto parent = open_.back();
            created.parent = parent;
            if (nodes[parent].last == none) nodes[parent].first = index;
            else nodes[nodes[parent].last].next = index;
            nodes[parent].last = index;
        }
        nodes.push_back(std::move(created));
        return index;
    }
    void text(View raw) {
        if (raw.empty()) return;
        const auto last = document_.nodes[open_.back()].last;
        const bool join = last != none && document_.nodes[last].name.empty();
        document_.nodes[join ? last : node({}, {})].text.append(raw);
    }
    void characters() {
        const auto end = std::min(text_.find('<', at_), text_.size());
        const auto raw = text_.substr(at_, end - at_);
        at_ = end;
        if (open_.empty()) { if (!Trim(raw).empty()) Bad("text outside the root element"); return; }
        text(decode(raw));
    }
    std::uint32_t lookup(View prefix) const {
        for (auto it = bindings_.rbegin(); it != bindings_.rend(); ++it)
            if (it->prefix == prefix) return it->space;
        return none;
    }
    std::uint32_t intern(std::string value) {
        auto& spaces = document_.spaces;
        for (std::uint32_t i = 0; i < spaces.size(); ++i)
            if (spaces[i] == value) return i;
        if (spaces.size() >= 256) Fail("item_limit", "The XML document names more than 256 namespaces.");
        spaces.push_back(std::move(value));
        return static_cast<std::uint32_t>(spaces.size() - 1);
    }
    void element() {
        ++at_;
        if (open_.empty() && !document_.nodes.empty()) Bad("more than one root element");
        if (open_.size() >= maximumDepth) Fail("depth_limit", "The XML document is nested more than 64 levels deep.");
        const auto qualified = name();
        View prefix, local;
        split(qualified, prefix, local);
        const auto index = node(prefix, local);
        const auto firstAttribute = document_.attributes.size();
        const auto depth = open_.size() + 1;
        bool empty = false;
        for (;;) {
            const auto before = at_;
            blanks();
            if (at_ >= text_.size()) truncated();
            if (text_[at_] == '>') { ++at_; break; }
            if (text_[at_] == '/') {
                ++at_;
                if (at_ >= text_.size()) truncated();
                if (text_[at_++] != '>') Bad("a tag is malformed");
                empty = true;
                break;
            }
            if (before == at_) Bad("a tag is malformed");
            const auto attribute = name();
            blanks();
            if (at_ >= text_.size()) truncated();
            if (text_[at_++] != '=') Bad("an attribute has no value");
            blanks();
            if (at_ >= text_.size()) truncated();
            const char quote = text_[at_++];
            if (quote != '"' && quote != '\'') Bad("an attribute value is not quoted");
            const auto end = text_.find(quote, at_);
            if (end == View::npos) truncated();
            const auto raw = text_.substr(at_, end - at_);
            if (raw.find('<') != View::npos) Bad("an attribute value holds '<'");
            at_ = end + 1;
            if (attribute == "xmlns" || attribute.starts_with("xmlns:")) {
                if (bindings_.size() >= 256) Fail("item_limit", "The XML document nests more than 256 namespace declarations.");
                bindings_.push_back({attribute == "xmlns" ? View{} : attribute.substr(6), intern(decode(raw)), depth});
                continue;
            }
            Attribute stored;
            split(attribute, stored.prefix, stored.name);
            auto& all = document_.attributes;
            if (all.size() - firstAttribute >= 128 || all.size() >= 2 * maximumNodes_) Fail("item_limit", "The XML document holds more attributes than this conversion admits.");
            for (std::size_t i = firstAttribute; i < all.size(); ++i)
                if (all[i].name == stored.name && all[i].prefix == stored.prefix) Bad("an attribute is repeated");
            stored.value = decode(raw);
            for (auto& c : stored.value) if (White(c)) c = ' ';
            all.push_back(std::move(stored));
        }
        for (std::size_t i = firstAttribute; i < document_.attributes.size(); ++i) {
            auto& a = document_.attributes[i];
            if (!a.prefix.empty()) a.space = lookup(a.prefix);
        }
        auto& created = document_.nodes[index];
        created.space = lookup(prefix);
        created.attributes = static_cast<std::uint32_t>(firstAttribute);
        created.attributeCount = static_cast<std::uint32_t>(document_.attributes.size() - firstAttribute);
        if (empty) leave(depth);
        else { open_.push_back(index); names_.push_back(qualified); }
    }
    void leave(std::size_t depth) { while (!bindings_.empty() && bindings_.back().depth >= depth) bindings_.pop_back(); }
    void close() {
        at_ += 2;
        const auto qualified = name();
        blanks();
        if (at_ >= text_.size()) truncated();
        if (text_[at_++] != '>') Bad("an end tag is malformed");
        if (open_.empty() || names_.back() != qualified) Bad("an end tag does not match its start tag");
        leave(open_.size());
        open_.pop_back(); names_.pop_back();
    }

    View text_;
    std::size_t at_ = 0;
    std::uint64_t maximumNodes_;
    Document document_;
    std::vector<std::uint32_t> open_;
    std::vector<View> names_;
    std::vector<Binding> bindings_;
};
}
Document Parse(View text, const registry::Limits& limits) { return Parser(text, limits).run(); }
} // namespace arken::fmt::subtitle::detail::xml
