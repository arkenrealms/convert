#include "detail.hpp"
#include <algorithm>
#include <new>

namespace arken::fmt::playlist {
namespace detail {
namespace {
enum Column : std::size_t { location, title, artist, album, duration, track, indexTime, file, columnCount };
constexpr std::array<std::string_view, columnCount> columnNames{"location", "title", "artist", "album", "duration_seconds", "track", "index_time", "file"};

struct Row {
    std::array<std::string_view, columnCount> cell{}; // trimmed
    std::string seconds;                              // canonical duration, empty when unknown
};
// The table's rows as entries, with what the target cannot hold already counted.
struct Source {
    std::vector<Row> rows;
    Tally tally;
};
bool HasControl(std::string_view text) noexcept {
    return std::any_of(text.begin(), text.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20 || c == 0x7F; });
}
Problem ReadRows(Format format, const Table& table, const Limits& limits, Source& out) {
    std::array<std::size_t, columnCount> at;
    at.fill(static_cast<std::size_t>(-1));
    std::size_t width = 0;
    if (!table.rows.empty()) {
        const auto& header = table.rows.front();
        width = header.size();
        for (std::size_t i = 0; i < header.size(); ++i)
            for (std::size_t c = 0; c < columnCount; ++c)
                if (at[c] == static_cast<std::size_t>(-1) && Same(Trim(header[i].value), columnNames[c])) at[c] = i;
    }
    if (at[location] == static_cast<std::size_t>(-1))
        return Fail("missing_location_column", "A playlist needs a table whose first row names a 'location' column.");
    if (table.rows.size() - 1 > limits.maximumEntries) return Fail("entry_limit", "The table holds more rows than a playlist conversion admits.");
    if ((table.rows.size() - 1) * sizeof(Row) > limits.maximumModelBytes) return Fail("model_limit", "The table needs more memory than this conversion admits.");
    out.rows.reserve(table.rows.size() - 1);
    // width x rows is the size of the table itself, so visiting every unknown cell is linear.
    std::vector<bool> known(width, false);
    std::uint64_t withoutLocation = 0;
    for (const auto index : at)
        if (index < width) known[index] = true;
    for (std::size_t r = 1; r < table.rows.size(); ++r) {
        const auto& cells = table.rows[r];
        Row row;
        bool any = false;
        for (std::size_t c = 0; c < columnCount; ++c) {
            if (at[c] >= cells.size()) continue;
            row.cell[c] = Trim(cells[at[c]].value);
            any = any || !row.cell[c].empty();
            if (row.cell[c].size() > limits.maximumFieldBytes) return Fail("field_limit", "A location, title or other field is longer than this conversion admits.");
            if (!ValidUtf8(row.cell[c])) return Fail("invalid_text", "A cell is not valid UTF-8 text.");
        }
        for (std::size_t i = 0; i < cells.size(); ++i)
            if ((i >= width || !known[i]) && !cells[i].value.empty()) {
                out.tally.add("other_cells_dropped");
                any = true;
            }
        if (!any) {
            out.tally.add("empty_rows_skipped");
            continue;
        }
        if (format == Format::cue && row.cell[location].empty()) row.cell[location] = row.cell[file];
        if (row.cell[location].empty() && format != Format::xspf) {
            out.tally.add("rows_without_location_dropped");
            ++withoutLocation;
            continue;
        }
        if (HasControl(row.cell[location]))
            return Fail("unrepresentable_location", "A location holds a line break or another control character, which a playlist cannot carry.");
        if (!row.cell[file].empty() && row.cell[file] != row.cell[location]) out.tally.add("file_dropped");
        if (!row.cell[duration].empty()) {
            auto parsed = Clock(row.cell[duration]);
            if (parsed.state == Duration::State::invalid) out.tally.add("invalid_durations_dropped");
            if (parsed.shortened) out.tally.add("durations_rounded");
            row.seconds = std::move(parsed.value);
        }
        if (format != Format::cue) {
            if (!row.cell[indexTime].empty()) out.tally.add("index_time_dropped");
            if (!row.cell[track].empty() && format != Format::xspf) out.tally.add("track_dropped");
        }
        out.rows.push_back(std::move(row));
    }
    if (out.rows.empty() && withoutLocation > 0 && format != Format::cue)
        return Fail("no_entries", "No row of the table holds a location, so the playlist would be empty.");
    return std::nullopt;
}
// Free text for a line format: a control character becomes a space.
std::string OneLine(std::string_view text, Tally& tally) {
    std::string out(text);
    if (HasControl(text)) {
        for (auto& c : out)
            if (static_cast<unsigned char>(c) < 0x20 || c == 0x7F) c = ' ';
        tally.add("line_breaks_replaced");
        out = std::string(Trim(out));
    }
    return out;
}
// Text or a double-quoted attribute value. Characters XML cannot carry become U+FFFD.
void Escape(std::string& out, std::string_view text, bool attribute, Tally& tally) {
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        const auto byte = static_cast<unsigned char>(c);
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (c == '"' && attribute) out += "&quot;";
        else if (c == '\r') out += "&#13;";
        else if (attribute && c == '\n') out += "&#10;";
        else if (attribute && c == '\t') out += "&#9;";
        else if ((byte < 0x20 && c != '\n' && c != '\t')
            || (byte == 0xEF && (text.substr(i, 3) == "\xEF\xBF\xBE" || text.substr(i, 3) == "\xEF\xBF\xBF"))) {
            out += "\xEF\xBF\xBD";
            tally.add("characters_replaced");
            if (byte == 0xEF) i += 2;
        } else {
            out += c;
        }
    }
}
class Writer {
public:
    Writer(Format format, const EncodeOptions& options, Source& source) : format_(format), options_(options), source_(source) {}
    [[nodiscard]] Problem begin();
    [[nodiscard]] Problem row(const Row&);
    void end();
    std::string out;
private:
    void element(std::string_view indent, std::string_view name, std::string_view text) {
        if (text.empty()) return;
        out.append(indent).append("<").append(name).append(">");
        Escape(out, text, false, source_.tally);
        out.append("</").append(name).append(">\n");
    }
    void attribute(std::string_view name, std::string_view text) {
        if (text.empty()) return;
        out.append(" ").append(name).append("=\"");
        Escape(out, text, true, source_.tally);
        out.append("\"");
    }
    std::uint64_t units(const Row& row, std::uint32_t perSecond) {
        bool rounded = false;
        const auto value = Units(row.seconds, perSecond, rounded);
        if (rounded) source_.tally.add("durations_rounded");
        return value;
    }
    std::string quoted(std::string_view text) {
        auto value = OneLine(text, source_.tally);
        if (value.find('"') != value.npos) {
            std::replace(value.begin(), value.end(), '"', '\'');
            source_.tally.add("quotes_replaced");
        }
        return "\"" + value + "\"";
    }
    void dropped(const Row& row, Column column) {
        const auto& cell = column == duration ? std::string_view(row.seconds) : row.cell[column];
        if (!cell.empty()) source_.tally.add(std::string(columnNames[column]) + "_dropped");
    }
    [[nodiscard]] Problem cue(const Row&);
    Format format_;
    const EncodeOptions& options_;
    Source& source_;
    std::uint64_t number_ = 0;  // entries written
    std::uint64_t lastTrack_ = 0;
    std::string_view file_;
    bool fileOpen_ = false;
    std::uint64_t lastFrames_ = 0;
    std::string_view discAlbum_;
};
Problem Writer::begin() {
    const auto& name = options_.playlistTitle;
    switch (format_) {
        case Format::m3u: {
            if (!options_.extended) {
                if (!name.empty()) source_.tally.add("playlist_title_dropped");
                break;
            }
            out = "#EXTM3U\n";
            const auto ascii = [](std::string_view text) { return std::all_of(text.begin(), text.end(), [](char c) { return static_cast<unsigned char>(c) < 0x80; }); };
            bool plain = ascii(name);
            for (const auto& row : source_.rows)
                plain = plain && ascii(row.cell[location]) && ascii(row.cell[title]) && ascii(row.cell[artist]) && ascii(row.cell[album]);
            if (!plain) out += "#EXTENC:UTF-8\n";
            if (!name.empty()) out.append("#PLAYLIST:").append(name).append("\n");
            break;
        }
        case Format::pls: out = "[playlist]\n"; break;
        case Format::xspf:
            out = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<playlist version=\"1\" xmlns=\"http://xspf.org/ns/0/\">\n";
            element("  ", "title", name);
            out += "  <trackList>\n";
            break;
        case Format::wpl:
            out = "<?wpl version=\"1.0\"?>\n<smil>\n  <head>\n    <meta name=\"ItemCount\" content=\"" + std::to_string(source_.rows.size()) + "\"/>\n";
            element("    ", "title", name);
            out += "  </head>\n  <body>\n    <seq>\n";
            break;
        case Format::asx:
            out = "<ASX VERSION=\"3.0\">\n";
            element("  ", "TITLE", name);
            out += "  <PARAM NAME=\"Encoding\" VALUE=\"UTF-8\"/>\n";
            break;
        case Format::cue: {
            if (source_.rows.empty()) return Fail("no_tracks", "A cue sheet needs at least one track.");
            if (source_.rows.size() > 99) return Fail("track_limit", "A cue sheet holds at most 99 tracks.");
            // One value shared by every row belongs to the disc.
            const auto shared = [&](Column column) {
                const auto first = source_.rows.front().cell[column];
                return std::all_of(source_.rows.begin(), source_.rows.end(), [&](const Row& row) { return row.cell[column] == first; }) ? first : std::string_view();
            };
            discAlbum_ = shared(album);
            if (const auto performer = shared(artist); !performer.empty()) out.append("PERFORMER ").append(quoted(performer)).append("\n");
            const auto disc = name.empty() ? discAlbum_ : std::string_view(name);
            if (!disc.empty()) out.append("TITLE ").append(quoted(disc)).append("\n");
            discAlbum_ = disc;
            break;
        }
    }
    return std::nullopt;
}
Problem Writer::cue(const Row& row) {
    if (row.cell[location].find('"') != std::string_view::npos)
        return Fail("unrepresentable_location", "A location holds a double quote, which a cue sheet cannot carry.");
    if (row.cell[album] != discAlbum_) dropped(row, album);
    std::uint64_t frames = 0;
    const auto time = row.cell[indexTime];
    bool known = !time.empty();
    if (known && !CueFrames(time, frames)) {
        // Decimal seconds are accepted too, rounded to the nearest frame.
        const auto seconds = Seconds(time);
        if (seconds.state != Duration::State::known) return Fail("invalid_index_time", "An index_time is neither mm:ss:ff nor decimal seconds.");
        bool ignored = false;
        const auto micro = Units(seconds.value, 1'000'000, ignored);
        frames = (micro * 75 + 500'000) / 1'000'000;
        if (frames * 1'000'000 != micro * 75) source_.tally.add("index_times_rounded");
    }
    // Readers take at most six digits of minutes.
    if (frames >= 1'000'000ull * 60 * 75) return Fail("invalid_index_time", "An index_time is longer than a cue sheet can state.");
    if (known) {
        // Not written, but a reader derives it from the next index time of the same file.
        if (!row.seconds.empty()) source_.tally.add("durations_implied_by_index_time");
    } else {
        dropped(row, duration);
        source_.tally.add("index_times_defaulted");
    }
    // A new FILE line unless this row goes on in the same file at a later time.
    if (!fileOpen_ || !known || row.cell[location] != file_ || frames < lastFrames_) {
        const auto lowered = Lowered(row.cell[location].substr(row.cell[location].size() - std::min<std::size_t>(row.cell[location].size(), 5)));
        const std::string_view name(lowered);
        const auto type = name.ends_with(".mp3") ? "MP3" : name.ends_with(".aif") || name.ends_with(".aiff") ? "AIFF" : name.ends_with(".bin") ? "BINARY" : "WAVE";
        out.append("FILE \"").append(row.cell[location]).append("\" ").append(type).append("\n");
        file_ = row.cell[location];
        fileOpen_ = true;
    }
    lastFrames_ = frames;
    std::uint64_t wanted = 0;
    if (const auto text = row.cell[track]; Digits(text) && text.size() <= 2)
        for (const char c : text) wanted = wanted * 10 + static_cast<unsigned>(c - '0');
    // Keep the source's numbers while they rise and leave room for the tracks that follow.
    const auto left = source_.rows.size() - static_cast<std::size_t>(number_) - 1;
    if (wanted <= lastTrack_ || wanted + left > 99) {
        if (!row.cell[track].empty()) source_.tally.add("tracks_renumbered");
        wanted = lastTrack_ + 1;
    }
    lastTrack_ = wanted;
    out.append(wanted < 10 ? "  TRACK 0" : "  TRACK ").append(std::to_string(wanted)).append(" AUDIO\n");
    if (!row.cell[title].empty()) out.append("    TITLE ").append(quoted(row.cell[title])).append("\n");
    if (!row.cell[artist].empty()) out.append("    PERFORMER ").append(quoted(row.cell[artist])).append("\n");
    out.append("    INDEX 01 ").append(CueTime(frames)).append("\n");
    return std::nullopt;
}
Problem Writer::row(const Row& row) {
    auto& tally = source_.tally;
    const auto where = row.cell[location];
    Problem problem;
    switch (format_) {
        case Format::m3u: {
            if (options_.extended) {
                const auto artistText = OneLine(row.cell[artist], tally), titleText = OneLine(row.cell[title], tally);
                const auto display = titleText.empty() ? std::string() : JoinDisplay(artistText, titleText);
                out.append("#EXTINF:").append(row.seconds.empty() ? "-1" : std::to_string(units(row, 1))).append(",").append(display).append("\n");
                // Spelled out when a reader could not split the display name back.
                const auto split = SplitDisplay(display);
                if (split.artist != artistText || split.title != titleText) out.append("#EXTART:").append(artistText).append("\n");
                if (!row.cell[album].empty()) out.append("#EXTALB:").append(OneLine(row.cell[album], tally)).append("\n");
            } else {
                for (const auto column : {title, artist, album, duration}) dropped(row, column);
            }
            // '#' starts a directive and '<' or '[' could be taken for another format.
            if (where.front() == '#' || (!options_.extended && number_ == 0 && (where.front() == '<' || where.front() == '['))) {
                out += "./";
                tally.add("locations_prefixed");
            }
            out.append(where).append("\n");
            break;
        }
        case Format::pls: {
            const auto index = std::to_string(number_ + 1);
            const auto artistText = OneLine(row.cell[artist], tally), titleText = OneLine(row.cell[title], tally);
            const auto display = JoinDisplay(artistText, titleText);
            const auto split = SplitDisplay(display);
            if (split.artist != artistText || split.title != titleText) tally.add("ambiguous_artist_titles");
            out.append("File").append(index).append("=").append(where).append("\n");
            if (!display.empty()) out.append("Title").append(index).append("=").append(display).append("\n");
            out.append("Length").append(index).append("=").append(row.seconds.empty() ? "-1" : std::to_string(units(row, 1))).append("\n");
            dropped(row, album);
            break;
        }
        case Format::xspf: {
            out += "    <track>\n";
            // The schema wants a URI. A plain path is written as it is and counted.
            if (std::any_of(where.begin(), where.end(), [](char c) { return static_cast<unsigned char>(c) <= 0x20 || static_cast<unsigned char>(c) >= 0x7F || std::string_view("\"<>\\^`{|}").find(c) != std::string_view::npos; }))
                tally.add("locations_not_uris");
            constexpr std::string_view indent = "      ";
            element(indent, "location", where);
            element(indent, "title", row.cell[title]);
            element(indent, "creator", row.cell[artist]);
            element(indent, "album", row.cell[album]);
            if (!row.seconds.empty()) element(indent, "duration", std::to_string(units(row, 1000)));
            auto number = row.cell[track];
            while (number.starts_with('0')) number.remove_prefix(1);
            if (Digits(number) && number.size() <= 9) element(indent, "trackNum", number);
            else dropped(row, track);
            out += "    </track>\n";
            break;
        }
        case Format::wpl:
            out += "      <media";
            attribute("src", where);
            attribute("albumTitle", row.cell[album]);
            attribute("trackTitle", row.cell[title]);
            attribute("trackArtist", row.cell[artist]);
            if (!row.seconds.empty()) attribute("duration", std::to_string(units(row, 1000)));
            out += "/>\n";
            break;
        case Format::asx:
            out += "  <ENTRY>\n";
            element("    ", "TITLE", row.cell[title]);
            element("    ", "AUTHOR", row.cell[artist]);
            if (!row.cell[album].empty()) {
                out += "    <PARAM NAME=\"Album\"";
                attribute("VALUE", row.cell[album]);
                out += "/>\n";
            }
            if (!row.seconds.empty()) {
                bool ignored = false;
                const auto whole = Units(std::string_view(row.seconds).substr(0, row.seconds.find('.')), 1, ignored);
                const auto two = [](std::uint64_t value) { return (value < 10 ? "0" : "") + std::to_string(value); };
                auto text = two(whole / 3600) + ":" + two(whole / 60 % 60) + ":" + two(whole % 60);
                if (const auto dot = row.seconds.find('.'); dot != row.seconds.npos) text += row.seconds.substr(dot);
                out += "    <DURATION";
                attribute("VALUE", text);
                out += "/>\n";
            }
            out += "    <REF";
            attribute("HREF", where);
            out += "/>\n  </ENTRY>\n";
            break;
        case Format::cue: problem = cue(row); break;
    }
    ++number_;
    return problem;
}
void Writer::end() {
    switch (format_) {
        case Format::pls: out.append("NumberOfEntries=").append(std::to_string(number_)).append("\nVersion=2\n"); break;
        case Format::xspf: out += "  </trackList>\n</playlist>\n"; break;
        case Format::wpl: out += "    </seq>\n  </body>\n</smil>\n"; break;
        case Format::asx: out += "</ASX>\n"; break;
        case Format::m3u:
        case Format::cue: break;
    }
}
} // namespace
} // namespace detail

