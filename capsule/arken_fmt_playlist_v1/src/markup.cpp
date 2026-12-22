#include "xml.hpp"
#include <algorithm>

// The markup formats: XSPF, WPL and ASX.
namespace arken::fmt::playlist::detail {
namespace {
constexpr std::string_view xspfNamespace = "http://xspf.org/ns/0/";
struct Binding { std::string prefix, uri; std::size_t depth; };
std::string_view Local(std::string_view name) noexcept {
    const auto colon = name.find(':');
    return colon == name.npos ? name : name.substr(colon + 1);
}
}

Decoded DecodeXspf(const SourceText& source, const Limits& limits) {
    Collector collector(limits, false);
    auto& tally = collector.tally;
    XmlReader reader(source.text, XmlReader::Mode::strict, tally);
    std::vector<Binding> bindings;
    std::string own;      // namespace of the root: XSPF, or none in a tolerated source
    std::string text;     // of the open leaf element
    std::string leaf;     // local name of the open leaf element, empty when none
    Entry entry;
    bool hasLocation = false, hasTitle = false, hasCreator = false, hasAlbum = false, hasDuration = false;
    bool list = false, listSeen = false, track = false;
    std::size_t depth = 0, skip = 0; // skip: depth of the ignored subtree's top element
    Token token;
    for (;;) {
        if (auto problem = reader.next(token)) return Refuse(std::move(problem));
        if (token.kind == Token::Kind::finish) break;
        if (token.kind == Token::Kind::text) {
            if (skip) continue;
            if (!leaf.empty()) {
                if (text.size() + token.text.size() > limits.maximumFieldBytes + 4096)
                    return Refuse(Fail("field_limit", "A location, title or other field is longer than this conversion admits."));
                text += token.text;
            } else if (!Trim(token.text).empty()) {
                tally.add("stray_text_dropped");
            }
            continue;
        }
        if (token.kind == Token::Kind::end) {
            const auto level = depth--;
            while (!bindings.empty() && bindings.back().depth >= level) bindings.pop_back();
            if (skip) {
                if (skip == level) skip = 0;
                continue;
            }
            if (level == 3) {
                if (track)
                    if (auto problem = collector.add(std::move(entry))) return Refuse(std::move(problem));
                entry = {};
                track = false;
            } else if (level == 2 && list) {
                list = false;
            } else if (level == 2 && !leaf.empty()) {
                if (leaf == "title") tally.text("playlist_title", text);
                else if (leaf == "creator") tally.text("playlist_creator", text);
                else if (!Trim(text).empty()) tally.add("playlist_fields_dropped");
            } else if (level == 4) {
                const auto once = [&](bool& has, std::string& target) -> Problem {
                    if (has) {
                        tally.add("repeated_fields_dropped");
                        return std::nullopt;
                    }
                    has = true;
                    return collector.field(target, text);
                };
                Problem problem;
                if (leaf == "location") {
                    if (hasLocation) tally.add("alternate_locations_dropped");
                    else problem = once(hasLocation, entry.location);
                } else if (leaf == "title") {
                    problem = once(hasTitle, entry.title);
                } else if (leaf == "creator") {
                    problem = once(hasCreator, entry.artist);
                } else if (leaf == "album") {
                    problem = once(hasAlbum, entry.album);
                } else if (leaf == "duration") {
                    if (hasDuration) tally.add("repeated_fields_dropped");
                    else if (!Trim(text).empty()) collector.duration(entry, Milliseconds(text));
                    hasDuration = true;
                } else if (leaf == "annotation") {
                    tally.add("annotations_dropped");
                } else if (leaf == "trackNum") {
                    tally.add("track_numbers_dropped");
                } else {
                    tally.add("track_fields_dropped"); // identifier, info, image, link, meta
                }
                if (problem) return Refuse(std::move(problem));
            }
            leaf.clear();
            text.clear();
            continue;
        }
        // Start tag. Bindings are bounded so that resolving a prefix stays cheap.
        ++depth;
        for (const auto& item : token.attributes) {
            const bool plain = item.name == "xmlns";
            if (!plain && !item.name.starts_with("xmlns:")) continue;
            if (bindings.size() >= 64) return Refuse(Fail("nesting_limit", "The markup holds more than 64 namespace declarations at once."));
            bindings.push_back({plain ? std::string() : item.name.substr(6), item.value, depth});
        }
        if (skip) continue;
        const auto colon = token.name.find(':');
        const auto prefix = colon == token.name.npos ? std::string_view() : std::string_view(token.name).substr(0, colon);
        std::string_view uri;
        for (auto it = bindings.rbegin(); it != bindings.rend(); ++it)
            if (it->prefix == prefix) {
                uri = it->uri;
                break;
            }
        const auto name = Local(token.name);
        if (token.attribute("xml:base")) tally.add("xml_base_not_applied");
        if (depth == 1) {
            if (name != "playlist" || (uri != xspfNamespace && !uri.empty()) || (uri.empty() && !prefix.empty()))
                return Refuse(Fail("wrong_format", "The root element is not an XSPF playlist."));
            own.assign(uri);
            if (uri.empty()) tally.add("namespace_missing");
            if (const auto* version = token.attribute("version")) {
                if (*version != "0" && *version != "1") return Refuse(Fail("unsupported_variant", "Only XSPF versions 0 and 1 are read."));
                tally.text("version", *version);
            } else {
                tally.add("version_missing");
            }
            continue;
        }
        const bool foreign = uri != own || (own.empty() && !prefix.empty());
        if (foreign || name == "extension" || !leaf.empty()) {
            tally.add(!leaf.empty() ? "nested_elements_dropped" : "extensions_dropped");
            skip = depth;
        } else if (depth == 2 && name == "trackList") {
            if (listSeen) return Refuse(Fail("malformed_playlist", "The playlist holds two track lists."));
            list = listSeen = true;
        } else if (depth == 3) {
            // Only a track list has element children that are not leaves.
            if (list && name == "track") {
                track = true;
                entry = {};
                hasLocation = hasTitle = hasCreator = hasAlbum = hasDuration = false;
            } else {
                tally.add("unknown_elements_dropped");
                skip = depth;
            }
        } else {
            leaf.assign(name);
        }
    }
    if (!listSeen) return Refuse(Fail("malformed_playlist", "The playlist holds no track list."));
    return collector.finish(source);
}

Decoded DecodeWpl(const SourceText& source, const Limits& limits) {
    Collector collector(limits, false);
    auto& tally = collector.tally;
    XmlReader reader(source.text, XmlReader::Mode::ampersands, tally);
    bool root = false, title = false, body = false, smart = false;
    std::string text;
    Token token;
    for (;;) {
        if (auto problem = reader.next(token)) return Refuse(std::move(problem));
        if (token.kind == Token::Kind::finish) break;
        const auto name = Lowered(Local(token.name));
        if (token.kind == Token::Kind::text) {
            if (title && text.size() < 4096) text += token.text;
            else if (!Trim(token.text).empty()) tally.add("stray_text_dropped");
        } else if (token.kind == Token::Kind::end) {
            if (name == "title" && title) {
                tally.text("playlist_title", text);
                title = false;
            }
        } else if (!root) {
            if (name != "smil") return Refuse(Fail("wrong_format", "The root element is not a Windows Media Player playlist."));
            root = true;
        } else if (name == "title") {
            title = true;
            text.clear();
        } else if (name == "body") {
            body = true;
        } else if (name == "media" || name == "audio" || name == "video" || name == "ref") {
            Entry entry;
            for (const auto& item : token.attributes) {
                Problem problem;
                if (Same(item.name, "src")) problem = collector.field(entry.location, item.value);
                else if (Same(item.name, "tracktitle")) problem = collector.field(entry.title, item.value);
                else if (Same(item.name, "trackartist")) problem = collector.field(entry.artist, item.value);
                else if (Same(item.name, "albumtitle")) problem = collector.field(entry.album, item.value);
                else if (Same(item.name, "duration")) collector.duration(entry, Milliseconds(item.value));
                else tally.add("attributes_dropped");
                if (problem) return Refuse(std::move(problem));
            }
            if (auto problem = collector.add(std::move(entry))) return Refuse(std::move(problem));
        } else if (name == "meta") {
            tally.add("metadata_dropped");
        } else if (name == "smartplaylist") {
            smart = true;
            tally.add("smart_playlist_rules_dropped");
        } else if (name != "head" && name != "seq") {
            tally.add("unknown_elements_dropped");
        }
    }
    if (smart && collector.entries.empty())
        return Refuse(Fail("unsupported_variant", "The source is an auto playlist: it holds search rules and no media entries."));
    if (!body) return Refuse(Fail("malformed_playlist", "The playlist holds no body element."));
    return collector.finish(source);
}

namespace {
// The INI form that Windows Media servers send for .asx links: [Reference] Ref1=<location>.
Decoded DecodeReference(const SourceText& source, const Limits& limits) {
    Collector collector(limits, false);
    std::string_view rest = source.text, line;
    bool section = false;
    while (NextLine(rest, line)) {
        line = Trim(line);
        if (line.empty()) continue;
        if (line.front() == '[') {
            section = Same(line, "[reference]");
            if (!section) collector.tally.add("other_sections_dropped");
            continue;
        }
        const auto equals = line.find('=');
        const auto key = Trim(line.substr(0, equals));
        if (!section || equals == line.npos || !Begins(key, "ref") || !Digits(key.substr(3))) {
            collector.tally.add("unknown_lines_dropped");
            continue;
        }
        Entry entry;
        if (auto problem = collector.field(entry.location, line.substr(equals + 1))) return Refuse(std::move(problem));
        if (auto problem = collector.add(std::move(entry))) return Refuse(std::move(problem));
    }
    if (collector.entries.empty()) return Refuse(Fail("malformed_playlist", "The [Reference] section holds no reference."));
    auto result = collector.finish(source);
    result.report.emplace_back("variant", "reference");
    return result;
}
}

Decoded DecodeAsx(const SourceText& source, const Limits& limits) {
    const auto start = Trim(source.text);
    if (Begins(start, "[reference]")) return DecodeReference(source, limits);
    if (Begins(start, "asf ")) return Refuse(Fail("unsupported_variant", "The source is a bare ASF reference, not an ASX metafile."));
    if (!start.starts_with('<')) return Refuse(Fail("wrong_format", "The source is not an ASX metafile."));
    Collector collector(limits, false);
    auto& tally = collector.tally;
    XmlReader reader(source.text, XmlReader::Mode::tolerant, tally);
    Entry entry;
    bool root = false, closed = false, inEntry = false, hasLocation = false, hasTitle = false, hasAuthor = false, hasDuration = false;
    std::string leaf, text;
    const auto finishLeaf = [&]() -> Problem {
        if (leaf.empty()) return std::nullopt;
        Problem problem;
        if (!inEntry) {
            if (leaf == "title") tally.text("playlist_title", text);
            else if (leaf == "author") tally.text("playlist_creator", text);
            else if (!Trim(text).empty()) tally.add("playlist_fields_dropped");
        } else if (leaf == "title" || leaf == "author") {
            auto& has = leaf == "title" ? hasTitle : hasAuthor;
            if (has) tally.add("repeated_fields_dropped");
            else problem = collector.field(leaf == "title" ? entry.title : entry.artist, text);
            has = true;
        } else if (!Trim(text).empty()) {
            tally.add("entry_fields_dropped"); // abstract, copyright
        }
        leaf.clear();
        text.clear();
        return problem;
    };
    const auto finishEntry = [&]() -> Problem {
        if (!inEntry) return std::nullopt;
        inEntry = false;
        return collector.add(std::move(entry));
    };
    const auto openEntry = [&] {
        entry = {};
        inEntry = true;
        hasLocation = hasTitle = hasAuthor = hasDuration = false;
    };
    Token token;
    for (;;) {
        if (auto problem = reader.next(token)) return Refuse(std::move(problem));
        if (token.kind == Token::Kind::finish) break;
        const auto& name = token.name;
        if (token.kind == Token::Kind::text) {
            if (!root && !Trim(token.text).empty()) return Refuse(Fail("wrong_format", "The source is not an ASX metafile."));
            if (!leaf.empty()) {
                if (text.size() + token.text.size() > limits.maximumFieldBytes + 4096)
                    return Refuse(Fail("field_limit", "A location, title or other field is longer than this conversion admits."));
                text += token.text;
            } else if (!Trim(token.text).empty()) {
                tally.add("stray_text_dropped");
            }
            continue;
        }
        if (token.kind == Token::Kind::end) {
            if (name == leaf || name == "entry" || name == "asx")
                if (auto problem = finishLeaf()) return Refuse(std::move(problem));
            if (name == "entry" || name == "asx") {
                if (name == "asx" && inEntry) tally.add("unclosed_entries");
                if (auto problem = finishEntry()) return Refuse(std::move(problem));
            }
            if (name == "asx" && root) {
                closed = true;
                if (!Trim(reader.rest()).empty()) tally.add("content_after_end_dropped");
                break;
            }
            continue;
        }
        if (!root) {
            if (name != "asx") return Refuse(Fail("wrong_format", "The root element is not ASX."));
            root = true;
            const auto* version = token.attribute("version");
            if (version) tally.text("version", *version);
            tally.add("attributes_dropped", token.attributes.size() - (version ? 1u : 0u));
            continue;
        }
        // Any new element ends an unclosed text element.
        if (auto problem = finishLeaf()) return Refuse(std::move(problem));
        const auto* href = token.attribute("href");
        std::uint64_t used = href ? 1 : 0;
        if (name == "entry") {
            if (inEntry) tally.add("unclosed_entries");
            if (auto problem = finishEntry()) return Refuse(std::move(problem));
            openEntry();
        } else if (name == "ref") {
            const bool loose = !inEntry;
            if (loose) {
                openEntry();
                tally.add("references_outside_entries");
            }
            if (hasLocation) {
                tally.add("alternate_locations_dropped");
            } else if (href) {
                hasLocation = true;
                if (auto problem = collector.field(entry.location, *href)) return Refuse(std::move(problem));
            } else {
                tally.add("references_without_location_dropped");
            }
            if (loose)
                if (auto problem = finishEntry()) return Refuse(std::move(problem));
        } else if (name == "entryref") {
            // A link to another metafile: kept as an entry, never followed.
            if (inEntry) tally.add("unclosed_entries");
            if (auto problem = finishEntry()) return Refuse(std::move(problem));
            Entry link;
            if (href)
                if (auto problem = collector.field(link.location, *href)) return Refuse(std::move(problem));
            tally.add("entry_references");
            if (auto problem = collector.add(std::move(link))) return Refuse(std::move(problem));
        } else if (name == "title" || name == "author" || name == "abstract" || name == "copyright") {
            leaf = name;
            text.clear();
        } else if (name == "duration") {
            const auto* value = token.attribute("value");
            used = value ? 1 : 0;
            if (!inEntry) tally.add("playlist_fields_dropped");
            else if (hasDuration) tally.add("repeated_fields_dropped");
            else if (value) collector.duration(entry, Clock(*value));
            hasDuration = hasDuration || inEntry;
        } else if (name == "param") {
            const auto *key = token.attribute("name"), *value = token.attribute("value");
            used = (key ? 1u : 0u) + (value ? 1u : 0u);
            if (inEntry && key && value && entry.album.empty() && (Same(*key, "album") || Same(*key, "wm/albumtitle"))) {
                if (auto problem = collector.field(entry.album, *value)) return Refuse(std::move(problem));
            } else if (!inEntry && key && value && Same(*key, "encoding")) {
                tally.text("declared_encoding", *value);
            } else {
                tally.add("parameters_dropped");
            }
        } else if (name == "base") {
            // Locations stay as written; the base is reported so that a caller can apply it.
            if (href) tally.text("base", *href);
        } else if (name == "repeat") {
            tally.add("repeats_flattened");
            used = 0;
        } else {
            tally.add("elements_dropped"); // banner, logo, moreinfo, starttime, event, ...
            used = token.attributes.size();
        }
        tally.add("attributes_dropped", token.attributes.size() - std::min<std::uint64_t>(used, token.attributes.size()));
    }
    if (!root) return Refuse(Fail("wrong_format", "The source is not an ASX metafile."));
    if (!closed) return Refuse(Fail("truncated", "The metafile has no closing ASX tag."));
    return collector.finish(source);
}
} // namespace arken::fmt::playlist::detail
