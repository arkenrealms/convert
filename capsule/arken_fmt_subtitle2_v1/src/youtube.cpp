#include "common.hpp"
#include <charconv>
#include <set>

// YouTube timed text: the json3 event list and the srv1, srv2 and srv3 XML documents.
namespace arken::fmt::subtitle2 {
namespace {
using namespace detail;
constexpr std::size_t maximumDepth = 64, maximumPens = 4096;

bool BlankLine(const Glyphs& text) {
    return std::all_of(text.begin(), text.end(), [](const Glyph& g) { return g.code == U'\n' || g.code == U' ' || g.code == U'\r' || g.code == 0x200b; });
}

// ---- json3 ----
class Json {
public:
    explicit Json(std::string_view text) : text_(text) {}
    [[noreturn]] void bad() const { Fail(at_ >= text_.size() ? Error::truncated : Error::invalid_syntax, line_); }
    char peek() {
        while (at_ < text_.size() && (text_[at_] == ' ' || text_[at_] == '\t' || text_[at_] == '\r' || text_[at_] == '\n'))
            if (text_[at_++] == '\n') ++line_;
        if (at_ >= text_.size()) bad();
        return text_[at_];
    }
    void expect(char c) {
        if (peek() != c) bad();
        ++at_;
    }
    bool done() {
        while (at_ < text_.size() && IsSpace(text_[at_])) ++at_;
        return at_ == text_.size();
    }
    std::string string(std::size_t maximum) {
        expect('"');
        std::string out;
        while (true) {
            if (at_ >= text_.size()) bad();
            const char c = text_[at_];
            if (c == '"') { ++at_; return out; }
            if (static_cast<unsigned char>(c) < 0x20) bad();
            if (out.size() > maximum) Fail(Error::text_limit, line_);
            if (c != '\\') { out += c; ++at_; continue; }
            ++at_;
            if (at_ >= text_.size()) bad();
            const char e = text_[at_++];
            switch (e) {
                case '"': case '\\': case '/': out += e; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    char32_t code = hex();
                    if (code >= 0xd800 && code <= 0xdbff && text_.substr(at_, 2) == "\\u") {
                        const auto keep = at_;
                        at_ += 2;
                        const auto low = hex();
                        if (low >= 0xdc00 && low <= 0xdfff) code = 0x10000 + ((code - 0xd800) << 10) + (low - 0xdc00);
                        else at_ = keep;
                    }
                    if (code >= 0xd800 && code <= 0xdfff) ++loneSurrogates;
                    AppendUtf8(out, code);
                    break;
                }
                default: --at_; bad();
            }
        }
    }
    std::int64_t integer() {
        (void)peek();
        const auto start = at_;
        skip();
        auto token = text_.substr(start, at_ - start);
        const auto point = token.find('.');
        if (point != token.npos) token = token.substr(0, point); // fractions of a millisecond
        std::int64_t value = 0;
        const auto parsed = std::from_chars(token.data(), token.data() + token.size(), value);
        if (parsed.ec != std::errc{} || parsed.ptr != token.data() + token.size() || value < -maximumMilliseconds || value > maximumMilliseconds)
            Fail(Error::invalid_timecode, line_);
        return value;
    }
    // Any value, without keeping it. Depth is bounded, not recursive.
    void skip() {
        std::string stack;
        do {
            const char c = peek();
            if (c == '{' || c == '[') {
                if (stack.size() >= maximumDepth) Fail(Error::nesting_limit, line_);
                ++at_;
                stack += c;
                if (peek() == (c == '{' ? '}' : ']')) { ++at_; stack.pop_back(); }
                else { if (c == '{') key(); continue; }
            } else if (c == '"') {
                skipString();
            } else {
                scalar();
            }
            while (!stack.empty()) { // after a value inside a container
                const char next = peek();
                ++at_;
                if (next == ',') { if (stack.back() == '{') key(); break; }
                if (next != (stack.back() == '{' ? '}' : ']')) { --at_; bad(); }
                stack.pop_back();
            }
        } while (!stack.empty());
    }
    template <class F> void object(F&& member) {
        expect('{');
        if (peek() == '}') { ++at_; return; }
        while (true) {
            const auto name = string(1024);
            expect(':');
            member(std::string_view(name));
            if (peek() == '}') { ++at_; return; }
            expect(',');
        }
    }
    template <class F> void array(F&& element) {
        expect('[');
        if (peek() == ']') { ++at_; return; }
        while (true) {
            element();
            if (peek() == ']') { ++at_; return; }
            expect(',');
        }
    }
    std::uint64_t loneSurrogates = 0;

private:
    void key() { (void)peek(); skipString(); expect(':'); }
    void skipString() {
        if (peek() != '"') bad();
        ++at_;
        while (at_ < text_.size() && text_[at_] != '"') {
            if (static_cast<unsigned char>(text_[at_]) < 0x20) bad();
            at_ += text_[at_] == '\\' ? 2 : 1;
        }
        if (at_ >= text_.size()) { at_ = text_.size(); bad(); }
        ++at_;
    }
    void scalar() {
        for (const std::string_view word : {"true", "false", "null"})
            if (text_.substr(at_, word.size()) == word) { at_ += word.size(); return; }
        const auto start = at_;
        const auto digits = [&] {
            const auto first = at_;
            while (at_ < text_.size() && IsDigit(text_[at_])) ++at_;
            if (at_ == first) bad();
        };
        if (text_[at_] == '-') ++at_;
        digits();
        if (at_ < text_.size() && text_[at_] == '.') { ++at_; digits(); }
        if (at_ < text_.size() && (text_[at_] == 'e' || text_[at_] == 'E')) {
            ++at_;
            if (at_ < text_.size() && (text_[at_] == '+' || text_[at_] == '-')) ++at_;
            digits();
        }
        if (at_ == start) bad();
    }
    char32_t hex() {
        std::uint32_t value = 0;
        const auto window = text_.substr(std::min(at_, text_.size()), 4);
        const auto parsed = std::from_chars(window.data(), window.data() + window.size(), value, 16);
        if (window.size() < 4) { at_ = text_.size(); bad(); }
        if (parsed.ec != std::errc{} || parsed.ptr != window.data() + 4) bad();
        at_ += 4;
        return value;
    }
    std::string_view text_;
    std::size_t at_ = 0;
    std::uint64_t line_ = 1;
};
void AppendPlain(std::string_view text, std::uint8_t style, Glyphs& out, const Limits& limits) {
    for (std::size_t at = 0; at < text.size();) {
        char32_t c = 0;
        if (!NextUtf8(text, at, c)) Fail(Error::invalid_encoding);
        if (out.size() >= limits.maximumCueCharacters) Fail(Error::text_limit);
        out.push_back({c, style});
    }
}
std::uint64_t Overlaps(const Track& track) {
    std::uint64_t count = 0;
    for (std::size_t i = 1; i < track.cues.size(); ++i) count += track.cues[i].startMilliseconds < track.cues[i - 1].endMilliseconds;
    return count;
}

// ---- XML ----
struct XmlTag {
    std::string_view inside; // between < and >, without the closing slash of an empty element
    std::string_view name;   // without the slash of an end tag
    bool end = false, empty = false;
};
class Xml {
public:
    Xml(std::string_view text, Counters& counters) : text_(text), counters_(counters) {}
    // Calls open(tag), close(name) and chars(decoded text) for a well-formed document with one root.
    template <class Open, class Close, class Chars> void run(Open&& open, Close&& close, Chars&& chars) {
        std::vector<std::string_view> stack;
        bool rooted = false;
        while (at_ < text_.size()) {
            const auto next = std::min(text_.find('<', at_), text_.size());
            if (next > at_) {
                const auto raw = text_.substr(at_, next - at_);
                if (stack.empty()) {
                    if (!Trimmed(raw).empty()) Fail(rooted ? Error::invalid_syntax : Error::wrong_magic, line());
                } else {
                    chars(decode(raw));
                }
                at_ = next;
                continue;
            }
            const auto rest = text_.substr(at_);
            if (rest.starts_with("<!--")) { skipTo("-->", 4); counters_.add("comments_dropped"); continue; }
            if (rest.starts_with("<?")) { skipTo("?>", 2); continue; }
            if (rest.starts_with("<![CDATA[")) {
                const auto first = at_ + 9;
                skipTo("]]>", 9);
                if (stack.empty()) Fail(Error::invalid_syntax, line());
                chars(std::string(text_.substr(first, at_ - 3 - first)));
                continue;
            }
            if (rest.starts_with("<!")) Fail(Error::unsupported_variant, line()); // document type declarations
            std::size_t p = 1;
            char quote = 0;
            for (; p < rest.size() && (quote || rest[p] != '>'); ++p) {
                if (quote) { if (rest[p] == quote) quote = 0; }
                else if (rest[p] == '"' || rest[p] == '\'') quote = rest[p];
                else if (rest[p] == '<') Fail(Error::invalid_syntax, line());
            }
            if (p >= rest.size()) Fail(Error::truncated, line());
            XmlTag tag;
            tag.inside = rest.substr(1, p - 1);
            if (tag.inside.starts_with('/')) { tag.end = true; tag.inside.remove_prefix(1); }
            else if (tag.inside.ends_with('/')) { tag.empty = true; tag.inside.remove_suffix(1); }
            tag.name = tag.inside.substr(0, std::min(tag.inside.find_first_of(" \t\r\n"), tag.inside.size()));
            if (tag.name.empty()) Fail(Error::invalid_syntax, line());
            if (tag.end) {
                if (stack.empty() || stack.back() != tag.name) Fail(Error::invalid_syntax, line());
                stack.pop_back();
                close(tag.name);
            } else {
                if (stack.empty() && rooted) Fail(Error::invalid_syntax, line());
                rooted = true;
                open(tag, stack.size());
                if (tag.empty) close(tag.name);
                else if (stack.size() >= maximumDepth) Fail(Error::nesting_limit, line());
                else stack.push_back(tag.name);
            }
            at_ += p + 1;
        }
        if (!stack.empty() || !rooted) Fail(rooted ? Error::truncated : Error::wrong_magic, line());
    }
    std::uint64_t line() const { return 1 + static_cast<std::uint64_t>(std::count(text_.begin(), text_.begin() + static_cast<std::ptrdiff_t>(std::min(at_, text_.size())), '\n')); }

private:
    void skipTo(std::string_view mark, std::size_t from) {
        const auto end = text_.find(mark, std::min(at_ + from, text_.size()));
        if (end == text_.npos) Fail(Error::truncated, line());
        at_ = end + mark.size();
    }
    std::string decode(std::string_view raw) const {
        std::string out;
        out.reserve(raw.size());
        for (std::size_t p = 0; p < raw.size();) {
            if (raw[p] != '&') { out += raw[p++]; continue; }
            const auto code = Entity(raw, p);
            if (!code || raw[p - 1] != ';') Fail(Error::invalid_syntax, line());
            AppendUtf8(out, code);
        }
        return out;
    }
    std::string_view text_;
    Counters& counters_;
    std::size_t at_ = 0;
};
// Decimal seconds with an optional fraction, to milliseconds.
bool Seconds(std::string_view text, std::int64_t& ms) {
    std::int64_t whole = 0;
    std::size_t p = 0;
    while (p < text.size() && IsDigit(text[p]) && p < 9) whole = whole * 10 + (text[p++] - '0');
    if (!p) return false;
    std::int64_t fraction = 0, scale = 100;
    if (p < text.size() && text[p] == '.') {
        const auto first = ++p;
        for (; p < text.size() && IsDigit(text[p]); ++p) {
            fraction += scale * (text[p] - '0');
            if (p - first < 3) scale /= 10;
            if (scale == 0) break;
        }
        while (p < text.size() && IsDigit(text[p])) ++p;
    }
    if (p != text.size()) return false;
    ms = whole * 1000 + fraction;
    return true;
}
bool Whole(std::string_view text, std::int64_t& ms) {
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), ms);
    return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size() && ms >= -maximumMilliseconds && ms <= maximumMilliseconds;
}
}

