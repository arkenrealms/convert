#include "detail.hpp"
#include <algorithm>
#include <array>

namespace arken::fmt::eml::detail {
namespace document = arken::document::v1;
void AddBlock(Context& context, document::Document& target, document::Block block) {
    if (target.blocks.size() >= context.limits.maximumBlocks) Fail("block_limit", "The message has more text blocks than this conversion admits.");
    context.charge(sizeof(document::Block));
    target.blocks.push_back(std::move(block));
}
namespace {
struct Entity { std::string_view name; char32_t code; };
constexpr Entity entities[] = {
#include "entities.inc"
};
bool Alpha(char c) noexcept { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool AlphaNumeric(char c) noexcept { return Alpha(c) || (c >= '0' && c <= '9'); }
bool Space(char c) noexcept { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }

// Decodes the character reference at s[at] == '&'; returns its length, 0 when it is plain text.
std::size_t Reference(std::string_view s, std::size_t at, std::string& out, bool attribute) {
    std::size_t i = at + 1;
    if (i < s.size() && s[i] == '#') {
        ++i;
        const bool hex = i < s.size() && (s[i] == 'x' || s[i] == 'X');
        if (hex) ++i;
        const auto digits = i;
        std::uint32_t code = 0;
        for (; i < s.size(); ++i) {
            const int digit = Hex(s[i]);
            if (digit < 0 || (!hex && digit > 9)) break;
            if (code < 0x110000) code = code * (hex ? 16u : 10u) + static_cast<std::uint32_t>(digit);
        }
        if (i == digits) return 0;
        if (i < s.size() && s[i] == ';') ++i;
        if (code >= 0x80 && code < 0xa0) { // numeric references to Windows-1252 positions
            out += DecodeCharset(std::string(1, static_cast<char>(code)), "windows-1252", true).text;
            return i - at;
        }
        if (code == 0 || code > 0x10ffff || (code >= 0xd800 && code < 0xe000)) code = 0xfffd;
        if (code < 0x20 && code != '\t' && code != '\n') code = ' ';
        if (code == 0x7f) code = ' ';
        AppendUtf8(out, code);
        return i - at;
    }
    while (i < s.size() && i - at < 12 && AlphaNumeric(s[i])) ++i;
    const auto name = s.substr(at + 1, i - at - 1);
    const auto* found = std::lower_bound(std::begin(entities), std::end(entities), name, [](const Entity& e, std::string_view n) { return e.name < n; });
    if (found == std::end(entities) || found->name != name) return 0;
    if (i >= s.size() || s[i] != ';') {
        if (found->code >= 0x100 || name.size() < 2) return 0; // only the legacy Latin-1 names work without ';'
        if (attribute && i < s.size() && (s[i] == '=' || AlphaNumeric(s[i]))) return 0; // href="?a=1&copy=2" is a query
    } else ++i;
    AppendUtf8(out, found->code);
    return i - at;
}
std::string Unescape(std::string_view s, bool attribute) {
    std::string out;
    for (std::size_t i = 0; i < s.size();) {
        const auto n = s[i] == '&' ? Reference(s, i, out, attribute) : 0;
        if (!n) out.push_back(s[i]);
        i += n ? n : 1;
    }
    return out;
}
std::string Attribute(std::string_view tag, std::string_view wanted) { // tag: text after the element name
    for (std::size_t i = 0; i < tag.size();) {
        while (i < tag.size() && (Space(tag[i]) || tag[i] == '/')) ++i;
        const auto start = i;
        while (i < tag.size() && !Space(tag[i]) && tag[i] != '=' && tag[i] != '/') ++i;
        const auto name = tag.substr(start, i - start);
        while (i < tag.size() && Space(tag[i])) ++i;
        if (i >= tag.size() || tag[i] != '=') {
            if (name.empty() && i < tag.size() && !Space(tag[i]) && tag[i] != '/') ++i;
            continue;
        }
        ++i;
        while (i < tag.size() && Space(tag[i])) ++i;
        std::string_view value;
        if (i < tag.size() && (tag[i] == '"' || tag[i] == '\'')) {
            const auto end = std::min(tag.find(tag[i], i + 1), tag.size());
            value = tag.substr(i + 1, end - i - 1);
            i = std::min(end + 1, tag.size());
        } else {
            const auto from = i;
            while (i < tag.size() && !Space(tag[i])) ++i;
            value = tag.substr(from, i - from);
        }
        if (EqualsNoCase(name, wanted)) return Unescape(value, true);
    }
    return {};
}
template <std::size_t N> bool In(const std::array<std::string_view, N>& names, std::string_view name) {
    return std::find(names.begin(), names.end(), name) != names.end();
}
constexpr std::array<std::string_view, 35> blockElements = {"p", "div", "ul", "ol", "table", "tr", "thead", "tbody", "tfoot", "address", "article",
    "aside", "section", "header", "footer", "nav", "main", "center", "form", "fieldset", "legend", "dl", "dt", "dd", "figure", "figcaption",
    "caption", "body", "html", "head", "details", "summary", "option", "dir", "menu"};
constexpr std::array<std::string_view, 6> droppedElements = {"script", "style", "title", "template", "xml", "noframes"};

class Reader {
public:
    Reader(Context& context, document::Document& target) : context_(context), target_(target) {}
    void Run(std::string_view s) {
        for (std::size_t at = 0; at < s.size();) {
            if (s[at] != '<') {
                const auto end = std::min(s.find('<', at), s.size());
                Text(Unescape(s.substr(at, end - at), false));
                at = end;
                continue;
            }
            const char next = at + 1 < s.size() ? s[at + 1] : ' ';
            const bool closing = next == '/' && at + 2 < s.size() && Alpha(s[at + 2]);
            if (!Alpha(next) && !closing) {
                if (next != '!' && next != '?' && next != '/') { Text("<"); ++at; continue; }
                const bool comment = s.substr(at).starts_with("<!--");
                const auto end = comment ? s.find("-->", at + 2) : s.find('>', at);
                if (end == std::string_view::npos) { Unfinished(s.size() - at); break; }
                at = end + (comment ? 3 : 1);
                continue;
            }
            auto i = at + (closing ? 2 : 1);
            const auto nameStart = i;
            while (i < s.size() && (AlphaNumeric(s[i]) || s[i] == ':' || s[i] == '-')) ++i;
            const auto name = Lowered(s.substr(nameStart, std::min<std::size_t>(i - nameStart, 16)));
            const auto attributes = i;
            char quote = 0, before = 0;
            for (; i < s.size() && (quote || s[i] != '>'); ++i) {
                if (quote) { if (s[i] == quote) quote = 0; }
                else if ((s[i] == '"' || s[i] == '\'') && before == '=') quote = s[i];
                if (!Space(s[i])) before = s[i];
            }
            if (i >= s.size()) { Unfinished(s.size() - at); break; }
            const auto tag = s.substr(attributes, i - attributes);
            at = i + 1;
            if (!closing && In(droppedElements, name) && !tag.ends_with("/")) {
                const auto end = EndTag(s, at, name);
                context_.count("html_elements_dropped");
                if (end == std::string_view::npos) { Unfinished(s.size() - at); break; }
                at = end;
                continue;
            }
            Tag(name, tag, closing);
        }
        Flush();
        context_.count("html_images_not_shown", images_);
    }

private:
    void Unfinished(std::size_t bytes) { context_.count("html_unfinished_markup_bytes_dropped", bytes); }
    static std::size_t EndTag(std::string_view s, std::size_t at, std::string_view name) {
        while ((at = s.find("</", at)) != std::string_view::npos) {
            const auto after = at + 2 + name.size();
            if (EqualsNoCase(s.substr(at + 2, name.size()), name) && (after >= s.size() || !AlphaNumeric(s[after]))) {
                const auto end = s.find('>', after);
                return end == std::string_view::npos ? end : end + 1;
            }
            at += 2;
        }
        return at;
    }
    void Tag(const std::string& name, std::string_view tag, bool closing) {
        const auto toggle = [&](std::uint32_t& depth) {
            if (!closing) ++depth;
            else if (depth) --depth;
            restyle_ = true;
        };
        if (name == "br") { Break(); return; }
        if (name == "b" || name == "strong") { toggle(bold_); return; }
        if (name == "i" || name == "em") { toggle(italic_); return; }
        if (name == "a") {
            link_ = closing ? std::string() : std::string(Trim(Attribute(tag, "href")));
            link_.erase(std::remove_if(link_.begin(), link_.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20; }), link_.end());
            sameLink_ = false;
            restyle_ = true;
            return;
        }
        if (name == "img" && !closing) {
            ++images_;
            Text(Attribute(tag, "alt"));
            return;
        }
        if (name == "td" || name == "th") {
            if (closing) return;
            DropSpace();
            if (AfterText()) Append("\t");
            return;
        }
        if (name.size() == 2 && name[0] == 'h' && name[1] >= '1' && name[1] <= '6') {
            Flush();
            heading_ = closing ? 0 : static_cast<std::uint8_t>(name[1] - '0');
            return;
        }
        if (name == "hr") {
            Flush();
            document::Block rule;
            rule.kind = document::BlockKind::thematic_break;
            AddBlock(context_, target_, std::move(rule));
            return;
        }
        if (name == "li") { Flush(); item_ = !closing; return; }
        if (name == "blockquote") { Flush(); toggle(quote_); return; }
        if (name == "pre") { Flush(); toggle(pre_); return; }
        if (!In(blockElements, name)) return;
        Flush();
        if (name == "ul" || name == "ol") {
            item_ = false;
            if (!closing) {
                if (lists_.size() < 64) lists_.push_back(name == "ol");
                else ++deepLists_;
            } else if (deepLists_) --deepLists_;
            else if (!lists_.empty()) lists_.pop_back();
        }
    }
    [[nodiscard]] bool Empty() const { return block_.runs.empty(); }
    // The block ends in a visible character, so a following space would count.
    [[nodiscard]] bool AfterText() const { return !Empty() && !block_.runs.back().text.empty() && !Space(block_.runs.back().text.back()); }
    void DropSpace() {
        if (!Empty() && !pre_ && block_.runs.back().text.ends_with(' ')) block_.runs.back().text.pop_back();
    }
    void Break() {
        DropSpace();
        if (Empty()) return;
        const auto& text = block_.runs.back().text;
        if (!text.empty() && text.back() == '\n' && !pre_) { Flush(); return; } // a blank line separates paragraphs
        Append("\n");
    }
    void Append(std::string_view text) {
        if (text.empty()) return;
        context_.charge(text.size());
        if (restyle_ || block_.runs.empty()) {
            const bool same = !block_.runs.empty() && block_.runs.back().bold == (bold_ > 0) && block_.runs.back().italic == (italic_ > 0)
                && (sameLink_ || block_.runs.back().link == link_); // one comparison per link: it may be long
            if (!same) {
                context_.charge(sizeof(document::Run) + link_.size());
                document::Run run;
                run.link = link_;
                run.bold = bold_ > 0;
                run.italic = italic_ > 0;
                block_.runs.push_back(std::move(run));
            }
            restyle_ = false;
            sameLink_ = true;
        }
        block_.runs.back().text.append(text);
    }
    void Text(std::string_view text) {
        if (pre_) { Append(text); return; }
        std::string out;
        for (const char c : text) {
            if (!Space(c)) out.push_back(c);
            else if (out.empty() ? AfterText() : out.back() != ' ') out.push_back(' '); // white space collapses
        }
        Append(out);
    }
    void Flush() {
        auto& runs = block_.runs;
        while (!runs.empty()) {
            auto& text = runs.back().text;
            while (!text.empty() && Space(text.back())) text.pop_back();
            if (!text.empty()) break;
            runs.pop_back();
        }
        const bool visible = std::any_of(runs.begin(), runs.end(), [](const document::Run& run) {
            for (std::size_t i = 0; i < run.text.size(); ++i) {
                if (Space(run.text[i])) continue;
                if (run.text[i] == '\xc2' && i + 1 < run.text.size() && run.text[i + 1] == '\xa0') { ++i; continue; }
                return true;
            }
            return false;
        });
        if (visible) {
            using Kind = document::BlockKind;
            block_.kind = heading_ ? Kind::heading : item_ ? Kind::list_item : quote_ ? Kind::block_quote : Kind::paragraph;
            if (heading_) block_.level = heading_;
            else if (item_) {
                block_.level = static_cast<std::uint8_t>(std::min<std::size_t>(lists_.empty() ? 0 : lists_.size() - 1, 8));
                block_.ordered = !lists_.empty() && lists_.back();
                item_ = false; // further paragraphs of the item follow it
            }
            AddBlock(context_, target_, std::move(block_));
        }
        block_ = {};
        restyle_ = true;
    }

    Context& context_;
    document::Document& target_;
    document::Block block_;
    std::string link_;
    std::vector<bool> lists_;
    std::uint64_t deepLists_ = 0, images_ = 0;
    std::uint32_t bold_ = 0, italic_ = 0, quote_ = 0, pre_ = 0;
    std::uint8_t heading_ = 0;
    bool restyle_ = true, item_ = false;
    bool sameLink_ = false; // the last run carries link_
};
}
void AppendHtml(Context& context, std::string_view html, document::Document& target) { Reader(context, target).Run(html); }
} // namespace arken::fmt::eml::detail
