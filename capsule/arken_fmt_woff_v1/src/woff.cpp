#include "detail.hpp"

namespace arken::fmt::woff {
using namespace detail;

DecodeResult DecodeWoff(Bytes source, const ReadOptions& options, const Limits& limits) noexcept {
    return Guard<DecodeResult>([&](DecodeResult& result) {
        auto& statistics = result.statistics;
        if (source.size() > limits.maximumSourceBytes) throw Failure{Error::source_limit};
        if (source.size() < 4) throw Failure{Error::truncated};
        if (Be32(source, 0) == Tag("wOF2")) throw Failure{Error::woff2_source};
        if (Be32(source, 0) != Tag("wOFF")) throw Failure{Error::wrong_magic};
        if (source.size() < 44) throw Failure{Error::truncated};
        Face face;
        face.version = Be32(source, 4);
        if (!SupportedVersion(face.version)) throw Failure{Error::unsupported_flavour};
        const std::uint64_t length = Be32(source, 8);
        if (length > source.size()) throw Failure{Error::truncated};
        if (length < 44) throw Failure{Error::invalid_header};
        if (length < source.size()) {
            if (!options.repair) throw Failure{Error::extraneous_data};
            statistics.unreferencedBytes += source.size() - length;
            source = source.first(static_cast<std::size_t>(length));
        }
        const auto count = Be16(source, 12);
        if (count == 0 || Be16(source, 14) != 0) throw Failure{Error::invalid_header};
        if (count > limits.maximumTables || count > 4095) throw Failure{Error::table_limit};
        const std::uint64_t directoryEnd = 44 + 20ull * count;
        if (source.size() < directoryEnd) throw Failure{Error::truncated};

        std::vector<Range> ranges{{0, directoryEnd, 0, 0, false}};
        const auto block = [&](std::size_t at, bool expanded) -> std::uint64_t {
            const std::uint64_t offset = Be32(source, at), size = Be32(source, at + 4);
            if ((offset == 0) != (size == 0) || (expanded && (Be32(source, at + 8) == 0) != (size == 0)))
                throw Failure{Error::invalid_header};
            if (!size) return 0;
            if (offset > source.size() || size > source.size() - offset) throw Failure{Error::table_out_of_bounds};
            if ((offset & 3) && !options.repair) throw Failure{Error::misaligned_table};
            ranges.push_back({offset, offset + size, 0, 0, false});
            return size;
        };
        statistics.metadataBytes = block(24, true);
        statistics.privateBytes = block(36, false);

        std::uint64_t total = 12 + 16ull * count;
        struct Stored { std::uint32_t tag; std::size_t original; Bytes data; };
        std::vector<Stored> stored;
        stored.reserve(count);
        face.tables.reserve(count);
        for (std::uint32_t i = 0; i < count; ++i) {
            const auto record = 44 + 20 * std::size_t(i);
            const auto tag = Be32(source, record);
            const std::uint64_t offset = Be32(source, record + 4), compressed = Be32(source, record + 8),
                original = Be32(source, record + 12);
            RequirePrintableTag(tag);
            if (compressed > original) throw Failure{Error::invalid_compressed_length, tag};
            if (offset > source.size() || compressed > source.size() - offset) throw Failure{Error::table_out_of_bounds, tag};
            if (compressed) {
                if (offset & 3) {
                    if (!options.repair) throw Failure{Error::misaligned_table, tag};
                    ++statistics.misalignedTables;
                }
                ranges.push_back({offset, offset + compressed, 0, tag, false});
            }
            total += Padded(original);
            stored.push_back({tag, static_cast<std::size_t>(original),
                source.subspan(static_cast<std::size_t>(offset), static_cast<std::size_t>(compressed))});
            face.tables.push_back({tag, Be32(source, record + 16), {}});
        }
        const auto before = statistics.unreferencedBytes;
        CheckRanges(ranges, source, statistics);
        if (statistics.unreferencedBytes != before && !options.repair) throw Failure{Error::extraneous_data};
        if (total > limits.maximumModelBytes || total > 0xffffffffull) throw Failure{Error::model_limit};
        if (total != Be32(source, 16)) throw Failure{Error::size_mismatch};

        std::vector<std::vector<std::byte>> inflated(count);
        for (std::size_t i = 0; i < stored.size(); ++i) {
            const auto original = stored[i].original;
            if (stored[i].data.size() == original) {
                face.tables[i].data = stored[i].data;
                continue;
            }
            ++statistics.compressedTables;
            switch (InflateZlib(stored[i].data, original, inflated[i])) {
                case InflateStatus::ok: break;
                case InflateStatus::corrupt: throw Failure{Error::corrupt_compressed_table, stored[i].tag};
                case InflateStatus::overflow:
                case InflateStatus::short_output: throw Failure{Error::decompressed_length_mismatch, stored[i].tag};
            }
            face.tables[i].data = inflated[i];
        }
        SortTables(face, statistics);
        VerifyChecksums(face, options, statistics);
        ValidateFace(face, options, statistics);
        statistics.sourceFaces = 1;
        std::uint32_t declared = 0;
        for (const auto& table : face.tables)
            if (table.tag == Tag("head")) declared = Be32(table.data, 8);
        result.fonts.faces.push_back({BuildSfnt(face)});
        std::size_t at = 12 + 16 * face.tables.size();
        for (const auto& table : face.tables) {
            if (table.tag == Tag("head") && Be32(result.fonts.faces[0].sfnt, at + 8) != declared) ++statistics.adjustmentsCorrected;
            at += static_cast<std::size_t>(Padded(table.data.size()));
        }
    });
}

EncodeResult EncodeWoff(const FontCollection& fonts, const ReadOptions& options, const Limits& limits) noexcept {
    return Guard<EncodeResult>([&](EncodeResult& result) {
        if (fonts.faces.empty()) throw Failure{Error::no_faces};
        if (fonts.faces.size() > 1) throw Failure{Error::multiple_faces};
        // Compress the canonical file, so the decoded font is byte for byte the TTF or OTF output.
        const auto canonical = BuildSfnt(ReadModelFace(fonts, 0, options, limits, result.statistics));
        Statistics ignored;
        const auto face = ReadSfnt(canonical, options, limits, ignored);
        const auto count = static_cast<std::uint32_t>(face.tables.size());
        std::uint64_t size = 44 + 20ull * count;
        // Only an expanding source (a WOFF bomb) gets past 64 MiB with default limits. Its highly repetitive
        // tables are the slowest input of the match search, so the search is kept short.
        const int effort = canonical.size() > 64ull * 1024 * 1024 ? 5 : 32;
        std::vector<std::vector<std::byte>> compressed(count);
        std::uint32_t fontRevision = 0;
        for (std::size_t i = 0; i < count; ++i) {
            const auto& table = face.tables[i];
            if (table.tag == Tag("head")) fontRevision = Be32(table.data, 4);
            if (!table.data.empty()) {
                if (!DeflateZlib(table.data, effort, compressed[i])) throw Failure{Error::compression_failed, table.tag};
                if (compressed[i].size() >= table.data.size()) compressed[i] = {};
                else ++result.statistics.compressedTables;
            }
            size += Padded(compressed[i].empty() ? table.data.size() : compressed[i].size());
            if (size > limits.maximumOutputBytes || size > 0xffffffffull) throw Failure{Error::output_limit};
        }
        auto& out = result.bytes;
        out.reserve(static_cast<std::size_t>(size));
        Put32(out, Tag("wOFF"));
        Put32(out, face.version);
        Put32(out, static_cast<std::uint32_t>(size));
        Put16(out, count);
        Put16(out, 0);
        Put32(out, static_cast<std::uint32_t>(canonical.size()));
        Put32(out, fontRevision); // majorVersion, minorVersion of the packaged font
        for (int i = 0; i < 5; ++i) Put32(out, 0); // no metadata, no private data
        std::uint64_t offset = 44 + 20ull * count;
        for (std::size_t i = 0; i < count; ++i) {
            const auto& table = face.tables[i];
            const auto length = compressed[i].empty() ? table.data.size() : compressed[i].size();
            Put32(out, table.tag);
            Put32(out, static_cast<std::uint32_t>(offset));
            Put32(out, static_cast<std::uint32_t>(length));
            Put32(out, static_cast<std::uint32_t>(table.data.size()));
            Put32(out, table.checksum);
            offset += Padded(length);
        }
        for (std::size_t i = 0; i < count; ++i) {
            const Bytes data = compressed[i].empty() ? face.tables[i].data : Bytes(compressed[i]);
            out.insert(out.end(), data.begin(), data.end());
            out.resize(static_cast<std::size_t>(Padded(out.size())));
        }
    });
}
} // namespace arken::fmt::woff
