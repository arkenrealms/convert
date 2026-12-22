#include "detail.hpp"
#include <algorithm>
#include <cstring>

namespace arken::fmt::xps::detail {
namespace {
constexpr std::uint32_t localSignature = 0x04034b50, centralSignature = 0x02014b50, endSignature = 0x06054b50;
constexpr std::uint32_t end64Signature = 0x06064b50, locator64Signature = 0x07064b50;
std::uint16_t U16(Bytes b, std::uint64_t p) {
    return static_cast<std::uint16_t>(std::to_integer<unsigned>(b[p]) | (std::to_integer<unsigned>(b[p + 1]) << 8));
}
std::uint32_t U32(Bytes b, std::uint64_t p) { return U16(b, p) | (std::uint32_t(U16(b, p + 2)) << 16); }
std::uint64_t U64(Bytes b, std::uint64_t p) { return U32(b, p) | (std::uint64_t(U32(b, p + 4)) << 32); }
bool Range(std::uint64_t total, std::uint64_t offset, std::uint64_t size) { return offset <= total && size <= total - offset; }
std::uint32_t Crc32(std::string_view bytes) noexcept {
    static constexpr auto table = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            auto c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xedb88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    std::uint32_t c = 0xffffffffu;
    for (const char b : bytes) c = table[(c ^ static_cast<std::uint8_t>(b)) & 0xff] ^ (c >> 8);
    return ~c;
}
// "name/[3].piece" and "name/[4].last.piece" (keys, already lower case).
bool SplitPiece(std::string_view key, std::string_view& name, std::uint32_t& number, bool& last) {
    constexpr std::string_view suffix = "].piece", lastSuffix = "].last.piece";
    last = false;
    if (key.ends_with(lastSuffix)) {
        last = true;
        key.remove_suffix(lastSuffix.size());
    } else if (key.ends_with(suffix)) key.remove_suffix(suffix.size());
    else return false;
    const auto open = key.rfind("/[");
    if (open == std::string_view::npos || open == 0) return false;
    const auto digits = key.substr(open + 2);
    if (digits.empty() || digits.size() > 9 || (digits.size() > 1 && digits[0] == '0')) return false;
    number = 0;
    for (const char c : digits) {
        if (c < '0' || c > '9') return false;
        number = number * 10 + static_cast<std::uint32_t>(c - '0');
    }
    name = key.substr(0, open);
    return true;
}
}

std::string Container::Key(std::string_view name) {
    while (!name.empty() && (name.front() == '/' || name.front() == '\\')) name.remove_prefix(1);
    std::string out;
    out.reserve(name.size());
    for (std::size_t i = 0; i < name.size(); ++i) {
        char c = name[i];
        if (c == '%' && i + 2 < name.size() && HexDigit(name[i + 1]) >= 0 && HexDigit(name[i + 2]) >= 0) {
            const auto value = HexDigit(name[i + 1]) * 16 + HexDigit(name[i + 2]);
            if (value != '/' && value != '\\' && value != 0 && value != '%') {
                c = static_cast<char>(static_cast<unsigned char>(value));
                i += 2;
            }
        } else if (c == '\\') c = '/';
        out.push_back(Lower(c));
    }
    return out;
}

std::string Container::Resolve(std::string_view base, std::string_view target) {
    while (!target.empty() && (target.front() == ' ' || target.front() == '\t' || target.front() == '\n')) target.remove_prefix(1);
    while (!target.empty() && (target.back() == ' ' || target.back() == '\t' || target.back() == '\n')) target.remove_suffix(1);
    target = target.substr(0, target.find_first_of("#?"));
    if (target.empty()) return {};
    const auto colon = target.find(':');
    if (colon != std::string_view::npos && target.substr(0, colon).find('/') == std::string_view::npos) return {}; // has a scheme
    if (target.starts_with("//")) return {};
    std::string joined;
    if (target.front() != '/' && target.front() != '\\') {
        const auto slash = base.rfind('/');
        if (slash != std::string_view::npos) joined.assign(base.substr(0, slash + 1));
    }
    joined += Key(target);
    std::string out;
    out.reserve(joined.size());
    std::size_t start = 0;
    while (start <= joined.size()) {
        auto end = joined.find('/', start);
        if (end == std::string::npos) end = joined.size();
        const auto segment = std::string_view(joined).substr(start, end - start);
        if (segment == "..") {
            const auto slash = out.rfind('/');
            out.resize(slash == std::string::npos ? 0 : slash);
        } else if (!segment.empty() && segment != ".") {
            if (!out.empty()) out.push_back('/');
            out += segment;
        }
        start = end + 1;
    }
    return out;
}

Container::Container(Bytes bytes, const Limits& limits) : bytes_(bytes) {
    static constexpr unsigned char ole[] = {0xd0, 0xcf, 0x11, 0xe0, 0xa1, 0xb1, 0x1a, 0xe1};
    if (bytes.size() >= sizeof ole && !std::memcmp(bytes.data(), ole, sizeof ole)) Fail(Error::encrypted);
    if (bytes.size() < 4 || U16(bytes, 0) != 0x4b50) Fail(Error::not_xps);
    if (bytes.size() < 22) Fail(Error::zip_malformed);
    std::uint64_t end = 0;
    bool found = false;
    const std::uint64_t lowest = bytes.size() > 22 + 65535 ? bytes.size() - 22 - 65535 : 0;
    for (std::uint64_t p = bytes.size() - 22;; --p) {
        if (U32(bytes, p) == endSignature && p + 22 + U16(bytes, p + 20) == bytes.size()) { end = p; found = true; break; }
        if (p == lowest) break;
    }
    if (!found) Fail(Error::zip_malformed);
    std::uint64_t count = U16(bytes, end + 10), size = U32(bytes, end + 12), offset = U32(bytes, end + 16);
    std::uint64_t diskCount = U16(bytes, end + 8), directoryEnd = end;
    std::uint32_t disk = U16(bytes, end + 4), directoryDisk = U16(bytes, end + 6);
    if (end >= 20 && U32(bytes, end - 20) == locator64Signature) {
        const auto record = U64(bytes, end - 12);
        if (U32(bytes, end - 16) != 0 || U32(bytes, end - 4) > 1) Fail(Error::zip_unsupported);
        if (!Range(end - 20, record, 56) || U32(bytes, record) != end64Signature) Fail(Error::zip_malformed);
        disk = U32(bytes, record + 16); directoryDisk = U32(bytes, record + 20);
        diskCount = U64(bytes, record + 24); count = U64(bytes, record + 32);
        size = U64(bytes, record + 40); offset = U64(bytes, record + 48);
        directoryEnd = record;
    }
    if (disk || directoryDisk || diskCount != count) Fail(Error::zip_unsupported);
    if (count > limits.maximumEntries) Fail(Error::entry_limit);
    if (!Range(directoryEnd, offset, size) || size / 46 < count) Fail(Error::zip_malformed);
    entries_.reserve(static_cast<std::size_t>(count));
    std::uint64_t p = offset;
    const auto limit = offset + size;
    for (std::uint64_t i = 0; i < count; ++i) {
        if (!Range(limit, p, 46) || U32(bytes, p) != centralSignature) Fail(Error::zip_malformed);
        Entry e;
        e.flags = U16(bytes, p + 8); e.method = U16(bytes, p + 10); e.crc = U32(bytes, p + 16);
        e.compressed = U32(bytes, p + 20); e.expanded = U32(bytes, p + 24);
        e.nameLength = U16(bytes, p + 28);
        const std::uint64_t extraLength = U16(bytes, p + 30), commentLength = U16(bytes, p + 32);
        e.localOffset = U32(bytes, p + 42);
        if (!Range(limit, p + 46, e.nameLength + extraLength + commentLength)) Fail(Error::zip_malformed);
        e.nameOffset = p + 46;
        const auto extra = bytes.subspan(static_cast<std::size_t>(p + 46 + e.nameLength), static_cast<std::size_t>(extraLength));
        for (std::size_t q = 0; extra.size() - q >= 4;) {
            const std::size_t id = U16(extra, q), length = U16(extra, q + 2);
            q += 4;
            if (extra.size() - q < length) break; // other producers' trailing padding
            if (id == 1) {
                std::size_t r = q;
                const auto wide = [&](std::uint64_t& field) {
                    if (field != 0xffffffffu) return;
                    if (q + length - r < 8) Fail(Error::zip_malformed);
                    field = U64(extra, r);
                    r += 8;
                };
                wide(e.expanded); wide(e.compressed); wide(e.localOffset);
            }
            q += length;
        }
        const std::string_view name(reinterpret_cast<const char*>(bytes.data()) + e.nameOffset, e.nameLength);
        p += 46 + e.nameLength + extraLength + commentLength;
        if (name.empty() || name.back() == '/') continue; // directory entries are not parts
        const auto index = static_cast<std::uint32_t>(entries_.size());
        const auto key = Key(name);
        std::string_view whole;
        std::uint32_t number = 0;
        bool last = false;
        if (SplitPiece(key, whole, number, last)) {
            auto& part = parts_[std::string(whole)];
            part.pieces.emplace_back(number, index);
            if (last) { part.lastPiece = number; ++part.lastCount; }
        } else parts_[key].whole.push_back(index);
        entries_.push_back(e);
    }
}

void Container::Append(const Entry& e, std::string& out) const {
    if (e.flags & 0x2041 || e.method == 99) Fail(Error::encrypted);
    if (e.method != 0 && e.method != 8) Fail(Error::zip_unsupported);
    if (e.method == 0 && e.compressed != e.expanded) Fail(Error::zip_malformed);
    const auto o = e.localOffset;
    if (!Range(bytes_.size(), o, 30) || U32(bytes_, o) != localSignature) Fail(Error::zip_malformed);
    const std::uint64_t nameLength = U16(bytes_, o + 26), extraLength = U16(bytes_, o + 28);
    const auto data = o + 30 + nameLength + extraLength;
    if (!Range(bytes_.size(), data, e.compressed)) Fail(Error::zip_malformed);
    if (U16(bytes_, o + 8) != e.method || nameLength != e.nameLength
        || std::memcmp(bytes_.data() + o + 30, bytes_.data() + e.nameOffset, e.nameLength) != 0) Fail(Error::zip_malformed);
    const auto source = bytes_.subspan(static_cast<std::size_t>(data), static_cast<std::size_t>(e.compressed));
    std::string piece;
    if (e.method == 0) piece.assign(reinterpret_cast<const char*>(source.data()), source.size());
    else if (!InflateRaw(source, static_cast<std::size_t>(e.expanded), piece)) Fail(Error::corrupt_data);
    if (Crc32(piece) != e.crc) Fail(Error::crc_mismatch);
    if (out.empty()) out = std::move(piece);
    else out += piece;
}

std::string Container::Read(const std::string& key, std::uint64_t maximum, std::uint64_t& budget) const {
    const auto found = parts_.find(key);
    if (found == parts_.end()) Fail(Error::missing_part);
    const auto& part = found->second;
    std::vector<std::uint32_t> order;
    if (!part.whole.empty()) {
        if (part.whole.size() > 1 || !part.pieces.empty()) Fail(Error::ambiguous_part);
        order = part.whole;
    } else {
        auto pieces = part.pieces;
        std::sort(pieces.begin(), pieces.end());
        if (part.lastCount == 0) Fail(Error::missing_part);
        for (std::size_t i = 0; i < pieces.size(); ++i) {
            if (i && pieces[i].first == pieces[i - 1].first) Fail(Error::ambiguous_part);
            if (pieces[i].first != i) Fail(Error::missing_part);
            order.push_back(pieces[i].second);
        }
        if (part.lastCount != 1 || part.lastPiece + 1 != pieces.size()) Fail(Error::ambiguous_part);
    }
    // Everything is bounded from the directory before a single byte is expanded. Deflate
    // cannot exceed 1032:1, so a larger declared size is a lie and is never allocated.
    // Every piece also costs a little, so rereading a part made of empty pieces is bounded too.
    std::uint64_t total = (order.size() - 1) * 64;
    if (total > maximum) Fail(Error::part_limit);
    for (const auto index : order) {
        const auto& e = entries_[index];
        if (e.expanded > maximum - total) Fail(Error::part_limit);
        if (e.method == 8 && e.expanded / 1032 > e.compressed) Fail(Error::corrupt_data);
        total += e.expanded;
    }
    if (total > budget) Fail(Error::part_limit);
    budget -= total;
    std::string out;
    for (const auto index : order) Append(entries_[index], out);
    return out;
}
} // namespace arken::fmt::xps::detail
