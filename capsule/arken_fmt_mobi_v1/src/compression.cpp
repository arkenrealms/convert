#include "detail.hpp"
#include <array>
#include <memory>

// Text records: trailing entries, PalmDOC LZ77 and HUFF/CDIC.
namespace arken::fmt::mobi::detail {
namespace {
void Reserve(const std::string& out, std::uint64_t more, std::uint64_t limit) {
    if (out.size() > limit || more > limit - out.size()) Fail(Error::text_limit);
}

// Drops the entries that bits 1..15 of the extra-data flags announce (each ends with its
// own size as a backwards variable-width integer) and then the multibyte overlap (bit 0).
std::string_view StripTrailing(std::string_view record, std::uint32_t flags) {
    for (std::uint32_t bits = flags >> 1; bits; bits >>= 1) {
        if (!(bits & 1)) continue;
        std::uint32_t size = 0, shift = 0;
        std::size_t at = record.size();
        while (true) {
            if (at == 0) Fail(Error::corrupt_text);
            const auto b = U8(record, --at);
            size |= (b & 0x7f) << shift;
            shift += 7;
            if ((b & 0x80) || shift >= 28) break;
        }
        if (size == 0 || size > record.size()) Fail(Error::corrupt_text);
        record.remove_suffix(size);
    }
    if (flags & 1) {
        if (record.empty()) Fail(Error::corrupt_text);
        const std::size_t size = (U8(record, record.size() - 1) & 3) + 1;
        if (size > record.size()) Fail(Error::corrupt_text);
        record.remove_suffix(size);
    }
    return record;
}

void ExpandLz77(std::string_view in, std::string& out, std::uint64_t limit) {
    const std::size_t base = out.size();
    for (std::size_t i = 0; i < in.size();) {
        const auto c = U8(in, i++);
        if (c == 0 || (c >= 9 && c < 0x80)) {
            Reserve(out, 1, limit);
            out.push_back(static_cast<char>(c));
        } else if (c <= 8) {
            if (c > in.size() - i) Fail(Error::corrupt_text);
            Reserve(out, c, limit);
            out.append(in.substr(i, c));
            i += c;
        } else if (c >= 0xc0) {
            Reserve(out, 2, limit);
            out.push_back(' ');
            out.push_back(static_cast<char>(c ^ 0x80));
        } else {
            if (i == in.size()) Fail(Error::corrupt_text);
            const auto pair = ((c << 8) | U8(in, i++)) & 0x3fff;
            const std::size_t distance = pair >> 3, length = (pair & 7) + 3;
            if (distance == 0 || distance > out.size() - base) Fail(Error::corrupt_text);
            Reserve(out, length, limit);
            for (std::size_t n = 0; n < length; ++n) out.push_back(out[out.size() - distance]);
        }
    }
}

// Canonical Huffman codes (HUFF record) naming phrases (CDIC records). A phrase is either
// literal text or itself Huffman-coded; coded phrases are expanded once, on first use.
class HuffDecoder {
public:
    HuffDecoder(const Database& db, const Header& h, const Limits& limits) : limits_(limits) {
        constexpr auto bad = Error::corrupt_text;
        if (h.huffCount < 2 || h.huffCount > 4096 || h.huffRecord >= db.records.size() - h.base
            || h.huffCount > db.records.size() - h.base - h.huffRecord)
            Fail(Error::invalid_header);
        const auto huff = db.records[h.base + h.huffRecord];
        if (Slice(huff, 0, 4, bad) != "HUFF") Fail(bad);
        const std::size_t first = Be32(huff, 8, bad), second = Be32(huff, 12, bad);
        for (std::size_t i = 0; i < 256; ++i) {
            const auto v = Be32(huff, first + 4 * i, bad);
            auto& e = first_[i];
            e.length = v & 0x1f;
            e.terminal = (v & 0x80) != 0;
            if (e.length == 0 || (e.length <= 8 && !e.terminal)) Fail(bad);
            e.maximum = Widen(v >> 8, e.length);
        }
        for (std::uint32_t n = 1; n <= 32; ++n) {
            minimum_[n] = std::uint64_t(Be32(huff, second + 8 * (n - 1), bad)) << (32 - n);
            maximum_[n] = Widen(Be32(huff, second + 8 * (n - 1) + 4, bad), n);
        }
        for (std::uint32_t r = 1; r < h.huffCount; ++r) {
            const auto cdic = db.records[h.base + h.huffRecord + r];
            if (Slice(cdic, 0, 4, bad) != "CDIC") Fail(bad);
            const std::uint64_t total = Be32(cdic, 8, bad);
            const auto bits = Be32(cdic, 12, bad);
            if (bits > 16 || total < phrases_.size()) Fail(bad);
            const auto count = std::min<std::uint64_t>(std::uint64_t(1) << bits, total - phrases_.size());
            if (count > cdic.size() / 2) Fail(bad);
            if (count > limits.maximumPhrases - std::min<std::uint64_t>(limits.maximumPhrases, phrases_.size())) Fail(Error::item_limit);
            for (std::size_t i = 0; i < count; ++i) {
                const std::size_t at = 16 + std::size_t(Be16(cdic, 16 + 2 * i, bad));
                const auto size = Be16(cdic, at, bad);
                Phrase phrase;
                phrase.bytes = Slice(cdic, at + 2, size & 0x7fff, bad);
                phrase.state = size & 0x8000 ? State::ready : State::coded;
                phrases_.push_back(phrase);
            }
        }
        expanded_.resize(phrases_.size());
    }
    void Expand(std::string_view in, std::string& out, std::uint64_t limit, std::uint32_t depth = 0) {
        const std::uint64_t bits = std::uint64_t(in.size()) * 8;
        for (std::uint64_t at = 0; at < bits;) {
            const auto code = Window(in, at);
            const auto& e = first_[code >> 24];
            std::uint32_t length = e.length;
            std::uint64_t top = e.maximum;
            if (!e.terminal) {
                while (length <= 32 && code < minimum_[length]) ++length;
                if (length <= 32) top = maximum_[length];
            }
            if (length > bits - at) {
                // Only padding inside the last byte may be left over.
                if (bits - at >= 8) Fail(Error::corrupt_text);
                break;
            }
            at += length;
            if (length > 32 || top < code) Fail(Error::corrupt_text);
            const auto index = (top - code) >> (32 - length);
            if (index >= phrases_.size()) Fail(Error::corrupt_text);
            const auto text = Text(static_cast<std::size_t>(index), depth);
            Reserve(out, text.size(), limit);
            out.append(text);
        }
    }

private:
    static constexpr std::uint64_t maximumPhrase = 1024 * 1024; // Real phrases are a few dozen bytes.
    enum class State : std::uint8_t { ready, coded, expanding };
    struct Entry { std::uint32_t length = 0; bool terminal = false; std::uint64_t maximum = 0; };
    struct Phrase { std::string_view bytes; State state = State::coded; };
    static std::uint64_t Widen(std::uint64_t value, std::uint32_t length) { return ((value + 1) << (32 - length)) - 1; }
    static std::uint64_t Window(std::string_view in, std::uint64_t at) {
        const auto byte = static_cast<std::size_t>(at >> 3);
        std::uint64_t v = 0;
        for (std::size_t i = 0; i < 5; ++i) v = (v << 8) | (byte + i < in.size() ? U8(in, byte + i) : 0);
        return (v >> (8 - (at & 7))) & 0xffffffffu;
    }
    std::string_view Text(std::size_t index, std::uint32_t depth) {
        if (phrases_[index].state == State::expanding) Fail(Error::corrupt_text); // A cycle.
        if (phrases_[index].state == State::coded) {
            if (depth >= limits_.maximumPhraseDepth) Fail(Error::corrupt_text);
            const auto coded = phrases_[index].bytes;
            phrases_[index].state = State::expanding;
            // Overlapping phrases may name the same bytes many times: bound the input work too.
            if (coded.size() > limits_.maximumPhraseBytes - work_) Fail(Error::text_limit);
            work_ += coded.size();
            std::string text;
            Expand(coded, text, std::min(maximumPhrase, limits_.maximumPhraseBytes - used_), depth + 1);
            if (text.size() > limits_.maximumPhraseBytes - used_) Fail(Error::text_limit);
            used_ += text.size();
            expanded_[index] = std::move(text); // expanded_ never reallocates, so views stay valid.
            phrases_[index].bytes = expanded_[index];
            phrases_[index].state = State::ready;
        }
        return phrases_[index].bytes;
    }
    const Limits& limits_;
    std::array<Entry, 256> first_{};
    std::array<std::uint64_t, 33> minimum_{}, maximum_{};
    std::vector<Phrase> phrases_;
    std::vector<std::string> expanded_;
    std::uint64_t work_ = 0, used_ = 0;
};
}

std::string ReadText(const Database& db, const Header& h, const Limits& limits) {
    if (h.textLength > limits.maximumTextBytes) Fail(Error::text_limit);
    std::string out;
    out.reserve(std::min<std::size_t>(h.textLength, std::size_t(h.textRecords) * 65536));
    std::unique_ptr<HuffDecoder> huff;
    if (h.compression == Compression::huff) huff = std::make_unique<HuffDecoder>(db, h, limits);
    for (std::size_t i = 1; i <= h.textRecords; ++i) { // ReadHeader() checked the count.
        const auto record = StripTrailing(db.records[h.base + i], h.extraFlags);
        switch (h.compression) {
            case Compression::stored:
                Reserve(out, record.size(), limits.maximumTextBytes);
                out.append(record);
                break;
            case Compression::lz77: ExpandLz77(record, out, limits.maximumTextBytes); break;
            case Compression::huff: huff->Expand(record, out, limits.maximumTextBytes); break;
        }
    }
    if (out.size() < h.textLength) Fail(Error::corrupt_text);
    return out;
}
} // namespace arken::fmt::mobi::detail
