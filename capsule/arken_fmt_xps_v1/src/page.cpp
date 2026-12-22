#include "detail.hpp"
#include "arken_file_conversion_v1/number_text.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <optional>
#include <utility>

namespace arken::fmt::xps::detail {
namespace {
constexpr double coordinateLimit = 1e12;
std::string_view Trim(std::string_view s) {
    while (!s.empty() && s.front() == ' ') s.remove_prefix(1);
    while (!s.empty() && s.back() == ' ') s.remove_suffix(1);
    return s;
}
bool Number(std::string_view s, double& out) {
    s = Trim(s);
    if (s.size() > 1 && s[0] == '+' && s[1] != '-') s.remove_prefix(1);
    const auto result = arken::number_text::FromChars(s.data(), s.data() + s.size(), out);
    return result.ec == std::errc{} && result.ptr == s.data() + s.size() && std::isfinite(out) && std::fabs(out) <= coordinateLimit;
}
// `count` numbers separated by commas and spaces.
bool Numbers(std::string_view s, double* out, std::size_t count) {
    std::size_t i = 0, n = 0;
    for (;;) {
        while (i < s.size() && (s[i] == ' ' || s[i] == ',')) ++i;
        if (i >= s.size()) return n == count;
        const auto start = i;
        while (i < s.size() && s[i] != ' ' && s[i] != ',') ++i;
        if (n >= count || !Number(s.substr(start, i - start), out[n++])) return false;
    }
}
// Some producers write infinite offsets for degenerate objects; those become 0 and are counted.
Matrix ParseMatrix(std::string_view text, Counts& counts) {
    double v[6];
    if (!Numbers(text, v, 6)) {
        std::string repaired;
        std::uint64_t replaced = 0;
        for (std::size_t i = 0; i < text.size();) {
            const auto end = std::min(text.find_first_of(", ", i), text.size());
            auto word = Lowered(text.substr(i, end - i));
            if (word.starts_with('-') || word.starts_with('+')) word.erase(0, 1);
            const bool endless = word == "infinity" || word == "inf" || word == "nan";
            if (endless) { repaired += '0'; ++replaced; }
            else repaired += text.substr(i, end - i);
            if (end < text.size()) repaired += text[end];
            i = end + 1;
        }
        if (!replaced || !Numbers(repaired, v, 6)) Fail(Error::invalid_page);
        counts.nonFiniteValues += replaced;
    }
    return {v[0], v[1], v[2], v[3], v[4], v[5]};
}
double RequiredNumber(const Event& event, std::string_view name) {
    const auto* text = event.find(name);
    double value = 0;
    if (!text || !Number(*text, value)) Fail(Error::invalid_page);
    return value;
}
// "{StaticResource name}" -> name
std::optional<std::string_view> StaticResource(std::string_view text) {
    text = Trim(text);
    constexpr std::string_view head = "{StaticResource ";
    if (!text.starts_with(head) || text.back() != '}') return std::nullopt;
    return Trim(text.substr(head.size(), text.size() - head.size() - 1));
}

struct Box { // empty until `any`
    double x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    bool any = false;
    void add(double x, double y) {
        if (!any) { x0 = x1 = x; y0 = y1 = y; any = true; return; }
        x0 = std::min(x0, x); x1 = std::max(x1, x);
        y0 = std::min(y0, y); y1 = std::max(y1, y);
    }
};
// Bounding box of the points of abbreviated geometry (control points included).
// False when the text is not that syntax.
bool GeometryBox(std::string_view s, Box& box) {
    double x = 0, y = 0, startX = 0, startY = 0;
    char command = 0;
    std::size_t i = 0;
    const auto separators = [&] { while (i < s.size() && (s[i] == ' ' || s[i] == ',')) ++i; };
    const auto number = [&](double& out) {
        separators();
        if (i < s.size() && s[i] == '+') ++i;
        const auto result = arken::number_text::FromChars(s.data() + i, s.data() + s.size(), out);
        if (result.ec != std::errc{} || !std::isfinite(out) || std::fabs(out) > coordinateLimit) return false;
        i = static_cast<std::size_t>(result.ptr - s.data());
        return true;
    };
    for (;;) {
        separators();
        if (i >= s.size()) return box.any;
        const char c = s[i];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) { command = c; ++i; }
        else if (!command) return false;
        const bool relative = command >= 'a';
        const char kind = Lower(command);
        const auto point = [&](double& px, double& py) {
            if (!number(px) || !number(py)) return false;
            if (relative) { px += x; py += y; }
            if (std::fabs(px) > coordinateLimit || std::fabs(py) > coordinateLimit) return false;
            box.add(px, py);
            return true;
        };
        double px = 0, py = 0;
        switch (kind) {
        case 'f': { double rule; if (!number(rule)) return false; command = 0; break; }
        case 'z': x = startX; y = startY; command = 0; break;
        case 'm': if (!point(px, py)) return false; x = startX = px; y = startY = py; command = relative ? 'l' : 'L'; break;
        case 'l': if (!point(px, py)) return false; x = px; y = py; break;
        case 'h': if (!number(px)) return false; x = relative ? x + px : px; if (std::fabs(x) > coordinateLimit) return false; box.add(x, y); break;
        case 'v': if (!number(py)) return false; y = relative ? y + py : py; if (std::fabs(y) > coordinateLimit) return false; box.add(x, y); break;
        case 'c': case 's': case 'q': {
            for (int k = kind == 'c' ? 3 : 2; k; --k)
                if (!point(px, py)) return false;
            x = px; y = py;
            break;
        }
        case 'a': {
            double skipped;
            for (int k = 0; k < 5; ++k)
                if (!number(skipped)) return false;
            if (!point(px, py)) return false;
            x = px; y = py;
            break;
        }
        default: return false;
        }
    }
}

double EstimatedAdvance(char32_t c) { return c == ' ' || c == 0xa0 ? 0.25 : c >= 0x1100 && !(c >= 0x1e00 && c <= 0x2e7f) ? 1.0 : 0.5; }

// Advance width of a run in em: explicit advances of Indices, else the font's metrics,
// else an estimate (`estimated`). Never fails: a malformed Indices only costs precision.
double RunWidth(std::string_view text, std::string_view indices, const Font* font, bool sideways, bool& estimated,
                std::vector<std::pair<std::size_t, double>>& gaps) {
    std::size_t at = 0;
    bool trail = false; // inside a UTF-16 surrogate pair
    char32_t last = 0;
    const auto nextUnit = [&](char32_t& c) {
        if (trail) { trail = false; c = 0; return true; }
        const auto n = DecodeUtf8(text, at, c);
        if (!n) return false;
        at += n;
        trail = c > 0xffff;
        last = c;
        return true;
    };
    const auto natural = [&](char32_t c, std::optional<std::uint32_t> glyph) {
        if (sideways) return 1.0;
        if (!font) { estimated = true; return EstimatedAdvance(c); }
        return font->advance(glyph ? *glyph : font->glyph(c));
    };
    double width = 0;
    std::uint32_t clusterGlyphs = 0;
    std::size_t i = 0;
    while (i < indices.size()) {
        auto end = indices.find(';', i);
        if (end == std::string_view::npos) end = indices.size();
        auto entry = Trim(indices.substr(i, end - i));
        i = end + 1;
        std::uint32_t units = 1;
        const auto unsignedNumber = [](std::string_view s, std::uint32_t& out) {
            const auto r = std::from_chars(s.data(), s.data() + s.size(), out);
            return r.ec == std::errc{} && r.ptr == s.data() + s.size();
        };
        if (!entry.empty() && entry.front() == '(') {
            const auto close = entry.find(')');
            if (close == std::string_view::npos) { estimated = true; break; }
            const auto cluster = entry.substr(1, close - 1);
            const auto colon = cluster.find(':');
            clusterGlyphs = 1;
            if (!unsignedNumber(cluster.substr(0, colon), units)
                || (colon != std::string_view::npos && !unsignedNumber(cluster.substr(colon + 1), clusterGlyphs))) { estimated = true; break; }
            entry.remove_prefix(close + 1);
        }
        char32_t c = 0;
        if (clusterGlyphs) {
            // First entry of a cluster consumes its code units, the following ones none.
            bool first = true;
            char32_t unit = 0;
            for (std::uint32_t k = 0; k < units && nextUnit(unit); ++k)
                if (first) { c = unit; first = false; }
            if (first) c = last;
            --clusterGlyphs;
            if (clusterGlyphs) {
                // Remaining glyphs of this cluster.
                const auto advanceOf = [&](std::string_view e) {
                    const auto comma = e.find(',');
                    std::uint32_t g = 0;
                    double a = 0;
                    const bool hasGlyph = unsignedNumber(e.substr(0, comma), g);
                    if (comma != std::string_view::npos) {
                        const auto rest = e.substr(comma + 1);
                        if (Number(rest.substr(0, rest.find(',')), a)) return a / 100;
                    }
                    return natural(c, hasGlyph ? std::optional<std::uint32_t>(g) : std::nullopt);
                };
                width += advanceOf(entry);
                while (clusterGlyphs && i < indices.size()) {
                    end = indices.find(';', i);
                    if (end == std::string_view::npos) end = indices.size();
                    width += advanceOf(Trim(indices.substr(i, end - i)));
                    i = end + 1;
                    --clusterGlyphs;
                }
                clusterGlyphs = 0;
                continue;
            }
        } else if (!nextUnit(c)) c = last;
        const auto comma = entry.find(',');
        std::uint32_t glyph = 0;
        const bool hasGlyph = unsignedNumber(entry.substr(0, comma), glyph);
        double explicitAdvance = 0;
        bool explicitly = false;
        if (comma != std::string_view::npos) {
            const auto rest = entry.substr(comma + 1);
            explicitly = Number(rest.substr(0, rest.find(',')), explicitAdvance);
        }
        const double advance = explicitly ? explicitAdvance / 100 : natural(c, hasGlyph ? std::optional<std::uint32_t>(glyph) : std::nullopt);
        width += advance;
        if (font && !sideways && !trail && c) // white space the producer left out of the text
            gaps.emplace_back(at, explicitly ? advance - font->advance(hasGlyph ? glyph : font->glyph(c)) : 0);
    }
    char32_t c = 0;
    while (nextUnit(c)) {
        if (!c) continue;
        width += natural(c, std::nullopt);
        if (!gaps.empty()) gaps.emplace_back(at, 0);
    }
    return std::isfinite(width) && std::fabs(width) < coordinateLimit ? width : 0;
}

enum class Kind : std::uint8_t {
    other,        // structure without extractable text: glyphs below it are counted
    drawing,      // FixedPage, Canvas, VisualBrush.Visual: glyphs below it are read
    glyphs, path,
    transform,    // X.RenderTransform, VisualBrush.Transform
    resources, dictionary,
    pathData, geometry,
    fill, brush
};
struct Frame {
    Kind kind = Kind::other;
    Matrix base, view, local, ctm; // ctm = view, then local, then base
    std::size_t scope = 0;
    std::int32_t link = -1;
    bool inBrush = false;
    Box port; // viewport of a brush, in the coordinates of the filled element
    Box clip; // page rectangle a brush shows, when `any`
    std::shared_ptr<const std::vector<Event>> deferred; // resource markup to read when the element ends
    void compose() { ctm = Compose(Compose(view, local), base); }
};
struct PendingGlyphs {
    std::string text, indices, font;
    double x = 0, y = 0, size = 0;
    bool rightToLeft = false, sideways = false, bold = false, italic = false;
};
// True for text with Latin, Greek or Cyrillic letters and no letter of a right-to-left script.
bool Backwards(std::string_view text) {
    bool letter = false;
    char32_t c = 0;
    for (std::size_t p = 0, n = 0; (n = DecodeUtf8(text, p, c)) != 0; p += n) {
        if ((c >= 0x590 && c <= 0x8ff) || (c >= 0xfb1d && c <= 0xfdff) || (c >= 0xfe70 && c <= 0xfeff) || (c >= 0x10800 && c <= 0x10fff) || (c >= 0x1e800 && c <= 0x1efff)) return false;
        letter = letter || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= 0xc0 && c <= 0x24f) || (c >= 0x370 && c <= 0x52f);
    }
    return letter;
}
// Records the markup of one keyed brush or visual of a resource dictionary.
class Recorder {
public:
    static bool wants(const Event& event) {
        return event.ns == Ns::xps && (event.name == "VisualBrush" || event.name == "Canvas" || event.name == "Path" || event.name == "Glyphs")
            && event.find("Key", Ns::key);
    }
    [[nodiscard]] bool active() const { return depth_ != 0; }
    void begin(const Event& event, Session& session) {
        resource_ = {};
        resource_.key = *event.find("Key", Ns::key);
        events_.clear();
        (void)add(event, session);
    }
    bool add(const Event& event, Session& session) { // true when the element is complete
        const auto items = 1 + event.attributes.size();
        if (items > session.recordLeft) Fail(Error::work_limit);
        session.recordLeft -= items;
        events_.push_back(event);
        if (event.start) {
            ++depth_;
            resource_.glyphs += event.ns == Ns::xps && event.name == "Glyphs";
        } else --depth_;
        return depth_ == 0;
    }
    Resource take() {
        resource_.markup = std::make_shared<const std::vector<Event>>(std::move(events_));
        events_ = {};
        return std::move(resource_);
    }

private:
    Resource resource_;
    std::vector<Event> events_;
    std::size_t depth_ = 0;
};
}

