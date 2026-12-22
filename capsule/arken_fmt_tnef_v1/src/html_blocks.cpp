#include "arken_markup_conversion_v1/api.hpp"
#include "text.hpp"
#include <algorithm>
#include <charconv>

namespace arken::fmt::tnef {
namespace {
namespace document = arken::document::v1;
char Lower(char c) noexcept { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
bool Letter(char c) noexcept { return Lower(c) >= 'a' && Lower(c) <= 'z'; }
bool Space(char c) noexcept { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }
bool OneOf(std::string_view name, std::initializer_list<std::string_view> names) {
    return std::find(names.begin(), names.end(), name) != names.end();
}
// The code point of a reference that starts at text[at] == '&' and its length; length 0 when it is not one.
std::pair<char32_t, std::size_t> Reference(std::string_view text, std::size_t at) {
    const auto end = text.substr(at, 40).find(';');
    if (end == std::string_view::npos || end < 2) return {0, 0};
    const auto name = text.substr(at + 1, end - 1);
    if (name[0] != '#') {
        const auto c = arken::markup::v1::NamedCharacterReference(name);
        return {c, c ? end + 1 : 0};
    }
    const bool hex = name.size() > 1 && (name[1] == 'x' || name[1] == 'X');
    const auto digits = name.substr(hex ? 2 : 1);
    std::uint32_t value = 0;
    const auto parsed = std::from_chars(digits.data(), digits.data() + digits.size(), value, hex ? 16 : 10);
    if (digits.empty() || parsed.ec != std::errc{} || parsed.ptr != digits.data() + digits.size()) return {0, 0};
    if (value >= 0x80 && value < 0xa0) value = UpperHalf(1252)[value - 0x80];
    if (value == 0 || value > 0x10ffff || (value >= 0xd800 && value < 0xe000)) value = 0xfffd;
    return {value, end + 1};
}

class Flattener {
public:
    Flattener(std::uint64_t maximumBlocks, std::uint64_t maximumBytes, document::Document& target, Counts& counts)
        : maximumBlocks_(maximumBlocks), bytesLeft_(maximumBytes), target_(target), counts_(counts) {}

    void run(std::string_view html) {
        for (std::size_t at = 0; at < html.size();) {
            const char c = html[at];
            if (c == '<' && at + 1 < html.size()) {
                if (html.substr(at, 4) == "<!--") {
                    const auto end = html.find("-->", at + 4);
                    at = end == std::string_view::npos ? html.size() : end + 3;
                    continue;
                }
                const bool closing = html[at + 1] == '/';
                const auto nameAt = at + (closing ? 2 : 1);
                if (html[at + 1] == '!' || html[at + 1] == '?' || (nameAt < html.size() && Letter(html[nameAt]))) {
                    at = tag(html, at, nameAt, closing);
                    continue;
                }
            }
            if (c == '&') {
                const auto [code, length] = Reference(html, at);
                if (length) {
                    if (code == 0xa0) character(" ");
                    else if (code >= 0x20 || code == '\t' || code == '\n') { std::string one; AppendUtf8(one, code); character(one); }
                    at += length;
                    continue;
                }
            }
            character(html.substr(at, 1));
            ++at;
        }
        flush();
    }

private:
    void character(std::string_view text) {
        if (text.size() == 1 && Space(text[0])) {
            if (preformatted_) text_ += text[0] == '\n' ? "\n" : text[0] == '\t' ? "\t" : text[0] == '\r' ? "" : " ";
            else pending_ = true;
            return;
        }
        if (text.size() == 1 && (static_cast<unsigned char>(text[0]) < 0x20 || text[0] == 0x7f)) {
            ++counts_["control_characters_removed"];
            return;
        }
        if (pending_) {
            const bool start = text_.empty() ? runs_.empty() : text_.back() == '\n' || text_.back() == '\t';
            if (!start) text_ += ' ';
            pending_ = false;
        }
        text_ += text;
    }
    void endRun() {
        if (text_.empty()) return;
        // A link that spans many blocks is repeated in each of them, so count it every time. The run
        // itself counts too: "<a>x" costs four source bytes but a whole run.
        const std::uint64_t size = text_.size() + link_.size() + sizeof(document::Run);
        if (size > bytesLeft_) Fail("model_limit", "The message body is larger than this conversion admits.");
        bytesLeft_ -= size;
        document::Run run;
        run.text = std::move(text_);
        run.link = link_;
        text_.clear();
        runs_.push_back(std::move(run));
    }
    void flush() {
        endRun();
        pending_ = false;
        while (!runs_.empty() && (runs_.back().text.back() == '\n' || runs_.back().text.back() == '\t' || runs_.back().text.back() == ' ')) {
            runs_.back().text.pop_back();
            if (runs_.back().text.empty()) runs_.pop_back();
        }
        if (runs_.empty()) return;
        if (target_.blocks.size() >= maximumBlocks_) Fail("item_limit", "The message body holds more paragraphs than this conversion admits.");
        document::Block block;
        block.runs = std::move(runs_);
        runs_.clear();
        if (heading_) {
            block.kind = document::BlockKind::heading;
            block.level = heading_;
        } else if (item_) {
            block.kind = document::BlockKind::list_item;
            block.level = static_cast<std::uint8_t>(std::min<std::size_t>(lists_.empty() ? 0 : lists_.size() - 1, 8));
            block.ordered = !lists_.empty() && lists_.back();
        }
        target_.blocks.push_back(std::move(block));
        item_ = false;
    }
    // Reads one tag, honouring quoted attribute values; returns the position after it.
    std::size_t tag(std::string_view html, std::size_t at, std::size_t nameAt, bool closing) {
        std::size_t end = nameAt;
        std::string name;
        while (end < html.size() && html[end] != '>' && html[end] != '/' && !Space(html[end])) {
            if (name.size() < 32) name += Lower(html[end]);
            ++end;
        }
        std::string href;
        while (end < html.size() && html[end] != '>') {
            if (Space(html[end]) || html[end] == '/' || html[end] == '=') {
                ++end;
                continue;
            }
            std::string key;
            while (end < html.size() && html[end] != '=' && html[end] != '>' && html[end] != '/' && !Space(html[end])) {
                if (key.size() < 32) key += Lower(html[end]);
                ++end;
            }
            while (end < html.size() && Space(html[end])) ++end;
            if (end >= html.size() || html[end] != '=') continue;
            ++end;
            while (end < html.size() && Space(html[end])) ++end;
            const char quote = end < html.size() && (html[end] == '"' || html[end] == '\'') ? html[end] : '\0';
            if (quote) ++end;
            const auto from = end;
            while (end < html.size() && (quote ? html[end] != quote : html[end] != '>' && !Space(html[end]))) ++end;
            if (name == "a" && key == "href" && href.empty()) href = attribute(html.substr(from, end - from));
            if (quote && end < html.size()) ++end;
        }
        end = std::min(end + 1, html.size());
        if (html[at + 1] == '!' || html[at + 1] == '?') return end;
        if (!closing && OneOf(name, {"script", "style", "title", "template", "noscript"})) {
            if (name != "title" && name != "style") ++counts_["html_elements_not_carried"];
            return skip(html, end, name);
        }
        apply(name, closing, href);
        return end;
    }
    static std::string attribute(std::string_view raw) {
        std::string out;
        for (std::size_t at = 0; at < raw.size() && out.size() < 8192;) {
            if (raw[at] == '&') {
                const auto [code, length] = Reference(raw, at);
                if (length) {
                    if (code >= 0x20) AppendUtf8(out, code);
                    at += length;
                    continue;
                }
            }
            if (static_cast<unsigned char>(raw[at]) >= 0x20) out += raw[at];
            ++at;
        }
        return out;
    }
    // A search bounded by the next '<' at each step, so repeated unclosed elements stay linear.
    static std::size_t skip(std::string_view html, std::size_t at, const std::string& name) {
        for (at = html.find("</", at); at != std::string_view::npos; at = html.find("</", at + 2)) {
            const auto candidate = html.substr(at + 2, name.size());
            if (candidate.size() == name.size() && std::equal(name.begin(), name.end(), candidate.begin(),
                    [](char a, char b) { return a == Lower(b); })) {
                const auto end = html.find('>', at);
                return end == std::string_view::npos ? html.size() : end + 1;
            }
        }
        return html.size();
    }
    void apply(const std::string& name, bool closing, const std::string& href) {
        if (name == "br") {
            pending_ = false;
            text_ += '\n';
        } else if (name == "a") {
            if (pending_ && (!text_.empty() || !runs_.empty())) text_ += ' ';
            pending_ = false;
            endRun();
            link_ = closing ? std::string() : href;
        } else if (name.size() == 2 && name[0] == 'h' && name[1] >= '1' && name[1] <= '6') {
            flush();
            heading_ = closing ? std::uint8_t(0) : static_cast<std::uint8_t>(name[1] - '0');
        } else if (name == "ul" || name == "ol") {
            flush();
            if (!closing && lists_.size() < 64) lists_.push_back(name == "ol");
            else if (closing && !lists_.empty()) lists_.pop_back();
        } else if (name == "li") {
            flush();
            item_ = !closing;
        } else if (name == "td" || name == "th") {
            if (closing) {
                pending_ = false;
                text_ += '\t';
            }
        } else if (name == "pre") {
            flush();
            preformatted_ = !closing;
        } else if (name == "img") {
            if (!closing) ++counts_["html_images_not_carried"];
        } else if (OneOf(name, {"p", "div", "table", "tr", "blockquote", "hr", "body", "html", "head", "section", "article",
                       "header", "footer", "address", "dl", "dt", "dd", "center", "form", "fieldset", "caption"})) {
            flush();
        }
    }

    std::uint64_t maximumBlocks_, bytesLeft_;
    document::Document& target_;
    Counts& counts_;
    std::vector<document::Run> runs_;
    std::string text_, link_;
    std::vector<bool> lists_;
    std::uint8_t heading_ = 0;
    bool pending_ = false, preformatted_ = false, item_ = false;
};
}

void AppendHtmlBlocks(std::string_view html, std::uint64_t maximumBlocks, std::uint64_t maximumBytes,
                      document::Document& target, Counts& counts) {
    Flattener(maximumBlocks, maximumBytes, target, counts).run(html);
}
} // namespace arken::fmt::tnef
