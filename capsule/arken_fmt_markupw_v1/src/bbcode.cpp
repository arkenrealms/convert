#include "detail.hpp"

namespace arken::fmt::markupw::detail {
namespace {
using Kind = doc::BlockKind;
class Bbcode final : public Writer {
public:
    using Writer::Writer;
    void heading(const Inline& content, unsigned level, unsigned) override {
        const auto digit = static_cast<char>('0' + level);
        switch (settings.bbcodeHeading) {
            case BbcodeHeading::h_tags:
                out.put("[h"); out.put(digit); out.put(']');
                flat(content);
                out.put("[/h"); out.put(digit); out.put(']');
                break;
            case BbcodeHeading::heading_tag:
                out.put("[heading="); out.put(digit); out.put(']');
                flat(content);
                out.put("[/heading]");
                break;
            case BbcodeHeading::bold: {
                // Bold inside the heading's own bold adds nothing.
                Inline bare;
                for (const auto& line : content) bare.push_back(unbold(line));
                out.put("[b]");
                flat(bare);
                out.put("[/b]");
                break;
            }
        }
    }
    void paragraph(const Inline& content) override { lines(content, "\n"); }
    void between(Kind previous, Kind next, const ListItem*) override {
        out.put(previous == Kind::list_item && next == previous ? "\n" : "\n\n");
    }
    void item(const Inline& content, const ListItem& item) override {
        if (item.switched) close(item.level, true);
        else if (open_.size() > item.level + 1) close(item.level + 1, true);
        if (item.starts) {
            open_.push_back(item.ordered);
            out.put(item.ordered ? "[list=1]\n" : "[list]\n");
        }
        out.put("[*]");
        lines(content, "\n");
    }
    void leave(Kind kind) override {
        if (kind == Kind::list_item) { out.put('\n'); close(0, false); }
        else out.put("\n[/quote]");
    }
    void quote(const Inline& content, bool first) override {
        if (first) out.put("[quote]\n");
        lines(content, "\n");
    }
    void code(const Code& code) override {
        out.put("[code");
        if (!code.language.empty()) { out.put('='); out.put(code.language); }
        out.put(']');
        for (auto line : code.lines) {
            out.put('\n');
            for (auto at = endTag(line); at != std::string_view::npos; at = endTag(line)) {
                out.put(line.substr(0, at + 1));
                zeroWidth();
                line.remove_prefix(at + 1);
            }
            out.put(line);
        }
        out.put("\n[/code]");
    }
    void table(const Table& table) override {
        out.put("[table]");
        for (std::size_t r = 0; r < table.rows.size(); ++r) {
            const bool header = table.header && r == 0;
            out.put("\n[tr]");
            for (const auto& cell : table.rows[r]) {
                out.put(header ? "[th]" : "[td]");
                lines(cell, "\n");
                out.put(header ? "[/th]" : "[/td]");
            }
            out.put("[/tr]");
        }
        out.put("\n[/table]");
    }
    void thematicBreak() override { out.put("[hr]"); }
protected:
    void escape(std::string_view t, int, int next) override {
        for (std::size_t i = 0; i < t.size(); ++i) {
            const int n = i + 1 < t.size() ? static_cast<int>(static_cast<std::uint8_t>(t[i + 1])) : next;
            if (t[i] != '[' || !(Alpha(n) || In(n, "/*") || n < kEdge)) { out.put(t[i]); continue; }
            switch (settings.bbcodeEscape) {
                case BbcodeEscape::zero_width_space: out.put('['); zeroWidth(); break;
                case BbcodeEscape::noparse: out.put("[noparse][[/noparse]"); break;
                case BbcodeEscape::plain: out.put("[plain][[/plain]"); break;
                case BbcodeEscape::entity: out.put("&#91;"); break;
            }
        }
    }
    void element(const Node& node, int, int) override {
        if (node.kind == NodeKind::link) {
            const bool mail = node.text.starts_with("mailto:") && node.text.find('?') == std::string::npos;
            out.put(mail ? "[email=" : "[url=");
            out.put(std::string_view(node.text).substr(mail ? 7 : 0));
            out.put(']');
            children(node);
            out.put(mail ? "[/email]" : "[/url]");
            return;
        }
        const std::string_view tag = node.kind == NodeKind::bold ? "b]" : "i]";
        out.put('['); out.put(tag);
        children(node);
        out.put("[/"); out.put(tag);
    }
private:
    static Nodes unbold(const Nodes& nodes) {
        Nodes result;
        for (const auto& node : nodes) {
            if (node.kind == NodeKind::bold) result.insert(result.end(), node.children.begin(), node.children.end());
            else {
                result.push_back(node);
                if (node.kind == NodeKind::link) result.back().children = unbold(node.children);
            }
        }
        return result;
    }
    static std::size_t endTag(std::string_view line) { // "[/code" in any letter case
        for (std::size_t at = line.find("[/"); at != std::string_view::npos; at = line.find("[/", at + 1)) {
            if (line.size() - at < 6) return std::string_view::npos;
            bool same = true;
            for (std::size_t i = 0; i < 4; ++i) same = same && (line[at + 2 + i] | 0x20) == "code"[i];
            if (same) return at;
        }
        return std::string_view::npos;
    }
    void close(std::size_t depth, bool more) { // `more`: the output continues with another item
        while (open_.size() > depth) {
            open_.pop_back();
            out.put("[/list]");
            if (more || open_.size() > depth) out.put('\n');
        }
    }
    std::vector<bool> open_;
};
}
WriterPointer MakeBbcode(Out& out, Counts& counts, const Settings& settings) { return std::make_unique<Bbcode>(out, counts, settings); }
} // namespace arken::fmt::markupw::detail
