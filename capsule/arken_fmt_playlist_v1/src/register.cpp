#include "arken_fmt_playlist_v1/playlist.hpp"
#include <algorithm>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace playlist = arken::fmt::playlist;
using playlist::Format;

playlist::Limits Bounded(const registry::Limits& limits) {
    playlist::Limits bounded;
    bounded.maximumSourceBytes = std::min(bounded.maximumSourceBytes, limits.maximumSourceBytes);
    bounded.maximumOutputBytes = std::min(bounded.maximumOutputBytes, limits.maximumOutputBytes);
    bounded.maximumModelBytes = std::min(bounded.maximumModelBytes, limits.maximumModelBytes);
    bounded.maximumEntries = std::min(bounded.maximumEntries, limits.maximumItems);
    return bounded;
}
struct Entry {
    Format format;
    const char* id;
    const char* name;
    std::vector<std::string> extensions;
    const char* mediaType;
    const char* reads;
    const char* writes;
    std::vector<std::pair<const char*, std::string_view>> samples;
};
void Add(registry::Registry& target, const Entry& entry) {
    const auto format = entry.format;
    registry::FormatInfo info;
    info.id = entry.id; info.name = entry.name; info.family = "playlist";
    info.extensions = entry.extensions; info.mediaType = entry.mediaType;
    info.sniff = [format](registry::Bytes bytes) { return playlist::Sniff(format, bytes); };
    target.addFormat(std::move(info));

    const bool lines = format == Format::m3u || format == Format::pls || format == Format::cue;
    const bool display = format == Format::m3u || format == Format::pls;
    registry::Decoder decoder;
    decoder.format = entry.id; decoder.model = std::string(registry::kind::table); decoder.notes = entry.reads;
    if (lines) decoder.options.push_back({"encoding", "choice:auto|utf-8|windows-1252", "auto", "Source text encoding; auto takes a byte order mark, then UTF-8, then Windows-1252."});
    if (display) decoder.options.push_back({"split_artist", "boolean", "true", "Split 'artist - title' display names at the first ' - '."});
    decoder.run = [format, lines, display](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        playlist::DecodeOptions wanted;
        std::string encoding = "auto";
        if (lines && !options.choice("encoding", {"auto", "utf-8", "windows-1252"}, encoding))
            return registry::DecodeFailure("invalid_options", "encoding must be auto, utf-8 or windows-1252.");
        wanted.encoding = encoding == "utf-8" ? playlist::Encoding::utf8 : encoding == "auto" ? playlist::Encoding::automatic : playlist::Encoding::windows1252;
        if (display && !options.boolean("split_artist", wanted.splitArtist))
            return registry::DecodeFailure("invalid_options", "split_artist must be true or false.");
        return playlist::Decode(format, source, wanted, Bounded(limits));
    };
    target.addDecoder(std::move(decoder));

    registry::Encoder encoder;
    encoder.format = entry.id; encoder.model = std::string(registry::kind::table); encoder.notes = entry.writes;
    encoder.lossy = true; // no playlist format holds every column of the layout, let alone of any table
    if (format != Format::pls) encoder.options.push_back({"playlist_title", "text", "", "Title of the whole playlist or disc."});
    if (format == Format::m3u) encoder.options.push_back({"extended", "boolean", "true", "Write #EXTM3U, #EXTINF, #EXTART and #EXTALB lines; false writes bare locations."});
    encoder.run = [format](const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
        playlist::EncodeOptions wanted;
        if (const auto title = options.text("playlist_title"); title && format != Format::pls) wanted.playlistTitle = std::string(*title);
        if (format == Format::m3u && !options.boolean("extended", wanted.extended))
            return registry::EncodeFailure("invalid_options", "extended must be true or false.");
        return playlist::Encode(format, registry::ModelAs<playlist::Table>(model), wanted, Bounded(limits));
    };
    target.addEncoder(std::move(encoder));

    for (const auto& [name, text] : entry.samples) {
        registry::Sample sample;
        sample.format = entry.id; sample.name = name;
        const auto* bytes = reinterpret_cast<const std::byte*>(text.data());
        sample.bytes.assign(bytes, bytes + text.size());
        target.addSample(std::move(sample));
    }
}
}

