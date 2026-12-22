#include "detail.hpp"
#include <algorithm>
#include <map>
#include <new>
#include <set>

namespace arken::fmt::msg {
namespace {
using namespace detail;
namespace doc = arken::document::v1;
namespace models = arken::file_conversion::v1::models;

constexpr std::string_view propertyStream = "__properties_version1.0", namedStorage = "__nameid_version1.0";
constexpr std::string_view valuePrefix = "__substg1.0_", recipientPrefix = "__recip_version1.0_", attachmentPrefix = "__attach_version1.0_";

// Property identifiers ([MS-OXPROPS]).
enum Id : std::uint32_t {
    messageClass = 0x001a, subject = 0x0037, submitTime = 0x0039, subjectPrefix = 0x003d, representingName = 0x0042,
    representingType = 0x0064, representingEmail = 0x0065, conversationTopic = 0x0070, transportHeaders = 0x007d,
    recipientType = 0x0c15, senderName = 0x0c1a, senderType = 0x0c1e, senderEmail = 0x0c1f, displayBcc = 0x0e02,
    displayCc = 0x0e03, displayTo = 0x0e04, deliveryTime = 0x0e06, normalizedSubject = 0x0e1d, bodyPlain = 0x1000,
    bodyRtf = 0x1009, bodyHtml = 0x1013, displayName = 0x3001, emailAddress = 0x3003, creationTime = 0x3007,
    modificationTime = 0x3008, attachData = 0x3701, attachExtension = 0x3703, attachShortName = 0x3704,
    attachMethod = 0x3705, attachLongName = 0x3707, attachMime = 0x370e, attachContentId = 0x3712, smtpAddress = 0x39fe,
    internetCodePage = 0x3fde, localeId = 0x3ff1, messageCodePage = 0x3ffd, senderSmtp = 0x5d01, representingSmtp = 0x5d02,
    recipientDisplayName = 0x5ff6, attachHidden = 0x7ffe
};
constexpr std::uint32_t carried[] = {messageClass, subject, submitTime, subjectPrefix, representingName, representingType,
    representingEmail, conversationTopic, senderName, senderType, senderEmail, displayBcc, displayCc, displayTo,
    deliveryTime, normalizedSubject, bodyPlain, internetCodePage, localeId, messageCodePage, senderSmtp, representingSmtp};
enum Type : std::uint32_t { typeInteger = 3, typeBoolean = 11, typeObject = 13, typeAnsi = 0x1e, typeUnicode = 0x1f, typeTime = 0x40, typeBinary = 0x102 };

struct Context {
    const cfb::File& file;
    Budget& budget;
    std::uint64_t replaced = 0;
    std::uint32_t codePage = 1252;
};

std::vector<std::byte> ReadEntry(Context& context, std::uint32_t entry) {
    const auto& info = context.file.entries()[entry];
    if (info.kind != cfb::EntryKind::stream) throw Error{"corrupt_property", "A message property is stored as a storage instead of a stream."};
    if (info.size > context.file.sourceBytes()) throw Error{"corrupt_chain", "A message property declares more bytes than the file holds."};
    context.budget.charge(info.size);
    auto read = context.file.read(entry);
    if (!read) throw Error{cfb::ErrorCode(read.error), cfb::ErrorMessage(read.error)};
    return std::move(read.bytes);
}
std::uint64_t Little(Bytes in, std::size_t at, unsigned width) {
    std::uint64_t value = 0;
    for (unsigned i = 0; i < width; ++i) value |= std::to_integer<std::uint64_t>(in[at + i]) << (8 * i);
    return value;
}
bool StartsWith(std::string_view text, std::string_view prefix) { return SameText(text.substr(0, prefix.size()), prefix); }
std::optional<std::uint32_t> Hex(std::string_view text) {
    if (text.empty() || text.size() > 8) return std::nullopt;
    std::uint32_t value = 0;
    for (const char c : text) {
        const int digit = c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (digit < 0) return std::nullopt;
        value = value << 4 | static_cast<std::uint32_t>(digit);
    }
    return value;
}

// The properties of one message, recipient or attachment storage.
class Properties {
public:
    // headerBytes: 32 for a message file, 24 for an embedded message, 8 for a recipient or attachment.
    Properties(Context& context, std::uint32_t storage, std::size_t headerBytes) : context_(context) {
        for (const auto child : context.file.entries()[storage].children) {
            const std::string_view name = context.file.entries()[child].name;
            if (StartsWith(name, valuePrefix) && name.size() == valuePrefix.size() + 8) {
                if (const auto tag = Hex(name.substr(valuePrefix.size()))) streams_.emplace(*tag, child);
            } else if (SameText(name, propertyStream)) {
                const auto bytes = ReadEntry(context, child);
                if (bytes.size() < headerBytes) throw Error{"truncated_properties", "The message property list ends early."};
                for (std::size_t at = headerBytes; at + 16 <= bytes.size(); at += 16)
                    fixed_.emplace(static_cast<std::uint32_t>(Little(bytes, at, 4)), Little(bytes, at + 8, 8));
                partial_ = (bytes.size() - headerBytes) % 16 != 0;
            }
        }
    }
    [[nodiscard]] std::optional<std::uint64_t> value(std::uint32_t id, std::uint32_t type) const {
        const auto found = fixed_.find(id << 16 | type);
        return found == fixed_.end() ? std::nullopt : std::optional(found->second);
    }
    [[nodiscard]] std::uint32_t integer(std::uint32_t id, std::uint32_t fallback) const {
        const auto found = value(id, typeInteger);
        return found ? static_cast<std::uint32_t>(*found) : fallback;
    }
    [[nodiscard]] std::uint32_t entry(std::uint32_t id, std::uint32_t type) const {
        const auto found = streams_.find(id << 16 | type);
        return found == streams_.end() ? cfb::noEntry : found->second;
    }
    // The property list gives this property a content, but no stream holds it.
    [[nodiscard]] bool lost(std::uint32_t id) const {
        bool content = false;
        for (const auto type : {typeUnicode, typeAnsi, typeBinary, typeObject}) {
            if (streams_.count(id << 16 | type)) return false;
            const std::uint32_t terminator = type == typeUnicode ? 2 : type == typeAnsi ? 1 : 0;
            content = content || static_cast<std::uint32_t>(value(id, type).value_or(0)) > terminator;
        }
        return content;
    }
    void require(std::uint32_t id) const {
        if (lost(id)) throw Error{"corrupt_property", "The message lists a property whose content is not in the file."};
    }
    [[nodiscard]] bool declared(std::uint32_t id, std::uint32_t type) const { return fixed_.count(id << 16 | type) != 0; }
    // Unicode first, then the 8-bit form in the message's code page. Trailing NULs are padding.
    [[nodiscard]] std::optional<std::string> text(std::uint32_t id) const {
        auto from = entry(id, typeUnicode);
        const bool wide = from != cfb::noEntry;
        if (!wide) from = entry(id, typeAnsi);
        if (from == cfb::noEntry) return std::nullopt;
        const auto bytes = ReadEntry(context_, from);
        context_.budget.charge(bytes.size() * 3 / 2);
        auto page = wide ? utf16Page : context_.codePage;
        if (page == utf16Page && !wide) page = 1252;
        auto out = DecodeText(bytes, page, context_.replaced);
        while (!out.empty() && out.back() == '\0') out.pop_back();
        return out;
    }
    // Every distinct property that no part of the output uses.
    [[nodiscard]] std::uint64_t others() const {
        std::set<std::uint32_t> ids;
        for (const auto& [tag, value] : fixed_) ids.insert(tag >> 16);
        for (const auto& [tag, value] : streams_) ids.insert(tag >> 16);
        for (const auto id : carried) ids.erase(id);
        return ids.size();
    }
    [[nodiscard]] bool empty() const { return fixed_.empty() && streams_.empty(); }
    [[nodiscard]] bool partial() const { return partial_; }

private:
    Context& context_;
    std::map<std::uint32_t, std::uint32_t> streams_;
    std::map<std::uint32_t, std::uint64_t> fixed_;
    bool partial_ = false;
};

// One line of display text: control characters and line breaks become spaces, runs of blanks collapse.
std::string Line(std::string_view in) {
    std::string out;
    for (std::size_t i = 0; i < in.size(); ++i) {
        const auto c = static_cast<unsigned char>(in[i]);
        const bool c1 = c == 0xc2 && i + 1 < in.size() && static_cast<unsigned char>(in[i + 1]) < 0xa0;
        if (c <= 0x20 || c == 0x7f || c1) {
            if (!out.empty() && out.back() != ' ') out.push_back(' ');
            i += c1;
        } else {
            out.push_back(in[i]);
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}
std::string LineOf(const Properties& properties, std::uint32_t id) {
    const auto value = properties.text(id);
    return value ? Line(*value) : std::string();
}

std::string Digits(std::uint64_t value, std::size_t width) {
    auto text = std::to_string(value);
    return text.size() < width ? std::string(width - text.size(), '0') + text : text;
}
std::string FormatTime(std::int64_t unixSeconds) {
    const auto days = (unixSeconds >= 0 ? unixSeconds : unixSeconds - 86399) / 86400;
    const auto rest = static_cast<std::uint64_t>(unixSeconds - days * 86400);
    // Civil date from a day count (proleptic Gregorian, eras of 400 years).
    const auto shifted = days + 719468;
    const auto era = (shifted >= 0 ? shifted : shifted - 146096) / 146097;
    const auto dayOfEra = static_cast<std::uint64_t>(shifted - era * 146097);
    const auto yearOfEra = (dayOfEra - dayOfEra / 1460 + dayOfEra / 36524 - dayOfEra / 146096) / 365;
    const auto dayOfYear = dayOfEra - (365 * yearOfEra + yearOfEra / 4 - yearOfEra / 100);
    const auto m = (5 * dayOfYear + 2) / 153;
    const auto month = m < 10 ? m + 3 : m - 9;
    const auto year = yearOfEra + static_cast<std::uint64_t>(era) * 400 + (month <= 2);
    return Digits(year, 4) + '-' + Digits(month, 2) + '-' + Digits(dayOfYear - (153 * m + 2) / 5 + 1, 2) + 'T' + Digits(rest / 3600, 2)
        + ':' + Digits(rest / 60 % 60, 2) + ':' + Digits(rest % 60, 2) + 'Z';
}
// FILETIME to Unix seconds. Zero and the "no date" value of Outlook (year 4501 and later) are absent.
std::optional<std::int64_t> UnixTime(std::optional<std::uint64_t> fileTime) {
    constexpr std::uint64_t none = 0x0cb34557a3dd4000ull;
    if (!fileTime || !*fileTime || *fileTime >= none) return std::nullopt;
    return static_cast<std::int64_t>(*fileTime / 10'000'000) - 11'644'473'600;
}
// RFC 5322 date ("Fri, 06 Jul 2007 01:27:17 -0400"), also with a two-digit year or a zone name.
std::optional<std::int64_t> HeaderTime(std::string_view text) {
    if (const auto comma = text.find(','); comma != text.npos) text.remove_prefix(comma + 1);
    std::vector<std::string_view> words;
    for (std::size_t i = 0; i < text.size() && words.size() < 5;) {
        while (i < text.size() && text[i] == ' ') ++i;
        const auto from = i;
        while (i < text.size() && text[i] != ' ') ++i;
        if (i > from) words.push_back(text.substr(from, i - from));
    }
    const auto number = [](std::string_view digits, std::int64_t& out) {
        if (digits.empty() || digits.size() > 4) return false;
        out = 0;
        for (const char c : digits) {
            if (c < '0' || c > '9') return false;
            out = out * 10 + (c - '0');
        }
        return true;
    };
    if (words.size() < 4) return std::nullopt;
    static constexpr std::string_view months[] = {"jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec"};
    std::int64_t day = 0, year = 0, hour = 0, minute = 0, second = 0, month = 0;
    for (std::int64_t i = 0; i < 12; ++i)
        if (SameText(words[1], months[i])) month = i + 1;
    const auto clock = words[3];
    if (!month || !number(words[0], day) || !number(words[2], year) || clock.size() < 4) return std::nullopt;
    const auto first = clock.find(':');
    if (first == clock.npos) return std::nullopt;
    const auto next = clock.find(':', first + 1);
    if (!number(clock.substr(0, first), hour) || !number(clock.substr(first + 1, next == clock.npos ? next : next - first - 1), minute)) return std::nullopt;
    if (next != clock.npos && !number(clock.substr(next + 1), second)) return std::nullopt;
    if (words[2].size() == 2) year += year < 50 ? 2000 : 1900;
    static constexpr std::int64_t lengths[] = {31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    const bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
    if (day < 1 || day > lengths[month - 1] || (month == 2 && day == 29 && !leap) || year < 1900 || hour > 23 || minute > 59 || second > 60)
        return std::nullopt;
    std::int64_t zone = 0; // minutes east of UTC
    if (words.size() > 4) {
        const auto word = words[4];
        std::int64_t digits = 0;
        if (word.size() == 5 && (word[0] == '+' || word[0] == '-') && number(word.substr(1), digits))
            zone = (digits / 100 * 60 + digits % 100) * (word[0] == '-' ? -1 : 1);
        else if (SameText(word, "EST") || SameText(word, "CDT")) zone = -300;
        else if (SameText(word, "EDT")) zone = -240;
        else if (SameText(word, "CST") || SameText(word, "MDT")) zone = -360;
        else if (SameText(word, "MST") || SameText(word, "PDT")) zone = -420;
        else if (SameText(word, "PST")) zone = -480;
        else if (!SameText(word, "GMT") && !SameText(word, "UT") && !SameText(word, "UTC") && !SameText(word, "Z")) return std::nullopt;
    }
    const auto y = month <= 2 ? year - 1 : year;
    const auto era = y / 400, yearOfEra = y - era * 400;
    const auto dayOfYear = (153 * (month > 2 ? month - 3 : month + 9) + 2) / 5 + day - 1;
    const auto days = era * 146097 + yearOfEra * 365 + yearOfEra / 4 - yearOfEra / 100 + dayOfYear - 719468;
    return days * 86400 + hour * 3600 + minute * 60 + second - zone * 60;
}
// Unfolded, decoded value of the first header field with this name.
std::string HeaderField(std::string_view headers, std::string_view name, std::uint64_t& replaced) {
    for (std::size_t at = 0; at < headers.size();) {
        auto end = std::min(headers.find('\n', at), headers.size());
        const auto line = headers.substr(at, end - at);
        if (line.size() > name.size() && line[name.size()] == ':' && SameText(line.substr(0, name.size()), name)) {
            std::string value(line.substr(name.size() + 1));
            while (end + 1 < headers.size() && (headers[end + 1] == ' ' || headers[end + 1] == '\t')) {
                const auto from = end + 1;
                end = std::min(headers.find('\n', from), headers.size());
                value += headers.substr(from, end - from);
            }
            return Line(DecodeHeaderWords(Line(value), replaced));
        }
        at = end + 1;
    }
    return {};
}

struct Address {
    std::string name, address; // address: SMTP when known, else the stored one
    bool exchange = false;     // address is a directory name, not an e-mail address
};
std::string Show(const Address& who) {
    if (who.address.empty() || (who.exchange && !who.name.empty())) return who.name;
    if (who.name.empty() || SameText(who.name, who.address)) return who.address;
    std::string_view name = who.name;
    if (name.size() > 2 && ((name.front() == '\'' && name.back() == '\'') || (name.front() == '"' && name.back() == '"')))
        name = name.substr(1, name.size() - 2);
    if (SameText(name, who.address)) return who.address;
    const auto bracketed = " <" + who.address + ">";
    if (who.name.size() >= bracketed.size() && SameText(std::string_view(who.name).substr(who.name.size() - bracketed.size()), bracketed))
        return who.name; // the display name already ends with the address
    return who.name + bracketed;
}
bool HasAt(std::string_view text) { return text.find('@') != text.npos; }
Address MakeAddress(std::string name, std::initializer_list<std::string> candidates) {
    Address out;
    out.name = std::move(name);
    for (const auto& candidate : candidates)
        if (out.address.empty() && HasAt(candidate) && !StartsWith(candidate, "/o=")) out.address = candidate;
    if (!out.address.empty()) return out;
    if (HasAt(out.name)) return out; // the display name already is the address
    for (const auto& candidate : candidates)
        if (out.address.empty() && !candidate.empty()) out.address = candidate;
    out.exchange = !out.address.empty();
    return out;
}

// Property numbers of the named properties shown for appointments, tasks and contacts ([MS-OXMSG] 2.2.3).
class NamedProperties {
public:
    explicit NamedProperties(Context& context) {
        const auto& file = context.file;
        const auto base = file.find(namedStorage);
        if (base == cfb::noEntry) return;
        const auto guidStream = file.find("__substg1.0_00020102", base), entryStream = file.find("__substg1.0_00030102", base);
        if (guidStream == cfb::noEntry || entryStream == cfb::noEntry) return;
        const auto guids = ReadEntry(context, guidStream), entries = ReadEntry(context, entryStream);
        for (std::size_t at = 0; at + 8 <= entries.size(); at += 8) {
            const auto name = static_cast<std::uint32_t>(Little(entries, at, 4));
            const auto kind = static_cast<std::uint32_t>(Little(entries, at + 4, 2));
            const auto guid = std::size_t(kind >> 1);
            if (kind & 1 || guid < 3 || (guid - 3) * 16 + 16 > guids.size()) continue; // named by a string, or a predefined set
            // {0006200X-0000-0000-C000-000000000046}: the Outlook item property sets.
            const auto from = (guid - 3) * 16;
            const auto set = static_cast<std::uint32_t>(Little(guids, from, 4));
            if (set >> 4 != 0x0006200 || Little(guids, from + 4, 4) || Little(guids, from + 8, 8) != 0x46000000000000c0ull) continue;
            const auto number = static_cast<std::uint32_t>(Little(entries, at + 6, 2));
            if (number < 0x8000 && name < 0x10000) numbers_.emplace((set & 15) << 16 | name, 0x8000 + number);
        }
    }
    // set: last digit of the property set (2 appointment, 3 task, 4 contact). 0 when absent.
    [[nodiscard]] std::uint32_t find(std::uint32_t set, std::uint32_t name) const {
        const auto found = numbers_.find(set << 16 | name);
        return found == numbers_.end() ? 0 : found->second;
    }

private:
    std::map<std::uint32_t, std::uint32_t> numbers_;
};

struct Attachment {
    std::uint32_t storage = 0;
    std::string name, mime;     // name as stored (one line)
    std::uint32_t data = cfb::noEntry;
    bool embedded = false, object = false, missing = false, inlined = false;
    std::uint64_t size = 0;
    std::optional<std::int64_t> modified;
};
struct Message {
    std::string subject, from, representing, to, cc, bcc, date, delivered, dateSource, className;
    std::string plain;
    bool hasPlain = false, hasHtml = false, hasRtf = false, htmlIsText = false;
    std::uint32_t html = cfb::noEntry, rtf = cfb::noEntry, htmlPage = 0;
    bool htmlLost = false, rtfLost = false; // listed, but the stream is gone
    std::uint64_t recipients = 0, recipientsNotShown = 0, exchangeOnly = 0, propertiesNotCarried = 0;
    bool partialProperties = false;
    std::vector<Attachment> attachments;
    std::vector<std::pair<const char*, std::string>> details; // appointment, task and contact fields
};

std::vector<std::uint32_t> Numbered(const cfb::File& file, std::string_view prefix) {
    std::vector<std::pair<std::uint32_t, std::uint32_t>> found;
    for (const auto child : file.entries()[0].children) {
        const auto& entry = file.entries()[child];
        if (entry.kind != cfb::EntryKind::storage || !StartsWith(entry.name, prefix)) continue;
        const auto hash = entry.name.rfind('#');
        const auto number = hash == entry.name.npos ? std::nullopt : Hex(std::string_view(entry.name).substr(hash + 1));
        found.emplace_back(number.value_or(0xffffffffu), child);
    }
    std::sort(found.begin(), found.end());
    std::vector<std::uint32_t> out;
    for (const auto& [number, child] : found) out.push_back(child);
    return out;
}
std::uint64_t SubtreeBytes(const cfb::File& file, std::uint32_t root) {
    std::uint64_t total = 0;
    std::vector<std::uint32_t> work{root};
    while (!work.empty()) {
        const auto& entry = file.entries()[work.back()];
        work.pop_back();
        total += entry.size; // sizes are 64-bit in version 4 files, so saturate
        if (total < entry.size) return ~0ull;
        work.insert(work.end(), entry.children.begin(), entry.children.end());
    }
    return total;
}

void LoadRecipients(Context& context, Message& message, const Properties& root, const std::string& headers) {
    struct Listed {
        std::string text;
        std::uint64_t count = 0;
    } lists[4];
    for (const auto storage : Numbered(context.file, recipientPrefix)) {
        context.budget.item();
        const Properties properties(context, storage, 8);
        if (properties.empty()) continue;
        ++message.recipients;
        auto name = LineOf(properties, recipientDisplayName);
        if (name.empty()) name = LineOf(properties, displayName);
        const auto who = MakeAddress(std::move(name), {LineOf(properties, smtpAddress), LineOf(properties, emailAddress)});
        message.exchangeOnly += who.exchange;
        const auto kind = properties.integer(recipientType, 1) & 3;
        auto& list = lists[kind];
        const auto shown = Show(who);
        if (!kind || shown.empty()) { // an originator, or nobody
            ++message.recipientsNotShown;
            continue;
        }
        context.budget.charge(shown.size() * 2);
        if (list.count++) list.text += "; ";
        list.text += shown;
    }
    const auto choose = [&](std::uint32_t id, unsigned kind, std::string_view field) {
        const auto display = LineOf(root, id);
        std::uint64_t names = 0;
        for (std::size_t at = 0; at < display.size();) {
            const auto end = std::min(display.find(';', at), display.size());
            names += !Blank(std::string_view(display).substr(at, end - at));
            at = end + 1;
        }
        // The display list wins only when it names somebody the recipient table lacks.
        if (lists[kind].count && lists[kind].count >= names) return lists[kind].text;
        if (!display.empty()) return display;
        return HeaderField(headers, field, context.replaced);
    };
    message.to = choose(displayTo, 1, "To");
    message.cc = choose(displayCc, 2, "Cc");
    message.bcc = choose(displayBcc, 3, "Bcc");
}

void LoadAttachments(Context& context, Message& message) {
    for (const auto storage : Numbered(context.file, attachmentPrefix)) {
        context.budget.item();
        context.budget.charge(sizeof(Attachment));
        const Properties properties(context, storage, 8);
        if (properties.empty()) continue;
        Attachment item;
        item.storage = storage;
        const auto method = properties.integer(attachMethod, 1);
        item.name = LineOf(properties, attachLongName);
        if (item.name.empty()) item.name = LineOf(properties, attachShortName);
        if (item.name.empty()) item.name = LineOf(properties, displayName);
        const auto extension = LineOf(properties, attachExtension);
        item.mime = LineOf(properties, attachMime);
        item.inlined = (properties.value(attachHidden, typeBoolean).value_or(0) & 0xff) != 0 || !LineOf(properties, attachContentId).empty();
        item.modified = UnixTime(properties.value(modificationTime, typeTime));
        properties.require(attachData);
        const auto object = properties.entry(attachData, typeObject), binary = properties.entry(attachData, typeBinary);
        if (object != cfb::noEntry) {
            item.data = object;
            if (context.file.entries()[object].kind == cfb::EntryKind::storage) {
                item.embedded = method == 5 || (method != 6 && context.file.find(propertyStream, object) != cfb::noEntry);
                item.object = !item.embedded;
            }
            if (item.embedded) {
                if (item.name.empty()) {
                    const Properties inner(context, object, 24);
                    item.name = LineOf(inner, detail::Blank(LineOf(inner, subject)) ? normalizedSubject : subject);
                }
                if (item.mime.empty()) item.mime = "application/vnd.ms-outlook";
            }
            item.size = SubtreeBytes(context.file, object);
        } else if (binary != cfb::noEntry) {
            item.data = binary;
            item.size = context.file.entries()[binary].size;
        } else if (method != 1 || !properties.declared(attachData, typeBinary)) {
            item.missing = true; // by reference or never downloaded
        }
        if (item.name.empty()) item.name = "attachment-" + std::to_string(message.attachments.size() + 1) + (extension.size() > 1 && extension[0] == '.' ? extension : "");
        message.attachments.push_back(std::move(item));
    }
}

// The fields an appointment, task or contact is about; a plain message has none.
void LoadDetails(Context& context, Message& message, const Properties& root) {
    struct Field {
        const char* label;
        std::uint32_t set, name; // set 0: `name` is the property itself
        bool time;
    };
    static constexpr Field meeting[] = {{"Start", 2, 0x820d, true}, {"End", 2, 0x820e, true}, {"Location", 2, 0x8208, false},
        {"Recurrence", 2, 0x8232, false}};
    static constexpr Field task[] = {{"Start", 3, 0x8104, true}, {"Due", 3, 0x8105, true}, {"Completed", 3, 0x810f, true}, {"Owner", 3, 0x811f, false}};
    static constexpr Field contact[] = {{"Company", 0, 0x3a16, false}, {"Department", 0, 0x3a18, false}, {"Job title", 0, 0x3a17, false},
        {"E-mail", 4, 0x8083, false}, {"E-mail 2", 4, 0x8093, false}, {"E-mail 3", 4, 0x80a3, false}, {"Business phone", 0, 0x3a08, false},
        {"Mobile phone", 0, 0x3a1c, false}, {"Home phone", 0, 0x3a09, false}, {"Business fax", 0, 0x3a24, false},
        {"Business address", 4, 0x801b, false}, {"Home address", 4, 0x801a, false}, {"Web page", 4, 0x802b, false}};
    std::span<const Field> fields;
    if (StartsWith(message.className, "IPM.Appointment") || StartsWith(message.className, "IPM.Schedule.Meeting")) fields = meeting;
    else if (StartsWith(message.className, "IPM.Task")) fields = task;
    else if (StartsWith(message.className, "IPM.Contact")) fields = contact;
    else return;
    const NamedProperties names(context);
    std::set<std::uint32_t> shown; // damaged maps can give one number to several names
    for (const auto& field : fields) {
        const auto id = field.set ? names.find(field.set, field.name) : field.name;
        if (!id) continue;
        std::string value;
        if (field.time) {
            if (const auto time = UnixTime(root.value(id, typeTime))) value = FormatTime(*time);
        } else {
            value = LineOf(root, id);
        }
        if (value.empty()) continue;
        message.details.emplace_back(field.label, std::move(value));
        if (shown.insert(id).second) --message.propertiesNotCarried;
    }
}

std::string Visible(std::string_view in, std::uint64_t& dropped) {
    std::string out;
    out.reserve(in.size());
    for (std::size_t i = 0; i < in.size(); ++i) {
        const auto c = static_cast<unsigned char>(in[i]);
        if (c == '\r') {
            if (i + 1 >= in.size() || in[i + 1] != '\n') out.push_back('\n');
        } else if (c == 0x0b || c == 0x0c) {
            out.push_back('\n');
        } else if ((c < 0x20 && c != '\t' && c != '\n') || c == 0x7f) {
            ++dropped;
        } else {
            out.push_back(in[i]);
        }
    }
    return out;
}

Message Load(Context& context) {
    const auto& file = context.file;
    if (file.find(propertyStream) == cfb::noEntry)
        throw Error{"not_a_message", "The compound file does not hold an Outlook message."};
    Message message;
    const Properties root(context, 0, 32);
    message.partialProperties = root.partial();
    const auto internet = root.integer(internetCodePage, 0), locale = root.integer(localeId, 0);
    auto page = root.integer(messageCodePage, 0);
    if (!page) page = locale ? CodePageForLocale(locale) : internet ? internet : 1252;
    context.codePage = page;
    message.htmlPage = internet;
    message.propertiesNotCarried = root.others();

    for (const char c : LineOf(root, messageClass))
        if (message.className.size() < 64 && ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_'))
            message.className.push_back(c);
    root.require(subject);
    root.require(bodyPlain);
    message.htmlLost = root.lost(bodyHtml);
    message.rtfLost = root.lost(bodyRtf);
    auto headersText = root.text(transportHeaders);
    const std::string headers = headersText ? std::move(*headersText) : std::string();
    auto title = root.text(subject).value_or("");
    if (title.size() >= 2 && title[0] == '\x01') title.erase(0, 2); // prefix-length marker of a message store
    message.subject = Line(title);
    if (message.subject.empty()) message.subject = Line(root.text(subjectPrefix).value_or("") + root.text(normalizedSubject).value_or(""));
    if (message.subject.empty()) message.subject = LineOf(root, conversationTopic);
    if (message.subject.empty()) message.subject = HeaderField(headers, "Subject", context.replaced);

    const auto sender = MakeAddress(LineOf(root, senderName), {LineOf(root, senderSmtp), LineOf(root, senderEmail)});
    const auto representing = MakeAddress(LineOf(root, representingName), {LineOf(root, representingSmtp), LineOf(root, representingEmail)});
    message.from = Show(sender);
    const auto represented = Show(representing);
    if (message.from.empty()) {
        message.from = represented;
        message.exchangeOnly += representing.exchange;
    } else {
        message.exchangeOnly += sender.exchange;
        const bool same = SameText(sender.address, representing.address) || SameText(sender.name, representing.name);
        if (!same && !represented.empty()) message.representing = represented;
    }
    if (const auto header = HeaderField(headers, "From", context.replaced); !header.empty() && (message.from.empty() || (!HasAt(message.from) && HasAt(header) && message.representing.empty())))
        message.from = header;
    LoadRecipients(context, message, root, headers);

    const auto submitted = UnixTime(root.value(submitTime, typeTime)), delivered = UnixTime(root.value(deliveryTime, typeTime));
    const auto headerDate = HeaderField(headers, "Date", context.replaced);
    if (delivered) message.delivered = FormatTime(*delivered);
    if (submitted) {
        message.date = FormatTime(*submitted);
        message.dateSource = "submitted";
    } else if (const auto parsed = HeaderTime(headerDate)) {
        message.date = FormatTime(*parsed);
        message.dateSource = "header";
    } else if (delivered) {
        message.date = FormatTime(*delivered);
        message.dateSource = "delivered";
    } else if (!headerDate.empty()) {
        message.date = headerDate;
        message.dateSource = "header_text";
    } else if (const auto created = UnixTime(root.value(creationTime, typeTime))) {
        message.date = FormatTime(*created);
        message.dateSource = "created";
    }

    if (auto body = root.text(bodyPlain)) {
        message.hasPlain = true;
        message.plain = std::move(*body);
    }
    for (const auto type : {typeBinary, typeUnicode, typeAnsi})
        if (message.html == cfb::noEntry && root.entry(bodyHtml, type) != cfb::noEntry) {
            message.html = root.entry(bodyHtml, type);
            message.hasHtml = file.entries()[message.html].size > 0;
            if (type != typeBinary) message.htmlPage = type == typeUnicode ? utf16Page : internet ? internet : page;
            message.htmlIsText = type != typeBinary;
        }
    message.rtf = root.entry(bodyRtf, typeBinary);
    message.hasRtf = message.rtf != cfb::noEntry && file.entries()[message.rtf].size > 0;
    LoadAttachments(context, message);
    LoadDetails(context, message, root);
    return message;
}

// ---- body ----
struct Body {
    std::string_view source = "none"; // plain, html, rtf, rtf_html or none
    std::string plain;                // text when `blocks` is not used
    Blocks blocks;
    bool structured = false;
};
std::string DecodeHtml(Context& context, const Message& message, Bytes raw) {
    auto page = message.htmlPage;
    if (raw.size() >= 3 && Little(raw, 0, 3) == 0xbfbbef) {
        page = utf8Page;
        raw = raw.subspan(3);
    } else if (raw.size() >= 2 && Little(raw, 0, 2) == 0xfeff) {
        page = utf16Page;
        raw = raw.subspan(2);
    } else if (!message.htmlIsText) {
        const auto declared = HtmlDeclaredCodePage(raw);
        if (!page || page == utf16Page) page = declared && declared != utf16Page ? declared : context.codePage;
        // Some writers store UTF-8 under a legacy code page and say so only in the markup.
        else if (page != utf8Page && declared == utf8Page && IsUtf8(raw)) page = utf8Page;
        if (page == utf16Page) page = 1252;
    }
    context.budget.charge(raw.size() * 3);
    auto html = DecodeText(raw, page, context.replaced);
    while (!html.empty() && html.back() == '\0') html.pop_back();
    return html;
}
std::string RawRtf(Context& context, const Message& message) {
    auto rtf = Decompress(ReadEntry(context, message.rtf), context.budget.bytes);
    context.budget.charge(rtf.size());
    return rtf;
}
Body LoadBody(Context& context, const Message& message, BodyChoice choice, Dropped& dropped) {
    Body body;
    const bool automatic = choice == BodyChoice::automatic;
    if (choice == BodyChoice::plain || (automatic && message.hasPlain && !Blank(message.plain))) {
        if (!message.hasPlain) throw Error{"body_not_stored", "The message does not store a plain text body."};
        body.source = "plain";
        body.plain = message.plain;
        return body;
    }
    constexpr Error lost{"corrupt_property", "The message lists a body whose content is not in the file."};
    if (choice == BodyChoice::html || (automatic && (message.hasHtml || message.htmlLost))) {
        if (message.htmlLost) throw lost;
        if (!message.hasHtml) throw Error{"body_not_stored", "The message does not store an HTML body."};
        body.blocks = HtmlToBlocks(DecodeHtml(context, message, ReadEntry(context, message.html)), context.budget, dropped);
        if (!automatic || !body.blocks.empty()) {
            body.source = "html";
            body.structured = true;
            return body;
        }
    }
    if (choice == BodyChoice::rtf || (automatic && (message.hasRtf || message.rtfLost))) {
        if (message.rtfLost) throw lost;
        if (!message.hasRtf) throw Error{"body_not_stored", "The message does not store an RTF body."};
        auto text = RtfToText(RawRtf(context, message), context.budget, context.replaced, dropped);
        if (text.html) {
            body.blocks = HtmlToBlocks(text.text, context.budget, dropped);
            body.structured = true;
        }
        if (!automatic || !(text.html ? body.blocks.empty() : Blank(text.text))) {
            body.source = text.html ? "rtf_html" : "rtf";
            if (!text.html) body.plain = std::move(text.text);
            return body;
        }
        body.structured = false;
    }
    if (message.hasPlain) {
        body.source = "plain";
        body.plain = message.plain; // stored but blank
    }
    return body;
}

doc::Block TextBlock(doc::BlockKind kind, std::string text) {
    doc::Block block;
    block.kind = kind;
    if (kind == doc::BlockKind::heading) block.level = 1;
    block.runs.push_back(doc::Run{std::move(text), {}, false, false});
    return block;
}
doc::Row TextRow(std::initializer_list<std::string> cells) {
    doc::Row row;
    for (const auto& cell : cells) row.push_back(cell.empty() ? doc::Cell{} : doc::Cell{doc::Run{cell, {}, false, false}});
    return row;
}
// Paragraphs are separated by blank lines; single line breaks stay inside a paragraph.
void AppendParagraphs(const std::string& text, std::vector<doc::Block>& out, Budget& budget) {
    std::string paragraph;
    const auto finish = [&] {
        if (paragraph.empty()) return;
        budget.item();
        budget.charge(paragraph.size() + sizeof(doc::Block) + sizeof(doc::Run));
        out.push_back(TextBlock(doc::BlockKind::paragraph, std::move(paragraph)));
        paragraph.clear();
    };
    for (std::size_t at = 0; at < text.size();) {
        const auto end = std::min(text.find('\n', at), text.size());
        auto line = std::string_view(text).substr(at, end - at);
        while (!line.empty() && (line.back() == ' ' || line.back() == '\t')) line.remove_suffix(1);
        if (Blank(line)) {
            finish();
        } else {
            if (!paragraph.empty()) paragraph.push_back('\n');
            paragraph += line;
        }
        at = end + 1;
    }
    finish();
}

// ---- archive ----
std::string SafeName(std::string_view stored, bool& changed) {
    std::string out;
    for (std::size_t i = 0; i < stored.size();) {
        const auto c = static_cast<unsigned char>(stored[i]);
        const std::size_t length = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
        const auto unit = stored.substr(i, length);
        i += length;
        if (length == 1 && (c < 0x20 || c == 0x7f || std::string_view("/\\:*?\"<>|").find(stored[i - 1]) != std::string_view::npos)) {
            out.push_back('_');
            continue;
        }
        if (length == 2 && c == 0xc2 && static_cast<unsigned char>(unit[1]) < 0xa0) {
            out.push_back('_');
            continue;
        }
        if (length == 3 && c == 0xe2) { // directional and zero-width controls can disguise an extension
            const auto b = static_cast<unsigned char>(unit[1]), d = static_cast<unsigned char>(unit[2]);
            if ((b == 0x80 && ((d >= 0x8b && d <= 0x8f) || (d >= 0xa8 && d <= 0xae))) || (b == 0x81 && d >= 0xa0 && d <= 0xaf)) {
                out.push_back('_');
                continue;
            }
        }
        out += unit;
    }
    const auto trim = [](char c) { return c == ' ' || c == '.'; };
    while (!out.empty() && trim(out.back())) out.pop_back();
    while (!out.empty() && out.front() == ' ') out.erase(0, 1);
    const auto dot = out.rfind('.');
    auto stem = out.substr(0, dot);
    auto extension = dot == out.npos ? std::string() : out.substr(dot);
    if (extension.size() > 32) {
        stem += extension;
        extension.clear();
    }
    if (stem.size() > 200) {
        std::size_t cut = 200;
        while (cut && (static_cast<unsigned char>(stem[cut]) & 0xc0) == 0x80) --cut;
        stem.resize(cut);
    }
    const auto device = std::string_view(stem).substr(0, stem.find('.'));
    for (const std::string_view reserved : {"con", "prn", "aux", "nul"})
        if (SameText(device, reserved)) { stem.insert(0, 1, '_'); break; }
    const auto port = std::string_view(stem).substr(0, stem.find('.'));
    if (port.size() == 4 && (StartsWith(port, "com") || StartsWith(port, "lpt")) && port[3] >= '0' && port[3] <= '9') stem.insert(0, 1, '_');
    out = stem + extension;
    changed = out != stored;
    return out;
}
class Names {
public:
    std::string unique(std::string name) {
        const auto lower = [](std::string text) {
            for (auto& c : text)
                if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
            return text;
        };
        if (used_.insert(lower(name)).second) return name;
        const auto dot = name.rfind('.');
        const auto split = dot == name.npos || dot == 0 ? name.size() : dot;
        auto& next = next_[lower(name)];
        for (std::uint64_t number = std::max<std::uint64_t>(next, 2);; ++number) {
            auto candidate = name.substr(0, split) + " (" + std::to_string(number) + ")" + name.substr(split);
            if (!used_.insert(lower(candidate)).second) continue;
            next = number + 1;
            return candidate;
        }
    }

private:
    std::set<std::string> used_;
    std::map<std::string, std::uint64_t> next_;
};

// Copies the storage of an embedded message (or OLE object) into a compound file of its own.
std::vector<std::byte> Extract(Context& context, const Attachment& item, std::uint32_t maximumDepth) {
    const auto& entries = context.file.entries();
    std::vector<Node> nodes;
    struct Work {
        std::uint32_t entry, node, depth;
    };
    std::vector<Work> work;
    const auto make = [&](std::uint32_t from) {
        context.budget.charge(sizeof(Node) + 64);
        const auto& entry = entries[from];
        Node node;
        node.name = entry.name;
        node.storage = entry.kind != cfb::EntryKind::stream;
        node.classId = entry.classId;
        node.stateBits = entry.stateBits;
        node.created = entry.created;
        node.modified = entry.modified;
        if (!node.storage) node.source = from;
        nodes.push_back(std::move(node));
        return static_cast<std::uint32_t>(nodes.size() - 1);
    };
    const auto expand = [&] {
        while (!work.empty()) {
            const auto at = work.back();
            work.pop_back();
            const bool nested = at.node && SameText(entries[at.entry].name, "__substg1.0_3701000D");
            const auto depth = at.depth + nested;
            if (depth > maximumDepth) throw Error{"depth_limit", "Messages are embedded in each other too deeply."};
            for (const auto child : entries[at.entry].children) {
                const auto node = make(child);
                nodes[at.node].children.push_back(node);
                if (nodes[node].storage) work.push_back({child, node, depth});
            }
        }
    };
    const bool stored = std::any_of(entries[item.data].classId.begin(), entries[item.data].classId.end(), [](std::uint8_t b) { return b != 0; });
    work.push_back({item.data, make(item.data), 1});
    expand();
    if (item.embedded) {
        // CLSID of a message, {00020D0B-0000-0000-C000-000000000046}, unless the storage has its own.
        if (!stored) nodes[0].classId = {0x0b, 0x0d, 0x02, 0, 0, 0, 0, 0, 0xc0, 0, 0, 0, 0, 0, 0, 0x46};
        bool properties = false, names = false;
        for (const auto child : nodes[0].children) {
            if (SameText(nodes[child].name, propertyStream) && !nodes[child].storage) {
                // A message file has an 8-byte longer property header than an embedded message.
                auto bytes = ReadEntry(context, nodes[child].source);
                if (bytes.size() < 24) throw Error{"truncated_properties", "The property list of an embedded message ends early."};
                bytes.insert(bytes.begin() + 24, 8, std::byte{0});
                nodes[child].data = std::move(bytes);
                nodes[child].source = cfb::noEntry;
                properties = true;
            }
            names = names || SameText(nodes[child].name, namedStorage);
        }
        if (!properties) throw Error{"corrupt_property", "An embedded message has no property list."};
        // Named properties are described once, at the top of the file.
        const auto shared = context.file.find(namedStorage);
        if (!names && shared != cfb::noEntry && entries[shared].kind == cfb::EntryKind::storage) {
            const auto node = make(shared);
            nodes[0].children.push_back(node);
            work.push_back({shared, node, 1});
            expand();
        }
    }
    return WriteCompound(nodes, &context.file, context.budget);
}

template <class Result> void SetFailure(Result& result, std::string_view code, std::string_view message) noexcept {
    result = Result{};
    result.failure.emplace();
    try {
        result.failure->code = std::string(code);
        result.failure->message = std::string(message);
    } catch (...) { // still a failure, only without its text
    }
}
template <class Result, class Work> Result Guard(Work work) noexcept {
    Result result;
    try {
        work(result);
    } catch (const Error& error) {
        SetFailure(result, error.code, error.message);
    } catch (const std::bad_alloc&) {
        SetFailure(result, "allocation_failed", "The conversion ran out of memory.");
    } catch (...) {
        SetFailure(result, "internal_failure", "The conversion failed unexpectedly.");
    }
    return result;
}

cfb::File Open(Bytes source, const Limits& limits) {
    cfb::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumStreamBytes = limits.maximumModelBytes;
    auto opened = cfb::Open(source, bounded);
    if (!opened) throw Error{cfb::ErrorCode(opened.error), cfb::ErrorMessage(opened.error)};
    return std::move(opened.file);
}

struct Counts {
    std::uint64_t embedded = 0, objects = 0, missing = 0, inlined = 0, bytes = 0;
};
void Describe(Report& report, const Context& context, const Message& message, const Body& body, const Dropped& dropped) {
    const auto add = [&](const char* name, std::uint64_t value) { report.push_back({name, std::to_string(value)}); };
    const auto flag = [&](const char* name, bool value) { report.push_back({name, value ? "true" : "false"}); };
    Counts counts;
    for (const auto& item : message.attachments) {
        counts.embedded += item.embedded;
        counts.objects += item.object;
        counts.missing += item.missing;
        counts.inlined += item.inlined;
        counts.bytes += item.size;
    }
    if (!message.className.empty()) report.push_back({"message_class", message.className});
    report.push_back({"body_source", std::string(body.source)});
    flag("plain_body_stored", message.hasPlain);
    flag("html_body_stored", message.hasHtml);
    flag("rtf_body_stored", message.hasRtf);
    if (!message.dateSource.empty()) report.push_back({"date_source", message.dateSource});
    if (!message.delivered.empty()) report.push_back({"delivered", message.delivered});
    add("recipients", message.recipients);
    add("recipients_not_shown", message.recipientsNotShown);
    add("addresses_without_smtp", message.exchangeOnly);
    add("attachments", message.attachments.size());
    add("attachment_bytes", counts.bytes);
    add("attachments_inline", counts.inlined);
    add("attachments_without_data", counts.missing);
    add("embedded_messages", counts.embedded);
    add("ole_objects", counts.objects);
    add("ansi_code_page", context.codePage);
    add("characters_replaced", context.replaced);
    add("body_images_dropped", dropped.images);
    add("body_objects_dropped", dropped.objects);
    add("body_hidden_elements_dropped", dropped.hidden);
    add("body_nesting_flattened", dropped.depth);
    add("properties_not_carried", message.propertiesNotCarried);
    if (message.partialProperties) flag("property_list_truncated_entry", true);
}
} // namespace

bool IsMessage(Bytes source) noexcept {
    const auto opened = cfb::Open(source);
    return opened && opened.file.contains(propertyStream);
}

DocumentResult ToDocument(Bytes source, const DocumentOptions& options, const Limits& limits) noexcept {
    return Guard<DocumentResult>([&](DocumentResult& result) {
        const auto file = Open(source, limits);
        Budget budget{limits.maximumModelBytes, limits.maximumItems};
        Context context{file, budget};
        const auto message = Load(context);
        Dropped dropped;
        auto body = LoadBody(context, message, options.body, dropped);
        auto& blocks = result.document.blocks;
        if (!message.subject.empty()) {
            budget.item();
            blocks.push_back(TextBlock(doc::BlockKind::heading, message.subject));
        }
        doc::Block header;
        header.kind = doc::BlockKind::table;
        const auto row = [&](const char* name, const std::string& value) {
            if (!value.empty()) header.rows.push_back(TextRow({name, value}));
        };
        row("From", message.from);
        row("On behalf of", message.representing);
        row("To", message.to);
        row("Cc", message.cc);
        row("Bcc", message.bcc);
        row("Date", message.date);
        for (const auto& [label, value] : message.details) row(label, value);
        if (!header.rows.empty()) {
            budget.item();
            blocks.push_back(std::move(header));
        }
        std::uint64_t controls = 0;
        if (body.structured) {
            for (auto& block : body.blocks) {
                for (auto& run : block.runs) run.text = Visible(run.text, controls);
                for (auto& cells : block.rows)
                    for (auto& cell : cells)
                        for (auto& run : cell) run.text = Visible(run.text, controls);
                blocks.push_back(std::move(block));
            }
        } else {
            budget.charge(body.plain.size());
            AppendParagraphs(Visible(body.plain, controls), blocks, budget);
        }
        if (!message.attachments.empty()) {
            doc::Block table;
            table.kind = doc::BlockKind::table;
            table.rows.push_back(TextRow({"Attachment", "Type", "Size"}));
            for (const auto& item : message.attachments)
                table.rows.push_back(TextRow({item.name, item.embedded ? "Outlook message" : item.object ? "OLE object" : item.mime,
                    item.missing ? "not stored in the message" : std::to_string(item.size) + " bytes"}));
            budget.item();
            blocks.push_back(std::move(table));
        }
        Describe(result.report, context, message, body, dropped);
        result.report.push_back({"control_characters_dropped", std::to_string(controls)});
        result.report.push_back({"attachment_contents_carried", "false"});
        result.report.push_back({"container_anomalies", std::to_string(file.anomalies())});
    });
}

ArchiveResult ToArchive(Bytes source, const ArchiveOptions& options, const Limits& limits) noexcept {
    return Guard<ArchiveResult>([&](ArchiveResult& result) {
        const auto file = Open(source, limits);
        Budget budget{limits.maximumModelBytes, limits.maximumItems};
        Context context{file, budget};
        const auto message = Load(context);
        Dropped dropped;
        auto body = LoadBody(context, message, options.body, dropped);
        Names names;
        const auto add = [&](std::string path, std::vector<std::byte> data, std::optional<std::int64_t> modified) {
            budget.item();
            models::ArchiveEntry entry;
            entry.path = std::move(path);
            entry.data = std::move(data);
            if (modified && *modified >= 0) {
                entry.hasModified = true;
                entry.modifiedUnixSeconds = *modified;
            }
            result.archive.entries.push_back(std::move(entry));
        };
        const auto bytes = [&](std::string_view text) {
            budget.charge(text.size());
            const auto view = AsBytes(text);
            return std::vector<std::byte>(view.begin(), view.end());
        };
        std::string text;
        std::uint64_t links = 0;
        if (body.structured) {
            const auto link = [&](const doc::Run& run) { links += !run.link.empty() && run.link != run.text; };
            for (const auto& block : body.blocks) {
                if (!text.empty()) text += block.kind == doc::BlockKind::list_item ? "\n" : "\n\n";
                if (block.kind == doc::BlockKind::list_item) text += "- ";
                for (const auto& run : block.runs) {
                    text += run.text;
                    link(run);
                }
                bool firstRow = true;
                for (const auto& cells : block.rows) {
                    if (!firstRow) text += '\n';
                    firstRow = false;
                    bool firstCell = true;
                    for (const auto& cell : cells) {
                        if (!firstCell) text += '\t';
                        firstCell = false;
                        for (const auto& run : cell) {
                            for (const char c : run.text) text += c == '\n' ? ' ' : c;
                            link(run);
                        }
                    }
                }
            }
            if (!text.empty()) text += '\n';
        } else {
            text = std::move(body.plain); // exactly as stored, in UTF-8
        }
        add(names.unique("body.txt"), bytes(text), std::nullopt);
        if (options.allBodies && message.hasHtml) add(names.unique("body.html"), ReadEntry(context, message.html), std::nullopt);
        if (options.allBodies && message.hasRtf) add(names.unique("body.rtf"), bytes(RawRtf(context, message)), std::nullopt);
        std::uint64_t renamed = 0;
        for (const auto& item : message.attachments) {
            if (item.missing) continue;
            bool changed = false;
            auto name = SafeName(item.name, changed);
            if (name.empty()) name = "attachment";
            const std::string_view suffix = item.embedded ? ".msg" : item.object ? ".ole" : "";
            if (!suffix.empty() && (name.size() < suffix.size() || !SameText(std::string_view(name).substr(name.size() - suffix.size()), suffix))) name += suffix;
            const auto wanted = name;
            name = names.unique(std::move(name));
            renamed += changed || name != wanted;
            std::vector<std::byte> data;
            if (item.embedded || item.object) data = Extract(context, item, limits.maximumEmbeddedDepth);
            else if (item.data != cfb::noEntry) data = ReadEntry(context, item.data);
            add(std::move(name), std::move(data), item.modified);
        }
        Describe(result.report, context, message, body, dropped);
        result.report.push_back({"body_links_dropped", std::to_string(links)});
        result.report.push_back({"attachment_names_changed", std::to_string(renamed)});
        result.report.push_back({"header_fields_carried", "false"});
        result.report.push_back({"container_anomalies", std::to_string(file.anomalies())});
    });
}

TextResult DecompressRtf(Bytes bytes, std::uint64_t maximumBytes) noexcept {
    return Guard<TextResult>([&](TextResult& result) { result.text = Decompress(bytes, maximumBytes); });
}
} // namespace arken::fmt::msg
