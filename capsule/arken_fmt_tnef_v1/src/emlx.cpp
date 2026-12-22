#include "text.hpp"
#include <algorithm>
#include <charconv>

namespace arken::fmt::tnef {
namespace {
constexpr std::size_t maximumDepth = 64; // property list nesting
bool Space(char c) noexcept { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
bool Digit(char c) noexcept { return c >= '0' && c <= '9'; }
char Lower(char c) noexcept { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

struct Parts {
    std::string_view message, propertyList;
};
// Splits the file at its byte count. Throws; callers that only look use LooksLikeEmlx.
Parts Split(std::string_view text) {
    std::size_t at = 0;
    std::uint64_t count = 0;
    while (at < text.size() && at < 32 && (text[at] == ' ' || text[at] == '\t')) ++at;
    const auto digits = at;
    for (; at < text.size() && Digit(text[at]) && at - digits < 12; ++at) count = count * 10 + static_cast<unsigned>(text[at] - '0');
    if (at == digits) Fail("missing_byte_count", "The file does not start with the message size of an Apple Mail message.");
    while (at < text.size() && at < 64 && (text[at] == ' ' || text[at] == '\t' || text[at] == '\r')) ++at;
    if (at >= text.size()) Fail("truncated", "The Apple Mail message ends after its size line.");
    if (text[at] != '\n') Fail("missing_byte_count", "The file does not start with the message size of an Apple Mail message.");
    ++at;
    if (count > text.size() - at) Fail("truncated", "The message is shorter than the size on its first line.");
    Parts parts;
    parts.message = text.substr(at, static_cast<std::size_t>(count));
    parts.propertyList = text.substr(at + static_cast<std::size_t>(count));
    while (!parts.propertyList.empty() && Space(parts.propertyList.front())) parts.propertyList.remove_prefix(1);
    return parts;
}
// The message must start with a header field: "Name:" in printable ASCII.
bool StartsWithHeader(std::string_view message) {
    if (message.starts_with("From ")) return true; // mbox envelope line kept by an import
    for (std::size_t at = 0; at < message.size() && at < 998; ++at) {
        const char c = message[at];
        if (c == ':') return at > 0;
        if (c <= ' ' || c > '~') return false;
    }
    return false;
}
// Header fields named X-Apple-Content-Length mark MIME parts that Apple Mail stores as separate files.
std::uint64_t ExternalParts(std::string_view message) {
    constexpr std::string_view field = "x-apple-content-length:";
    std::uint64_t count = 0;
    for (std::size_t line = 0; line < message.size();) {
        const auto candidate = message.substr(line, field.size());
        if (candidate.size() == field.size() && std::equal(field.begin(), field.end(), candidate.begin(), [](char a, char b) { return a == Lower(b); })) ++count;
        const auto end = message.find('\n', line);
        if (end == std::string_view::npos) break;
        line = end + 1;
    }
    return count;
}

[[noreturn]] void BadList() { Fail("invalid_property_list", "The property list after the message is not well-formed."); }
std::string Unescaped(std::string_view text) {
    std::string out;
    for (std::size_t at = 0; at < text.size(); ++at) {
        if (text[at] != '&') {
            out += text[at];
            continue;
        }
        const auto end = text.substr(at, 12).find(';');
        if (end == std::string_view::npos) BadList();
        const auto name = text.substr(at + 1, end - 1);
        if (name == "amp") out += '&';
        else if (name == "lt") out += '<';
        else if (name == "gt") out += '>';
        else if (name == "quot") out += '"';
        else if (name == "apos") out += '\'';
        else if (name.size() > 1 && name[0] == '#') {
            const bool hex = name[1] == 'x';
            const auto digits = name.substr(hex ? 2 : 1);
            std::uint32_t value = 0;
            const auto parsed = std::from_chars(digits.data(), digits.data() + digits.size(), value, hex ? 16 : 10);
            if (digits.empty() || parsed.ec != std::errc{} || parsed.ptr != digits.data() + digits.size() || !value || value > 0x10ffff
                || (value >= 0xd800 && value < 0xe000))
                BadList();
            AppendUtf8(out, value);
        } else {
            BadList();
        }
        at += end;
    }
    return out;
}

using Scalars = std::vector<std::pair<std::string, std::string>>; // key -> text of a scalar of the top dictionary
// XML property list: elements only from the property-list vocabulary, one dictionary at the top.
Scalars ReadPropertyList(std::string_view text, std::uint64_t maximumItems) {
    for (std::size_t at = 0; at < text.size();) {
        const auto length = Utf8Step(text, at);
        if (!length || text[at] == '\0') BadList();
        at += length;
    }
    Scalars scalars;
    std::vector<std::string_view> open; // names of the open elements
    std::string key;
    bool haveKey = false, haveDict = false, done = false;
    std::uint64_t items = 0;
    std::size_t at = 0;
    const auto find = [&](std::string_view mark, std::size_t from) {
        const auto found = text.find(mark, from);
        if (found == std::string_view::npos) Fail("truncated", "The property list after the message is cut off.");
        return found;
    };
    const auto value = [&](std::string content) { // a complete value of the top dictionary
        if (open.size() != 2) return;
        if (!haveKey) BadList();
        scalars.emplace_back(std::move(key), std::move(content));
        key.clear();
        haveKey = false;
    };
    while (at < text.size()) {
        if (Space(text[at])) {
            ++at;
            continue;
        }
        if (text[at] != '<') BadList();
        if (text.substr(at, 4) == "<!--") {
            at = find("-->", at + 4) + 3;
            continue;
        }
        const auto end = find(">", at);
        auto tag = text.substr(at + 1, end - at - 1);
        at = end + 1;
        if (tag.empty()) BadList();
        if (done) BadList();
        if (tag[0] == '?') continue;
        if (tag[0] == '!') { // the DOCTYPE; an internal subset would hold '<' and '[' and is rejected
            if (!open.empty() || !tag.starts_with("!DOCTYPE") || tag.find('[') != std::string_view::npos) BadList();
            continue;
        }
        if (++items > maximumItems) Fail("item_limit", "The property list holds more values than this conversion admits.");
        if (tag[0] == '/') {
            tag.remove_prefix(1);
            while (!tag.empty() && Space(tag.back())) tag.remove_suffix(1);
            if (open.empty() || open.back() != tag) BadList();
            open.pop_back();
            if (tag == "plist") done = true;
            else value("");
            continue;
        }
        const bool empty = tag.back() == '/';
        if (empty) tag.remove_suffix(1);
        const auto name = tag.substr(0, std::min(tag.find_first_of(" \t\r\n"), tag.size()));
        if (open.empty()) {
            if (name != "plist" || empty) BadList();
            open.push_back(name);
            continue;
        }
        if (open.size() == 1) {
            if (name != "dict" || haveDict) BadList();
            haveDict = true;
            if (!empty) open.push_back(name);
            continue;
        }
        if (name == "dict" || name == "array") {
            if (open.size() == 2 && !haveKey) BadList();
            if (empty) {
                value("");
                continue;
            }
            if (open.size() >= maximumDepth) Fail("depth_limit", "The property list is nested deeper than this conversion admits.");
            open.push_back(name);
            continue;
        }
        if (name == "true" || name == "false") {
            if (!empty) BadList();
            value(std::string(name));
            continue;
        }
        if (name != "key" && name != "string" && name != "integer" && name != "real" && name != "date" && name != "data") BadList();
        std::string content;
        if (!empty) {
            const auto close = find("<", at);
            content = Unescaped(text.substr(at, close - at));
            const auto closeEnd = find(">", close);
            auto closing = text.substr(close + 1, closeEnd - close - 1);
            while (!closing.empty() && Space(closing.back())) closing.remove_suffix(1);
            if (closing.empty() || closing[0] != '/' || closing.substr(1) != name) BadList();
            at = closeEnd + 1;
        }
        if (name != "key") {
            value(std::move(content));
        } else if (open.size() == 2) {
            if (haveKey) BadList();
            key = std::move(content);
            haveKey = true;
        }
    }
    if (!done) Fail("truncated", "The property list after the message is cut off.");
    if (!haveDict || haveKey) BadList();
    return scalars;
}
std::optional<std::uint64_t> Integer(const std::string& text) {
    std::uint64_t value = 0;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    if (text.empty() || parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size()) return std::nullopt;
    return value;
}
// The well-attested bits of Apple Mail's undocumented message flags. Others (bit 6, "draft", is set on
// received mail by current versions) stay in the raw number and in metadata.plist.
void DescribeFlags(std::uint64_t flags, registry::Report& report) {
    constexpr std::pair<std::string_view, unsigned> bits[] = {{"flag_read", 0}, {"flag_deleted", 1}, {"flag_answered", 2},
        {"flag_flagged", 4}, {"flag_forwarded", 8}, {"flag_redirected", 9}, {"flag_junk", 24}, {"flag_not_junk", 25}};
    report.push_back({"flags", std::to_string(flags)});
    for (const auto& [name, bit] : bits) report.push_back({std::string(name), (flags >> bit) & 1 ? "true" : "false"});
    report.push_back({"flag_attachment_count", std::to_string((flags >> 10) & 63)});
}
}

bool LooksLikeEmlx(Bytes bytes) noexcept {
    try {
        const auto parts = Split(AsText(bytes));
        return StartsWithHeader(parts.message) && (parts.propertyList.starts_with("<?xml") || parts.propertyList.starts_with("<plist")
            || parts.propertyList.starts_with("<!DOCTYPE plist"));
    } catch (...) {
        return false;
    }
}

ArchiveResult ReadEmlx(Bytes source, const Limits& limits) {
    return Guarded<ArchiveResult>([&](ArchiveResult& result) {
        if (source.size() > limits.maximumSourceBytes) Fail("source_limit", "The message is larger than this conversion admits.");
        const auto parts = Split(AsText(source));
        if (!StartsWithHeader(parts.message)) Fail("invalid_message", "The counted bytes do not start with a mail header.");
        if (parts.propertyList.empty()) Fail("truncated", "The property list that ends every Apple Mail message is missing.");
        if (parts.propertyList.starts_with("bplist")) Fail("unsupported_property_list", "Binary property lists after the message are not supported.");
        if (limits.maximumItems < 2) Fail("item_limit", "The message holds more files than this conversion admits.");
        if (parts.message.size() + parts.propertyList.size() > limits.maximumModelBytes) Fail("model_limit", "The message is larger than this conversion admits.");
        const auto scalars = ReadPropertyList(parts.propertyList, limits.maximumItems);

        auto& entries = result.value.entries;
        entries.resize(2);
        entries[0].path = "message.eml";
        entries[1].path = "metadata.plist";
        const auto copy = [](std::string_view text) {
            const auto bytes = std::as_bytes(std::span(text));
            return std::vector<std::byte>(bytes.begin(), bytes.end());
        };
        entries[0].data = copy(parts.message);
        entries[1].data = copy(parts.propertyList);

        auto& report = result.report;
        report.push_back({"message_bytes", std::to_string(parts.message.size())});
        report.push_back({"property_list_bytes", std::to_string(parts.propertyList.size())});
        report.push_back({"property_list_values", std::to_string(scalars.size())});
        // A repeated key counts once, with its last value, as property-list readers do.
        for (const std::string_view name : {"flags", "date-received", "date-last-viewed"}) {
            const auto found = std::find_if(scalars.rbegin(), scalars.rend(), [&](const auto& item) { return item.first == name; });
            if (found == scalars.rend()) continue;
            const auto& text = found->second;
            const auto number = Integer(text);
            if (!number) continue;
            if (name == "flags") {
                DescribeFlags(*number, report);
            } else if (name == "date-received" && *number && *number < 253'402'300'800ull) { // before the year 10000
                report.push_back({"date_received", text});
                entries[0].hasModified = true;
                entries[0].modifiedUnixSeconds = static_cast<std::int64_t>(*number);
            } else if (name == "date-last-viewed" && *number < 253'402'300'800ull) {
                report.push_back({"date_last_viewed", text});
            }
        }
        // A ".partial.emlx" keeps the content of these parts in files next to it.
        if (const auto external = ExternalParts(parts.message)) report.push_back({"parts_stored_outside_the_message", std::to_string(external)});
    });
}
} // namespace arken::fmt::tnef
