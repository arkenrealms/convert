#include "detail.hpp"
#include <algorithm>
#include <limits>
#include <map>

namespace arken::fmt::comic::detail {
namespace {
constexpr std::uint64_t block = 512;
constexpr std::uint64_t maximumHeaderText = 1024 * 1024; // one pax or GNU long-name record
[[noreturn]] void Malformed(const char* what) { Fail("invalid_tar", std::string("The TAR container is damaged: ") + what + "."); }
[[noreturn]] void Truncated() { Fail("truncated", "The TAR container is truncated."); }

std::string Field(Bytes b, std::uint64_t at, std::uint64_t length) {
    std::string out;
    for (std::uint64_t i = 0; i < length && U8(b, at + i); ++i) out += static_cast<char>(U8(b, at + i));
    return out;
}
// Octal text, or GNU base-256 when the top bit is set.
std::uint64_t Number(Bytes b, std::uint64_t at, std::uint64_t length) {
    constexpr auto cap = std::uint64_t{1} << 62;
    std::uint64_t value = 0;
    if (U8(b, at) & 0x80) {
        if (U8(b, at) != 0x80) Malformed("a number is out of range");
        for (std::uint64_t i = 1; i < length; ++i) {
            if (value >= cap >> 8) Malformed("a number is out of range");
            value = value << 8 | U8(b, at + i);
        }
        return value;
    }
    std::uint64_t i = 0;
    while (i < length && U8(b, at + i) == ' ') ++i;
    for (; i < length; ++i) {
        const auto c = U8(b, at + i);
        if (c == 0 || c == ' ') break;
        if (c < '0' || c > '7' || value >= cap >> 3) Malformed("a number is not octal");
        value = value << 3 | std::uint64_t(c - '0');
    }
    return value;
}
void CheckHeader(Bytes b, std::uint64_t at) {
    std::uint64_t plain = 0;
    std::int64_t legacy = 0; // some old writers summed signed characters
    for (std::uint64_t i = 0; i < block; ++i) {
        const std::uint8_t c = i >= 148 && i < 156 ? std::uint8_t{' '} : U8(b, at + i);
        plain += c;
        legacy += static_cast<std::int8_t>(c);
    }
    const auto stored = Number(b, at + 148, 8);
    if (stored != plain && static_cast<std::int64_t>(stored) != legacy) Malformed("a header checksum does not match");
}
struct Pending {
    std::optional<std::string> path, link;
    std::optional<std::uint64_t> size;
};
void ReadPax(std::string_view text, bool global, Pending& pending) {
    while (!text.empty()) {
        std::size_t length = 0;
        const auto parsed = std::from_chars(text.data(), text.data() + text.size(), length);
        const auto digits = static_cast<std::size_t>(parsed.ptr - text.data());
        if (parsed.ec != std::errc{} || digits >= text.size() || text[digits] != ' ' || length < digits + 4 || length > text.size()
            || text[length - 1] != '\n')
            Malformed("an extended header is malformed");
        const auto record = text.substr(digits + 1, length - digits - 2);
        const auto equals = record.find('=');
        if (equals == std::string_view::npos) Malformed("an extended header is malformed");
        const auto key = record.substr(0, equals), value = record.substr(equals + 1);
        if (key.starts_with("GNU.sparse.")) Fail("sparse_member", "Sparse TAR members are not read.");
        if (key == "path" || key == "linkpath" || key == "size") {
            if (global) Malformed("a global header overrides a member name or size");
            if (key == "path") {
                pending.path = std::string(value);
            } else if (key == "linkpath") {
                pending.link = std::string(value);
            } else {
                std::uint64_t size = 0;
                const auto number = std::from_chars(value.data(), value.data() + value.size(), size);
                if (number.ec != std::errc{} || number.ptr != value.data() + value.size()) Malformed("an extended header size is malformed");
                pending.size = size;
            }
        }
        text.remove_prefix(length);
    }
}
bool Zero(Bytes b, std::uint64_t from, std::uint64_t to) {
    return std::all_of(b.begin() + static_cast<std::ptrdiff_t>(from), b.begin() + static_cast<std::ptrdiff_t>(to),
        [](std::byte c) { return c == std::byte{0}; });
}
}

Listing ReadTar(Bytes b, const Limits& limits) {
    Listing listing;
    std::map<std::string, std::size_t, std::less<>> seen;
    Pending pending;
    std::uint64_t p = 0, headers = 0;
    bool ended = false;
    while (p < b.size()) {
        if (b.size() - p < block) {
            if (!headers) Fail("wrong_container", "The file is not a TAR container.");
            Truncated();
        }
        if (Zero(b, p, p + block)) {
            // One zero block ends the archive; what follows may only be padding.
            if (!Zero(b, p, b.size())) Malformed("data follows the end marker");
            ended = true;
            break;
        }
        if (!headers) {
            try {
                CheckHeader(b, 0);
            } catch (const Reject&) {
                Fail("wrong_container", "The file is not a TAR container.");
            }
        } else {
            CheckHeader(b, p);
        }
        // Metadata records count too, so a file of nothing but headers stays bounded.
        if (++headers > limits.maximumMembers * 4 + 16 || listing.members.size() >= limits.maximumMembers)
            Fail("member_limit", "The comic archive holds more members than this conversion admits.");
        const char type = static_cast<char>(U8(b, p + 156));
        auto size = Number(b, p + 124, 12);
        const auto data = p + block;
        const bool metadata = type == 'x' || type == 'g' || type == 'L' || type == 'K';
        if (!metadata && pending.size) size = *pending.size;
        // Links, devices and FIFOs carry no data whatever their size field says; so do directories.
        const bool bodiless = type >= '1' && type <= '6';
        if (bodiless) size = 0;
        if (size > b.size() - data) Truncated();
        const auto padded = (size + block - 1) / block * block;
        if (padded > b.size() - data) Truncated();
        const auto next = data + padded;
        if (metadata) {
            if (size > maximumHeaderText) Malformed("an extended header is too large");
            const std::string_view text(reinterpret_cast<const char*>(b.data() + data), static_cast<std::size_t>(size));
            if (type == 'x' || type == 'g') ReadPax(text, type == 'g', pending);
            else (type == 'L' ? pending.path : pending.link) = Field(b, data, size);
            p = next;
            continue;
        }
        Member m;
        if (pending.path) {
            m.name = *pending.path;
        } else {
            m.name = Field(b, p, 100);
            // The prefix field exists only in POSIX ustar ("ustar\0"), not in GNU headers ("ustar  ").
            if (StartsWith(b, std::string_view("ustar\0", 6), p + 257) && U8(b, p + 345)) m.name = Field(b, p + 345, 155) + "/" + m.name;
        }
        const auto link = pending.link ? *pending.link : Field(b, p + 157, 100);
        pending = {};
        while (m.name.starts_with("./")) m.name.erase(0, 2);
        m.offset = data;
        m.stored = m.expanded = size;
        p = next;
        if (type == '5' || m.name.empty() || m.name.back() == '/') {
            if (m.name.empty() && type != '5') Malformed("a member has no name");
            if (size) Malformed("a directory entry carries data");
            if (m.name.empty()) m.name = "./"; // "./" itself
            m.directory = true;
            listing.members.push_back(std::move(m));
            continue;
        }
        if (type == '1') {
            auto target = std::string_view(link);
            while (target.starts_with("./")) target.remove_prefix(2);
            const auto it = seen.find(target);
            if (it == seen.end()) Malformed("a hard link names no earlier member");
            m.offset = listing.members[it->second].offset;
            m.stored = m.expanded = listing.members[it->second].expanded;
        } else if (type == '2' || type == '3' || type == '4' || type == '6') {
            ++listing.specialMembers;
            continue;
        } else if (type == 'S') {
            Fail("sparse_member", "Sparse TAR members are not read.");
        } else if (type == 'V') {
            continue; // GNU volume label: a name, no content
        } else if (type != '0' && type != '\0' && type != '7') {
            Fail("unsupported_member", "The TAR container holds member " + Quoted(m.name) + " of an unknown type.");
        }
        if (!seen.emplace(m.name, listing.members.size()).second)
            Fail("duplicate_member", "The comic archive holds member " + Quoted(m.name) + " twice.");
        listing.members.push_back(std::move(m));
    }
    if (!ended) Truncated();
    return listing;
}
} // namespace arken::fmt::comic::detail
