#include "codec.hpp"

namespace arken::fmt::jp2 {
namespace {
using namespace detail;

struct Channel {
    std::uint32_t component = 0;
    std::int32_t column = -1; // palette column, or -1 for the sample itself
    std::uint32_t precision = 8;
    bool isSigned = false;
};
struct Plan {
    std::uint32_t colours = 3;
    std::array<Channel, 3> colour{};
    std::optional<Channel> alpha;
    bool premultiplied = false, luma = false; // luma: sYCC
    bool icc = false;
};

Error SelectChannels(const File& file, const Codestream& stream, std::vector<Channel>& channels, Info& info) {
    const auto direct = [&](std::uint32_t component) {
        return Channel{component, -1, stream.components[component].precision, stream.components[component].isSigned};
    };
    if (!file.palette) {
        if (!file.mapping.empty()) {
            for (const auto& entry : file.mapping) {
                if (entry.palette || entry.component >= stream.components.size()) return Error::invalid_palette;
                channels.push_back(direct(entry.component));
            }
        } else
            for (std::uint32_t c = 0; c < stream.components.size(); ++c) channels.push_back(direct(c));
        return Error::none;
    }
    const auto& palette = *file.palette;
    const auto columns = static_cast<std::uint32_t>(palette.precision.size());
    info.paletteEntries = palette.entries;
    info.paletteDepthCorrected = palette.depthCorrected;
    auto mapping = file.mapping;
    bool usesPalette = false;
    for (const auto& entry : mapping) usesPalette = usesPalette || entry.palette;
    // A palette that nothing refers to, over a single index component: files of broken
    // writers. The only sensible reading is one channel per column.
    if (!usesPalette) {
        if (stream.components.size() != 1) return Error::invalid_palette;
        mapping.clear();
        for (std::uint32_t c = 0; c < columns; ++c) mapping.push_back({0, true, c});
        info.componentMappingAssumed = true;
    }
    for (const auto& entry : mapping) {
        if (entry.component >= stream.components.size()) return Error::invalid_palette;
        if (!entry.palette) {
            channels.push_back(direct(entry.component));
            continue;
        }
        if (entry.column >= columns) return Error::invalid_palette;
        channels.push_back({entry.component, static_cast<std::int32_t>(entry.column), palette.precision[entry.column], palette.isSigned[entry.column]});
    }
    return Error::none;
}

Error AssignChannels(const File& file, const std::vector<Channel>& channels, Plan& plan, Info& info) {
    std::vector<bool> used(channels.size());
    std::array<bool, 3> have{};
    for (const auto& definition : file.definitions) {
        if (definition.channel >= channels.size() || used[definition.channel]) return Error::invalid_channel_definition;
        const auto& channel = channels[definition.channel];
        if (definition.type == 0) {
            if (definition.association == 0 || definition.association == 65535) continue; // no colour named: taken in order
            if (definition.association > plan.colours) return Error::colour_channel_mismatch;
            if (have[definition.association - 1]) return Error::invalid_channel_definition;
            have[definition.association - 1] = true;
            plan.colour[definition.association - 1] = channel;
        } else if (definition.type == 1 || definition.type == 2) {
            // Opacity of the whole image; per-colour opacity has no place in RGBA.
            if (definition.association != 0 && !(plan.colours == 1 && definition.association == 1)) return Error::unsupported_channels;
            if (plan.alpha) return Error::unsupported_channels;
            plan.alpha = channel;
            plan.premultiplied = definition.type == 2;
            info.alpha = plan.premultiplied ? Alpha::premultiplied : Alpha::straight;
        } else ++info.channelsDropped;
        used[definition.channel] = true;
    }
    std::uint32_t next = 0;
    for (std::size_t c = 0; c < channels.size(); ++c) {
        if (used[c]) continue;
        while (next < plan.colours && have[next]) ++next;
        if (next < plan.colours) {
            have[next] = true;
            plan.colour[next] = channels[c];
        } else if (!file.definitions.empty()) ++info.channelsDropped;
        else if (c + 1 == channels.size() && !plan.alpha) { // one channel beyond the colours
            plan.alpha = channels[c];
            info.alpha = Alpha::assumed;
        } else return Error::colour_channel_mismatch;
    }
    for (std::uint32_t c = 0; c < plan.colours; ++c)
        if (!have[c]) return Error::colour_channel_mismatch;
    return Error::none;
}

Error SelectColour(const File& file, const Codestream& stream, std::size_t channels, const Limits& limits, bool ignoreProfile,
                   IccTransform& icc, Plan& plan, Info& info) {
    Error first = Error::none;
    for (const auto& colour : file.colours) {
        Error error = Error::none;
        bool usable = false;
        if (colour.method == 1) {
            switch (colour.enumerated) {
            case 16: plan.colours = 3; info.colour = ColourSource::srgb; usable = true; break;
            case 17: plan.colours = 1; info.colour = ColourSource::gray; usable = true; break;
            case 18: plan.colours = 3; plan.luma = true; info.colour = ColourSource::sycc; usable = true; break;
            case 11: case 12: case 13: error = Error::unsupported_cmyk; break;
            case 14: error = Error::unsupported_lab; break;
            default: error = Error::unsupported_colour_space; break;
            }
        } else if ((colour.method == 2 || colour.method == 3) && ignoreProfile) {
            info.profileIgnored = true;
        } else if (colour.method == 2 || colour.method == 3) {
            error = icc.load(colour.icc, limits, plan.colours);
            if (error == Error::none) {
                plan.icc = usable = true;
                info.colour = ColourSource::icc;
            }
        } // vendor and parameterised methods: a reader ignores the whole box
        if (usable) {
            info.colourSpecificationsIgnored = static_cast<std::uint32_t>(file.colours.size() - 1);
            return Error::none;
        }
        if (first == Error::none) first = error;
    }
    if (first != Error::none) return first;
    info.colourSpecificationsIgnored = static_cast<std::uint32_t>(file.colours.size());
    // Nothing states the colour space: the channel count and the sampling decide.
    if (channels <= 2) {
        plan.colours = 1;
        info.colour = ColourSource::assumed_gray;
        return Error::none;
    }
    plan.colours = 3;
    const auto& c = stream.components;
    const auto full = [&](std::size_t i) { return c[i].dx == stream.baseX && c[i].dy == stream.baseY; };
    const auto coarser = [&](std::size_t i) {
        return !full(i) && c[i].dx % stream.baseX == 0 && c[i].dx / stream.baseX <= 4 && c[i].dy % stream.baseY == 0 && c[i].dy / stream.baseY <= 4; // down to 4:1:1 and 4:1:0
    };
    plan.luma = !file.palette && (c.size() == 3 || (c.size() == 4 && full(3))) && full(0) && coarser(1) && coarser(2)
        && c[1].dx == c[2].dx && c[1].dy == c[2].dy;
    info.colour = plan.luma ? ColourSource::assumed_sycc : ColourSource::assumed_rgb;
    return Error::none;
}

// One channel, one output row at a time, as unsigned samples 0..2^precision-1.
struct Reader {
    const std::int32_t* data = nullptr;
    const Component* component = nullptr;
    const Palette* palette = nullptr;
    Channel channel;
    std::vector<std::uint32_t> columns; // source column per output column

