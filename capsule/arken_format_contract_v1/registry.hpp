#pragma once
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <typeinfo>
#include <utility>
#include <vector>

// Format registry for the standalone converter: one capsule per format
// (capsule/arken_fmt_<id>_v1) registers what it can read and write, and the
// registry routes source bytes -> model -> output bytes. Header-only and
// independent of every codec capsule, so a format capsule can be built and
// qualified on its own. See FORMAT_CAPSULES.md for the capsule contract.
//
// Everything here is memory-only: no file, network or process access. A codec
// receives complete source bytes plus explicit limits and returns a complete
// result or a typed failure, never a partial success.
namespace arken::file_conversion::v1::registry {
inline constexpr std::string_view revision = "arken-format-registry-v1-r3";
using Bytes = std::span<const std::byte>;

// Model kinds: the in-memory interchange a decoder produces and an encoder consumes.
//   kind        C++ type held by Model::value                      header
//   "image"     arken::image::v1::Image (straight RGBA8, top-left)  arken_image_codecs_v1/api.hpp
//   "audio"     arken::audio::v1::Audio (interleaved int32 PCM)     arken_audio_codecs_v1/api.hpp
//   "document"  arken::document::v1::Document (block model)         arken_document_extraction_v1/api.hpp
//   "table"     the Table type of                                   arken_document_extraction_v1/tabular.hpp
//   "data"      models::Value (ordered JSON-superset tree)          arken_format_contract_v1/models/data.hpp
//   "archive"   models::Archive (entries with bytes)                arken_format_contract_v1/models/archive.hpp
//   "font"      models::FontCollection (sfnt faces)                 arken_format_contract_v1/models/font.hpp
//   "subtitle"  models::SubtitleTrack (timed cues)                  arken_format_contract_v1/models/subtitle.hpp
namespace kind {
inline constexpr std::string_view image = "image", audio = "audio", document = "document",
    table = "table", data = "data", archive = "archive", font = "font", subtitle = "subtitle";
}

// Keep shared, immutable payloads cheap to copy. The route name alone cannot
// prove that an independent provider returned the expected C++ object.
class Payload {
    std::shared_ptr<const void> object_;
    const std::type_info* type_ = nullptr;
public:
    Payload(std::nullptr_t = nullptr) noexcept {}
    template<class T> explicit Payload(std::shared_ptr<const T> object)
        : object_(std::move(object)), type_(&typeid(T)) {}
    explicit operator bool() const noexcept { return bool(object_); }
    template<class T> const T& get() const {
        if (!object_ || !type_ || *type_ != typeid(T)) throw std::bad_cast();
        return *static_cast<const T*>(object_.get());
    }
};
struct Model {
    std::string kind;
    Payload value;
};
template <class T> [[nodiscard]] Model MakeModel(std::string_view kind, T value) {
    return Model{std::string(kind), Payload(std::make_shared<const T>(std::move(value)))};
}
template <class T> [[nodiscard]] const T& ModelAs(const Model& model) {
    return model.value.get<T>();
}

// code: stable snake_case identifier ("truncated", "unsupported_variant", "limit_exceeded", ...).
// message: one sentence a person can act on. Never include source bytes or paths.
struct Failure {
    std::string code;
    std::string message;
};
// What a conversion did that the caller should know: counts, dropped content,
// selected item, lossy steps. Values are decimal numbers, true/false or short text.
using Report = std::vector<std::pair<std::string, std::string>>;

// Explicit budgets. A codec must check the relevant ones BEFORE the matching
// allocation or work, and may apply tighter format-specific limits of its own.
struct Limits {
    std::uint64_t maximumSourceBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumOutputBytes = 64ull * 1024 * 1024;
    std::uint64_t maximumModelBytes = 512ull * 1024 * 1024; // decoded in-memory model
    std::uint64_t maximumItems = 1'000'000;                 // entries, rows, blocks, frames, cues
};

// Flat name -> scalar text. The command layer builds it from a JSON object of
// scalars; tests build it directly. Typed getters return false when the value
// is present but malformed or out of range, and leave `out` untouched when absent.
class Options {
public:
    Options() = default;
    void set(std::string name, std::string value) { values_[std::move(name)] = std::move(value); }
    [[nodiscard]] bool has(std::string_view name) const { return values_.find(name) != values_.end(); }
    [[nodiscard]] std::optional<std::string_view> text(std::string_view name) const {
        const auto it = values_.find(name);
        if (it == values_.end()) return std::nullopt;
        return std::string_view(it->second);
    }
    [[nodiscard]] bool boolean(std::string_view name, bool& out) const {
        const auto value = text(name);
        if (!value) return true;
        if (*value == "true") { out = true; return true; }
        if (*value == "false") { out = false; return true; }
        return false;
    }
    [[nodiscard]] bool integer(std::string_view name, std::int64_t minimum, std::int64_t maximum,
                               std::int64_t& out) const {
        const auto value = text(name);
        if (!value) return true;
        std::int64_t parsed = 0;
        const auto* first = value->data();
        const auto* last = first + value->size();
        const auto result = std::from_chars(first, last, parsed);
        if (result.ec != std::errc{} || result.ptr != last || parsed < minimum || parsed > maximum) return false;
        out = parsed;
        return true;
    }
    [[nodiscard]] bool choice(std::string_view name, std::initializer_list<std::string_view> allowed,
                              std::string& out) const {
        const auto value = text(name);
        if (!value) return true;
        for (const auto candidate : allowed)
            if (candidate == *value) { out = std::string(*value); return true; }
        return false;
    }
    [[nodiscard]] const std::map<std::string, std::string, std::less<>>& values() const noexcept { return values_; }

private:
    std::map<std::string, std::string, std::less<>> values_;
};

// type: "boolean" | "integer:MIN..MAX" | "choice:a|b|c" | "text". Shown in the catalogue;
// an option that no selected decoder, encoder, transform or transcoder declares is rejected.
struct OptionSpec {
    std::string name;
    std::string type;
    std::string defaultValue;
    std::string description;
};

struct Decoded {
    std::optional<Failure> failure;
    Model model;
    Report report;
    explicit operator bool() const noexcept { return !failure; }
};
struct Encoded {
    std::optional<Failure> failure;
    std::vector<std::byte> bytes;
    Report report;
    explicit operator bool() const noexcept { return !failure; }
};
[[nodiscard]] inline Decoded DecodeFailure(std::string code, std::string message) {
    Decoded result;
    result.failure = Failure{std::move(code), std::move(message)};
    return result;
}
[[nodiscard]] inline Encoded EncodeFailure(std::string code, std::string message) {
    Encoded result;
    result.failure = Failure{std::move(code), std::move(message)};
    return result;
}

struct FormatInfo {
    std::string id;                      // unique lowercase identifier: "yaml"
    std::string name;                    // display name: "YAML"
    std::string family;                  // "image", "audio", "video", "document", "table", "data", "markup",
                                         // "subtitle", "ebook", "archive", "font", "email", "geo", ...
    std::vector<std::string> extensions; // lowercase, no dot, canonical first: {"yaml", "yml"}; may contain dots ("tar.gz")
    std::string mediaType;               // "application/yaml"
    std::function<bool(Bytes)> sniff;    // optional: true when the bytes are plausibly this format
};
struct Decoder {
    std::string format;
    std::string model;
    std::vector<OptionSpec> options;
    std::function<Decoded(Bytes, const Options&, const Limits&)> run;
    std::string notes; // profile summary: what is read, what is rejected
};
struct Encoder {
    std::string format;
    std::string model;
    std::vector<OptionSpec> options;
    std::function<Encoded(const Model&, const Options&, const Limits&)> run;
    std::string notes;
    bool lossy = false; // true when the output cannot reproduce the model exactly
};
// Model -> model bridge (for example table -> data), used when no decoder/encoder pair shares a model.
struct Transform {
    std::string from, to;
    std::vector<OptionSpec> options;
    std::function<Decoded(const Model&, const Options&, const Limits&)> run;
    std::string notes;
};
// Direct format -> format conversion that should not go through a model
// (higher fidelity or no meaningful model). Preferred over model routing.
struct Transcoder {
    std::string from, to;
    std::vector<OptionSpec> options;
    std::function<Encoded(Bytes, const Options&, const Limits&)> run;
    std::string notes;
    bool lossy = false;
    // An explicit operation must not silently degrade to another conversion.
    bool exclusive = false;
};
// Same-model processing step selected by options (audio: sample_rate, channels, bit_depth;
// image: width, height, rotate; ...). A filter runs after decoding (and any transform) when
// at least one of the options it declares is present, in registration order.
struct Filter {
    std::string model;
    std::vector<OptionSpec> options;
    std::function<Decoded(const Model&, const Options&, const Limits&)> run;
    std::string notes;
    bool lossy = false;
};
// A tiny valid source file used by generic proofs to exercise every route.
struct Sample {
    std::string format;
    std::string name;
    std::vector<std::byte> bytes;
};

class Registry {
public:
    struct Conversion {
        std::optional<Failure> failure;
        std::vector<std::byte> bytes;
        std::string mediaType;
        std::string route; // "decode:<model>:encode", "decode:<a>:transform:<b>:encode" or "transcode"
        bool lossy = false;
        Report report;
        explicit operator bool() const noexcept { return !failure; }
    };