DecodeResult DecodeYouTubeJson(Bytes source, const DecodeOptions& options, const Limits& limits) noexcept {
    return RunDecoder(source, limits, [&](Counters& counters) {
        const auto text = LoadText(source, TextEncoding::utf8, counters);
        const auto start = Trimmed(text);
        if (start.empty() || start.front() != '{') Fail(Error::wrong_magic);
        // Pens (styles) first: events refer to them by position and members come in any order.
        std::vector<std::uint8_t> pens;
        bool events = false;
        {
            Json json(text);
            json.object([&](std::string_view name) {
                if (name == "wireMagic") {
                    if (json.string(64) != "pb3") Fail(Error::unsupported_variant);
                } else if (name == "pens" && json.peek() == '[') {
                    json.array([&] {
                        if (pens.size() >= maximumPens) Fail(Error::nesting_limit);
                        std::uint8_t style = 0;
                        json.object([&](std::string_view attribute) {
                            const auto flag = attribute == "bAttr" ? bold : attribute == "iAttr" ? italic : attribute == "uAttr" ? underline : std::uint8_t{0};
                            if (!flag) json.skip();
                            else if (json.peek() == 't') { json.skip(); style |= flag; }
                            else if (json.peek() == 'f') json.skip();
                            else if (json.integer()) style |= flag;
                        });
                        pens.push_back(style);
                    });
                } else {
                    if (name == "events") events = true;
                    json.skip();
                }
            });
            if (!json.done()) Fail(Error::invalid_syntax);
        }
        if (!events) Fail(Error::wrong_magic);
        const auto penStyle = [&](std::int64_t id) {
            if (id < 0 || static_cast<std::uint64_t>(id) >= pens.size()) { counters.add("unknown_pens"); return std::uint8_t{0}; }
            return pens[static_cast<std::size_t>(id)];
        };
        Collector cues(limits, counters);
        Json json(text);
        json.object([&](std::string_view name) {
            if (name != "events") { json.skip(); return; }
            json.array([&] {
                std::int64_t at = 0, duration = -1, pen = 0;
                bool timed = false, segmented = false;
                struct Part { std::size_t from; std::int64_t pen; };
                std::vector<Part> parts; // pens resolve after the event's own pPenId is known
                Glyphs glyphs;
                json.object([&](std::string_view member) {
                    if (member == "tStartMs") { at = json.integer(); timed = true; }
                    else if (member == "dDurationMs") duration = json.integer();
                    else if (member == "pPenId") pen = json.integer();
                    else if (member == "segs") {
                        segmented = true;
                        json.array([&] {
                            Part part{glyphs.size(), -1};
                            json.object([&](std::string_view field) {
                                if (field == "utf8") AppendPlain(json.string(std::size_t{4} * limits.maximumCueCharacters), 0, glyphs, limits);
                                else if (field == "pPenId") part.pen = json.integer();
                                else {
                                    if (field == "tOffsetMs") counters.add("word_times_dropped");
                                    json.skip();
                                }
                            });
                            if (glyphs.size() > part.from) parts.push_back(part);
                        });
                    } else json.skip();
                });
                if (!segmented) { counters.add("window_events_dropped"); return; }
                if (!timed) at = 0; // json3 leaves out zero values
                if (at < 0) Fail(Error::invalid_timecode);
                if (BlankLine(glyphs)) { counters.add("blank_events_dropped"); return; }
                for (std::size_t i = 0; i < parts.size(); ++i) {
                    const auto id = parts[i].pen >= 0 ? parts[i].pen : pen;
                    const auto style = id == 0 && pens.empty() ? std::uint8_t{0} : penStyle(id);
                    const auto end = i + 1 < parts.size() ? parts[i + 1].from : glyphs.size();
                    for (auto g = parts[i].from; g < end; ++g) glyphs[g].style = style;
                }
                cues.add(at, duration > 0 ? at + duration : openEnd, glyphs);
            });
        });
        counters.add("lone_surrogates_replaced", json.loneSurrogates);
        auto track = cues.finish(options.shiftMilliseconds);
        counters.add("overlapping_cues", Overlaps(track));
        return track;
    });
}