    void prepare(const Codestream& stream, const opj_image_t& image, const Palette* table, const Channel& selected) {
        channel = selected;
        component = &stream.components[channel.component];
        data = image.comps[channel.component].data;
        palette = channel.column >= 0 ? table : nullptr;
        const std::uint64_t first = (std::uint64_t(stream.x0) + stream.baseX - 1) / stream.baseX;
        columns.resize(stream.width);
        for (std::uint32_t x = 0; x < stream.width; ++x)
            columns[x] = Nearest((first + x) * stream.baseX, component->dx, component->x0, component->width);
    }
    // The sample whose grid position is at or before `position` (15444-1 puts sample i of a
    // component at i * step); clamped where the image starts between two samples.
    static std::uint32_t Nearest(std::uint64_t position, std::uint32_t step, std::uint32_t origin, std::uint32_t count) {
        const std::uint64_t index = position / step;
        return index <= origin ? 0 : static_cast<std::uint32_t>(std::min<std::uint64_t>(index - origin, count - 1));
    }
    void row(const Codestream& stream, std::uint32_t y, std::uint32_t* out, std::uint64_t& clamped) const {
        const std::uint64_t first = (std::uint64_t(stream.y0) + stream.baseY - 1) / stream.baseY;
        const auto* line = data + std::size_t(Nearest((first + y) * stream.baseY, component->dy, component->y0, component->height)) * component->width;
        const std::int32_t offset = channel.isSigned ? std::int32_t(1) << (channel.precision - 1) : 0;
        const std::int32_t top = (std::int32_t(1) << channel.precision) - 1;
        for (std::uint32_t x = 0; x < stream.width; ++x) {
            std::int32_t value = line[columns[x]];
            if (palette) {
                const auto last = static_cast<std::int32_t>(palette->entries) - 1;
                const auto index = std::clamp(value, 0, last);
                clamped += index != value;
                value = palette->values[std::size_t(index) * palette->precision.size() + static_cast<std::size_t>(channel.column)];
            } else value = std::clamp(value, -offset, top - offset); // the codec clamps already
            out[x] = static_cast<std::uint32_t>(value + offset);
        }
    }
    [[nodiscard]] std::uint32_t maximum() const { return (1u << channel.precision) - 1; }
};

std::uint32_t Scale(std::uint32_t value, std::uint32_t from, std::uint32_t to) { return from == to ? value : (value * std::uint64_t(to) + from / 2) / from; }

// value and alpha at their own precisions; the result is 0..to, rounded once.
std::uint32_t Unpremultiply(std::uint32_t value, std::uint32_t valueMaximum, std::uint32_t alpha, std::uint32_t alphaMaximum, std::uint32_t to) {
    if (alpha == 0) return 0;
    const std::uint64_t numerator = std::uint64_t(value) * alphaMaximum * to, denominator = std::uint64_t(alpha) * valueMaximum;
    return static_cast<std::uint32_t>(std::min<std::uint64_t>((numerator + denominator / 2) / denominator, to));
}

template <class Sample>
Error Render(const Codestream& stream, const opj_image_t& decoded, const File& file, const Plan& plan, const IccTransform& icc,
             std::uint32_t to, arken::image::v1::Image& image, Info& info) {
    const Palette* palette = file.palette ? &*file.palette : nullptr;
    std::array<Reader, 4> readers;
    for (std::uint32_t c = 0; c < plan.colours; ++c) readers[c].prepare(stream, decoded, palette, plan.colour[c]);
    if (plan.alpha) readers[3].prepare(stream, decoded, palette, *plan.alpha);
    std::array<std::vector<std::uint32_t>, 4> rows;
    for (auto& row : rows) row.resize(stream.width);
    std::vector<Sample> wide(std::size_t(stream.width) * 4);
    for (std::uint32_t y = 0; y < stream.height; ++y) {
        for (std::uint32_t c = 0; c < plan.colours; ++c) readers[c].row(stream, y, rows[c].data(), info.paletteIndicesClamped);
        if (plan.alpha) readers[3].row(stream, y, rows[3].data(), info.paletteIndicesClamped);
        const std::uint32_t alphaMaximum = plan.alpha ? readers[3].maximum() : 1;
        auto* out = wide.data();
        for (std::uint32_t x = 0; x < stream.width; ++x, out += 4) {
            const std::uint32_t alpha = plan.alpha ? rows[3][x] : 1;
            if (plan.luma) {
                // sYCC (IEC 61966-2-1 Amendment 1): full range, BT.601 coefficients, chroma zero at half range.
                const double luma = double(rows[0][x]) / readers[0].maximum();
                const double blue = (double(rows[1][x]) - (1u << (plan.colour[1].precision - 1))) / readers[1].maximum();
                const double red = (double(rows[2][x]) - (1u << (plan.colour[2].precision - 1))) / readers[2].maximum();
                const double rgb[3] = {luma + 1.402 * red, luma - 0.344136 * blue - 0.714136 * red, luma + 1.772 * blue};
                for (int c = 0; c < 3; ++c) {
                    auto value = static_cast<std::uint32_t>(std::clamp(rgb[c], 0.0, 1.0) * to + 0.5);
                    if (plan.premultiplied) value = Unpremultiply(value, to, alpha, alphaMaximum, to);
                    out[c] = static_cast<Sample>(value);
                }
            } else
                for (std::uint32_t c = 0; c < plan.colours; ++c)
                    out[c] = static_cast<Sample>(plan.premultiplied ? Unpremultiply(rows[c][x], readers[c].maximum(), alpha, alphaMaximum, to)
                                                                    : Scale(rows[c][x], readers[c].maximum(), to));
            if (plan.colours == 1) out[1] = out[2] = out[0];
            out[3] = static_cast<Sample>(Scale(alpha, alphaMaximum, to));
        }
        auto* target = image.rgba8.data() + std::size_t(y) * stream.width * 4;
        if (plan.icc && !icc.identity()) {
            if (!icc.run(wide.data(), target, stream.width)) return Error::unsupported_icc_profile;
        } else
            for (std::size_t i = 0; i < wide.size(); ++i) target[i] = static_cast<std::uint8_t>(wide[i]); // `to` is 255
    }
    return Error::none;
}

DecodeResult Fail(Error error) {
    DecodeResult result;
    result.error = error;
    return result;
}
} // namespace

DecodeResult Decode(std::span<const std::byte> source, const Limits& limits, const DecodeOptions& options) noexcept {
    try {
        if (source.size() > limits.maximumSourceBytes) return Fail(Error::source_limit);
        File file;
        auto error = ParseFile(source, file);
        if (error != Error::none) return Fail(error);
        Codestream stream;
        error = Inspect(file.codestream, limits, stream);
        if (error != Error::none) return Fail(error);
        // A box that claims more than the file holds is tolerable only when the codestream
        // proves complete by itself.
        if (file.lengthClamped && stream.missingEndMarker) return Fail(Error::truncated);
        // Without the end marker, only the box length or the tile-part counts show that no
        // tile-part was cut off.
        if (stream.missingEndMarker && stream.openTilePartCount && !file.lengthStated) return Fail(Error::truncated);

        DecodeResult result;
        auto& info = result.info;
        info.container = file.container;
        info.components = static_cast<std::uint32_t>(stream.components.size());
        info.tiles = stream.tilesX * stream.tilesY;
        info.tileParts = stream.tileParts;
        info.layers = stream.layers;
        info.resolutions = stream.resolutions;
        info.reversible = stream.reversible;
        info.highThroughput = stream.highThroughput;
        info.missingEndMarker = stream.missingEndMarker;
        info.metadataBoxesDropped = file.metadataBoxes;
        info.codestreamsIgnored = file.extraCodestreams;
        info.trailingBytesIgnored = file.trailingBytes + (file.codestream.size() - stream.length);
        info.headerMismatch = file.hasHeader && (file.headerWidth != stream.x1 - stream.x0 || file.headerHeight != stream.y1 - stream.y0
            || file.headerComponents != stream.components.size());

        std::vector<Channel> channels;
        error = SelectChannels(file, stream, channels, info);
        if (error != Error::none) return Fail(error);
        if (channels.size() > maximumComponents) return Fail(Error::component_limit);
        Plan plan;
        IccTransform icc;
        error = SelectColour(file, stream, channels.size(), limits, options.ignoreProfile, icc, plan, info);
        if (error != Error::none) return Fail(error);
        error = AssignChannels(file, channels, plan, info);
        if (error != Error::none) return Fail(error);
        const auto account = [&](const Channel& channel) {
            info.bitsPerChannel = std::max(info.bitsPerChannel, channel.precision);
        };
        for (std::uint32_t c = 0; c < plan.colours; ++c) account(plan.colour[c]);
        if (plan.alpha) account(*plan.alpha);
        for (const auto& component : stream.components) {
            info.signedComponents += component.isSigned;
            info.upsampledComponents += component.dx != stream.baseX || component.dy != stream.baseY;
        }

        Diagnostics diagnostics;
        Source input{file.codestream.first(stream.length)};
        std::vector<std::byte> terminated; // the codec insists on the end marker
        if (stream.missingEndMarker) {
            terminated.reserve(stream.length + 2);
            terminated.assign(input.bytes.begin(), input.bytes.end());
            terminated.insert(terminated.end(), {std::byte{0xff}, std::byte{0xd9}});
            input.bytes = terminated;
        }
        Codec codec(opj_create_decompress(OPJ_CODEC_J2K));
        Stream reader(opj_stream_create(std::min<std::size_t>(std::max<std::size_t>(input.bytes.size(), 4096), OPJ_J2K_STREAM_CHUNK_SIZE), OPJ_TRUE));
        if (!codec || !reader) return Fail(Error::allocation_failed);
        Observe(codec.get(), diagnostics);
        opj_stream_set_user_data(reader.get(), &input, nullptr);
        opj_stream_set_user_data_length(reader.get(), input.bytes.size());
        opj_stream_set_read_function(reader.get(), ReadSource);
        opj_stream_set_skip_function(reader.get(), SkipSource);
        opj_stream_set_seek_function(reader.get(), SeekSource);
        opj_dparameters_t parameters;
        opj_set_default_decoder_parameters(&parameters);
        if (!opj_setup_decoder(codec.get(), &parameters)) return Fail(Error::codec_failure);
        // Strict: incomplete tile data is an error. Off only for the known writer defect of a
        // tile-part count that is one too low, which strict mode refuses to correct.
        if (!opj_decoder_set_strict_mode(codec.get(), stream.offByOneTilePartCount ? OPJ_FALSE : OPJ_TRUE)) return Fail(Error::codec_failure);
        opj_image_t* raw = nullptr;
        const bool header = opj_read_header(reader.get(), codec.get(), &raw);
        CodecImage decoded(raw);
        if (!header || !decoded || decoded->numcomps != stream.components.size()) return Fail(Error::codec_failure);
        if (!opj_decode(codec.get(), reader.get(), decoded.get()) || !opj_end_decompress(codec.get(), reader.get()))
            return Fail(Error::codec_failure);
        if (stream.offByOneTilePartCount && diagnostics.warnings) return Fail(Error::codec_failure);
        for (std::size_t c = 0; c < stream.components.size(); ++c) {
            const auto& have = decoded->comps[c];
            const auto& want = stream.components[c];
            if (!have.data || have.w != want.width || have.h != want.height || have.prec != want.precision || (have.sgnd != 0) != want.isSigned)
                return Fail(Error::codec_failure);
        }
        info.codecWarnings = diagnostics.warnings;
        reader.reset();
        codec.reset();

        auto& image = result.image;
        image.width = stream.width;
        image.height = stream.height;
        image.sourceBitsPerChannel = static_cast<std::uint8_t>(info.bitsPerChannel);
        image.rgba8.resize(std::size_t(stream.width) * stream.height * 4);
        // Samples above eight bits keep their precision through a profile; otherwise every
        // sample is rounded to eight bits exactly once.
        error = plan.icc && !icc.identity() && info.bitsPerChannel > 8
            ? Render<std::uint16_t>(stream, *decoded, file, plan, icc, 65535, image, info)
            : Render<std::uint8_t>(stream, *decoded, file, plan, icc, 255, image, info);
        if (error != Error::none) return Fail(error);
        return result;
    } catch (const std::bad_alloc&) { return Fail(Error::allocation_failed);
    } catch (...) { return Fail(Error::codec_failure); }
}
} // namespace arken::fmt::jp2