    void addFormat(FormatInfo info) { formats_.push_back(std::move(info)); }
    void addDecoder(Decoder decoder) { decoders_.push_back(std::move(decoder)); }
    void addEncoder(Encoder encoder) { encoders_.push_back(std::move(encoder)); }
    void addTransform(Transform transform) { transforms_.push_back(std::move(transform)); }
    void addTranscoder(Transcoder transcoder) { transcoders_.push_back(std::move(transcoder)); }
    void addFilter(Filter filter) { filters_.push_back(std::move(filter)); }
    void addSample(Sample sample) { samples_.push_back(std::move(sample)); }

    [[nodiscard]] const std::vector<FormatInfo>& formats() const noexcept { return formats_; }
    [[nodiscard]] const std::vector<Decoder>& decoders() const noexcept { return decoders_; }
    [[nodiscard]] const std::vector<Encoder>& encoders() const noexcept { return encoders_; }
    [[nodiscard]] const std::vector<Transform>& transforms() const noexcept { return transforms_; }
    [[nodiscard]] const std::vector<Transcoder>& transcoders() const noexcept { return transcoders_; }
    [[nodiscard]] const std::vector<Filter>& filters() const noexcept { return filters_; }
    [[nodiscard]] const std::vector<Sample>& samples() const noexcept { return samples_; }

