#include "internal.hpp"
#include <algorithm>

namespace arken::fmt::sevenzip::detail {
namespace {
constexpr std::uint32_t maximumCodersPerFolder = 32;
constexpr std::uint32_t maximumInputsPerFolder = 32;

// Bounds-checked reader. After a failure every read returns zero and ok() stays false.
class Cursor {
public:
    explicit Cursor(Bytes bytes) noexcept : rest_(bytes) {}
    [[nodiscard]] bool ok() const noexcept { return ok_; }
    [[nodiscard]] std::size_t left() const noexcept { return rest_.size(); }
    std::uint8_t byte() noexcept {
        if (rest_.empty()) { ok_ = false; return 0; }
        const auto value = rest_[0];
        rest_ = rest_.subspan(1);
        return value;
    }
    std::uint64_t number() noexcept { // 7z variable-length integer
        const std::uint8_t first = byte();
        std::uint64_t value = 0;
        std::uint8_t mask = 0x80;
        for (unsigned i = 0; i < 8; ++i, mask = static_cast<std::uint8_t>(mask >> 1)) {
            if (!(first & mask)) return value | (std::uint64_t(first & (mask - 1u)) << (8 * i));
            value |= std::uint64_t(byte()) << (8 * i);
        }
        return value;
    }
    Bytes take(std::uint64_t size) noexcept {
        if (size > rest_.size()) { ok_ = false; rest_ = {}; return {}; }
        const auto part = rest_.first(static_cast<std::size_t>(size));
        rest_ = rest_.subspan(static_cast<std::size_t>(size));
        return part;
    }
    void skipProperty() noexcept { (void)take(number()); }
    // Skips sized records until `id`; false when the list ends first.
    bool waitFor(std::uint64_t id) noexcept {
        while (ok_) {
            const auto type = number();
            if (!ok_) return false;
            if (type == id) return true;
            if (type == idEnd) return false;
            skipProperty();
        }
        return false;
    }

private:
    Bytes rest_;
    bool ok_ = true;
};
std::uint64_t CountBits(Bytes bits, std::uint64_t count) noexcept { // most significant bit first
    std::uint64_t sum = 0;
    for (std::uint64_t i = 0; i < count; ++i) sum += (bits[static_cast<std::size_t>(i >> 3)] >> (7 - (i & 7))) & 1u;
    return sum;
}
std::uint32_t Le32(const std::uint8_t* p) noexcept {
    return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) | (std::uint32_t(p[2]) << 16) | (std::uint32_t(p[3]) << 24);
}
// Digest list for `count` items; fills `defined` and `values` when given.
bool ReadDigests(Cursor& in, std::uint64_t count, std::vector<std::uint8_t>* defined, std::vector<std::uint32_t>* values) {
    const bool all = in.byte() != 0;
    Bytes bits;
    if (!all) bits = in.take((count + 7) / 8);
    if (!in.ok()) return false;
    const auto present = all ? count : CountBits(bits, count);
    if (present > in.left() / 4) return false;
    const auto digests = in.take(present * 4);
    if (!defined) return true;
    defined->assign(static_cast<std::size_t>(count), 0);
    values->assign(static_cast<std::size_t>(count), 0);
    std::size_t next = 0;
    for (std::size_t i = 0; i < count; ++i) {
        if (!all && !((bits[i >> 3] >> (7 - (i & 7))) & 1u)) continue;
        (*defined)[i] = 1;
        (*values)[i] = Le32(digests.data() + next);
        next += 4;
    }
    return true;
}

Error ReadFolder(Cursor& in, const Limits& limits, Streams& out) {
    Folder folder;
    const auto coderCount = in.number();
    if (!in.ok() || coderCount == 0) return Error::invalid_header;
    if (coderCount > maximumCodersPerFolder) return Error::unsupported_coder_graph;
    // A record costs far more memory than its three header bytes, which themselves may expand from almost none.
    if (out.coders.size() / 4 > limits.maximumEntries) return Error::entry_limit;
    folder.firstCoder = static_cast<std::uint32_t>(out.coders.size());
    folder.coders = static_cast<std::uint32_t>(coderCount);
    std::uint32_t inputs = 0;
    for (std::uint32_t i = 0; i < folder.coders; ++i) {
        const auto flags = in.byte();
        if (flags & 0xc0) return Error::unsupported_header;
        const unsigned idSize = flags & 15u;
        if (idSize > 8) return Error::unsupported_header;
        Coder coder{0, nullptr, 0, 1};
        for (const auto b : in.take(idSize)) coder.method = (coder.method << 8) | b;
        if (flags & 0x10) {
            const auto ins = in.number(), outs = in.number();
            if (!in.ok()) return Error::invalid_header;
            if (outs != 1) return Error::unsupported_header; // pre-9.20 BCJ2 layout does not use this either
            if (ins > maximumInputsPerFolder) return Error::unsupported_coder_graph;
            coder.inputs = static_cast<std::uint32_t>(ins);
        }
        if (flags & 0x20) {
            const auto props = in.take(in.number());
            coder.props = props.data();
            coder.propsSize = static_cast<std::uint32_t>(props.size());
        }
        if (!in.ok()) return Error::invalid_header;
        inputs += coder.inputs;
        if (inputs > maximumInputsPerFolder) return Error::unsupported_coder_graph;
        out.coders.push_back(coder);
    }
    folder.bonds = folder.coders - 1;
    folder.firstBond = static_cast<std::uint32_t>(out.bonds.size());
    if (inputs < folder.bonds) return Error::invalid_header;
    bool inputUsed[maximumInputsPerFolder] = {}, coderUsed[maximumCodersPerFolder] = {};
    for (std::uint32_t i = 0; i < folder.bonds; ++i) {
        const auto input = in.number(), coder = in.number();
        if (!in.ok() || input >= inputs || coder >= folder.coders || inputUsed[input] || coderUsed[coder]) return Error::invalid_header;
        inputUsed[input] = coderUsed[coder] = true;
        out.bonds.push_back({static_cast<std::uint32_t>(input), static_cast<std::uint32_t>(coder)});
    }
    folder.packs = inputs - folder.bonds;
    if (folder.packs == 0) return Error::invalid_header;
    folder.firstPack = static_cast<std::uint32_t>(out.packInputs.size());
    if (folder.packs == 1) {
        std::uint32_t input = 0;
        while (inputUsed[input]) ++input; // exactly one is free: inputs == bonds + 1
        out.packInputs.push_back(input);
    } else {
        for (std::uint32_t i = 0; i < folder.packs; ++i) {
            const auto input = in.number();
            if (!in.ok() || input >= inputs || inputUsed[input]) return Error::invalid_header;
            inputUsed[input] = true;
            out.packInputs.push_back(static_cast<std::uint32_t>(input));
        }
    }
    while (coderUsed[folder.mainCoder]) ++folder.mainCoder; // exactly one is free: coders == bonds + 1
    out.folders.push_back(folder);
    return Error::none;
}

Error ReadStreams(Cursor& in, const Limits& limits, Streams& out, std::uint64_t& subStreams) {
    subStreams = 0;
    auto type = in.number();
    if (type == idPackInfo) {
        out.packOffset = in.number();
        const auto count = in.number();
        if (!in.ok() || !in.waitFor(idSize)) return Error::invalid_header;
        if (count > in.left()) return Error::invalid_header; // at least one byte per size
        if (count / 4 > limits.maximumEntries) return Error::entry_limit;
        out.packSizes.reserve(static_cast<std::size_t>(count));
        for (std::uint64_t i = 0; i < count; ++i) out.packSizes.push_back(in.number());
        for (type = in.number(); in.ok() && type != idEnd; type = in.number()) {
            if (type == idCrc) {
                if (!ReadDigests(in, count, nullptr, nullptr)) return Error::invalid_header;
            } else {
                in.skipProperty();
            }
        }
        type = in.number();
    }
    if (!in.ok()) return Error::invalid_header;
    if (type == idUnpackInfo) {
        if (!in.waitFor(idFolder)) return Error::invalid_header;
        const auto count = in.number();
        const auto external = in.byte();
        if (!in.ok() || count > in.left()) return Error::invalid_header;
        if (external) return Error::unsupported_header;
        if (count > limits.maximumEntries) return Error::entry_limit;
        for (std::uint64_t i = 0; i < count; ++i)
            if (const auto error = ReadFolder(in, limits, out); error != Error::none) return error;
        if (out.packInputs.size() > out.packSizes.size()) return Error::invalid_header;
        if (!in.waitFor(idCodersUnpackSize) || out.coders.size() > in.left()) return Error::invalid_header;
        out.unpackSizes.reserve(out.coders.size());
        for (std::size_t i = 0; i < out.coders.size(); ++i) out.unpackSizes.push_back(in.number());
        for (type = in.number(); in.ok() && type != idEnd; type = in.number()) {
            if (type == idCrc) {
                if (!ReadDigests(in, count, &out.folderCrcDefined, &out.folderCrcs)) return Error::invalid_header;
            } else {
                in.skipProperty();
            }
        }
        type = in.number();
    }
    if (!in.ok()) return Error::invalid_header;
    if (out.folderCrcDefined.empty()) {
        out.folderCrcDefined.assign(out.folders.size(), 0);
        out.folderCrcs.assign(out.folders.size(), 0);
    }
    subStreams = out.folders.size();
    if (type == idSubStreams) {
        std::uint64_t sizes = 0, digests = 0;
        for (const auto defined : out.folderCrcDefined) digests += !defined;
        for (type = in.number(); in.ok() && type != idCrc && type != idSize && type != idEnd; type = in.number()) {
            if (type != idNumUnpackStream) { in.skipProperty(); continue; }
            subStreams = sizes = digests = 0;
            for (std::size_t i = 0; i < out.folders.size(); ++i) {
                const auto streams = in.number();
                if (!in.ok()) return Error::invalid_header;
                if (streams > limits.maximumEntries || subStreams + streams > limits.maximumEntries) return Error::entry_limit;
                subStreams += streams;
                if (streams) sizes += streams - 1;
                if (streams != 1 || !out.folderCrcDefined[i]) digests += streams;
                // The SDK would misattribute this folder's bytes to a later entry.
                if (!streams && out.unpackSizes[out.folders[i].firstCoder + out.folders[i].mainCoder]) return Error::unsupported_header;
            }
        }
        if (type == idSize) {
            for (std::uint64_t i = 0; i < sizes && in.ok(); ++i) (void)in.number();
            type = in.number();
        }
        for (; in.ok() && type != idEnd; type = in.number()) {
            if (type == idCrc) {
                if (!ReadDigests(in, digests, nullptr, nullptr)) return Error::invalid_header;
            } else {
                in.skipProperty();
            }
        }
        type = in.number();
    }
    return in.ok() && type == idEnd ? Error::none : Error::invalid_header;
}
}