registry::Decoded Decode(Format format, std::span<const std::byte> source, const DecodeOptions& options, const Limits& limits) noexcept {
    using namespace detail;
    try {
        if (source.size() > limits.maximumSourceBytes) return registry::DecodeFailure("source_limit", "The playlist is larger than this conversion admits.");
        if (source.empty()) return registry::DecodeFailure("empty_source", "The source file is empty.");
        SourceText text;
        const auto rule = format == Format::xspf || format == Format::wpl ? TextRule::markup : format == Format::asx ? TextRule::loose : TextRule::lines;
        const bool lines = rule == TextRule::lines;
        if (auto problem = ReadText(source, rule, lines ? options.encoding : Encoding::automatic, text)) return Refuse(std::move(problem));
        switch (format) {
            case Format::m3u: return DecodeM3u(text, options, limits);
            case Format::pls: return DecodePls(text, options, limits);
            case Format::xspf: return DecodeXspf(text, limits);
            case Format::wpl: return DecodeWpl(text, limits);
            case Format::asx: return DecodeAsx(text, limits);
            case Format::cue: return DecodeCue(text, limits);
        }
        return registry::DecodeFailure("invalid_options", "Unknown playlist format.");
    } catch (...) {
        return {Failure{"allocation_failed", "The playlist needs more memory than is available."}, {}, {}};
    }
}
registry::Encoded Encode(Format format, const Table& table, const EncodeOptions& options, const Limits& limits) noexcept {
    using namespace detail;
    try {
        const auto refuse = [](Problem problem) {
            registry::Encoded result;
            result.failure = std::move(problem);
            return result;
        };
        const std::string_view name = options.playlistTitle;
        if (name.size() > 1024 || !ValidUtf8(name) || HasControl(name) || Trim(name).size() != name.size())
            return registry::EncodeFailure("invalid_options", "playlist_title must be one trimmed line of at most 1024 bytes.");
        Source source;
        if (auto problem = ReadRows(format, table, limits, source)) return refuse(std::move(problem));
        Writer writer(format, options, source);
        if (auto problem = writer.begin()) return refuse(std::move(problem));
        for (const auto& row : source.rows) {
            if (auto problem = writer.row(row)) return refuse(std::move(problem));
            // Checked per row: one row adds a bounded amount.
            if (writer.out.size() > limits.maximumOutputBytes) break;
        }
        writer.end();
        if (writer.out.size() > limits.maximumOutputBytes) return registry::EncodeFailure("output_limit", "The playlist is larger than this conversion admits.");
        if (writer.out.empty()) return registry::EncodeFailure("no_entries", "A plain M3U needs at least one entry.");
        registry::Encoded result;
        const auto* bytes = reinterpret_cast<const std::byte*>(writer.out.data());
        result.bytes.assign(bytes, bytes + writer.out.size());
        result.report = {{"entries_written", std::to_string(source.rows.size())}};
        source.tally.into(result.report);
        return result;
    } catch (...) {
        return {Failure{"allocation_failed", "The playlist needs more memory than is available."}, {}, {}};
    }
}
bool Sniff(Format format, std::span<const std::byte> source) noexcept {
    using namespace detail;
    std::string_view text(reinterpret_cast<const char*>(source.data()), std::min<std::size_t>(source.size(), 4096));
    if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
    text = Trim(text);
    const auto holds = [&](std::string_view lowercase) {
        for (std::size_t i = 0; i + lowercase.size() <= text.size(); ++i)
            if (Begins(text.substr(i), lowercase)) return true;
        return false;
    };
    switch (format) {
        case Format::m3u: return Begins(text, "#extm3u");
        case Format::pls: return Begins(text, "[playlist]");
        case Format::xspf: return text.starts_with('<') && text.find("xspf.org/ns/0") != text.npos && holds("playlist");
        case Format::wpl: return text.starts_with("<?wpl") || (text.starts_with('<') && holds("<smil") && holds("<media ") && !holds("<html"));
        case Format::asx: return Begins(text, "<asx") && text.size() > 4 && std::string_view("> \t\r\n").find(text[4]) != std::string_view::npos;
        case Format::cue: {
            // Only cue commands up to a TRACK line that follows a FILE line.
            std::string_view line;
            bool file = false;
            while (NextLine(text, line)) {
                line = Trim(line);
                if (line.empty()) continue;
                const auto space = line.find_first_of(" \t");
                if (space == line.npos || space > 10) return false;
                std::array<char, 10> lowered{};
                for (std::size_t i = 0; i < space; ++i) lowered[i] = Lower(line[i]);
                const std::string_view command(lowered.data(), space);
                if (!CueCommand(command)) return false;
                if (command == "track") return file;
                file = file || command == "file";
            }
            return false;
        }
    }
    return false;
}
} // namespace arken::fmt::playlist