    [[nodiscard]] const FormatInfo* format(std::string_view id) const noexcept {
        for (const auto& info : formats_)
            if (info.id == id) return &info;
        return nullptr;
    }
    // Longest registered extension that the lowercased file name ends with after a dot
    // ("photo.tar.gz" prefers "tar.gz" over "gz"). nullptr when nothing matches.
    [[nodiscard]] std::vector<const FormatInfo*> formatsForFileName(std::string_view fileName) const {
        std::string lowered(fileName);
        for (auto& c : lowered)
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        std::vector<const FormatInfo*> best;
        std::size_t bestLength = 0;
        for (const auto& info : formats_)
            for (const auto& extension : info.extensions) {
                if (extension.empty() || lowered.size() <= extension.size()) continue;
                const auto at = lowered.size() - extension.size();
                if (lowered[at - 1] != '.' || lowered.compare(at, extension.size(), extension) != 0) continue;
                if (extension.size() > bestLength) { best.clear(); bestLength = extension.size(); }
                if (extension.size() == bestLength && (best.empty() || best.back() != &info)) best.push_back(&info);
            }
        return best;
    }
    [[nodiscard]] const FormatInfo* formatForFileName(std::string_view name) const {
        const auto matches = formatsForFileName(name);
        return matches.size() == 1 ? matches.front() : nullptr;
    }
    [[nodiscard]] const FormatInfo* resolveSharedExtension(std::string_view name, const std::vector<std::string>& signatures) const {
        const FormatInfo* result = nullptr;
        for (auto* candidate : formatsForFileName(name)) {
            for (const auto& id : signatures) if (candidate->id == id) {
                if (result && result != candidate) return nullptr;
                result = candidate;
            }
        }
        return result;
    }
    [[nodiscard]] bool canConvert(std::string_view from, std::string_view to) const {
        return !plan(from, to).empty();
    }
    // Decode `source` as `from` and encode it as `to`. Checks the byte budgets, rejects
    // options that no step of the selected route declares, and converts any exception into
    // a typed failure. When several routes exist (a format may have more than one decoder
    // or encoder) they are tried in registration order: the first success wins, otherwise
    // the first route's failure is returned, except that a route which accepts the options
    // speaks before one that does not declare them (its codec never looked at the source).
    [[nodiscard]] Conversion convert(std::string_view from, std::string_view to, Bytes source,
                                     const Options& options = {}, const Limits& limits = {}) const {
        const auto failed = [](std::string code, std::string message) {
            Conversion result;
            result.failure = Failure{std::move(code), std::move(message)};
            return result;
        };
        const auto* target = format(to);
        if (!format(from)) return failed("unknown_input_format", "The input format is not registered.");
        if (!target) return failed("unknown_output_format", "The output format is not registered.");
        if (source.empty()) return failed("empty_source", "The source file is empty.");
        if (source.size() > limits.maximumSourceBytes)
            return failed("source_limit", "The source file is larger than this conversion admits.");
        const auto routes = plan(from, to);
        if (routes.empty()) return failed("conversion_unavailable", "No conversion is registered between these formats.");
        std::optional<Conversion> first;
        bool firstAccepts = false;
        for (const auto& route : routes) {
            auto attempt = run(route, source, options, limits);
            if (attempt) {
                attempt.mediaType = target->mediaType;
                return attempt;
            }
            const bool accepted = accepts(route, options);
            if (!first || (accepted && !firstAccepts)) {
                first = std::move(attempt);
                firstAccepts = accepted;
            }
        }
        return *first;
    }

private:
    struct Route {
        const Transcoder* transcoder = nullptr;
        const Decoder* decoder = nullptr;
        const Transform* transform = nullptr;
        const Encoder* encoder = nullptr;
    };
    [[nodiscard]] std::vector<Route> plan(std::string_view from, std::string_view to) const {
        std::vector<Route> routes;
        for (const auto& transcoder : transcoders_) {
            if (transcoder.from != from || transcoder.to != to) continue;
            Route direct{&transcoder, nullptr, nullptr, nullptr};
            if (transcoder.exclusive) return {direct};
            routes.push_back(direct);
        }
        for (const auto& decoder : decoders_) {
            if (decoder.format != from) continue;
            for (const auto& encoder : encoders_)
                if (encoder.format == to && encoder.model == decoder.model)
                    routes.push_back(Route{nullptr, &decoder, nullptr, &encoder});
        }
        for (const auto& decoder : decoders_) {
            if (decoder.format != from) continue;
            for (const auto& encoder : encoders_) {
                if (encoder.format != to || encoder.model == decoder.model) continue;
                for (const auto& transform : transforms_)
                    if (transform.from == decoder.model && transform.to == encoder.model)
                        routes.push_back(Route{nullptr, &decoder, &transform, &encoder});
            }
        }
        return routes;
    }
    [[nodiscard]] static bool declares(const std::vector<OptionSpec>& specs, std::string_view name) {
        for (const auto& spec : specs)
            if (spec.name == name) return true;
        return false;
    }
    [[nodiscard]] static bool selected(const Filter& filter, const Options& options) {
        for (const auto& spec : filter.options)
            if (options.has(spec.name)) return true;
        return false;
    }
    [[nodiscard]] bool declares(const Route& route, std::string_view name) const {
        if ((route.transcoder && declares(route.transcoder->options, name)) ||
            (route.decoder && declares(route.decoder->options, name)) ||
            (route.transform && declares(route.transform->options, name)) ||
            (route.encoder && declares(route.encoder->options, name)))
            return true;
        if (!route.encoder) return false;
        for (const auto& filter : filters_)
            if (filter.model == route.encoder->model && declares(filter.options, name)) return true;
        return false;
    }
    [[nodiscard]] bool accepts(const Route& route, const Options& options) const {
        for (const auto& [name, value] : options.values()) {
            (void)value;
            if (!declares(route, name)) return false;
        }
        return true;
    }
    [[nodiscard]] Conversion run(const Route& route, Bytes source, const Options& options, const Limits& limits) const {
        Conversion result;
        const auto fail = [&](std::string code, std::string message) {
            result.failure = Failure{std::move(code), std::move(message)};
            result.bytes.clear();
            return result;
        };
        for (const auto& [name, value] : options.values()) {
            (void)value;
            if (!declares(route, name))
                return fail("invalid_options", "Option '" + name + "' is not accepted by this conversion.");
        }
        // Models are type-erased: a step that returns another kind than it declared (or no value)
        // would make the next one read the wrong C++ type.
        const auto holds = [](const Model& model, const std::string& declared) { return model.value && model.kind == declared; };
        const auto mistyped = [&] { return fail("internal_failure", "A conversion step returned a model of another kind than it declares."); };
        try {
            if (route.transcoder) {
                auto encoded = route.transcoder->run(source, options, limits);
                if (!encoded) return fail(encoded.failure->code, encoded.failure->message);
                result.bytes = std::move(encoded.bytes);
                result.report = std::move(encoded.report);
                result.route = "transcode";
                result.lossy = route.transcoder->lossy;
            } else {
                auto decoded = route.decoder->run(source, options, limits);
                if (!decoded) return fail(decoded.failure->code, decoded.failure->message);
                if (!holds(decoded.model, route.decoder->model)) return mistyped();
                result.report = std::move(decoded.report);
                result.route = "decode:" + decoded.model.kind;
                if (route.transform) {
                    auto bridged = route.transform->run(decoded.model, options, limits);
                    if (!bridged) return fail(bridged.failure->code, bridged.failure->message);
                    if (!holds(bridged.model, route.transform->to)) return mistyped();
                    result.report.insert(result.report.end(), bridged.report.begin(), bridged.report.end());
                    decoded.model = std::move(bridged.model);
                    result.route += ":transform:" + decoded.model.kind;
                }
                for (const auto& filter : filters_) {
                    if (filter.model != decoded.model.kind || !selected(filter, options)) continue;
                    auto filtered = filter.run(decoded.model, options, limits);
                    if (!filtered) return fail(filtered.failure->code, filtered.failure->message);
                    if (!holds(filtered.model, filter.model)) return mistyped();
                    result.report.insert(result.report.end(), filtered.report.begin(), filtered.report.end());
                    decoded.model = std::move(filtered.model);
                    result.route += ":filter";
                    result.lossy = result.lossy || filter.lossy;
                }
                auto encoded = route.encoder->run(decoded.model, options, limits);
                if (!encoded) return fail(encoded.failure->code, encoded.failure->message);
                result.report.insert(result.report.end(), encoded.report.begin(), encoded.report.end());
                result.bytes = std::move(encoded.bytes);
                result.route += ":encode";
                result.lossy = result.lossy || route.encoder->lossy;
            }
        } catch (const std::bad_alloc&) {
            return fail("allocation_failed", "The conversion ran out of memory.");
        } catch (...) {
            return fail("internal_failure", "The conversion failed unexpectedly.");
        }
        if (result.bytes.empty()) return fail("empty_output", "The conversion produced no output.");
        if (result.bytes.size() > limits.maximumOutputBytes)
            return fail("output_limit", "The converted file is larger than this conversion admits.");
        return result;
    }

    std::vector<FormatInfo> formats_;
    std::vector<Decoder> decoders_;
    std::vector<Encoder> encoders_;
    std::vector<Transform> transforms_;
    std::vector<Transcoder> transcoders_;
    std::vector<Filter> filters_;
    std::vector<Sample> samples_;
};
} // namespace arken::file_conversion::v1::registry
