#include "document.hpp"
#include <algorithm>
#include <cstring>

namespace arken::fmt::xml::detail {
namespace {
class Writer {
public:
    Writer(const Document& document, const Layout& layout, const Limits& limits, Statistics& statistics)
        : d_(document), layout_(layout), limit_(limits.maximumOutputBytes), statistics_(statistics) {}

    std::vector<std::byte> run() {
        if (layout_.declaration) {
            put("<?xml version=\"1.0\" encoding=\"UTF-8\"");
            if (!d_.standalone.empty()) {
                put(" standalone=\"");
                put(d_.standalone);
                put("\"");
            }
            put("?>");
        }
        for (const auto& event : d_.events) write(event);
        if (layout_.indent) put("\n");
        return std::move(out_);
    }

private:
    // Not inlined: GCC 13 otherwise reports impossible copy sizes (-Wstringop-overflow).
    [[gnu::noinline]] void put(std::string_view text) {
        if (text.size() > limit_ || out_.size() > limit_ - text.size()) throw Fail{Error::output_limit};
        if (text.empty()) return;
        const auto at = out_.size();
        out_.resize(at + text.size());
        std::memcpy(out_.data() + at, text.data(), text.size());
    }
    void put(Slice s) { put(d_.view(s)); }
    void escaped(std::string_view text, bool attribute) {
        std::size_t from = 0;
        for (std::size_t i = 0; i < text.size(); ++i) {
            std::string_view with;
            switch (text[i]) {
                case '&': with = "&amp;"; break;
                case '<': with = "&lt;"; break;
                case '>': with = "&gt;"; break;
                case '\r': with = "&#13;"; break;
                case '"': with = attribute ? "&quot;" : ""; break;
                case '\t': with = attribute ? "&#9;" : ""; break;
                case '\n': with = attribute ? "&#10;" : ""; break;
                default: break;
            }
            if (with.empty()) continue;
            put(text.substr(from, i - from));
            put(with);
            from = i + 1;
        }
        put(text.substr(from));
    }
    void closePending() {
        if (pending_) put(">");
        pending_ = false;
    }
    void lineBreak(std::size_t depth) {
        if (!layout_.indent || out_.empty()) return;
        put("\n");
        static constexpr std::string_view spaces = "                                                                ";
        for (std::size_t left = depth * layout_.indent; left;) {
            const auto count = std::min(left, spaces.size());
            put(spaces.substr(0, count));
            left -= count;
        }
    }
    // Before a tag, comment or instruction: ends the parent's start tag and goes to a new line when allowed.
    void child() {
        closePending();
        if (open_.empty() || (open_.back() & indentable)) lineBreak(open_.size());
    }
    void write(const Event& event) {
        switch (event.kind) {
            case EventKind::start:
                child();
                put("<");
                put(event.name);
                for (std::size_t i = 0; i < event.attributeCount; ++i) {
                    const auto& attribute = d_.attributes[event.firstAttribute + i];
                    put(" ");
                    put(attribute.name);
                    put("=\"");
                    escaped(d_.view(attribute.value), true);
                    put("\"");
                }
                pending_ = true;
                open_.push_back(event.flags);
                break;
            case EventKind::end: {
                const auto flags = open_.back();
                open_.pop_back();
                if (pending_) {
                    put("/>");
                    pending_ = false;
                    break;
                }
                if (flags & indentable) lineBreak(open_.size());
                put("</");
                put(event.name);
                put(">");
                break;
            }
            case EventKind::text: {
                if (!(open_.back() & keepText)) {
                    ++statistics_.whitespaceDropped;
                    break;
                }
                auto text = d_.view(event.content);
                if (text.empty()) break;
                closePending();
                // A reference keeps deliberate whitespace from being read back as formatting.
                if ((event.flags & explicitText) && IsWhitespace(text)) {
                    put(text[0] == ' ' ? "&#32;" : text[0] == '\t' ? "&#9;" : text[0] == '\n' ? "&#10;" : "&#13;");
                    text.remove_prefix(1);
                }
                escaped(text, false);
                break;
            }
            case EventKind::cdata:
                closePending();
                put("<![CDATA[");
                put(event.content);
                put("]]>");
                break;
            case EventKind::comment:
                if (layout_.dropComments) break;
                child();
                put("<!--");
                put(event.content);
                put("-->");
                break;
            case EventKind::instruction:
                child();
                put("<?");
                put(event.name);
                if (event.content.size) put(" ");
                put(event.content);
                put("?>");
                break;
            case EventKind::doctype:
                child();
                put("<!DOCTYPE ");
                put(event.name);
                put(event.content);
                put(">");
                break;
        }
    }

    const Document& d_;
    const Layout& layout_;
    std::uint64_t limit_;
    Statistics& statistics_;
    std::vector<std::byte> out_;
    std::vector<std::uint8_t> open_;
    bool pending_ = false;
};
} // namespace

std::vector<std::byte> Serialize(const Document& document, const Layout& layout, const Limits& limits, Statistics& statistics) {
    return Writer(document, layout, limits, statistics).run();
}
} // namespace arken::fmt::xml::detail