EncodeResult EncodeYouTubeJson(const Track& track, const EncodeOptions&, const Limits& limits) noexcept {
    return RunEncoder(track, limits, [&](Counters& counters) {
        Writer out(limits);
        std::vector<Glyphs> cues;
        std::set<std::uint8_t> styles{0};
        cues.reserve(track.cues.size());
        std::uint64_t glyphs = 0, written = 0;
        for (std::size_t i = 0; i < track.cues.size(); ++i) {
            cues.push_back(CueGlyphs(track.cues[i], i + 1, limits, counters));
            glyphs += cues.back().size();
            if (glyphs > limits.maximumModelBytes / sizeof(Glyph)) Fail(Error::text_limit, i + 1);
            for (const auto& glyph : cues.back()) styles.insert(glyph.style);
        }
        std::map<std::uint8_t, std::size_t> pens;
        out.put("{\"wireMagic\":\"pb3\",\"pens\":[");
        for (const auto style : styles) {
            const auto id = pens.size();
            pens.emplace(style, id);
            std::string pen = id ? ",{" : "{";
            for (const auto& [flag, name] : {std::pair{bold, "bAttr"}, std::pair{italic, "iAttr"}, std::pair{underline, "uAttr"}})
                if (style & flag) pen += (pen.back() == '{' ? "\"" : ",\"") + std::string(name) + "\":1";
            out.put(pen + "}");
        }
        out.put("],\"wsWinStyles\":[{}],\"wpWinPositions\":[{}],\"events\":[");
        for (std::size_t i = 0; i < cues.size(); ++i) {
            if (cues[i].empty()) continue;
            const auto& cue = track.cues[i];
            if (!cue.speaker.empty()) counters.add("speakers_dropped");
            out.put(std::string(written++ ? ",\n" : "\n") + "{\"tStartMs\":" + std::to_string(cue.startMilliseconds) + ",\"dDurationMs\":"
                + std::to_string(cue.endMilliseconds - cue.startMilliseconds) + ",\"segs\":[");
            for (std::size_t g = 0; g < cues[i].size();) {
                const auto style = cues[i][g].style;
                std::string segment = g ? ",{\"utf8\":\"" : "{\"utf8\":\"";
                for (; g < cues[i].size() && cues[i][g].style == style; ++g) {
                    const auto c = cues[i][g].code;
                    if (c == U'"') segment += "\\\"";
                    else if (c == U'\\') segment += "\\\\";
                    else if (c == U'\n') segment += "\\n";
                    else if (c == U'\t') segment += "\\t";
                    else AppendUtf8(segment, c);
                }
                segment += '"';
                if (style) segment += ",\"pPenId\":" + std::to_string(pens.at(style));
                out.put(segment + "}");
            }
            out.put("]}");
        }
        if (!written) Fail(Error::no_cues);
        out.put("\n]}\n");
        if (!track.language.empty()) counters.add("language_dropped");
        return out.take();
    });
}

