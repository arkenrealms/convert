#include "detail.hpp"
#include <algorithm>
#include <map>
#include <new>

namespace arken::fmt::comic {
namespace {
using namespace detail;
using Milli = std::int64_t; // thousandths of a point
constexpr Milli maximumSide = 14'400'000; // PDF 1.7 Annex C.2: 200 inches
constexpr Milli minimumSide = 3'000;

std::string Points(Milli value) {
    std::string out = value < 0 ? "-" : "";
    value = value < 0 ? -value : value;
    out += std::to_string(value / 1000);
    if (const auto part = value % 1000) {
        auto digits = std::to_string(1000 + part).substr(1);
        while (digits.back() == '0') digits.pop_back();
        out += "." + digits;
    }
    return out;
}
// PDF text string: a literal for ASCII, UTF-16BE hex otherwise. `text` is valid UTF-8.
std::string TextString(std::string_view text) {
    const bool ascii = std::all_of(text.begin(), text.end(), [](char c) { return c >= 0x20 && c < 0x7f; });
    if (ascii) {
        std::string out = "(";
        for (const char c : text) {
            if (c == '(' || c == ')' || c == '\\') out += '\\';
            out += c;
        }
        return out + ")";
    }
    std::string out = "<FEFF";
    const auto unit = [&](std::uint32_t u) {
        for (int shift = 12; shift >= 0; shift -= 4) out += "0123456789ABCDEF"[u >> shift & 15];
    };
    for (std::size_t i = 0; i < text.size();) {
        const auto c = static_cast<std::uint8_t>(text[i]);
        const std::size_t extra = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
        std::uint32_t code = extra ? c & (0x3fu >> extra) : c;
        for (std::size_t k = 1; k <= extra; ++k) code = code << 6 | (static_cast<std::uint8_t>(text[i + k]) & 0x3fu);
        i += extra + 1;
        if (code >= 0x10000) {
            unit(0xd800 + ((code - 0x10000) >> 10));
            unit(0xdc00 + ((code - 0x10000) & 0x3ff));
        } else {
            unit(code);
        }
    }
    return out + ">";
}

class Document {
public:
    explicit Document(std::uint64_t maximum) : maximum_(maximum) { append("%PDF-1.7\n%\xe2\xe3\xcf\xd3\n"); }
    [[nodiscard]] std::uint32_t reserve() {
        offsets_.push_back(0);
        return static_cast<std::uint32_t>(offsets_.size());
    }
    void object(std::uint32_t id, std::string_view body) {
        open(id);
        append(body);
        append("\nendobj\n");
    }
    // `dictionary` without /Length and the closing brackets.
    void stream(std::uint32_t id, std::string_view dictionary, Bytes data) {
        open(id);
        append(dictionary);
        append(" /Length " + std::to_string(data.size()) + " >>\nstream\n");
        append(data);
        append("\nendstream\nendobj\n");
    }
    [[nodiscard]] std::vector<std::byte> finish(std::uint32_t root, std::uint32_t info) {
        const auto start = out_.size();
        const auto count = std::to_string(offsets_.size() + 1);
        append("xref\n0 " + count + "\n0000000000 65535 f \n");
        for (const auto offset : offsets_) {
            const auto digits = std::to_string(offset);
            append(std::string(10 - digits.size(), '0') + digits + " 00000 n \n"); // offsets stay far below 10^10
        }
        append("trailer\n<< /Size " + count + " /Root " + std::to_string(root) + " 0 R /Info " + std::to_string(info) + " 0 R >>\nstartxref\n"
            + std::to_string(start) + "\n%%EOF\n");
        return std::move(out_);
    }

private:
    void open(std::uint32_t id) {
        offsets_[id - 1] = out_.size();
        append(std::to_string(id) + " 0 obj\n");
    }
    void append(std::string_view text) { append(std::as_bytes(std::span(text))); }
    void append(Bytes data) {
        if (data.size() > maximum_ - out_.size()) Fail("output_limit", "The PDF is larger than this conversion admits.");
        out_.insert(out_.end(), data.begin(), data.end());
    }
    std::vector<std::byte> out_;
    std::vector<std::uint64_t> offsets_;
    std::uint64_t maximum_;
};

struct Placement {
    std::string mediaBox, matrix;
    bool scaled = false; // the dpi size exceeded the largest PDF page
};
Placement Place(std::uint32_t width, std::uint32_t height, std::uint32_t orientation, const Settings& settings) {
    if (orientation >= 5) std::swap(width, height);
    Placement place;
    Milli w = 0, h = 0, boxWidth = 0, boxHeight = 0;
    const auto fit = [&](Milli limitWidth, Milli limitHeight) { // largest size of the same shape inside the limits
        if (std::uint64_t(limitWidth) * height <= std::uint64_t(limitHeight) * width) {
            w = limitWidth;
            h = std::max<Milli>(1, (limitWidth * height + width / 2) / width);
        } else {
            h = limitHeight;
            w = std::max<Milli>(1, (limitHeight * width + height / 2) / height);
        }
    };
    if (settings.pageSize == PageSize::image) {
        w = (Milli(width) * 72'000 + settings.dpi / 2) / settings.dpi;
        h = (Milli(height) * 72'000 + settings.dpi / 2) / settings.dpi;
        if (w > maximumSide || h > maximumSide) {
            fit(maximumSide, maximumSide);
            place.scaled = true;
        }
        boxWidth = std::max(w, minimumSide);
        boxHeight = std::max(h, minimumSide);
    } else {
        boxWidth = settings.pageSize == PageSize::a4 ? 595'276 : 612'000;
        boxHeight = settings.pageSize == PageSize::a4 ? 841'890 : 792'000;
        if (width > height) std::swap(boxWidth, boxHeight);
        fit(boxWidth, boxHeight);
    }
    const Milli x = (boxWidth - w) / 2, y = (boxHeight - h) / 2;
    // The raw picture fills the unit square; each Exif orientation is one matrix onto the page box.
    Milli m[6] = {w, 0, 0, h, x, y};
    const auto set = [&](Milli a, Milli b, Milli c, Milli d, Milli e, Milli f) {
        m[0] = a; m[1] = b; m[2] = c; m[3] = d; m[4] = e; m[5] = f;
    };
    switch (orientation) {
        case 2: set(-w, 0, 0, h, x + w, y); break;
        case 3: set(-w, 0, 0, -h, x + w, y + h); break;
        case 4: set(w, 0, 0, -h, x, y + h); break;
        case 5: set(0, -h, -w, 0, x + w, y + h); break;
        case 6: set(0, -h, w, 0, x, y + h); break;
        case 7: set(0, h, w, 0, x, y); break;
        case 8: set(0, h, -w, 0, x + w, y); break;
        default: break;
    }
    place.mediaBox = "[0 0 " + Points(boxWidth) + " " + Points(boxHeight) + "]";
    for (const auto value : m) place.matrix += Points(value) + " ";
    return place;
}

struct Counts {
    std::uint64_t jpeg = 0, raster = 0, companions = 0, system = 0, others = 0, rotated = 0, extraFrames = 0, reduced = 0, scaled = 0, cmyk = 0,
        profilesIgnored = 0, masks = 0, unrotated = 0;
};
class Builder {
public:
    Builder(Bytes source, const Settings& settings, const Limits& limits)
        : source_(source), settings_(settings), limits_(limits), document_(limits.maximumOutputBytes) {}

    Result run(Container container) {
        const auto listing = ReadContainer(container, source_, limits_);
        std::vector<const Member*> pages;
        const Member* metadata = nullptr;
        for (const auto& m : listing.members) {
            if (m.directory) continue;
            switch (Classify(m.name)) {
                case Role::page: pages.push_back(&m); break;
                case Role::systemFile: ++counts_.system; break;
                case Role::companion: ++counts_.companions; break;
                case Role::other: ++counts_.others; break;
                case Role::comicInfo:
                    // The one nearest the root describes the book; any other is a companion file.
                    if (metadata) ++counts_.companions;
                    if (!metadata || depth(m.name) < depth(metadata->name)) metadata = &m;
                    break;
            }
        }
        if (pages.empty()) Fail("no_pages", "The comic archive holds no page images.");
        if (pages.size() > limits_.maximumPages) Fail("page_limit", "The comic archive holds more pages than this conversion admits.");
        std::sort(pages.begin(), pages.end(), [](const Member* a, const Member* b) { return NaturalLess(a->name, b->name); });

        const auto catalog = document_.reserve(), tree = document_.reserve(), info = document_.reserve();
        ComicInfo comic;
        const auto status = metadata ? readMetadata(*metadata, comic) : std::string("absent");
        std::string kids;
        for (std::size_t i = 0; i < pages.size(); ++i) kids += std::to_string(addPage(*pages[i], i + 1, tree)) + " 0 R ";
        document_.object(tree, "<< /Type /Pages /Count " + std::to_string(pages.size()) + " /Kids [" + kids + "] >>");
        document_.object(catalog, "<< /Type /Catalog /Pages " + std::to_string(tree) + " 0 R"
            + (comic.rightToLeft ? " /ViewerPreferences << /Direction /R2L >>" : "") + " >>");
        document_.object(info, information(comic));

        Result result;
        result.bytes = document_.finish(catalog, info);
        auto& report = result.report;
        const auto count = [&](const char* name, std::uint64_t value) { report.push_back({name, std::to_string(value)}); };
        const auto positive = [&](const char* name, std::uint64_t value) { if (value) count(name, value); };
        count("pages", pages.size());
        count("jpeg_pages_untouched", counts_.jpeg);
        count("decoded_pages", counts_.raster);
        report.push_back({"comic_info", status});
        const auto text = [&](const char* name, const std::string& value) { if (!value.empty()) report.push_back({name, value}); };
        text("title", comic.title);
        text("series", comic.series);
        text("number", comic.number);
        text("writer", comic.writer);
        if (comic.rightToLeft) report.push_back({"right_to_left", "true"});
        positive("comic_info_unused_fields", comic.unusedFields);
        positive("comic_info_shortened_values", comic.shortenedValues);
        if (listing.comment) report.push_back({"dropped_archive_comment", "true"});
        count("skipped_members", counts_.companions + counts_.system + counts_.others + listing.specialMembers + (metadata ? 1 : 0));
        positive("skipped_companion_files", counts_.companions);
        positive("skipped_system_files", counts_.system);
        positive("skipped_other_files", counts_.others);
        positive("skipped_links_and_devices", listing.specialMembers);
        positive("rotated_pages", counts_.rotated);
        positive("pages_with_ignored_orientation", counts_.unrotated);
        positive("cmyk_pages", counts_.cmyk);
        positive("transparent_pages", counts_.masks);
        positive("ignored_icc_profiles", counts_.profilesIgnored);
        positive("pages_scaled_to_pdf_limit", counts_.scaled);
        positive("dropped_frames", counts_.extraFrames);
        positive("pages_reduced_to_8_bit", counts_.reduced);
        if (counts_.extraFrames || counts_.reduced) report.push_back({"lossy_output", "true"});
        return result;
    }

private:
    static std::ptrdiff_t depth(std::string_view name) {
        return std::count_if(name.begin(), name.end(), [](char c) { return c == '/' || c == '\\'; });
    }
    // Metadata is optional: a damaged ComicInfo.xml is reported and never stops the pages.
    std::string readMetadata(const Member& m, ComicInfo& comic) {
        if (m.expanded > 1024 * 1024) return "too_large";
        try {
            return ParseComicInfo(Extract(source_, m, limits_, expanded_), comic) ? "used" : "malformed";
        } catch (const Reject& reject) {
            if (reject.code == "expanded_limit") throw;
            return "unreadable";
        }
    }
    static std::string information(const ComicInfo& comic) {
        auto issue = comic.series;
        if (!issue.empty() && !comic.number.empty()) issue += " #" + comic.number;
        std::string out = "<< /Producer (arken-convert)";
        const auto add = [&](const char* key, const std::string& value) {
            if (!value.empty()) out += std::string(" /") + key + " " + TextString(value);
        };
        add("Title", comic.title.empty() ? issue : comic.title);
        add("Subject", issue);
        add("Author", comic.writer);
        add("Series", comic.series);
        add("Number", comic.number);
        return out + " >>";
    }
    std::uint32_t addPage(const Member& m, std::size_t number, std::uint32_t tree) {
        const auto bytes = Extract(source_, m, limits_, expanded_);
        const auto id = document_.reserve(), contents = document_.reserve();
        std::uint32_t picture = 0;
        Placement place;
        try {
            const auto type = SniffImage(bytes);
            picture = type == ImageType::jpeg ? addJpeg(bytes, place) : addRaster(type, bytes, place);
        } catch (Reject& reject) {
            if (reject.code != "output_limit")
                reject.message = "Page " + std::to_string(number) + ", member " + Quoted(m.name) + ", cannot be used: " + reject.message
                    + (reject.message.ends_with('.') ? "" : ".");
            throw;
        }
        const auto drawing = "q " + place.matrix + "cm /Im0 Do Q";
        document_.stream(contents, "<<", std::as_bytes(std::span(drawing)));
        document_.object(id, "<< /Type /Page /Parent " + std::to_string(tree) + " 0 R /MediaBox " + place.mediaBox + " /Resources << /XObject << /Im0 "
            + std::to_string(picture) + " 0 R >> >> /Contents " + std::to_string(contents) + " 0 R >>");
        counts_.scaled += place.scaled;
        return id;
    }
    static std::string imageHeader(std::uint32_t width, std::uint32_t height, const std::string& space) {
        return "<< /Type /XObject /Subtype /Image /Width " + std::to_string(width) + " /Height " + std::to_string(height) + " /BitsPerComponent 8 /ColorSpace " + space;
    }
    std::uint32_t addJpeg(Bytes bytes, Placement& place) {
        auto jpeg = ParseJpeg(bytes);
        if (std::uint64_t(jpeg.width) * jpeg.height > limits_.maximumJpegPixels) Fail("pixel_limit", "it has more pixels than this conversion admits");
        std::string space = jpeg.components == 1 ? "/DeviceGray" : jpeg.components == 3 ? "/DeviceRGB" : "/DeviceCMYK";
        if (!jpeg.profile.empty()) {
            const std::string key(reinterpret_cast<const char*>(jpeg.profile.data()), jpeg.profile.size());
            auto& profile = profiles_[key]; // scans of one book share one profile
            if (!profile) {
                profile = document_.reserve();
                document_.stream(profile, "<< /N " + std::to_string(jpeg.components) + " /Alternate " + space, jpeg.profile);
            }
            space = "[/ICCBased " + std::to_string(profile) + " 0 R]";
        }
        auto header = imageHeader(jpeg.width, jpeg.height, space) + " /Filter /DCTDecode";
        if (jpeg.components == 4 && jpeg.adobe) header += " /Decode [1 0 1 0 1 0 1 0]"; // Adobe stores CMYK inverted
        if (jpeg.untaggedRgb) header += " /DecodeParms << /ColorTransform 0 >>";
        const auto id = document_.reserve();
        document_.stream(id, header, bytes);
        place = Place(jpeg.width, jpeg.height, jpeg.orientation, settings_);
        ++counts_.jpeg;
        counts_.rotated += jpeg.orientation != 1;
        counts_.cmyk += jpeg.components == 4;
        counts_.profilesIgnored += jpeg.profileIgnored;
        return id;
    }
    std::uint32_t addRaster(ImageType type, Bytes bytes, Placement& place) {
        const auto page = DecodePage(type, bytes, limits_, decodedPixels_);
        const auto filter = [&](std::uint32_t components) {
            return " /Filter /FlateDecode /DecodeParms << /Predictor 15 /Colors " + std::to_string(components) + " /Columns " + std::to_string(page.width) + " >>";
        };
        auto header = imageHeader(page.width, page.height, page.components == 1 ? "/DeviceGray" : "/DeviceRGB") + filter(page.components);
        if (!page.alpha.empty()) {
            const auto mask = document_.reserve();
            document_.stream(mask, imageHeader(page.width, page.height, "/DeviceGray") + filter(1), page.alpha);
            header += " /SMask " + std::to_string(mask) + " 0 R";
            ++counts_.masks;
        }
        const auto id = document_.reserve();
        document_.stream(id, header, page.colour);
        place = Place(page.width, page.height, 1, settings_);
        ++counts_.raster;
        counts_.extraFrames += page.extraFrames;
        counts_.reduced += page.reducedDepth;
        counts_.unrotated += page.ignoredOrientation;
        return id;
    }

    Bytes source_;
    const Settings& settings_;
    const Limits& limits_;
    Document document_;
    Counts counts_;
    std::map<std::string, std::uint32_t, std::less<>> profiles_;
    std::uint64_t expanded_ = 0, decodedPixels_ = 0;
};
}

Result ToPdf(Container container, std::span<const std::byte> source, const Settings& settings, const Limits& limits) noexcept {
    Result result;
    try {
        if (settings.dpi < 10 || settings.dpi > 2400) Fail("invalid_options", "The dpi must be between 10 and 2400.");
        return Builder(source, settings, limits).run(container);
    } catch (Reject& reject) {
        result.failure = {std::move(reject.code), std::move(reject.message)};
    } catch (const std::bad_alloc&) {
        result.failure = {"allocation_failed", "The conversion ran out of memory."};
    }
    return result;
}

bool LooksLikeComic(Container container, std::span<const std::byte> source) noexcept {
    try {
        std::uint64_t pages = 0;
        for (const auto& m : ReadContainer(container, source, Limits{}).members) {
            if (m.directory) continue;
            const auto role = Classify(m.name);
            if (role == Role::other) return false;
            pages += role == Role::page;
        }
        return pages > 0;
    } catch (...) {
        return false;
    }
}
} // namespace arken::fmt::comic