Matrix Compose(const Matrix& m, const Matrix& o) {
    const Matrix r{m.a * o.a + m.b * o.c, m.a * o.b + m.b * o.d, m.c * o.a + m.d * o.c, m.c * o.b + m.d * o.d,
        m.e * o.a + m.f * o.c + o.e, m.e * o.b + m.f * o.d + o.f};
    for (const double v : {r.a, r.b, r.c, r.d, r.e, r.f})
        if (!std::isfinite(v) || std::fabs(v) > coordinateLimit) Fail(Error::invalid_page);
    return r;
}

namespace {
Box Corners(const Box& box, const Matrix& matrix) {
    Box out;
    for (const double x : {box.x0, box.x1})
        for (const double y : {box.y0, box.y1}) {
            const auto corner = Compose(Matrix{1, 0, 0, 1, x, y}, matrix);
            out.add(corner.e, corner.f);
        }
    return out;
}
// The middle of a run, a little above its baseline.
std::pair<double, double> Middle(const GlyphRun& run) {
    const double half = (run.rightToLeft ? -run.width : run.width) / 2;
    return {run.x + run.dx * half + run.dy * run.size * 0.3, run.y + run.dy * half - run.dx * run.size * 0.3};
}
class PageReader {
public:
    PageReader(Session& session, const std::string& part) : session_(session), part_(part) {}
    Page run() {
        MarkupReader reader(session_.container.Read(part_, session_.limits.maximumPartBytes, session_.expandedLeft), session_.limits);
        Event event;
        while (reader.next(event)) {
            if (recorder_.active()) {
                if (recorder_.add(event, session_)) dictionary_.push_back(recorder_.take());
            } else if (event.start && !frames_.empty() && frames_.back().kind == Kind::dictionary && Recorder::wants(event)) recorder_.begin(event, session_);
            else if (event.start) start(event);
            else end();
        }
        session_.counts.unknownElements += reader.unknownElements;
        return std::move(page_);
    }

private:
    using Scope = std::vector<Resource>;