void arken_fmt_playlist_register(registry::Registry& target) {
    Add(target, {Format::m3u, "m3u", "M3U playlist", {"m3u", "m3u8"}, "audio/x-mpegurl",
        "Plain and extended M3U/M3U8 as location, title, artist, album, duration_seconds. UTF-8, UTF-16 with a byte order mark, or Windows-1252. "
        "Other directives, attributes and comments are counted, not carried. HLS media and master playlists are rejected as hls_manifest.",
        "UTF-8 extended M3U with whole-second durations, or bare locations. Needs a 'location' column; locations are never resolved.",
        {{"extended", "#EXTM3U\n#PLAYLIST:Road trip\n#EXTINF:215,Ada Byrne - Northern Line\n#EXTALB:Maps\nmusic/northern-line.mp3\n"
                      "#EXTINF:-1 tvg-id=\"radio.one\" group-title=\"News, talk\",Radio One\nhttp://radio.example/live\n"},
            {"plain-windows-1252", "caf\xE9.mp3\r\nC:\\Music\\two.mp3\r\n"}}});
    Add(target, {Format::pls, "pls", "PLS playlist", {"pls"}, "audio/x-scpls",
        "[playlist] with FileN, TitleN, LengthN in any order and case; numbering gaps are tolerated. Same columns and encodings as M3U.",
        "UTF-8 PLS version 2 with whole-second lengths. Album has no place and is counted. Needs a 'location' column.",
        {{"two-entries", "[playlist]\nNumberOfEntries=2\nFile1=http://radio.example/one\nTitle1=Radio One\nLength1=-1\nfile3=tracks/b side.ogg\ntitle3=Ada Byrne - B Side\nlength3=184\nVersion=2\n"}}});
    Add(target, {Format::xspf, "xspf", "XSPF playlist", {"xspf"}, "application/xspf+xml",
        "XSPF 0 and 1: location, title, creator, album and duration of every track; locations are kept as written, never decoded. "
        "Annotations, links, extensions and further fields are counted. A document type declaration is rejected.",
        "XSPF 1 with millisecond durations and trackNum. Needs a 'location' column; a location that is not a URI is written as it is and counted.",
        {{"two-tracks", "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<playlist version=\"1\" xmlns=\"http://xspf.org/ns/0/\">\n  <title>Maps &amp; Lines</title>\n  <trackList>\n"
                        "    <track><location>file:///music/northern%20line.mp3</location><title>Northern Line</title><creator>Ada Byrne</creator><album>Maps</album><duration>215250</duration></track>\n"
                        "    <track><location>http://radio.example/live</location><annotation>Live stream</annotation></track>\n  </trackList>\n</playlist>\n"}}});
    Add(target, {Format::wpl, "wpl", "Windows Media Player playlist", {"wpl"}, "application/vnd.ms-wpl",
        "media elements with src, trackTitle, trackArtist, albumTitle and duration. Auto playlists that hold only search rules are rejected.",
        "One seq of media elements with millisecond durations. Needs a 'location' column.",
        {{"two-media", "<?wpl version=\"1.0\"?>\r\n<smil>\r\n  <head>\r\n    <meta name=\"Generator\" content=\"Example\"/>\r\n    <title>Road trip</title>\r\n  </head>\r\n  <body>\r\n    <seq>\r\n"
                       "      <media src=\"..\\Ada Byrne\\Northern Line.mp3\" albumTitle=\"Maps\" trackTitle=\"Northern Line\" trackArtist=\"Ada Byrne\" duration=\"215250\"/>\r\n"
                       "      <media src=\"R&amp;B\\two.wma\"/>\r\n    </seq>\r\n  </body>\r\n</smil>\r\n"}}});
    Add(target, {Format::asx, "asx", "ASX metafile", {"asx", "wax", "wvx"}, "video/x-ms-asf",
        "ENTRY/REF with TITLE, AUTHOR, DURATION and an Album PARAM; case-insensitive, unquoted attributes and unclosed elements tolerated; also the [Reference] form. "
        "The first REF of an entry is the location, alternates are counted; linked metafiles are listed, never followed.",
        "ASX 3.0 in UTF-8 with one REF per entry. Needs a 'location' column.",
        {{"loose-markup", "<asx version = 3.0>\n<Title>Radio & more</title>\n<ENTRY><REF HREF=http://radio.example/live/>\n<TITLE>Radio One</TITLE><AUTHOR>Example</AUTHOR></ENTRY>\n"
                          "<entry><title>Northern Line</title><author>Ada Byrne</author><duration value=\"00:03:35.25\"/><ref href=\"mms://media.example/north.wma\"/><ref href=\"http://media.example/north.wma\"/></entry>\n</ASX>\n"}}});
    Add(target, {Format::cue, "cue", "Cue sheet", {"cue"}, "application/x-cue",
        "One row per TRACK: file, title, performer (or the disc's), disc title as album, track number and the INDEX 01 time as mm:ss:ff; durations are derived within a file. "
        "Other commands, indexes and remarks are counted.",
        "FILE, TRACK, TITLE, PERFORMER and INDEX 01 for 1 to 99 audio tracks. Without an index_time column every row starts its own FILE at 00:00:00.",
        {{"album", "REM GENRE Pop\r\nPERFORMER \"Ada Byrne\"\r\nTITLE \"Maps\"\r\nFILE \"maps.wav\" WAVE\r\n  TRACK 01 AUDIO\r\n    TITLE \"Northern Line\"\r\n    INDEX 01 00:00:00\r\n"
                   "  TRACK 02 AUDIO\r\n    TITLE \"B Side\"\r\n    PERFORMER \"Guest\"\r\n    ISRC GBAYE0000001\r\n    INDEX 00 03:33:10\r\n    INDEX 01 03:35:19\r\n"}}});
}
