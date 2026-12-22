#include "detail.hpp"
#include <algorithm>
#include <map>

// The line-oriented formats: M3U, PLS and CUE.
namespace arken::fmt::playlist::detail {
namespace {
// ---- M3U ----
enum class Hls : std::uint32_t { none, media, master };
Hls HlsTag(std::string_view line) noexcept {
    if (!Begins(line, "#ext-x-")) return Hls::none;
    const auto name = line.substr(7, line.find(':') == line.npos ? line.npos : line.find(':') - 7);
    for (const std::string_view tag : {"stream-inf", "i-frame-stream-inf", "media", "session-data", "session-key", "content-steering"})
        if (Same(Trim(name), tag)) return Hls::master;
    for (const std::string_view tag : {"targetduration", "media-sequence", "discontinuity-sequence", "endlist", "playlist-type", "i-frames-only",
             "byterange", "discontinuity", "key", "map", "program-date-time", "gap", "bitrate", "part", "part-inf", "server-control",
             "skip", "preload-hint", "rendition-report", "daterange", "independent-segments", "start", "define", "allow-cache", "version"})
        if (Same(Trim(name), tag)) return Hls::media;
    return Hls::none;
}
struct Info {
    std::string_view duration, display;
    std::uint64_t attributes = 0;
};
bool AttributeAhead(std::string_view text) noexcept {
    const auto end = text.find_first_of("= \t,\"");
    return end != text.npos && end > 0 && text[end] == '=' && end + 1 < text.size() && text[end + 1] == '"';
}
// #EXTINF:<seconds>[ key="value"...],<display name>
Info ParseInfo(std::string_view text) noexcept {
    Info out;
    text = Trim(text);
    const auto tokenEnd = std::min(text.find_first_of(" \t,"), text.size());
    if (text.substr(0, tokenEnd).find('=') == text.npos) {
        out.duration = text.substr(0, tokenEnd);
        text.remove_prefix(tokenEnd);
    }
    // Attributes run to the first comma outside quotes. Some writers also put a comma before them.
    for (;;) {
        text = Trim(text);
        bool quoted = false;
        std::size_t comma = text.npos, lastQuote = 0;
        std::uint64_t equals = 0;
        for (std::size_t i = 0; i < text.size() && comma == text.npos; ++i) {
            if (text[i] == '"') {
                quoted = !quoted;
                lastQuote = i;
            } else if (!quoted && text[i] == '=') {
                ++equals;
            } else if (!quoted && text[i] == ',') {
                comma = i;
            }
        }
        if (comma == text.npos && quoted) comma = text.find(',', lastQuote) == text.npos ? text.find(',') : text.find(',', lastQuote);
        if (comma == text.npos) {
            if (equals) out.attributes += equals;
            else out.display = text;
            return out;
        }
        out.attributes += equals;
        text = Trim(text.substr(comma + 1));
        if (!AttributeAhead(text)) {
            out.display = text;
            return out;
        }
    }
}
}

Decoded DecodeM3u(const SourceText& source, const DecodeOptions& options, const Limits& limits) {
    std::string_view rest = source.text, line;
    // HLS manifests share the extension and the first line but describe segments of one stream.
    Hls hls = Hls::none;
    while (hls != Hls::master && NextLine(rest, line))
        if (const auto found = HlsTag(Trim(line)); found != Hls::none) hls = found;
    if (hls != Hls::none)
        return Refuse(Fail("hls_manifest", std::string("The source is an HLS (HTTP Live Streaming) ") + (hls == Hls::master ? "master" : "media")
            + " playlist, a streaming manifest and not a list of tracks."));

    Collector collector(limits, false);
    auto& tally = collector.tally;
    struct Pending {
        bool info = false, album = false, artist = false;
        std::string display, albumText, artistText, duration;
    } pending;
    // An album or artist line that stands once, before the first entry, describes the whole list.
    std::string headerAlbum, headerArtist;
    std::uint64_t albumLines = 0, artistLines = 0;
    bool headerHasAlbum = false, headerHasArtist = false, extended = false, content = false, header = true;
    const auto name = [&](Entry& entry, bool explicitArtist, std::string_view artist, std::string_view display) {
        if (explicitArtist) {
            entry.artist.assign(artist);
            if (!artist.empty() && display.size() > artist.size() + 3 && display.starts_with(artist) && display.substr(artist.size(), 3) == " - ")
                display.remove_prefix(artist.size() + 3);
            entry.title.assign(Trim(display));
        } else if (options.splitArtist) {
            const auto split = SplitDisplay(display);
            entry.artist.assign(split.artist);
            entry.title.assign(split.title);
        } else {
            entry.title.assign(display);
        }
    };
    std::string firstDisplay;
    rest = source.text;
    while (NextLine(rest, line)) {
        line = Trim(line);
        if (line.empty()) continue;
        if (!content && (line.front() == '<' || Same(line, "[playlist]") || Same(line, "[reference]")))
            return Refuse(Fail("wrong_format", "The source is markup or another playlist format, not M3U."));
        content = true;
        if (line.front() != '#') {
            Entry entry;
            if (auto problem = collector.field(entry.location, line)) return Refuse(std::move(problem));
            entry.duration = pending.duration;
            entry.album = pending.albumText;
            name(entry, pending.artist, pending.artistText, pending.display);
            if (collector.entries.empty()) firstDisplay = pending.display;
            if (auto problem = collector.add(std::move(entry))) return Refuse(std::move(problem));
            pending = {};
            header = false;
            continue;
        }
        const auto value = [&] { return Trim(line.substr(std::min(line.find(':'), line.size() - 1) + 1)); };
        if (Begins(line, "#extm3u")) {
            extended = true;
            if (Trim(line.substr(7)).size()) tally.add("header_attributes_dropped");
        } else if (Begins(line, "#extinf:")) {
            header = false;
            if (pending.info) tally.add("entry_information_without_location");
            const auto info = ParseInfo(value());
            pending.info = true;
            pending.duration.clear();
            if (!info.duration.empty()) {
                Entry holder;
                collector.duration(holder, Clock(info.duration));
                pending.duration = std::move(holder.duration);
            }
            tally.add("attributes_dropped", info.attributes);
            if (auto problem = collector.field(pending.display, info.display)) return Refuse(std::move(problem));
        } else if (Begins(line, "#extalb:")) {
            ++albumLines;
            if (pending.album) tally.add("repeated_directives_dropped");
            pending.album = true;
            if (auto problem = collector.field(pending.albumText, value())) return Refuse(std::move(problem));
            if (header) {
                headerHasAlbum = true;
                headerAlbum = pending.albumText;
            }
        } else if (Begins(line, "#extart:")) {
            ++artistLines;
            if (pending.artist) tally.add("repeated_directives_dropped");
            pending.artist = true;
            if (auto problem = collector.field(pending.artistText, value())) return Refuse(std::move(problem));
            if (header) {
                headerHasArtist = true;
                headerArtist = pending.artistText;
            }
        } else if (Begins(line, "#playlist:")) {
            tally.text("playlist_title", value());
        } else if (Begins(line, "#extenc:")) {
            tally.text("declared_encoding", value());
            if (source.encoding == "windows-1252" && options.encoding == Encoding::automatic) {
                const auto declared = Lowered(value());
                if (declared == "utf-8" || declared == "utf8") return Refuse(Fail("invalid_encoding", "The playlist declares UTF-8 but its text is not valid UTF-8."));
                if (declared != "windows-1252" && declared != "cp1252" && declared != "iso-8859-1" && declared != "latin1")
                    return Refuse(Fail("unsupported_encoding", "The playlist declares a character encoding other than UTF-8 and Windows-1252."));
            }
        } else if (Begins(line, "#ext") || Begins(line, "#kodiprop:")) {
            tally.add("directives_dropped");
        } else {
            tally.add("comments_dropped");
        }
    }
    if (pending.info || pending.album || pending.artist) {
        if (pending.info) tally.add("entry_information_without_location");
        else tally.add("directives_without_location");
    }
    if (!extended && collector.entries.empty()) return Refuse(Fail("not_a_playlist", "The source holds no playlist entry and no #EXTM3U header."));
    // Information about a track that never comes, and no other track: the list was cut short.
    if (collector.entries.empty() && (pending.info || pending.album || pending.artist))
        return Refuse(Fail("truncated", "The playlist describes a track but holds no location."));
    if (collector.entries.size() > 1) {
        // Every entry can take a copy of the header text: charge the copies before they are made.
        const std::uint64_t copies = (headerHasAlbum && albumLines == 1 ? headerAlbum.size() : 0) + (headerHasArtist && artistLines == 1 ? headerArtist.size() : 0);
        if (auto problem = collector.charge(copies * collector.entries.size())) return Refuse(std::move(problem));
        if (headerHasAlbum && albumLines == 1)
            for (auto& entry : collector.entries)
                if (entry.album.empty()) entry.album = headerAlbum;
        if (headerHasArtist && artistLines == 1) {
            name(collector.entries.front(), false, {}, firstDisplay);
            for (auto& entry : collector.entries)
                if (entry.artist.empty()) entry.artist = headerArtist;
        }
    }
    auto result = collector.finish(source);
    result.report.emplace_back("extended", extended ? "true" : "false");
    return result;
}

// ---- PLS ----
Decoded DecodePls(const SourceText& source, const DecodeOptions& options, const Limits& limits) {
    Collector collector(limits, false);
    auto& tally = collector.tally;
    struct Slot {
        std::string file, title, length;
        bool hasFile = false, hasTitle = false, hasLength = false;
    };
    std::map<std::uint32_t, Slot> slots;
    bool section = false, seen = false;
    std::string declared;
    std::string_view rest = source.text, line;
    while (NextLine(rest, line)) {
        line = Trim(line);
        if (line.empty()) continue;
        if (line.front() == '[') {
            section = Same(line, "[playlist]");
            if (section && seen) tally.add("repeated_sections_merged");
            if (!section) tally.add("other_sections_dropped");
            seen = seen || section;
            continue;
        }
        if (line.front() == ';' || line.front() == '#') {
            tally.add("comments_dropped");
            continue;
        }
        const auto equals = line.find('=');
        if (!section || equals == line.npos) {
            tally.add("unknown_lines_dropped");
            continue;
        }
        const auto key = Trim(line.substr(0, equals)), value = Trim(line.substr(equals + 1));
        const auto split = std::min(key.find_first_of("0123456789"), key.size());
        const auto stem = key.substr(0, split), digits = key.substr(split);
        const bool file = Same(stem, "file"), title = Same(stem, "title"), length = Same(stem, "length");
        if (Same(key, "numberofentries")) {
            declared.assign(value.substr(0, 32));
        } else if (Same(key, "version")) {
            tally.text("version", value);
        } else if (Same(key, "playlistname")) {
            tally.text("playlist_title", value);
        } else if ((file || title || length) && Digits(digits) && digits.size() <= 9) {
            std::uint32_t number = 0;
            for (const char c : digits) number = number * 10 + static_cast<unsigned>(c - '0');
            if (slots.size() >= limits.maximumEntries && !slots.contains(number))
                return Refuse(Fail("entry_limit", "The playlist holds more entries than this conversion admits."));
            auto& slot = slots[number];
            auto& has = file ? slot.hasFile : title ? slot.hasTitle : slot.hasLength;
            if (has) {
                tally.add("repeated_keys_dropped"); // the first value stands
                continue;
            }
            has = true;
            if (auto problem = collector.field(file ? slot.file : title ? slot.title : slot.length, value)) return Refuse(std::move(problem));
        } else {
            tally.add("unknown_keys_dropped");
        }
    }
    if (!seen) return Refuse(Fail("wrong_format", "The source has no [playlist] section."));
    std::uint32_t expected = slots.empty() ? 0 : slots.begin()->first;
    for (auto& [number, slot] : slots) {
        if (number != expected) tally.add("numbering_gaps");
        expected = number + 1;
        if (!slot.hasFile || slot.file.empty()) {
            tally.add("keys_without_file_dropped", (slot.hasTitle ? 1u : 0u) + (slot.hasLength ? 1u : 0u) + (slot.hasFile ? 1u : 0u));
            continue;
        }
        Entry entry;
        entry.location = std::move(slot.file);
        if (options.splitArtist) {
            const auto display = SplitDisplay(slot.title);
            entry.artist.assign(display.artist);
            entry.title.assign(display.title);
        } else {
            entry.title = std::move(slot.title);
        }
        if (!slot.length.empty()) collector.duration(entry, Clock(slot.length));
        if (auto problem = collector.add(std::move(entry))) return Refuse(std::move(problem));
    }
    // An empty list says so. Keys without any file, or a count that is not zero, mean lost entries.
    if (collector.entries.empty() && (!slots.empty() || declared.empty() || declared.find_first_not_of('0') != declared.npos))
        return Refuse(Fail("malformed_playlist", "The playlist holds no FileN entry and does not declare itself empty."));
    if (!declared.empty()) {
        if (declared != std::to_string(collector.entries.size())) tally.add("declared_count_mismatch");
    } else {
        tally.add("declared_count_missing");
    }
    return collector.finish(source);
}

// ---- CUE ----
bool CueCommand(std::string_view name) noexcept {
    for (const std::string_view command : {"rem", "catalog", "cdtextfile", "file", "flags", "index", "isrc", "performer", "postgap", "pregap",
             "songwriter", "title", "track"})
        if (name == command) return true;
    return false;
}
Decoded DecodeCue(const SourceText& source, const Limits& limits) {
    Collector collector(limits, true);
    auto& tally = collector.tally;
    std::string discTitle, discPerformer, file;
    struct Track {
        Entry entry;
        bool open = false, hasTitle = false, hasPerformer = false, hasIndex = false;
        std::uint64_t frames = 0, file = 0;
    } track;
    struct Start { bool known; std::uint64_t frames, file; };
    std::vector<Start> starts;
    std::uint64_t fileCount = 0, tracksOfFile = 0;
    bool hasDiscTitle = false, hasDiscPerformer = false, recognised = false;
    const auto flush = [&]() -> Problem {
        if (!track.open) return std::nullopt;
        auto& entry = track.entry;
        if (!track.hasIndex) tally.add("tracks_without_index_01");
        entry.location = entry.file;
        entry.album = discTitle;
        if (!track.hasPerformer) entry.artist = discPerformer;
        starts.push_back({track.hasIndex, track.frames, track.file});
        if (auto problem = collector.add(std::move(entry))) return problem;
        track = {};
        return std::nullopt;
    };
    std::string_view rest = source.text, line;
    while (NextLine(rest, line)) {
        line = Trim(line);
        if (line.empty()) continue;
        const auto space = std::min(line.find_first_of(" \t"), line.size());
        const auto command = Lowered(line.substr(0, std::min<std::size_t>(space, 32)));
        auto value = Trim(line.substr(space));
        if (space > 32 || !CueCommand(command)) {
            tally.add("unknown_lines_dropped");
            continue;
        }
        recognised = true;
        // Text runs from the first quote to the last one on the line: quotes cannot be escaped.
        const auto text = [&](std::string_view raw) {
            if (!raw.starts_with('"')) return raw;
            raw.remove_prefix(1);
            const auto close = raw.rfind('"');
            if (close == raw.npos) {
                tally.add("unterminated_quotes");
                return raw;
            }
            if (command != "file" && !Trim(raw.substr(close + 1)).empty()) tally.add("text_after_quotes_dropped");
            return raw.substr(0, close);
        };
        if (command == "rem") {
            tally.add("remarks_dropped");
        } else if (command == "file") {
            auto name = value;
            std::string_view type;
            if (value.starts_with('"')) {
                name = text(value);
                if (const auto close = value.rfind('"'); close > 0) type = Trim(value.substr(close + 1));
            } else if (const auto split = value.find_last_of(" \t"); split != value.npos) {
                type = value.substr(split + 1);
                // "FILE my song.wav" lacks the type: its last word belongs to the name.
                if (type.find('.') == type.npos) name = Trim(value.substr(0, split));
                else type = {};
            }
            if (Trim(name).empty()) return Refuse(Fail("malformed_cue", "A FILE line names no file."));
            if (fileCount > 0 && tracksOfFile == 0 && !track.open) tally.add("files_without_tracks_dropped");
            // INDEX 01 decides which file a track belongs to, so a FILE line may stand inside a track.
            if (track.open && track.hasIndex)
                if (auto problem = flush()) return Refuse(std::move(problem));
            if (auto problem = collector.field(file, name)) return Refuse(std::move(problem));
            if (!type.empty() && !Same(type, "wave")) tally.add("file_types_other_than_wave");
            ++fileCount;
            tracksOfFile = 0;
        } else if (command == "track") {
            if (auto problem = flush()) return Refuse(std::move(problem));
            const auto end = std::min(value.find_first_of(" \t"), value.size());
            auto number = value.substr(0, end);
            if (!Digits(number) || number.size() > 3) return Refuse(Fail("malformed_cue", "A TRACK line has no track number."));
            if (fileCount == 0) return Refuse(Fail("malformed_cue", "A TRACK line stands before the first FILE line."));
            while (number.size() > 1 && number.front() == '0') number.remove_prefix(1);
            track.open = true;
            // A performer or title between a later FILE and its first track replaces the disc's.
            hasDiscTitle = hasDiscPerformer = false;
            track.entry.track.assign(number);
            track.entry.file = file;
            if (!Same(Trim(value.substr(end)), "audio")) tally.add("tracks_not_audio");
            ++tracksOfFile;
        } else if (command == "index") {
            const auto end = std::min(value.find_first_of(" \t"), value.size());
            const auto number = value.substr(0, end);
            std::uint64_t frames = 0;
            if (!Digits(number) || number.size() > 2 || !CueFrames(Trim(value.substr(end)), frames))
                return Refuse(Fail("malformed_cue", "An INDEX line does not hold a number and a mm:ss:ff time."));
            if (!track.open) return Refuse(Fail("malformed_cue", "An INDEX line stands outside a track."));
            if (number == "1" || number == "01") {
                if (track.hasIndex) return Refuse(Fail("malformed_cue", "A track holds two INDEX 01 lines."));
                track.hasIndex = true;
                track.frames = frames;
                track.file = fileCount;
                track.entry.file = file;
                track.entry.index = CueTime(frames);
            } else {
                tally.add("other_indexes_dropped");
            }
        } else if (command == "title" || command == "performer") {
            const bool title = command == "title";
            auto& has = track.open ? (title ? track.hasTitle : track.hasPerformer) : (title ? hasDiscTitle : hasDiscPerformer);
            auto& target = track.open ? (title ? track.entry.title : track.entry.artist) : (title ? discTitle : discPerformer);
            if (has) {
                tally.add("repeated_fields_dropped");
                continue;
            }
            has = true;
            if (auto problem = collector.field(target, text(value))) return Refuse(std::move(problem));
        } else {
            tally.add(command + "_dropped");
        }
    }
    if (auto problem = flush()) return Refuse(std::move(problem));
    if (!recognised) return Refuse(Fail("wrong_format", "The source holds no cue sheet command."));
    if (collector.entries.empty()) return Refuse(Fail("no_tracks", "The cue sheet holds no track."));
    // A track lasts until the next INDEX 01 of the same file; the last one of a file is open-ended.
    for (std::size_t i = 0; i + 1 < starts.size(); ++i) {
        const auto &from = starts[i], &to = starts[i + 1];
        if (!from.known || !to.known || from.file != to.file || to.frames < from.frames) continue;
        const auto frames = to.frames - from.frames;
        const auto thousandths = (frames * 1000 + 37) / 75;
        collector.entries[i].duration = Milliseconds(std::to_string(thousandths)).value;
        tally.add("durations_derived");
    }
    return collector.finish(source);
}
} // namespace arken::fmt::playlist::detail