DecodeResult DecodeYouTubeXml(Bytes source, const DecodeOptions& options, const Limits& limits) noexcept {
    return RunDecoder(source, limits, [&](Counters& counters) {
        const auto text = LoadText(source, TextEncoding::utf8, counters);
        enum class Kind { srv1, srv2, srv3 } kind = Kind::srv1;
        std::map<std::string, std::uint8_t, std::less<>> pens;
        Collector cues(limits, counters);
        Glyphs glyphs;
        std::string escaped; // srv1 and srv2 escape HTML inside XML
        HtmlText html(limits, counters, false);
        bool inCue = false;
        std::int64_t at = 0, duration = -1;
        std::uint8_t cueStyle = 0, style = 0;
        const auto attribute = [&](const XmlTag& tag, std::string_view name, std::string& value) {
            std::string raw;
            if (!Attribute(tag.inside, name, raw)) return false;
            value.clear();
            for (std::size_t p = 0; p < raw.size();) {
                const auto code = raw[p] == '&' ? Entity(raw, p) : char32_t{0};
                if (code) AppendUtf8(value, code);
                else value += raw[p++];
            }
            return true;
        };
        const auto penOf = [&](const XmlTag& tag, std::uint8_t inherited) {
            std::string id;
            if (!attribute(tag, "p", id)) return inherited;
            const auto found = pens.find(id);
            if (found == pens.end()) { counters.add("unknown_pens"); return inherited; }
            return found->second;
        };
        Xml xml(text, counters);
        xml.run([&](const XmlTag& tag, std::size_t depth) {
            std::string value;
            if (depth == 0) {
                if (tag.name == "transcript") kind = Kind::srv1;
                else if (tag.name == "timedtext") {
                    kind = Kind::srv2;
                    if (attribute(tag, "format", value)) {
                        if (value != "3" && value != "2") Fail(Error::unsupported_variant, xml.line());
                        kind = value == "3" ? Kind::srv3 : Kind::srv2;
                    }
                } else Fail(Error::wrong_magic, xml.line());
                return;
            }
            const bool cue = kind == Kind::srv3 ? tag.name == "p" : tag.name == "text";
            if (cue) {
                if (inCue) Fail(Error::invalid_syntax, xml.line());
                const bool seconds = kind == Kind::srv1;
                duration = -1;
                at = 0;
                if (!attribute(tag, seconds ? "start" : "t", value)) Fail(Error::invalid_timecode, xml.line());
                if (!(seconds ? Seconds(value, at) : Whole(value, at)) || at < 0) Fail(Error::invalid_timecode, xml.line());
                if (attribute(tag, seconds ? "dur" : "d", value) && !(seconds ? Seconds(value, duration) : Whole(value, duration)))
                    Fail(Error::invalid_timecode, xml.line());
                inCue = true;
                glyphs.clear();
                escaped.clear();
                style = cueStyle = penOf(tag, 0);
            } else if (kind == Kind::srv3 && inCue && tag.name == "s") {
                style = penOf(tag, cueStyle);
                if (attribute(tag, "t", value)) counters.add("word_times_dropped");
            } else if (kind == Kind::srv3 && inCue && tag.name == "br") {
                if (glyphs.size() >= limits.maximumCueCharacters) Fail(Error::text_limit, xml.line());
                glyphs.push_back({U'\n', style});
            } else if (kind == Kind::srv3 && !inCue && tag.name == "pen") {
                std::string id;
                if (!attribute(tag, "id", id)) return;
                if (pens.size() >= maximumPens || id.size() > 256) Fail(Error::nesting_limit, xml.line());
                std::uint8_t flags = 0;
                for (const auto& [name, flag] : {std::pair{"b", bold}, std::pair{"i", italic}, std::pair{"u", underline}})
                    if (attribute(tag, name, value) && value == "1") flags |= flag;
                pens[id] = flags;
            } else if (tag.name != "head" && tag.name != "body") {
                counters.add(inCue ? "markup_tags_dropped" : "layout_elements_dropped");
            }
        }, [&](std::string_view name) {
            if (!inCue) return;
            if (name == "s") { style = cueStyle; return; }
            if (name != (kind == Kind::srv3 ? "p" : "text")) return;
            inCue = false;
            if (kind != Kind::srv3) {
                html.reset();
                html.fragment(escaped);
                glyphs = html.glyphs();
            }
            if (BlankLine(glyphs)) { counters.add("blank_events_dropped"); return; }
            cues.add(at, duration > 0 ? at + duration : openEnd, glyphs);
        }, [&](const std::string& chars) {
            if (!inCue) {
                if (!Trimmed(chars).empty()) Fail(Error::invalid_syntax, xml.line());
                return;
            }
            if (kind == Kind::srv3) {
                AppendPlain(chars, style, glyphs, limits);
            } else {
                if (escaped.size() + chars.size() > std::size_t{8} * limits.maximumCueCharacters) Fail(Error::text_limit, xml.line());
                escaped += chars;
            }
        });
        counters.set("variant", kind == Kind::srv1 ? "srv1" : kind == Kind::srv2 ? "srv2" : "srv3");
        auto track = cues.finish(options.shiftMilliseconds);
        counters.add("overlapping_cues", Overlaps(track));
        return track;
    });
}

bool SniffYouTubeJson(Bytes bytes) noexcept {
    auto text = AsText(bytes.first(std::min<std::size_t>(bytes.size(), 16384)));
    if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
    text = Trimmed(text);
    if (!text.starts_with('{')) return false;
    if (text.find("\"tStartMs\"") != text.npos && text.find("\"events\"") != text.npos) return true;
    return text.find("\"wireMagic\"") != text.npos && text.find("\"pb3\"") != text.npos;
}
bool SniffYouTubeXml(Bytes bytes) noexcept {
    auto text = AsText(bytes.first(std::min<std::size_t>(bytes.size(), 4096)));
    if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
    text = Trimmed(text);
    if (text.starts_with("<?xml")) {
        const auto end = text.find("?>");
        if (end == text.npos) return false;
        text = Trimmed(text.substr(end + 2));
    }
    if (text.starts_with("<timedtext")) return true;
    return text.starts_with("<transcript>") && text.find("<text start=") != text.npos;
}
} // namespace arken::fmt::subtitle2