    void define(Resource&& resource) {
        if (scope_.size() >= 100'000) Fail(Error::work_limit);
        session_.work(1);
        scope_.push_back(std::move(resource));
    }
    const Resource* lookup(std::string_view key) {
        for (auto i = scope_.size(); i-- > 0;) {
            session_.work(scope_[i].key.size() == key.size() ? 1 + key.size() / 16 : 1);
            if (scope_[i].key == key) return &scope_[i];
        }
        return nullptr;
    }
    // The recorded markup an attribute refers to, when it is a `wanted` element.
    std::shared_ptr<const std::vector<Event>> markup(const std::string* reference, std::string_view wanted) {
        if (!reference) return nullptr;
        const auto key = StaticResource(*reference);
        const auto* resource = key ? lookup(*key) : nullptr;
        if (!resource || !resource->markup || (!wanted.empty() && resource->markup->front().name != wanted)) return nullptr;
        return resource->markup;
    }
    void countDropped(const std::string* reference) {
        const auto key = reference ? StaticResource(*reference) : std::nullopt;
        if (!key) return;
        if (const auto* resource = lookup(*key)) session_.counts.skippedBrushRuns += resource->glyphs;
    }
    // Reads recorded markup as if it stood below the current element. Definitions only refer
    // to earlier ones in valid files; the depth and item budgets bound every other shape.
    void replay(const std::vector<Event>& events, Kind wrapper) {
        if (++replayDepth_ > 16) Fail(Error::invalid_page);
        Frame frame;
        frame.kind = wrapper;
        frame.base = frames_.back().ctm;
        frame.link = frames_.back().link;
        frame.inBrush = frames_.back().inBrush;
        frame.clip = frames_.back().clip;
        frame.scope = scope_.size();
        if (frames_.back().kind == Kind::brush) clip(frame, frames_.back());
        frame.compose();
        frames_.push_back(frame);
        for (const auto& event : events) {
            if (!session_.replayLeft) Fail(Error::work_limit);
            --session_.replayLeft;
            // The attributes are read again every time, however large they are.
            for (const auto& attribute : event.attributes) session_.work(attribute.value.size() * 2);
            if (event.start) start(event);
            else end();
        }
        frames_.pop_back();
        --replayDepth_;
    }
    Matrix transform(std::string_view text) {
        if (text.find('{') == std::string_view::npos) return ParseMatrix(text, session_.counts);
        const auto key = StaticResource(text);
        if (!key) Fail(Error::invalid_page);
        const auto* resource = lookup(*key);
        if (!resource || resource->markup) Fail(Error::invalid_page);
        return resource->matrix;
    }
    const Scope& remote(const std::string& key) {
        const auto cached = session_.dictionaries.find(key);
        if (cached != session_.dictionaries.end()) return cached->second.entries;
        Dictionary loaded;
        loaded.reader = std::make_unique<MarkupReader>(session_.container.Read(key, session_.limits.maximumPartBytes, session_.expandedLeft), session_.limits);
        auto& scope = loaded.entries;
        Recorder recorder;
        Event event;
        std::size_t depth = 0;
        while (loaded.reader->next(event)) {
            if (scope.size() >= 100'000) Fail(Error::work_limit);
            if (recorder.active()) {
                if (recorder.add(event, session_)) scope.push_back(recorder.take());
                continue;
            }
            if (!event.start) { --depth; continue; }
            if (depth == 0 && (event.ns != Ns::xps || event.name != "ResourceDictionary")) Fail(Error::invalid_page);
            if (depth == 1 && event.ns == Ns::xps && event.name == "MatrixTransform") {
                const auto* name = event.find("Key", Ns::key);
                const auto* matrix = event.find("Matrix");
                if (name && matrix) scope.push_back({*name, ParseMatrix(*matrix, session_.counts), nullptr, 0});
            } else if (depth == 1 && Recorder::wants(event)) {
                recorder.begin(event, session_);
                continue;
            }
            ++depth;
        }
        return session_.dictionaries.emplace(key, std::move(loaded)).first->second.entries;
    }
    void start(const Event& event) {
        Frame frame;
        const bool root = frames_.empty();
        const Kind parent = root ? Kind::other : frames_.back().kind;
        if (!root) {
            frame.base = frames_.back().ctm;
            frame.link = frames_.back().link;
            frame.inBrush = frames_.back().inBrush;
            frame.clip = frames_.back().clip;
        }
        frame.scope = scope_.size();
        const auto name = event.name;
        auto& counts = session_.counts;
        if (root) {
            if (event.ns != Ns::xps || name != "FixedPage") Fail(Error::invalid_page);
            frame.kind = Kind::drawing;
        } else if (event.ns != Ns::xps) {
            frame.kind = Kind::other;
        } else if (name == "Canvas" && parent == Kind::drawing) {
            frame.kind = Kind::drawing;
            if (const auto* matrix = event.find("RenderTransform")) frame.local = transform(*matrix);
            navigate(event, frame);
        } else if (name == "Glyphs") {
            if (parent == Kind::drawing) {
                startGlyphs(event, frame);
                countDropped(event.find("Fill"));
            } else if (parent != Kind::dictionary) ++counts.skippedBrushRuns;
        } else if (name == "Path") {
            ++counts.paths;
            if (parent == Kind::drawing) {
                frame.kind = Kind::path;
                if (const auto* matrix = event.find("RenderTransform")) frame.local = transform(*matrix);
                boxes_.push_back({});
                navigate(event, frame);
                if (const auto* data = event.find("Data")) (void)GeometryBox(*data, boxes_.back());
                frame.deferred = markup(event.find("Fill"), "VisualBrush");
                countDropped(event.find("Stroke"));
            }
        } else if (name == "Path.Fill" && parent == Kind::path) frame.kind = Kind::fill;
        else if (name == "Path.Data" && parent == Kind::path) frame.kind = Kind::pathData;
        else if (parent == Kind::pathData || parent == Kind::geometry) {
            frame.kind = Kind::geometry;
            geometry(event);
        } else if (name == "VisualBrush" && parent == Kind::fill) {
            frame.kind = Kind::brush;
            frame.inBrush = true;
            startBrush(event, frame);
        } else if (name == "VisualBrush.Visual" && parent == Kind::brush) {
            frame.kind = Kind::drawing;
            clip(frame, frames_.back());
        }
        else if ((name == "Canvas.RenderTransform" && parent == Kind::drawing) || (name == "Glyphs.RenderTransform" && parent == Kind::glyphs)
            || (name == "Path.RenderTransform" && parent == Kind::path) || (name == "VisualBrush.Transform" && parent == Kind::brush))
            frame.kind = Kind::transform;
        else if (name == "MatrixTransform") {
            const auto* text = event.find("Matrix");
            if (parent == Kind::transform || parent == Kind::dictionary) {
                if (!text) Fail(Error::invalid_page);
                if (parent == Kind::dictionary) {
                    if (const auto* key = event.find("Key", Ns::key)) dictionary_.push_back({*key, ParseMatrix(*text, session_.counts), nullptr, 0});
                } else {
                    auto& owner = frames_[frames_.size() - 2];
                    owner.local = ParseMatrix(*text, session_.counts);
                    owner.compose();
                }
            }
        } else if (parent == Kind::drawing && (name == "FixedPage.Resources" || name == "Canvas.Resources")) frame.kind = Kind::resources;
        else if (name == "ResourceDictionary" && parent == Kind::resources) {
            frame.kind = Kind::dictionary;
            dictionary_.clear();
            if (const auto* source = event.find("Source")) {
                const auto key = Container::Resolve(part_, *source);
                if (key.empty()) Fail(Error::missing_part);
                const auto& entries = remote(key);
                for (const auto& entry : entries) session_.work(16 + entry.key.size() / 4); // copied for every element that uses it
                dictionary_ = entries;
            }
        } else if (name == "ImageBrush") ++counts.images;
        for (const auto& attribute : event.attributes)
            if (attribute.name == "AutomationProperties.Name" && !attribute.value.empty()) ++counts.alternateTexts;
        if (frame.kind != Kind::other) countDropped(event.find("OpacityMask"));
        frame.compose();
        frames_.push_back(std::move(frame));
    }
    void end() {
        if (const auto deferred = std::exchange(frames_.back().deferred, nullptr))
            replay(*deferred, frames_.back().kind == Kind::path ? Kind::fill : Kind::drawing);
        const auto frame = frames_.back();
        frames_.pop_back();
        if (frame.kind == Kind::glyphs) finishGlyphs(frame);
        else if (frame.kind == Kind::path) finishPath(frame);
        scope_.resize(frame.scope);
        // Resources live until the element that owns the property element ends.
        if (frame.kind == Kind::dictionary) {
            for (auto& resource : dictionary_) define(std::move(resource));
            dictionary_.clear();
            const auto size = scope_.size();
            frames_.back().scope = size; // the X.Resources frame must not drop them
        }
    }
    // Restricts `frame` to what `brush` shows: only the viewbox, mapped to the viewport, is
    // painted (Office draws a whole sheet once per page and moves the viewbox).
    static void clip(Frame& frame, const Frame& brush) {
        const auto shown = Corners(brush.port, Compose(brush.local, brush.base));
        if (!frame.clip.any) { frame.clip = shown; return; }
        frame.clip.x0 = std::max(frame.clip.x0, shown.x0); frame.clip.x1 = std::min(frame.clip.x1, shown.x1);
        frame.clip.y0 = std::max(frame.clip.y0, shown.y0); frame.clip.y1 = std::min(frame.clip.y1, shown.y1);
    }
    void navigate(const Event& event, Frame& frame) {
        const auto* uri = event.find("FixedPage.NavigateUri");
        if (!uri || uri->empty()) return;
        if (uri->size() > session_.textLeft) Fail(Error::text_limit);
        session_.textLeft -= uri->size();
        frame.link = static_cast<std::int32_t>(page_.links.size());
        page_.links.push_back(*uri);
        ++session_.counts.links;
    }
    void geometry(const Event& event) {
        auto& box = boxes_.back(); // a Path is open around every geometry frame
        if (event.name == "PathGeometry") {
            if (const auto* figures = event.find("Figures")) (void)GeometryBox(*figures, box);
        } else if (event.name == "PathFigure") {
            double v[2];
            const auto* point = event.find("StartPoint");
            if (point && Numbers(*point, v, 2)) box.add(v[0], v[1]);
        } else if (const auto* points = event.find("Points")) (void)GeometryBox("M " + *points, box);
        else if (const auto* target = event.find("Point")) {
            double v[2];
            if (Numbers(*target, v, 2)) box.add(v[0], v[1]);
        }
    }
    void startBrush(const Event& event, Frame& frame) {
        double from[4], to[4];
        const auto* viewbox = event.find("Viewbox");
        const auto* viewport = event.find("Viewport");
        if (!viewbox || !viewport || !Numbers(*viewbox, from, 4) || !Numbers(*viewport, to, 4)) Fail(Error::invalid_page);
        if (from[2] > 0 && from[3] > 0) {
            const double sx = to[2] / from[2], sy = to[3] / from[3];
            frame.view = Compose(Matrix{1, 0, 0, 1, -from[0], -from[1]}, Matrix{sx, 0, 0, sy, to[0], to[1]});
        }
        if (const auto* matrix = event.find("Transform")) frame.local = transform(*matrix);
        frame.deferred = markup(event.find("Visual"), "");
        frame.port = {to[0], to[1], to[0] + to[2], to[1] + to[3], true};
    }
    void startGlyphs(const Event& event, Frame& frame) {
        frame.kind = Kind::glyphs;
        glyphs_ = {};
        if (const auto* matrix = event.find("RenderTransform")) frame.local = transform(*matrix);
        navigate(event, frame);
        glyphs_.x = RequiredNumber(event, "OriginX");
        glyphs_.y = RequiredNumber(event, "OriginY");
        glyphs_.size = RequiredNumber(event, "FontRenderingEmSize");
        if (glyphs_.size < 0) Fail(Error::invalid_page);
        if (const auto* text = event.find("UnicodeString")) glyphs_.text = text->starts_with("{}") ? text->substr(2) : *text;
        if (const auto* indices = event.find("Indices")) glyphs_.indices = *indices;
        if (const auto* font = event.find("FontUri")) glyphs_.font = *font;
        if (const auto* level = event.find("BidiLevel")) {
            double value = 0;
            if (!Number(*level, value) || value < 0 || value > 61 || value != std::floor(value)) Fail(Error::invalid_page);
            glyphs_.rightToLeft = (static_cast<int>(value) & 1) != 0;
        }
        const auto* sideways = event.find("IsSideways");
        glyphs_.sideways = sideways && (*sideways == "true" || *sideways == "1");
        if (const auto* style = event.find("StyleSimulations")) {
            glyphs_.bold = style->find("Bold") != std::string::npos;
            glyphs_.italic = style->find("Italic") != std::string::npos;
        }
    }
    const Font* font(const std::string& uri) {
        if (uri.empty()) return nullptr;
        const auto key = Container::Resolve(part_, uri);
        std::uint32_t face = 0;
        const auto hash = uri.find('#');
        if (hash != std::string::npos) {
            const auto digits = std::string_view(uri).substr(hash + 1);
            (void)std::from_chars(digits.data(), digits.data() + digits.size(), face);
        }
        const auto id = key + '#' + std::to_string(face);
        const auto cached = session_.fonts.find(id);
        if (cached != session_.fonts.end()) return cached->second.get();
        std::shared_ptr<const Font> loaded;
        if (session_.container.Has(key)) {
            try {
                auto candidate = std::make_shared<Font>();
                const auto slash = key.rfind('/');
                if (candidate->load(session_.container.Read(key, session_.limits.maximumFontBytes, session_.fontLeft),
                        std::string_view(key).substr(slash == std::string::npos ? 0 : slash + 1), face)) loaded = std::move(candidate);
            } catch (const Failed&) { loaded = nullptr; } // metrics only: the run's width is estimated instead
        }
        return session_.fonts.emplace(id, std::move(loaded)).first->second.get();
    }
    void finishGlyphs(const Frame& frame) {
        auto& counts = session_.counts;
        if (glyphs_.text.empty()) {
            if (Trim(glyphs_.indices).empty()) ++counts.emptyRuns;
            else ++counts.unrecoverableRuns;
            return;
        }
        if (page_.runs.size() >= session_.limits.maximumPageGlyphRuns || !session_.runsLeft) Fail(Error::glyph_run_limit);
        --session_.runsLeft;
        if (glyphs_.text.size() > session_.textLeft) Fail(Error::text_limit);
        session_.textLeft -= glyphs_.text.size();
        GlyphRun run;
        const auto& m = frame.ctm;
        const auto origin = Compose(Matrix{1, 0, 0, 1, glyphs_.x, glyphs_.y}, m);
        run.x = origin.e;
        run.y = origin.f;
        const double along = std::sqrt(m.a * m.a + m.b * m.b), up = std::sqrt(m.c * m.c + m.d * m.d);
        if (along > 0) { run.dx = m.a / along; run.dy = m.b / along; }
        run.size = glyphs_.size * up;
        bool estimated = false;
        std::vector<std::pair<std::size_t, double>> gaps;
        const auto* metrics = font(glyphs_.font);
        run.width = RunWidth(glyphs_.text, glyphs_.indices, metrics, glyphs_.sideways, estimated, gaps) * glyphs_.size * along;
        if (!std::isfinite(run.size) || !std::isfinite(run.width) || run.size > coordinateLimit || std::fabs(run.width) > coordinateLimit) Fail(Error::invalid_page);
        run.link = frame.link;
        run.rightToLeft = glyphs_.rightToLeft;
        if (const auto& shown = frame.clip; shown.any) {
            const auto [x, y] = Middle(run);
            if (x < shown.x0 || x > shown.x1 || y < shown.y0 || y > shown.y1) { ++counts.clippedBrushRuns; return; }
        }
        run.bold = glyphs_.bold || (metrics && metrics->bold);
        run.italic = glyphs_.italic || (metrics && metrics->italic);
        run.text = std::move(glyphs_.text);
        insertSpaces(run.text, gaps);
        if (run.rightToLeft && Backwards(run.text)) {
            // Latin letters in a right-to-left run show in reverse: read what the page shows.
            std::string forward;
            forward.reserve(run.text.size());
            for (auto p = run.text.size(); p > 0;) {
                auto q = p - 1;
                while (q && (static_cast<unsigned char>(run.text[q]) & 0xc0) == 0x80) --q;
                forward.append(run.text, q, p - q);
                p = q;
            }
            run.text = std::move(forward);
            run.x -= run.dx * run.width;
            run.y -= run.dy * run.width;
            run.rightToLeft = false;
            ++counts.reversedRuns;
        }
        if (estimated) ++counts.estimatedWidthRuns;
        if (run.rightToLeft) ++counts.rightToLeftRuns;
        if (frame.inBrush) ++counts.brushRuns;
        ++counts.glyphRuns;
        page_.runs.push_back(std::move(run));
    }
    // A glyph advance much wider than the glyph is a word gap, unless the whole run is spaced
    // out (letter-spacing): the median extra advance, at most half an em, is taken off first.
    void insertSpaces(std::string& text, const std::vector<std::pair<std::size_t, double>>& gaps) {
        if (gaps.empty()) return;
        double base = 0;
        if (gaps.size() >= 3) {
            std::vector<double> extras;
            extras.reserve(gaps.size());
            for (const auto& gap : gaps) extras.push_back(gap.second);
            const auto middle = extras.begin() + static_cast<std::ptrdiff_t>((extras.size() - 1) / 2);
            std::nth_element(extras.begin(), middle, extras.end());
            base = std::clamp(*middle, 0.0, 0.5);
        }
        std::string out;
        std::size_t from = 0;
        for (const auto& [at, extra] : gaps) {
            if (extra - base <= 0.15 || at == 0 || at >= text.size() || text[at] == ' ' || text[at - 1] == ' ') continue;
            if (static_cast<unsigned char>(text[at - 1]) >= 0x80 || static_cast<unsigned char>(text[at]) >= 0x80) {
                char32_t next = 0;
                (void)DecodeUtf8(text, at, next);
                if (next == 0xa0 || next >= 0x2e80 || (next >= 0x300 && next < 0x370) || text.compare(at - std::min<std::size_t>(at, 2), 2, "\xc2\xa0") == 0) continue;
            }
            out.append(text, from, at - from);
            out.push_back(' ');
            from = at;
            ++session_.counts.insertedSpaces;
        }
        if (from) text = out + text.substr(from);
    }
    void finishPath(const Frame& frame) {
        const auto shape = boxes_.back();
        boxes_.pop_back();
        if (frame.link < 0) return;
        if (!frames_.empty() && frames_.back().link == frame.link) return; // inherited from a Canvas
        if (!shape.any) { ++session_.counts.unplacedLinks; return; }
        const auto box = Corners(shape, frame.ctm);
        page_.areas.push_back({box.x0, box.y0, box.x1, box.y1, frame.link});
    }

    Session& session_;
    const std::string& part_;
    std::vector<Frame> frames_;
    Scope scope_, dictionary_;
    Recorder recorder_;
    unsigned replayDepth_ = 0;
    PendingGlyphs glyphs_;
    std::vector<Box> boxes_; // one per open Path (a brush can nest paths)
    Page page_;
};
}

Page ReadPage(Session& session, const std::string& part) {
    auto page = PageReader(session, part).run();
    if (!page.areas.empty()) {
        std::vector<bool> used(page.areas.size(), false);
        for (auto& run : page.runs) {
            if (run.link >= 0) continue;
            session.work(page.areas.size());
            const auto [x, y] = Middle(run);
            for (std::size_t i = page.areas.size(); i-- > 0;) // topmost area wins
                if (const auto& a = page.areas[i]; x >= a.x0 && x <= a.x1 && y >= a.y0 && y <= a.y1) {
                    run.link = a.link;
                    used[i] = true;
                    break;
                }
        }
        for (const bool placed : used)
            if (!placed) ++session.counts.unplacedLinks;
    }
    return page;
}
} // namespace arken::fmt::xps::detail
