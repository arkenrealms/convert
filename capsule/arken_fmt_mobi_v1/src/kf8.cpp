#include "detail.hpp"
#include <bit>

// Kindle Format 8: the text is one flow holding, for every XHTML file, a skeleton followed
// by the fragments to insert into it. Two index tables (INDX records with a TAGX tag table)
// give the skeleton extents and the insertion points.
namespace arken::fmt::mobi::detail {
namespace {
constexpr auto bad = Error::invalid_index;
struct Tag { std::uint32_t id = 0, values = 0, mask = 0; bool end = false; };
struct IndexEntry {
    std::string_view name;
    std::vector<std::pair<std::uint32_t, std::vector<std::uint32_t>>> tags;
    [[nodiscard]] std::uint32_t Value(std::uint32_t tag, std::size_t at) const {
        for (const auto& [id, values] : tags)
            if (id == tag && at < values.size()) return values[at];
        Fail(bad);
    }
};

// Forward variable-width integer: seven bits a byte, high bit on the last one.
std::uint32_t Varint(std::string_view s, std::size_t& p) {
    std::uint32_t value = 0;
    for (int i = 0; i < 5; ++i) {
        if (p >= s.size()) Fail(bad);
        const auto b = U8(s, p++);
        value = (value << 7) | (b & 0x7f);
        if (b & 0x80) return value;
    }
    Fail(bad);
}

std::vector<IndexEntry> ReadIndex(const Database& db, const Header& h, std::uint32_t at, const Limits& limits) {
    const std::size_t available = db.records.size() - h.base;
    if (at >= available) Fail(bad);
    const auto main = db.records[h.base + at];
    if (Slice(main, 0, 4, bad) != "INDX") Fail(bad);
    const std::size_t tagx = Be32(main, 4, bad);
    const std::uint32_t recordCount = Be32(main, 24, bad);
    if (recordCount >= available - at) Fail(bad);
    if (Slice(main, tagx, 4, bad) != "TAGX") Fail(bad);
    const std::uint32_t tagxLength = Be32(main, tagx + 4, bad), controlBytes = Be32(main, tagx + 8, bad);
    if (tagxLength < 12 || tagxLength > 12 + 4 * 256 || (tagxLength & 3) || controlBytes == 0 || controlBytes > 16) Fail(bad);
    const auto table = Slice(main, tagx + 12, tagxLength - 12, bad);
    std::vector<Tag> tags;
    for (std::size_t p = 0; p < table.size(); p += 4)
        tags.push_back(Tag{U8(table, p), U8(table, p + 1), U8(table, p + 2), U8(table, p + 3) == 1});

    std::vector<IndexEntry> entries;
    // Tags and values together: a tag may hold no value at all and still takes memory.
    std::uint64_t valueBudget = limits.maximumItems > 1u << 24 ? std::uint64_t(1) << 26 : limits.maximumItems * 4;
    for (std::uint32_t r = 1; r <= recordCount; ++r) {
        const auto record = db.records[h.base + at + r];
        if (Slice(record, 0, 4, bad) != "INDX") Fail(bad);
        const std::size_t idxt = Be32(record, 20, bad);
        const std::uint32_t count = Be32(record, 24, bad);
        if (Slice(record, idxt, 4, bad) != "IDXT" || count > (record.size() - idxt - 4) / 2) Fail(bad);
        if (count > limits.maximumItems - std::min<std::uint64_t>(limits.maximumItems, entries.size())) Fail(Error::item_limit);
        for (std::uint32_t i = 0; i < count; ++i) {
            const std::size_t start = Be16(record, idxt + 4 + 2 * i, bad);
            const std::size_t end = i + 1 < count ? Be16(record, idxt + 6 + 2 * i, bad) : idxt;
            if (end <= start || end > idxt) Fail(bad);
            const auto raw = record.substr(start, end - start);
            IndexEntry entry;
            entry.name = Slice(raw, 1, U8(raw, 0), bad);
            std::size_t control = 1 + entry.name.size(), p = control + controlBytes;
            if (p > raw.size()) Fail(bad);
            // First the counts of all tags, then their values.
            struct Pending { const Tag* tag; std::uint32_t count, bytes; };
            std::vector<Pending> pending;
            for (const auto& tag : tags) {
                if (tag.end) { ++control; continue; }
                if (control >= 1 + entry.name.size() + controlBytes) Fail(bad);
                const auto value = U8(raw, control) & tag.mask;
                if (!value) continue;
                if (value == tag.mask && std::popcount(tag.mask) > 1) pending.push_back({&tag, 0, Varint(raw, p)});
                else pending.push_back({&tag, value >> std::countr_zero(tag.mask), 0});
            }
            for (const auto& item : pending) {
                if (valueBudget == 0) Fail(Error::item_limit);
                --valueBudget;
                std::vector<std::uint32_t> values;
                const auto read = [&] {
                    if (valueBudget == 0) Fail(Error::item_limit);
                    --valueBudget;
                    values.push_back(Varint(raw, p));
                };
                if (item.count) {
                    for (std::uint32_t n = 0; n < item.count * item.tag->values; ++n) read();
                } else {
                    if (item.bytes > raw.size() - p) Fail(bad);
                    const auto stop = p + item.bytes;
                    while (p < stop) read();
                    if (p != stop) Fail(bad);
                }
                entry.tags.emplace_back(item.tag->id, std::move(values));
            }
            entries.push_back(std::move(entry));
        }
    }
    return entries;
}

std::uint64_t Decimal(std::string_view digits) {
    if (digits.empty() || digits.size() > 12) Fail(bad);
    std::uint64_t value = 0;
    for (const char c : digits) {
        if (c < '0' || c > '9') Fail(bad);
        value = value * 10 + std::uint64_t(c - '0');
    }
    return value;
}

// An insertion point inside a tag is moved behind it (some books have such offsets).
// Adds the bytes it looked at to `searched`.
std::size_t OutsideTag(const std::string& text, std::size_t at, std::uint64_t& searched) {
    constexpr std::size_t window = 4096;
    const std::string_view view(text);
    const auto from = at > window ? at - window : 0;
    const auto open = view.substr(from, at - from).find_last_of("<>");
    searched += at - from - (open == std::string_view::npos ? 0 : open);
    if (open == std::string_view::npos || view[from + open] != '<') return at;
    const auto close = view.substr(at, window).find_first_of("<>");
    searched += close == std::string_view::npos ? window : close;
    if (close == std::string_view::npos || view[at + close] != '>') return at;
    return at + close + 1;
}
}

Kf8Text ReassembleKf8(const Database& db, const Header& h, const std::string& text, const Limits& limits) {
    Kf8Text result;
    std::string_view flow = text;
    if (h.fdst != none32 && h.fdst != 0) {
        const auto record = h.fdst < db.records.size() - h.base ? db.records[h.base + h.fdst] : std::string_view{};
        // A book with a single flow has no FDST record: the field keeps its MOBI 6 meaning
        // (first and last content record). With more flows the record must exist.
        if (record.substr(0, 4) != "FDST") {
            if (h.flows > 1) Fail(bad);
        } else {
            const auto table = Be32(record, 4, bad), count = Be32(record, 8, bad);
            if (count == 0 || table > record.size() || count > (record.size() - table) / 8) Fail(bad);
            std::uint64_t previous = 0;
            for (std::uint32_t i = 0; i < count; ++i) {
                const std::uint64_t start = Be32(record, table + 8 * std::size_t(i), bad), end = Be32(record, table + 8 * std::size_t(i) + 4, bad);
                if (start != previous || end < start || end > text.size()) Fail(bad);
                // Text behind the end of the last flow belongs to that flow.
                if (i == 0 && count > 1) flow = flow.substr(0, static_cast<std::size_t>(end));
                previous = end;
            }
            result.otherFlows = count - 1;
        }
    }
    if (h.skeleton == none32 || h.skeleton == 0) {
        result.parts.emplace_back(flow);
        return result;
    }
    const auto skeletons = ReadIndex(db, h, h.skeleton, limits);
    const auto fragments = h.fragment == none32 || h.fragment == 0 ? std::vector<IndexEntry>{} : ReadIndex(db, h, h.fragment, limits);
    std::uint64_t cursor = 0, moved = 0;
    std::size_t next = 0;
    const auto unreferenced = [&](std::uint64_t to) {
        if (to < cursor || to > flow.size()) Fail(bad);
        if (to == cursor) return;
        // Never lose text: bytes that no table names are read as a part of their own.
        result.unreferencedBytes += to - cursor;
        result.parts.emplace_back(flow.substr(static_cast<std::size_t>(cursor), static_cast<std::size_t>(to - cursor)));
        cursor = to;
    };
    for (const auto& skeleton : skeletons) {
        const auto count = skeleton.Value(1, 0);
        const std::uint64_t position = skeleton.Value(6, 0), length = skeleton.Value(6, 1);
        unreferenced(position);
        std::string part(Slice(flow, position, length, bad));
        cursor = position + length;
        if (count > fragments.size() - next) Fail(bad);
        for (std::uint32_t i = 0; i < count; ++i, ++next) {
            const auto& fragment = fragments[next];
            const auto insert = Decimal(fragment.name);
            const std::uint64_t size = fragment.Value(6, 1);
            if (insert < position || insert - position > part.size()) Fail(bad);
            const auto piece = Slice(flow, cursor, size, bad);
            auto at = static_cast<std::size_t>(insert - position);
            const auto outside = OutsideTag(part, at, moved);
            if (outside != at) ++result.relocated;
            at = outside;
            moved += part.size() - at;
            if (moved > limits.maximumMoveBytes) Fail(Error::text_limit);
            part.insert(at, piece);
            cursor += size;
            ++result.fragments;
        }
        result.parts.push_back(std::move(part));
    }
    if (next != fragments.size()) Fail(bad);
    unreferenced(flow.size());
    result.reassembled = true;
    return result;
}
} // namespace arken::fmt::mobi::detail
