#include "rst.hpp"
#include <array>

namespace arken::fmt::markupr::detail {
namespace {
bool openPunctuation(char32_t c) {
    return c == '\'' || c == '"' || c == '(' || c == '[' || c == '{' || c == '<' || c == '-' || c == '/' || c == ':';
}
bool wide(char32_t c) { // non-ASCII white space, dashes, quotes and brackets
    return c == 0xA0 || c == 0xA1 || c == 0xA7 || c == 0xAB || c == 0xB6 || c == 0xB7 || c == 0xBB || c == 0xBF || (c >= 0x2000 && c <= 0x2027 && c != 0x200B)
        || (c >= 0x202F && c <= 0x205F) || (c >= 0x3000 && c <= 0x3003) || (c >= 0x3008 && c <= 0x3011) || (c >= 0x3014 && c <= 0x301F)
        || (c >= 0xFF01 && c <= 0xFF0F) || (c >= 0xFF1A && c <= 0xFF1F) || c == 0xFF3B || c == 0xFF3D || (c >= 0xFF5B && c <= 0xFF65);
}
}
bool Rst::opens(sv s, std::size_t at, std::size_t length) {
    if (at + length >= s.size() || space(s[at + length]) || begins(s.substr(at + length), "\xC2\xA0")) return false;
    if (!at) return true;
    const auto before = decodeBefore(s, at);
    if (before == ' ' || before == '\n') return true;
    if (!openPunctuation(before) && !wide(before)) return false;
    const char next = s[at + length];
    const char close = before == '\'' ? '\'' : before == '"' ? '"' : before == '(' ? ')' : before == '[' ? ']' : before == '{' ? '}' : before == '<' ? '>' : '\0';
    return !close || next != close;
}
bool Rst::closes(sv s, std::size_t at, std::size_t length) {
    if (!at || space(s[at - 1])) return false;
    const auto next = at + length;
    if (next >= s.size() || space(s[next])) return true;
    if (!high(s[next])) return sv("'\")]}>-/\\:.,;!?").find(s[next]) != npos;
    std::size_t size = 0;
    return wide(decodeAt(s, next, size));
}
std::string Rst::normalized(sv name) {
    std::string out;
    for (std::size_t i = 0; i < name.size(); ++i) {
        if (name[i] == '\\' && i + 1 < name.size()) out += lower(name[++i]);
        else if (space(name[i])) {
            if (!out.empty() && out.back() != ' ') out += ' ';
        } else out += lower(name[i]);
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}
bool Rst::resolve(sv name, std::string& target) const {
    auto key = normalized(name);
    for (int hop = 0; hop < 8; ++hop) {
        const auto it = targets_.find(key);
        if (it == targets_.end() || it->second.empty()) return false;
        if (it->second.back() != '_') {
            target = it->second;
            return true;
        }
        key = normalized(sv(it->second).substr(0, it->second.size() - 1));
    }
    return false;
}
void Rst::refer(Runs& out, sv text, sv name) {
    std::string target;
    if (resolve(name, target)) {
        Style style;
        style.link = target;
        ++b.c.links;
        b.put(out, text, style);
    } else {
        ++b.c.internalLinksFlattened;
        b.put(out, text, {});
    }
}
namespace {
std::string unescaped(sv s) {
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            ++i;
            if (!space(s[i])) out += s[i];
        } else out += s[i];
    }
    return out;
}
}
// `...` with an optional role before or after it, or a reference mark behind it.
bool Rst::phrase(Runs& out, sv s, std::size_t& at, sv role) {
    if (at + 1 >= s.size() || space(s[at + 1])) return false;
    std::size_t end = at + 1;
    std::size_t after = 0;
    sv suffix, trailing;
    for (;; ++end) {
        while (end < s.size() && s[end] != '`') {
            b.work(1);
            end += s[end] == '\\' && end + 1 < s.size() ? 2 : 1;
        }
        if (end >= s.size()) return false;
        if (end == at + 1 || space(s[end - 1])) continue;
        after = end + 1;
        suffix = trailing = {};
        if (begins(s.substr(after), "__")) suffix = s.substr(after, 2);
        else if (begins(s.substr(after), "_")) suffix = s.substr(after, 1);
        else if (role.empty() && after < s.size() && s[after] == ':') {
            auto k = after + 1;
            while (k < s.size() && (alnum(s[k]) || s[k] == '-' || s[k] == '_' || s[k] == '.' || s[k] == '+' || s[k] == ':')) ++k;
            if (k > after + 2 && s[k - 1] == ':') trailing = s.substr(after + 1, k - after - 2);
        }
        const auto length = 1 + suffix.size() + (trailing.empty() ? 0 : trailing.size() + 2);
        if (closes(s, end, length)) {
            after = end + length;
            break;
        }
        if (!trailing.empty() && closes(s, end, 1)) {
            trailing = {};
            break;
        }
    }
    if (role.empty()) role = trailing;
    const auto content = s.substr(at + 1, end - at - 1);
    // `text <target>`: an embedded address or alias.
    sv label = content, target;
    if (content.back() == '>') {
        const auto open = content.rfind('<');
        if (open != npos && (!open || space(content[open - 1])) && open + 2 < content.size()) {
            label = trimRight(content.substr(0, open));
            target = content.substr(open + 1, content.size() - open - 2);
        }
    }
    if (!suffix.empty() && role.empty()) {
        if (target.empty()) {
            if (suffix.size() == 2) {
                std::string address;
                const bool known = nextAnonymous_ < anonymous_.size();
                if (known) address = anonymous_[nextAnonymous_];
                ++nextAnonymous_;
                if (known && address.size() > 1 && address.back() == '_') {
                    refer(out, unescaped(content), sv(address).substr(0, address.size() - 1));
                } else if (known && !address.empty()) {
                    Style style;
                    style.link = address;
                    ++b.c.links;
                    b.put(out, unescaped(content), style);
                } else {
                    ++b.c.internalLinksFlattened;
                    b.put(out, unescaped(content), {});
                }
            } else refer(out, unescaped(content), content);
        } else {
            std::string address;
            for (const char c : unescaped(target))
                if (!space(c)) address += c;
            const auto text = label.empty() ? std::string(address) : unescaped(label);
            if (address.size() > 1 && address.back() == '_' && target[target.size() - 2] != '\\') {
                if (address.front() == '`') address = address.substr(1, address.size() - (address.size() > 2 ? 3 : 2)) + "_";
                refer(out, text, sv(address).substr(0, address.size() - 1));
            } else {
                if (address.find('@') != npos && address.find_first_of(":/") == npos) address.insert(0, "mailto:");
                if (suffix.size() == 1 && !label.empty() && targets_.size() < 1'000'000) targets_.try_emplace(normalized(label), address);
                Style style;
                style.link = address;
                ++b.c.links;
                b.put(out, text, style);
            }
        }
        at = after;
        return true;
    }
    Style style;
    if (role == "strong") style.bold = true;
    else if (role == "emphasis") style.italic = true;
    else if (role == "code" || role == "literal") ++b.c.inlineCodeFlattened;
    else ++b.c.stylesDropped;
    if (same(role, "pep") || same(role, "rfc")) b.put(out, same(role, "pep") ? "PEP " : "RFC ", style);
    // Cross reference roles show their title; the target inside the project is not an address.
    if (!role.empty() && !target.empty() && !label.empty()) {
        ++b.c.internalLinksFlattened;
        b.put(out, unescaped(label), style);
    } else b.put(out, role == "math" || role == "code" || role == "literal" ? std::string(content) : unescaped(content), style);
    at = after;
    return true;
}
Runs Rst::inlineRuns(sv text) {
    Runs out;
    inlineInto(out, text, 0);
    return out;
}
void Rst::inlineInto(Runs& out, sv s, unsigned depth) {
    // First position from which a closing mark is known to be missing, per mark.
    std::array<std::size_t, 6> missing;
    missing.fill(npos);
    const auto find = [&](std::size_t slot, sv mark, std::size_t from, bool escapes) -> std::size_t {
        if (from >= missing[slot]) return npos;
        for (std::size_t i = from; i + mark.size() <= s.size();) {
            b.work(1);
            if (escapes && s[i] == '\\') {
                i += 2;
                continue;
            }
            if (s[i] == mark[0] && begins(s.substr(i), mark) && closes(s, i, mark.size())) return i;
            ++i;
        }
        missing[slot] = from;
        return npos;
    };
    std::string plain;
    const auto flush = [&] {
        b.put(out, plain, {});
        plain.clear();
    };
    std::size_t i = 0;
    while (i < s.size()) {
        b.work(1);
        const char c = s[i];
        if (c == '\\' && i + 1 < s.size()) {
            std::size_t size = 1;
            (void)decodeAt(s, i + 1, size);
            if (!space(s[i + 1])) plain += s.substr(i + 1, size);
            i += 1 + size;
            continue;
        }
        if (c == '*') {
            const bool strong = i + 1 < s.size() && s[i + 1] == '*';
            const std::size_t length = strong ? 2 : 1;
            if (opens(s, i, length)) {
                const auto end = find(strong ? 0 : 1, strong ? "**" : "*", i + length + (s[i + length] == '\\' ? 2 : 1), true);
                if (end != npos) {
                    flush();
                    Style style;
                    (strong ? style.bold : style.italic) = true;
                    b.put(out, unescaped(s.substr(i + length, end - i - length)), style);
                    i = end + length;
                    continue;
                }
                ++b.c.unclosedMarkup;
            }
            plain.append(length, '*');
            i += length;
            continue;
        }
        if (c == '`') {
            if (i + 1 < s.size() && s[i + 1] == '`') {
                if (opens(s, i, 2)) {
                    const auto end = find(2, "``", i + 3, false);
                    if (end != npos) {
                        flush();
                        ++b.c.inlineCodeFlattened;
                        b.put(out, s.substr(i + 2, end - i - 2), {});
                        i = end + 2;
                        continue;
                    }
                    ++b.c.unclosedMarkup;
                }
                plain += "``";
                i += 2;
                continue;
            }
            if (opens(s, i, 1) && i < missing[3]) {
                flush();
                if (phrase(out, s, i, {})) continue;
                missing[3] = i;
                ++b.c.unclosedMarkup;
            }
            plain += c;
            ++i;
            continue;
        }
        if (c == ':' && i + 2 < s.size() && alpha(s[i + 1]) && opens(s, i, 1)) {
            auto end = i + 1;
            while (end < s.size() && end - i < 64 && (alnum(s[end]) || s[end] == '-' || s[end] == '_' || s[end] == '.' || s[end] == '+' || s[end] == ':')) ++end;
            if (end + 1 < s.size() && s[end] == '`' && s[end - 1] == ':' && i < missing[3]) {
                flush();
                auto at = end;
                if (phrase(out, s, at, s.substr(i + 1, end - i - 2))) {
                    i = at;
                    continue;
                }
                if (!space(s[end + 1])) missing[3] = i; // otherwise the mark did not open anything
                ++b.c.unclosedMarkup;
            }
            plain += c;
            ++i;
            continue;
        }
        if (c == '_' && i + 1 < s.size() && s[i + 1] == '`' && opens(s, i, 2)) {
            const auto end = find(4, "`", i + (s[i + 2] == '\\' ? 4 : 3), true);
            if (end != npos) {
                ++b.c.anchorsDropped;
                plain += unescaped(s.substr(i + 2, end - i - 2));
                i = end + 1;
                continue;
            }
        }
        if (c == '|' && opens(s, i, 1) && !(i + 1 < s.size() && s[i + 1] == '|')) {
            auto end = i + 1;
            while (end < s.size() && end - i < 256 && s[end] != '|') end += s[end] == '\\' ? 2 : 1;
            if (end < s.size() && s[end] == '|' && end > i + 1 && !space(s[end - 1])) {
                const auto name = s.substr(i + 1, end - i - 1);
                std::size_t suffix = 0;
                while (suffix < 2 && end + 1 + suffix < s.size() && s[end + 1 + suffix] == '_') ++suffix;
                const auto it = substitutions_.find(normalized(name));
                if (it != substitutions_.end() && closes(s, end, 1 + suffix) && depth < 4) {
                    flush();
                    std::string address = it->second.link;
                    if (suffix == 1) (void)resolve(name, address);
                    else if (suffix == 2) {
                        if (nextAnonymous_ < anonymous_.size()) address = anonymous_[nextAnonymous_];
                        ++nextAnonymous_;
                    }
                    if (it->second.image) ++b.c.imagesReplaced;
                    if (!address.empty()) {
                        Runs parts;
                        if (it->second.image) b.put(parts, it->second.text, {});
                        else inlineInto(parts, it->second.text, depth + 1);
                        ++b.c.links;
                        for (const auto& part : parts) {
                            Style style;
                            style.bold = part.bold;
                            style.italic = part.italic;
                            style.link = address;
                            b.put(out, part.text, style);
                        }
                    } else if (it->second.image) b.put(out, it->second.text, {});
                    else inlineInto(out, it->second.text, depth + 1);
                    i = end + 1 + suffix;
                    continue;
                }
            }
        }
        if (c == '[' && opens(s, i, 1)) {
            const auto end = s.substr(i, 80).find(']');
            if (end != npos && end > 1 && i + end + 1 < s.size() && s[i + end + 1] == '_' && closes(s, i + end, 2)) {
                plain += s.substr(i, end + 1);
                ++b.c.internalLinksFlattened;
                i += end + 2;
                continue;
            }
        }
        if ((alnum(c) || high(c)) && !wordBefore(s, i)) {
            if (const auto length = scheme(s, i)) {
                const auto end = addressEnd(s, i, "\\");
                if (end > i + length) {
                    flush();
                    Style style;
                    style.link = s.substr(i, end - i);
                    ++b.c.links;
                    b.put(out, style.link, style);
                    i = end;
                    continue;
                }
            }
            auto end = i;
            std::size_t size = 1;
            while (end < s.size()) {
                if (wordAt(s, end)) {
                    (void)decodeAt(s, end, size);
                    end += size;
                } else if (sv("-._+:").find(s[end]) != npos && wordAt(s, end + 1)) ++end;
                else break;
            }
            if (end == i) { // non-ASCII punctuation
                (void)decodeAt(s, i, size);
                plain += s.substr(i, size);
                i += size;
                continue;
            }
            b.work(end - i);
            const auto word = s.substr(i, end - i);
            std::size_t marks = 0;
            while (marks < 3 && end + marks < s.size() && s[end + marks] == '_') ++marks;
            if ((marks == 1 || marks == 2) && opens(s, i, 0) && closes(s, end, marks)) {
                flush();
                if (marks == 1) refer(out, word, word);
                else {
                    Style style;
                    if (nextAnonymous_ < anonymous_.size()) style.link = anonymous_[nextAnonymous_];
                    ++nextAnonymous_;
                    if (style.link.empty()) ++b.c.internalLinksFlattened;
                    else ++b.c.links;
                    b.put(out, word, style);
                }
                i = end + marks;
                continue;
            }
            if (end < s.size() && s[end] == '@' && opens(s, i, 0)) {
                const auto stop = addressEnd(s, end + 1, "\\@()[]{}/:");
                if (stop > end + 3 && s.substr(end + 1, stop - end - 1).find('.') != npos && alnum(s[end + 1])) {
                    flush();
                    const auto address = "mailto:" + std::string(s.substr(i, stop - i));
                    Style style;
                    style.link = address;
                    ++b.c.links;
                    b.put(out, s.substr(i, stop - i), style);
                    i = stop;
                    continue;
                }
            }
            plain += word;
            i = end;
            continue;
        }
        plain += c;
        ++i;
    }
    flush();
}
} // namespace arken::fmt::markupr::detail