Error WalkEncodedHeader(Bytes bytes, const Limits& limits, Streams& out) {
    Cursor in(bytes);
    std::uint64_t subStreams = 0;
    if (const auto error = ReadStreams(in, limits, out, subStreams); error != Error::none) return error;
    if (out.folders.empty()) return Error::invalid_header;
    return out.folders.size() == 1 ? Error::none : Error::unsupported_header;
}

Error WalkHeader(Bytes bytes, const Limits& limits, HeaderFacts& out) {
    Cursor in(bytes);
    auto type = in.number();
    if (type == idArchiveProperties) {
        for (type = in.number(); in.ok() && type != idEnd; type = in.number()) {
            in.skipProperty();
            ++out.propertiesDropped;
        }
        type = in.number();
    }
    if (type == idAdditionalStreams) return Error::unsupported_header;
    std::uint64_t subStreams = 0;
    if (type == idMainStreams) {
        if (const auto error = ReadStreams(in, limits, out.streams, subStreams); error != Error::none) return error;
        type = in.number();
    }
    if (!in.ok()) return Error::invalid_header;
    if (type == idEnd) return Error::none;
    if (type != idFiles) return Error::invalid_header;
    out.files = in.number();
    if (!in.ok()) return Error::invalid_header;
    if (out.files > limits.maximumEntries) return Error::entry_limit;
    std::uint64_t emptyStreams = 0;
    std::uint32_t seen = 0;
    for (type = in.number(); in.ok() && type != idEnd; type = in.number()) {
        Cursor property(in.take(in.number()));
        if (!in.ok()) return Error::invalid_header;
        if (type >= idEmptyStream && type <= idAttributes) {
            if (seen & (1u << type)) return Error::invalid_header; // repeated property
            seen |= 1u << type;
        }
        switch (type) {
        case idEmptyStream: {
            const auto bits = property.take((out.files + 7) / 8);
            if (!property.ok()) return Error::invalid_header;
            emptyStreams = CountBits(bits, out.files);
            break;
        }
        case idAnti: {
            if (!(seen & (1u << idEmptyStream))) return Error::invalid_header;
            const auto bits = property.take((emptyStreams + 7) / 8);
            if (!property.ok()) return Error::invalid_header;
            if (CountBits(bits, emptyStreams)) return Error::anti_item;
            break;
        }
        case idNames:
            if (property.byte() != 0) return property.ok() ? Error::unsupported_header : Error::invalid_header;
            if (property.left() / 2 < out.files) return Error::invalid_header;
            break;
        case idCreationTime: case idAccessTime: case idModificationTime: case idAttributes: {
            const bool all = property.byte() != 0;
            const auto bits = all ? Bytes{} : property.take((out.files + 7) / 8);
            const auto external = property.byte();
            if (!property.ok()) return Error::invalid_header;
            if (external) return Error::unsupported_header;
            if (type == idAccessTime) out.accessTimes = all ? out.files : CountBits(bits, out.files);
            break;
        }
        case idEmptyFile: case idDummy: break;
        case idStartPosition: case idComment: default: ++out.propertiesDropped; break;
        }
    }
    if (!in.ok()) return Error::invalid_header;
    return Error::none; // structure after this point is the SDK's to judge
}
} // namespace arken::fmt::sevenzip::detail
