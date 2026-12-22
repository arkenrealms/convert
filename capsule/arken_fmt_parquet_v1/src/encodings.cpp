#include "detail.hpp"
#include <algorithm>
#include <cstring>

namespace arken::fmt::parquet::detail {
namespace {
[[noreturn]] void Corrupt() { Raise(Error::corrupt_values); }

// Little-endian, least-significant-bit-first fields. The caller checks the bounds.
class BitReader {
public:
    explicit BitReader(Bytes data) noexcept : data_(data) {}
    std::uint64_t get(unsigned width) noexcept {
        std::uint64_t value = 0;
        for (unsigned got = 0; got < width;) {
            const auto offset = unsigned(bit_ & 7);
            const auto take = std::min(8 - offset, width - got);
            value |= std::uint64_t((unsigned(data_[bit_ >> 3]) >> offset) & ((1u << take) - 1)) << got;
            bit_ += take;
            got += take;
        }
        return value;
    }
private:
    Bytes data_;
    std::size_t bit_ = 0;
};

// DELTA_BINARY_PACKED: exactly `count` values. Advances `data` past the encoded block sequence.
// Arithmetic wraps, as the format specifies.
std::vector<std::uint64_t> DecodeDelta(Bytes& data, std::size_t count) {
    std::size_t at = 0;
    const auto varint = [&] {
        std::uint64_t v = 0;
        if (!Varint(data, at, v)) Corrupt();
        return v;
    };
    const auto blockSize = varint(), miniBlocks = varint(), total = varint();
    auto value = static_cast<std::uint64_t>(ZigZag(varint()));
    if (blockSize == 0 || blockSize % 128 || blockSize > (1u << 24) || miniBlocks == 0 || miniBlocks > blockSize / 32
        || blockSize % miniBlocks || (blockSize / miniBlocks) % 32) Corrupt();
    if (total != count) Corrupt();
    const auto perMini = static_cast<std::size_t>(blockSize / miniBlocks);
    std::vector<std::uint64_t> out;
    if (count) {
        out.reserve(count);
        out.push_back(value);
    }
    while (out.size() < count) {
        const auto minimum = static_cast<std::uint64_t>(ZigZag(varint()));
        if (miniBlocks > data.size() - at) Corrupt();
        const auto widths = data.subspan(at, static_cast<std::size_t>(miniBlocks));
        at += widths.size();
        for (const auto width : widths) {
            if (out.size() == count) break; // unused miniblocks have a width and no data
            if (width > 64) Corrupt();
            const auto wanted = std::min(perMini, count - out.size());
            if (data.size() - at < (std::uint64_t(wanted) * width + 7) / 8) Corrupt();
            BitReader bits(data.subspan(at));
            for (std::size_t i = 0; i < wanted; ++i) {
                value += minimum + bits.get(width);
                out.push_back(value);
            }
            // Some writers cut the padding of the last miniblock.
            at += std::min(perMini / 8 * width, data.size() - at);
        }
    }
    data = data.subspan(at);
    return out;
}
std::vector<std::size_t> DecodeLengths(Bytes& data, std::size_t count) {
    const auto raw = DecodeDelta(data, count);
    std::vector<std::size_t> out;
    out.reserve(count);
    for (const auto v : raw) {
        const auto length = static_cast<std::uint32_t>(v);
        if (length > 0x7fffffffu) Corrupt();
        out.push_back(length);
    }
    return out;
}
void PutLe(std::uint8_t* to, std::uint64_t value, std::size_t width) noexcept {
    for (std::size_t i = 0; i < width; ++i) to[i] = static_cast<std::uint8_t>(value >> (8 * i));
}
void DeltaStrings(Bytes data, std::size_t count, Values& out) {
    const auto lengths = DecodeLengths(data, count);
    out.strings.reserve(count);
    for (const auto length : lengths) {
        if (length > data.size()) Corrupt();
        out.strings.push_back(data.first(length));
        data = data.subspan(length);
    }
}
} // namespace

std::string EncodingName(std::int32_t encoding) {
    constexpr std::string_view names[] = {"PLAIN", "GROUP_VAR_INT", "PLAIN_DICTIONARY", "RLE", "BIT_PACKED", "DELTA_BINARY_PACKED",
        "DELTA_LENGTH_BYTE_ARRAY", "DELTA_BYTE_ARRAY", "RLE_DICTIONARY", "BYTE_STREAM_SPLIT", "ALP"};
    if (encoding >= 0 && encoding < 11) return std::string(names[encoding]);
    return "number " + std::to_string(encoding);
}
std::string_view PhysicalName(Physical type) noexcept {
    constexpr std::string_view names[] = {"BOOLEAN", "INT32", "INT64", "INT96", "FLOAT", "DOUBLE", "BYTE_ARRAY", "FIXED_LEN_BYTE_ARRAY"};
    return names[static_cast<std::size_t>(type)];
}
std::size_t PhysicalWidth(Physical type, std::size_t fixedLength) noexcept {
    switch (type) {
        case Physical::boolean: return 1;
        case Physical::int32: case Physical::float32: return 4;
        case Physical::int64: case Physical::float64: return 8;
        case Physical::int96: return 12;
        case Physical::byte_array: return 0;
        case Physical::fixed: return fixedLength;
    }
    return 0;
}

void DecodeHybrid(Bytes data, unsigned width, std::size_t count, std::vector<std::uint32_t>& out) {
    out.clear();
    out.reserve(count);
    std::size_t at = 0;
    const std::size_t valueBytes = (width + 7) / 8;
    while (out.size() < count) {
        std::uint64_t header = 0;
        if (!Varint(data, at, header)) Corrupt();
        const auto left = count - out.size();
        if (header & 1) {
            const auto groups = header >> 1;
            const auto values = groups > left / 8 ? left : static_cast<std::size_t>(groups * 8);
            if (data.size() - at < (std::uint64_t(values) * width + 7) / 8) Corrupt();
            BitReader bits(data.subspan(at));
            for (std::size_t i = 0; i < values; ++i) out.push_back(static_cast<std::uint32_t>(bits.get(width)));
            const auto remaining = std::uint64_t(data.size() - at);
            at += static_cast<std::size_t>(width && groups > remaining / width ? remaining : groups * width);
        } else {
            const auto run = std::min<std::uint64_t>(header >> 1, left);
            if (data.size() - at < valueBytes) Corrupt();
            std::uint32_t value = 0;
            for (std::size_t i = 0; i < valueBytes; ++i) value |= std::uint32_t(data[at + i]) << (8 * i);
            if (width < 32 && value >> width) Corrupt();
            at += valueBytes;
            out.insert(out.end(), static_cast<std::size_t>(run), value);
        }
    }
}

void DecodeValues(std::int32_t encoding, Physical type, std::size_t fixedLength, Bytes data, std::size_t count, Values& out, Budget& budget) {
    out = {};
    out.count = count;
    const auto width = out.width = PhysicalWidth(type, fixedLength);
    const auto unsupported = [&] {
        Raise(Error::unsupported_encoding, "uses the " + EncodingName(encoding) + " encoding for " + std::string(PhysicalName(type))
            + " values, which this converter does not read");
    };
    if (encoding == 1 || encoding == 4 || encoding < 0 || encoding > 9) unsupported();
    if (count == 0) return;
    switch (encoding) {
        case 0: // PLAIN
            if (type == Physical::boolean) {
                if (data.size() < (count + 7) / 8) Corrupt();
                budget.charge(count);
                out.storage.resize(count);
                for (std::size_t i = 0; i < count; ++i) out.storage[i] = (data[i / 8] >> (i % 8)) & 1;
                out.fixed = out.storage;
            } else if (width) {
                if (data.size() / width < count) Corrupt();
                out.fixed = data.first(count * width);
            } else {
                if (data.size() / 4 < count) Corrupt();
                out.strings.reserve(count);
                for (std::size_t i = 0; i < count; ++i) {
                    if (data.size() < 4) Corrupt();
                    const std::size_t length = Le32(data.data());
                    data = data.subspan(4);
                    if (length > data.size()) Corrupt();
                    out.strings.push_back(data.first(length));
                    data = data.subspan(length);
                }
            }
            return;
        case 3: { // RLE: length-prefixed hybrid of one bit
            if (type != Physical::boolean) unsupported();
            if (data.size() < 4) Corrupt();
            const std::size_t length = Le32(data.data());
            if (length > data.size() - 4) Corrupt();
            budget.charge(std::uint64_t(count) * 5);
            std::vector<std::uint32_t> bits;
            DecodeHybrid(data.subspan(4, length), 1, count, bits);
            out.storage.assign(bits.begin(), bits.end());
            out.fixed = out.storage;
            return;
        }
        case 5: { // DELTA_BINARY_PACKED
            if (type != Physical::int32 && type != Physical::int64) unsupported();
            budget.charge(std::uint64_t(count) * (8 + width));
            const auto values = DecodeDelta(data, count);
            out.storage.resize(count * width);
            for (std::size_t i = 0; i < count; ++i) PutLe(out.storage.data() + i * width, values[i], width);
            out.fixed = out.storage;
            return;
        }
        case 6: // DELTA_LENGTH_BYTE_ARRAY
            if (type != Physical::byte_array) unsupported();
            budget.charge(std::uint64_t(count) * 16);
            DeltaStrings(data, count, out);
            return;
        case 7: { // DELTA_BYTE_ARRAY: shared prefix lengths, then the suffixes
            if (type != Physical::byte_array && type != Physical::fixed) unsupported();
            budget.charge(std::uint64_t(count) * 24);
            const auto prefixes = DecodeLengths(data, count);
            Values suffixes;
            DeltaStrings(data, count, suffixes);
            std::uint64_t total = 0;
            std::size_t previous = 0;
            for (std::size_t i = 0; i < count; ++i) {
                if (prefixes[i] > previous) Corrupt();
                previous = prefixes[i] + suffixes.strings[i].size();
                if (width && previous != width) Corrupt();
                total += previous; // at most 2^31 values of less than 2^33 bytes
            }
            budget.charge(total);
            out.storage.resize(static_cast<std::size_t>(total));
            if (!width) out.strings.reserve(count);
            std::size_t at = 0, before = 0;
            for (std::size_t i = 0; i < count; ++i) {
                const auto suffix = suffixes.strings[i];
                const auto prefix = prefixes[i];
                auto* to = out.storage.data() + at;
                if (prefix) std::memcpy(to, out.storage.data() + before, prefix);
                if (!suffix.empty()) std::memcpy(to + prefix, suffix.data(), suffix.size());
                const auto size = prefix + suffix.size();
                if (!width) out.strings.push_back(Bytes(out.storage).subspan(at, size));
                before = at;
                at += size;
            }
            out.fixed = out.storage;
            return;
        }
        case 9: { // BYTE_STREAM_SPLIT
            if (type == Physical::boolean || type == Physical::byte_array || type == Physical::int96) unsupported();
            if (data.size() / width != count || data.size() % width) Corrupt();
            budget.charge(data.size());
            out.storage.resize(count * width);
            for (std::size_t stream = 0; stream < width; ++stream)
                for (std::size_t i = 0; i < count; ++i) out.storage[i * width + stream] = data[stream * count + i];
            out.fixed = out.storage;
            return;
        }
        default: unsupported(); // dictionary encodings are resolved by the caller
    }
}
} // namespace arken::fmt::parquet::detail
