#include "arken_fmt_playlist_v1/playlist.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>

// Without arguments: every check. Tools for tests/oracle.py:
//   --dump <format> <file>...       one JSON line per file: rows and report, or the failure code
//   --recode <from> <to> <file>     the converted bytes on stdout; exit 3 with the code on stderr when refused
namespace {
namespace playlist = arken::fmt::playlist;
namespace registry = arken::file_conversion::v1::registry;
namespace tabular = arken::document::v1::tabular;
using playlist::Format;
using Rows = std::vector<std::vector<std::string>>;
constexpr std::array<std::pair<const char*, Format>, 6> formats{{{"m3u", Format::m3u}, {"pls", Format::pls}, {"xspf", Format::xspf},
    {"wpl", Format::wpl}, {"asx", Format::asx}, {"cue", Format::cue}}};
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
std::span<const std::byte> Bytes(std::string_view text) { return std::as_bytes(std::span(text.data(), text.size())); }
std::string Text(const std::vector<std::byte>& bytes) { return {reinterpret_cast<const char*>(bytes.data()), bytes.size()}; }
Rows Data(const registry::Decoded& decoded) { // without the header row
    Rows out;
    const auto& table = registry::ModelAs<playlist::Table>(decoded.model);
    for (std::size_t r = 1; r < table.rows.size(); ++r) {
        out.emplace_back();
        for (const auto& cell : table.rows[r]) out.back().push_back(cell.value);
    }
    return out;
}
std::string Reported(const registry::Report& report, std::string_view name) {
    for (const auto& [key, value] : report)
        if (key == name) return value;
    return {};
}
std::string Join(const Rows& rows) {
    std::string out;
    for (const auto& row : rows) {
        for (const auto& cell : row) out += "[" + cell + "]";
        out += "\n";
    }
    return out;
}
void Reads(Format format, std::string_view source, const Rows& expected, const std::vector<std::pair<std::string, std::string>>& report = {},
           const playlist::DecodeOptions& options = {}) {
    const auto decoded = playlist::Decode(format, Bytes(source), options);
    Check(bool(decoded), "rejected (" + (decoded.failure ? decoded.failure->code + "): " + decoded.failure->message : "") + "\n" + std::string(source));
    const auto rows = Data(decoded);
    Check(rows == expected, "unexpected rows\n" + Join(rows) + "expected\n" + Join(expected));
    const auto& table = registry::ModelAs<playlist::Table>(decoded.model);
    Check(table.columns == (format == Format::cue ? 8u : 5u), "unexpected width");
    for (const auto& row : table.rows) Check(row.size() == table.columns, "the table is not rectangular");
    Check(table.rows[0][0].value == "location" && table.rows[0][4].value == "duration_seconds", "unexpected header");
    for (const auto& [name, value] : report)
        Check(Reported(decoded.report, name) == value, "report " + name + " is '" + Reported(decoded.report, name) + "', expected '" + value + "'");
}
void Rejects(Format format, std::string_view source, std::string_view code, const playlist::DecodeOptions& options = {}, const playlist::Limits& limits = {}) {
    const auto decoded = playlist::Decode(format, Bytes(source), options, limits);
    Check(!decoded, "accepted instead of " + std::string(code) + ": " + std::string(source.substr(0, 200)));
    Check(decoded.failure->code == code && !decoded.model.value, "failed with " + decoded.failure->code + " instead of " + std::string(code));
}
playlist::Table Make(const Rows& rows) {
    playlist::Table table;
    table.columns = rows.empty() ? 0 : rows.front().size();
    for (const auto& row : rows) {
        table.rows.emplace_back();
        for (const auto& cell : row) table.rows.back().push_back({cell.empty() ? tabular::CellKind::empty : tabular::CellKind::text, cell, {}});
    }
    return table;
}
const std::vector<std::string> header{"location", "title", "artist", "album", "duration_seconds"};
const std::vector<std::string> cueHeader{"location", "title", "artist", "album", "duration_seconds", "track", "index_time", "file"};
std::string Writes(Format format, const Rows& rows, const std::vector<std::pair<std::string, std::string>>& report = {}, const playlist::EncodeOptions& options = {}) {
    const auto table = Make(rows);
    const auto encoded = playlist::Encode(format, table, options);
    Check(bool(encoded), "writer refused: " + (encoded.failure ? encoded.failure->code : ""));
    Check(playlist::Encode(format, table, options).bytes == encoded.bytes, "the writer is not deterministic");
    for (const auto& [name, value] : report)
        Check(Reported(encoded.report, name) == value, "writer report " + name + " is '" + Reported(encoded.report, name) + "', expected '" + value + "'");
    return Text(encoded.bytes);
}
void Refuses(Format format, const Rows& rows, std::string_view code, const playlist::EncodeOptions& options = {}, const playlist::Limits& limits = {}) {
    const auto encoded = playlist::Encode(format, Make(rows), options, limits);
    Check(!encoded && encoded.failure->code == code, "writer gave " + (encoded ? "a result" : encoded.failure->code) + " instead of " + std::string(code));
}

void M3u() {
    constexpr auto F = Format::m3u;
    Reads(F, "a.mp3\r\n\r\n# note\r\nhttp://h/b?x=1#y\r\n", {{"a.mp3", "", "", "", ""}, {"http://h/b?x=1#y", "", "", "", ""}},
        {{"comments_dropped", "1"}, {"extended", "false"}, {"encoding", "utf-8"}, {"entries", "2"}});
    Reads(F, "#EXTM3U url-tvg=\"http://x\"\n#PLAYLIST: Mix \n#EXTINF:215,A - B - C\na.mp3\n#EXTINF:-1,Live\nb\n#EXTINF:12.50,T\nc\n#EXTINF:3:05,T\nd\n#EXTINF:abc,T\ne\n",
        {{"a.mp3", "B - C", "A", "", "215"}, {"b", "Live", "", "", ""}, {"c", "T", "", "", "12.5"}, {"d", "T", "", "", "185"}, {"e", "T", "", "", ""}},
        {{"playlist_title", "Mix"}, {"unknown_durations", "1"}, {"invalid_durations_dropped", "1"}, {"header_attributes_dropped", "1"}});
    // Attributes, commas in quotes, a comma before the attributes, no comma, an unbalanced quote.
    Reads(F, "#EXTM3U\n#EXTINF:-1 tvg-id=\"a\" group-title=\"x, y\",N, M\n1\n#EXTINF:-1, tvg-id=\"a\" b=\"c\",N\n2\n#EXTINF:7 No comma\n3\n"
             "#EXTINF:0 tvg-name=\"a\"b\",N\n4\n#EXTINF: tvg-id=\"a\",N\n5\n#EXTINF:,N\n6\n",
        {{"1", "N, M", "", "", ""}, {"2", "N", "", "", ""}, {"3", "No comma", "", "", "7"}, {"4", "N", "", "", "0"}, {"5", "N", "", "", ""}, {"6", "N", "", "", ""}},
        {{"attributes_dropped", "6"}});
    Reads(F, "#EXTM3U\n#EXTINF:1,X - Y\n#EXTART:\n#EXTALB:L\n#EXTVLCOPT:o\n#EXTGRP:g\n1\n#EXTINF:1,X - Y - Z\n#EXTART:X - Y\n2\n#EXTINF:1,Own - Name\n#EXTART:Other\n3\n",
        {{"1", "X - Y", "", "L", "1"}, {"2", "Z", "X - Y", "", "1"}, {"3", "Own - Name", "Other", "", "1"}}, {{"directives_dropped", "2"}});
    // One album and artist line in the head describe the list; otherwise they belong to the next entry.
    Reads(F, "#EXTM3U\n#EXTALB:Alb\n#EXTART:Art\n#EXTINF:1,G - One\n1\n#EXTINF:2,Two\n2\n", {{"1", "One", "G", "Alb", "1"}, {"2", "Two", "Art", "Alb", "2"}});
    Reads(F, "#EXTALB:Alb\n1\n#EXTALB:Bla\n2\n3\n", {{"1", "", "", "Alb", ""}, {"2", "", "", "Bla", ""}, {"3", "", "", "", ""}});
    Reads(F, "#EXTM3U\n#EXTINF:1,A\n#EXTINF:2,B\nx\n#EXTINF:3,C\n", {{"x", "B", "", "", "2"}}, {{"entry_information_without_location", "2"}});
    Reads(F, "#EXTM3U\n", {}, {{"entries", "0"}});
    Rejects(F, "#EXTM3U\n#EXTINF:12,A - B\n", "truncated");
    Rejects(F, "#EXTM3U\n#EXTALB:L\n", "truncated");
    playlist::DecodeOptions whole;
    whole.splitArtist = false;
    Reads(F, "#EXTINF:1,A - B\nx", {{"x", "A - B", "", "", "1"}}, {}, whole);
    // Text: byte order marks, Windows-1252, old Macintosh line ends, DOS end of file.
    Reads(F, "\xEF\xBB\xBF" "caf\xC3\xA9.mp3\n", {{"caf\xC3\xA9.mp3", "", "", "", ""}}, {{"byte_order_mark", "true"}});
    Reads(F, "caf\xE9 \x80.mp3\ra\r\x1A", {{"caf\xC3\xA9 \xE2\x82\xAC.mp3", "", "", "", ""}, {"a", "", "", "", ""}}, {{"encoding", "windows-1252"}});
    Reads(F, std::string_view("\xFF\xFE" "a\0\xE9\0\x3D\xD8\x00\xDE\n\0", 12), {{"a\xC3\xA9\xF0\x9F\x98\x80", "", "", "", ""}}, {{"encoding", "utf-16le"}});
    Reads(F, std::string_view("\xFE\xFF\0a", 4), {{"a", "", "", "", ""}}, {{"encoding", "utf-16be"}});
    playlist::DecodeOptions as;
    as.encoding = playlist::Encoding::windows1252;
    Reads(F, "\xC3\xA9", {{"\xC3\x83\xC2\xA9", "", "", "", ""}}, {}, as);
    as.encoding = playlist::Encoding::utf8;
    Rejects(F, "\xE9", "invalid_encoding", as);
    Rejects(F, "\x81\x40.mp3", "unsupported_encoding");
    Rejects(F, std::string_view("a\0b", 3), "not_text");
    Rejects(F, std::string_view("\xFF\xFE" "a", 3), "invalid_encoding");
    Rejects(F, std::string_view("\xFF\xFE\x00\xD8", 4), "invalid_encoding");
    Rejects(F, "#EXTM3U\n#EXTENC:UTF-8\n\xE9.mp3\n", "invalid_encoding");
    Rejects(F, "#EXTM3U\n#EXTENC:Shift_JIS\n\xE9.mp3\n", "unsupported_encoding");
    Rejects(F, "# only a comment\n", "not_a_playlist");
    Rejects(F, "", "empty_source");
    Rejects(F, "<html>", "wrong_format");
    Rejects(F, "[playlist]\nFile1=a\n", "wrong_format");
    Rejects(F, "#EXTM3U\n#EXT-X-TARGETDURATION:10\n#EXTINF:9.9,\ns.ts\n#EXT-X-ENDLIST\n", "hls_manifest");
    Rejects(F, "#EXTM3U\n#EXT-X-VERSION:3\n#EXT-X-STREAM-INF:BANDWIDTH=1\nlow.m3u8\n", "hls_manifest");
    Check(playlist::Decode(F, Bytes("#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=1\nlow.m3u8\n")).failure->message.find("HLS (HTTP Live Streaming) master") != std::string::npos, "HLS is not named");
    Reads(F, "#EXTM3U\n#EXT-X-APP app\nx\n", {{"x", "", "", "", ""}}, {{"directives_dropped", "1"}});

    Check(Writes(F, {header, {"a.mp3", "T", "A", "L", "1.5"}, {"b", "", "", "", ""}}, {{"durations_rounded", "1"}, {"entries_written", "2"}})
        == "#EXTM3U\n#EXTINF:2,A - T\n#EXTALB:L\na.mp3\n#EXTINF:-1,\nb\n", "M3U text");
    Check(Writes(F, {header, {"\xC3\xA9", "X - Y", "", "", ""}}, {}, {"Mix", true}) == "#EXTM3U\n#EXTENC:UTF-8\n#PLAYLIST:Mix\n#EXTINF:-1,X - Y\n#EXTART:\n\xC3\xA9\n", "M3U disambiguation");
    Check(Writes(F, {header, {"a", "T", "A", "L", "1"}, {"b", "", "", "", ""}}, {{"title_dropped", "1"}, {"artist_dropped", "1"}, {"album_dropped", "1"}, {"duration_seconds_dropped", "1"}},
        {"", false}) == "a\nb\n", "plain M3U text");
    Check(Writes(F, {header, {"#a", "two\nlines", "", "", ""}}, {{"locations_prefixed", "1"}, {"line_breaks_replaced", "1"}}) == "#EXTM3U\n#EXTINF:-1,two lines\n./#a\n", "M3U escapes");
    Refuses(F, {header, {"a\n#EXTINF:1,injected\nb", "", "", "", ""}}, "unrepresentable_location");
    Refuses(F, {header}, "no_entries", {"", false});
}
void Pls() {
    constexpr auto F = Format::pls;
    Reads(F, "\n[PlayList]\r\nnumberofentries=3\r\nTITLE3=A - T\r\nFile3 = c\r\nfile1=a=b\r\nLength1=-1\r\nLENGTH3=65\r\nTitle7=orphan\r\nVersion=2\r\nX=1\r\n",
        {{"a=b", "", "", "", ""}, {"c", "T", "A", "", "65"}},
        {{"numbering_gaps", "2"}, {"declared_count_mismatch", "1"}, {"keys_without_file_dropped", "1"}, {"unknown_keys_dropped", "1"}, {"version", "2"}, {"unknown_durations", "1"}});
    Reads(F, "[playlist]\nFile1=a\nFile1=b\nFile10=j\nFile2=c\n;c\njunk\n[other]\nFile5=x\n", {{"a", "", "", "", ""}, {"c", "", "", "", ""}, {"j", "", "", "", ""}},
        {{"repeated_keys_dropped", "1"}, {"declared_count_missing", "1"}, {"comments_dropped", "1"}, {"other_sections_dropped", "1"}, {"unknown_lines_dropped", "2"}});
    Reads(F, "[playlist]\nNumberOfEntries=0\n", {});
    Reads(F, "audio/x-scpls pls\n[playlist]\nPlaylistName=Mix\nFile1=a\n", {{"a", "", "", "", ""}}, {{"unknown_lines_dropped", "1"}, {"playlist_title", "Mix"}});
    Rejects(F, "File1=a\n", "wrong_format");
    Rejects(F, "[other]\n", "wrong_format");
    // No entry is a result only when the source says that it is empty.
    Rejects(F, "[playlist]\n", "malformed_playlist");
    Rejects(F, "[playlist]\nNumberOfEntries=4\n", "malformed_playlist");
    Rejects(F, "[playlist]\nNumberOfEntries=0\nTitle1=a\n", "malformed_playlist");
    Check(Writes(F, {header, {"a", "T", "A", "L", "1.4"}, {"b", "X - Y", "", "", ""}}, {{"album_dropped", "1"}, {"ambiguous_artist_titles", "1"}, {"durations_rounded", "1"}})
        == "[playlist]\nFile1=a\nTitle1=A - T\nLength1=1\nFile2=b\nTitle2=X - Y\nLength2=-1\nNumberOfEntries=2\nVersion=2\n", "PLS text");
}
void Xspf() {
    constexpr auto F = Format::xspf;
    const std::string open = "<?xml version='1.0'?><playlist version=\"1\" xmlns=\"http://xspf.org/ns/0/\">";
    Reads(F, open + "<!-- c --><title>P &amp; <![CDATA[<Q>]]></title><creator>Me</creator><annotation>x</annotation><trackList><track><location> file:///a%20b.mp3 </location>"
        "<location>second</location><title>T&#x41;</title><creator>C</creator><album>L</album><duration>1500</duration><annotation>n</annotation><trackNum>4</trackNum><image>i</image>"
        "<extension application=\"a\"><title>not this</title></extension></track><track><title>only</title><duration>x</duration></track><track/></trackList><link rel=\"r\">z</link></playlist>",
        {{"file:///a%20b.mp3", "TA", "C", "L", "1.5"}, {"", "only", "", "", ""}, {"", "", "", "", ""}},
        {{"playlist_title", "P & <Q>"}, {"playlist_creator", "Me"}, {"playlist_fields_dropped", "2"}, {"alternate_locations_dropped", "1"}, {"annotations_dropped", "1"},
            {"track_numbers_dropped", "1"}, {"track_fields_dropped", "1"}, {"extensions_dropped", "1"}, {"entries_without_location", "2"}, {"invalid_durations_dropped", "1"}});
    Reads(F, "<x:playlist xmlns:x='http://xspf.org/ns/0/' version='0' xmlns:y='urn:y'><x:trackList><x:track><y:location>n</y:location><x:location>a</x:location></x:track></x:trackList></x:playlist>",
        {{"a", "", "", "", ""}}, {{"extensions_dropped", "1"}, {"version", "0"}});
    Reads(F, "<playlist><trackList><track><location>a<b>c</b>d</location></track></trackList></playlist>", {{"ad", "", "", "", ""}}, {{"namespace_missing", "1"}, {"version_missing", "1"}, {"nested_elements_dropped", "1"}});
    Reads(F, "<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?><playlist version='1'><trackList><track><title>\xE9</title></track></trackList></playlist>", {{"", "\xC3\xA9", "", "", ""}}, {{"encoding", "iso-8859-1"}});
    Rejects(F, open + "<trackList><track><location>a</location></track></trackList>", "truncated");
    Rejects(F, open + "</playlist>", "malformed_playlist");
    Rejects(F, open + "<trackList/><trackList/></playlist>", "malformed_playlist");
    Rejects(F, "<playlist version='2' xmlns='http://xspf.org/ns/0/'><trackList/></playlist>", "unsupported_variant");
    Rejects(F, "<playlist xmlns='urn:other'><trackList/></playlist>", "wrong_format");
    Rejects(F, "<rss/>", "wrong_format");
    Rejects(F, "plain text", "wrong_format");
    Rejects(F, "<!DOCTYPE playlist [<!ENTITY a \"b\">]><playlist/>", "doctype");
    Rejects(F, open + "<title>&a;</title><trackList/></playlist>", "unknown_entity");
    Rejects(F, open + "<title>&#0;</title><trackList/></playlist>", "unknown_entity");
    for (const char* bad : {"<title>x</titel>", "<title a=b>x</title>", "<title a='1' a='2'/>", "<title>]]></title>", "<!-- a -- b -->", "<title a='<'/>", "< title/>", "<title a/>", "<?xml version='1.0'?>"})
        Rejects(F, open + bad + "<trackList/></playlist>", "malformed_markup");
    Rejects(F, open + "<trackList/></playlist><x/>", "malformed_markup");
    Rejects(F, "<?xml version=\"1.0\" encoding=\"EUC-JP\"?><playlist><trackList/></playlist>", "unsupported_encoding");
    Rejects(F, "<playlist><title>\xE9</title><trackList/></playlist>", "invalid_encoding");
    std::string deep = open;
    for (int i = 0; i < 63; ++i) deep += "<e>";
    std::string shut;
    for (int i = 0; i < 63; ++i) shut += "</e>";
    Reads(F, deep + shut + "<trackList/></playlist>", {});
    Rejects(F, deep + "<e></e>" + shut + "<trackList/></playlist>", "nesting_limit");
    std::string wide = "<title";
    for (int i = 0; i < 64; ++i) wide += " a" + std::to_string(i) + "=''";
    Reads(F, open + wide + "/><trackList/></playlist>", {});
    Rejects(F, open + wide + " b=''/><trackList/></playlist>", "attribute_limit");
    Check(Writes(F, {cueHeader, {"C:\\a b.mp3", "<T>", "A&B", "L\"", "1.0005", "07", "00:01:00", "C:\\a b.mp3"}, {"", "only", "", "", "", "x", "", ""}},
        {{"locations_not_uris", "1"}, {"durations_rounded", "1"}, {"index_time_dropped", "1"}, {"track_dropped", "1"}, {"file_dropped", ""}}, {"P", true})
        == "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<playlist version=\"1\" xmlns=\"http://xspf.org/ns/0/\">\n  <title>P</title>\n  <trackList>\n    <track>\n"
           "      <location>C:\\a b.mp3</location>\n      <title>&lt;T&gt;</title>\n      <creator>A&amp;B</creator>\n      <album>L\"</album>\n      <duration>1001</duration>\n"
           "      <trackNum>7</trackNum>\n    </track>\n    <track>\n      <title>only</title>\n    </track>\n  </trackList>\n</playlist>\n", "XSPF text");
}
void Wpl() {
    constexpr auto F = Format::wpl;
    Reads(F, "<?wpl version=\"1.0\"?>\n<smil><head><meta name=\"Generator\" content=\"x\"/><title>P</title></head><body><seq><media src=\"..\\R&amp;B.mp3\" cid=\"{1}\"/>"
        "<media src=\"a & b\" trackTitle=\"T\" trackArtist=\"A\" albumTitle=\"L\" duration=\"2500\"/></seq></body></smil>",
        {{"..\\R&B.mp3", "", "", "", ""}, {"a & b", "T", "A", "L", "2.5"}},
        {{"playlist_title", "P"}, {"attributes_dropped", "1"}, {"literal_ampersands", "1"}, {"metadata_dropped", "1"}});
    Rejects(F, "<?wpl version=\"1.0\"?><smil><head/><body><seq><smartPlaylist version=\"1\"><querySet/></smartPlaylist></seq></body></smil>", "unsupported_variant");
    Rejects(F, "<html/>", "wrong_format");
    Rejects(F, "<smil><head/></smil>", "malformed_playlist");
    Rejects(F, "<smil><body><seq><media src='a'/></seq></body>", "truncated");
    Check(Writes(F, {header, {"R&B \"x\"", "a\tb", "", "L", "2"}}, {}, {"P", true})
        == "<?wpl version=\"1.0\"?>\n<smil>\n  <head>\n    <meta name=\"ItemCount\" content=\"1\"/>\n    <title>P</title>\n  </head>\n  <body>\n    <seq>\n"
           "      <media src=\"R&amp;B &quot;x&quot;\" albumTitle=\"L\" trackTitle=\"a&#9;b\" duration=\"2000\"/>\n    </seq>\n  </body>\n</smil>\n", "WPL text");
}
void Asx() {
    constexpr auto F = Format::asx;
    Reads(F, "<ASX version=3.0><Title>P</TITLE><Param Name=Encoding Value=utf-8><Entry><REF href = http://h/a/ /><ref HREF='b'/><Title>T &amp; U & V</title><AUTHOR>A</author>"
        "<Duration value=\"1:02:03.5\"/><param name='WM/AlbumTitle' value='L'/><abstract>z</abstract></entry><ENTRY><REF HREF=http://h/b/></ENTRY><EntryRef href=\"more.asx\"/><BASE HREF=\"http://base/\"/>"
        "<entry clientskip=no><ref href=c></asx>",
        {{"http://h/a/", "T & U & V", "A", "L", "3723.5"}, {"http://h/b", "", "", "", ""}, {"more.asx", "", "", "", ""}, {"c", "", "", "", ""}},
        {{"playlist_title", "P"}, {"declared_encoding", "utf-8"}, {"alternate_locations_dropped", "1"}, {"literal_ampersands", "1"}, {"entry_references", "1"}, {"unclosed_entries", "1"},
            {"base", "http://base/"}, {"entry_fields_dropped", "1"}, {"attributes_dropped", "1"}, {"version", "3.0"}});
    Reads(F, "<asx><ref href=\"a\"><title>caf\xE9</title><repeat count=2><entry><title>x<title>y</entry></repeat></asx>", {{"a", "", "", "", ""}, {"", "x", "", "", ""}},
        {{"playlist_title", "caf\xC3\xA9"}, {"references_outside_entries", "1"}, {"repeats_flattened", "1"}, {"repeated_fields_dropped", "1"}, {"encoding", "windows-1252"}});
    Reads(F, "[Reference]\r\nRef1=http://h/a?MSWMExt=.asf\r\nRef2=http://h/b\r\n", {{"http://h/a?MSWMExt=.asf", "", "", "", ""}, {"http://h/b", "", "", "", ""}}, {{"variant", "reference"}});
    Reads(F, "<asx/>", {});
    Reads(F, "<asx><ref href=\"a\"/></asx>\n<asx><ref href=\"b\"/></asx>", {{"a", "", "", "", ""}}, {{"content_after_end_dropped", "1"}});
    Reads(F, "<asx><ref href=\"a\"/></asx>\r\n", {{"a", "", "", "", ""}}, {{"content_after_end_dropped", ""}});
    Rejects(F, "<asx><entry><ref href=\"a\"/></entry>", "truncated");
    Rejects(F, "<asx><entry><ref href=\"a", "truncated");
    Rejects(F, "<html><body>404</body></html>", "wrong_format");
    Rejects(F, "ASF http://h/a", "unsupported_variant");
    Rejects(F, "[Reference]\n", "malformed_playlist");
    Rejects(F, "<!DOCTYPE asx><asx></asx>", "doctype");
    Check(Writes(F, {header, {"mms://h/a?b&c", "T", "A", "L", "3723.5"}, {"b", "", "", "", ""}}, {}, {"P", true})
        == "<ASX VERSION=\"3.0\">\n  <TITLE>P</TITLE>\n  <PARAM NAME=\"Encoding\" VALUE=\"UTF-8\"/>\n  <ENTRY>\n    <TITLE>T</TITLE>\n    <AUTHOR>A</AUTHOR>\n    <PARAM NAME=\"Album\" VALUE=\"L\"/>\n"
           "    <DURATION VALUE=\"01:02:03.5\"/>\n    <REF HREF=\"mms://h/a?b&amp;c\"/>\n  </ENTRY>\n  <ENTRY>\n    <REF HREF=\"b\"/>\n  </ENTRY>\n</ASX>\n", "ASX text");
}
void Cue() {
    constexpr auto F = Format::cue;
    Reads(F, "REM DATE 1999\nCATALOG 0123456789012\nperformer \"P\"\nTITLE \"Disc\"\nFILE \"a b.wav\" WAVE\n  TRACK 01 AUDIO\n    TITLE \"The \"Big\" One\"\n    INDEX 01 00:00:00\n"
        "  TRACK 02 AUDIO\n    PERFORMER Q R\n    FLAGS DCP\n    INDEX 00 00:09:70\n    INDEX 01 00:10:01\nFILE c.mp3 MP3\n  TRACK 03 AUDIO\n    TITLE \"open\n    INDEX 01 75:00:74\nnonsense here\n",
        {{"a b.wav", "The \"Big\" One", "P", "Disc", "10.013", "1", "00:00:00", "a b.wav"}, {"a b.wav", "", "Q R", "Disc", "", "2", "00:10:01", "a b.wav"},
            {"c.mp3", "open", "P", "Disc", "", "3", "75:00:74", "c.mp3"}},
        {{"remarks_dropped", "1"}, {"catalog_dropped", "1"}, {"flags_dropped", "1"}, {"other_indexes_dropped", "1"}, {"durations_derived", "1"}, {"unterminated_quotes", "1"},
            {"unknown_lines_dropped", "1"}, {"file_types_other_than_wave", "1"}});
    // INDEX 01 decides the file; a track without one keeps the file it was opened in.
    Reads(F, "FILE \"1.wav\" WAVE\nTRACK 01 AUDIO\nINDEX 01 00:00:00\nTRACK 02 AUDIO\nINDEX 00 03:00:00\nFILE \"2.wav\" WAVE\nINDEX 01 00:00:00\nTRACK 03 MODE1/2352\nFILE \"3.wav\" WAVE\nTRACK 04 AUDIO\nINDEX 01 0:0:0\n",
        {{"1.wav", "", "", "", "", "1", "00:00:00", "1.wav"}, {"2.wav", "", "", "", "", "2", "00:00:00", "2.wav"}, {"2.wav", "", "", "", "", "3", "", "2.wav"}, {"3.wav", "", "", "", "", "4", "00:00:00", "3.wav"}},
        {{"tracks_without_index_01", "1"}, {"tracks_not_audio", "1"}});
    // Fields between a FILE line and its first track apply from there on.
    Reads(F, "PERFORMER A\nTITLE X\nFILE 1.wav WAVE\nTRACK 01 AUDIO\nINDEX 01 00:00:00\nFILE 2.wav WAVE\nPERFORMER B\nTITLE Y\nTITLE Z\nTRACK 01 AUDIO\nINDEX 01 00:00:00\nFILE 3.wav WAVE\nTRACK 02 AUDIO\nINDEX 01 00:00:00\n",
        {{"1.wav", "", "A", "X", "", "1", "00:00:00", "1.wav"}, {"2.wav", "", "B", "Y", "", "1", "00:00:00", "2.wav"}, {"3.wav", "", "B", "Y", "", "2", "00:00:00", "3.wav"}},
        {{"repeated_fields_dropped", "1"}});
    // Words after the closing quote are counted; a FILE line without a type keeps its whole name.
    Reads(F, "FILE my song.wav\nTRACK 01 AUDIO\nTITLE \"abc\" lost words\nINDEX 01 00:00:00\n", {{"my song.wav", "abc", "", "", "", "1", "00:00:00", "my song.wav"}},
        {{"text_after_quotes_dropped", "1"}, {"file_types_other_than_wave", ""}});
    const std::string track = "FILE a WAVE\nTRACK 01 AUDIO\n";
    for (const char* time : {"00:60:00", "00:00:75", "00:00", "0:0:0:0", "a:00:00", "", "-1:00:00"}) Rejects(F, track + "INDEX 01 " + time + "\n", "malformed_cue");
    Rejects(F, track + "INDEX 01 00:00:00\nINDEX 01 00:00:01\n", "malformed_cue");
    Rejects(F, "TRACK 01 AUDIO\n", "malformed_cue");
    Rejects(F, "FILE \"\" WAVE\n", "malformed_cue");
    Rejects(F, "FILE a WAVE\nTRACK x AUDIO\n", "malformed_cue");
    Rejects(F, "FILE a WAVE\nINDEX 01 00:00:00\n", "malformed_cue");
    Rejects(F, "FILE a WAVE\n", "no_tracks");
    Rejects(F, "hello world\n", "wrong_format");
    Check(Writes(F, {cueHeader, {"a.flac", "T", "P", "D", "10", "3", "00:00:00", "a.flac"}, {"a.flac", "say \"x\"", "P", "D", "", "4", "10", "a.flac"}, {"b.mp3", "", "P", "D", "9", "2", "", ""}},
        {{"quotes_replaced", "1"}, {"tracks_renumbered", "1"}, {"index_times_defaulted", "1"}, {"duration_seconds_dropped", "1"}, {"durations_implied_by_index_time", "1"}})
        == "PERFORMER \"P\"\nTITLE \"D\"\nFILE \"a.flac\" WAVE\n  TRACK 03 AUDIO\n    TITLE \"T\"\n    PERFORMER \"P\"\n    INDEX 01 00:00:00\n  TRACK 04 AUDIO\n    TITLE \"say 'x'\"\n    PERFORMER \"P\"\n"
           "    INDEX 01 00:10:00\nFILE \"b.mp3\" MP3\n  TRACK 05 AUDIO\n    PERFORMER \"P\"\n    INDEX 01 00:00:00\n", "cue text");
    Refuses(F, {header}, "no_tracks");
    Refuses(F, {header, {"a\"b", "", "", "", ""}}, "unrepresentable_location");
    Refuses(F, {cueHeader, {"a", "", "", "", "", "", "soon", ""}}, "invalid_index_time");
    Refuses(F, {cueHeader, {"a", "", "", "", "", "", "60000000", ""}}, "invalid_index_time");
    Check(Data(playlist::Decode(F, Bytes(Writes(F, {cueHeader, {"a", "", "", "", "", "", "59999999", ""}}))))[0][6] == "999999:59:00", "longest index time");
    Rows many{header};
    for (int i = 0; i < 99; ++i) many.push_back({"f" + std::to_string(i), "", "", "", ""});
    Check(Data(playlist::Decode(F, Bytes(Writes(F, many)))).size() == 99, "99 tracks");
    many.push_back({"one more", "", "", "", ""});
    Refuses(F, many, "track_limit");
}
void Writers() {
    for (const auto& [id, format] : formats) {
        const std::string name(id);
        // Any order and case, unknown columns counted, empty rows skipped, rows without location dropped.
        const Rows odd{{" Title ", "Rating", "LOCATION"}, {"T", "5", "a.mp3"}, {"", "", ""}, {"lost", "", ""}};
        const auto text = Writes(format, odd, {{"other_cells_dropped", "1"}, {"empty_rows_skipped", "1"}, {"rows_without_location_dropped", format == Format::xspf ? "" : "1"}});
        const auto decoded = playlist::Decode(format, Bytes(text));
        Check(bool(decoded) && Data(decoded)[0][0] == "a.mp3" && Data(decoded)[0][1] == "T", name + ": reordered columns");
        Refuses(format, {}, "missing_location_column");
        if (format != Format::xspf) Refuses(format, {header, {"", "lost", "", "", ""}}, format == Format::cue ? "no_tracks" : "no_entries");
        Refuses(format, {{"url", "title"}, {"a", "b"}}, "missing_location_column");
        Refuses(format, {header, {"a", "\xFF", "", "", ""}}, "invalid_text");
        Refuses(format, {header, {"a", "", "", "", ""}}, "invalid_options", {"two\nlines", true});
        playlist::Limits limits;
        limits.maximumEntries = 1;
        Check(bool(playlist::Encode(format, Make({header, {"a", "", "", "", ""}}), {}, limits)), name + ": one row at the limit");
        Refuses(format, {header, {"a", "", "", "", ""}, {"b", "", "", "", ""}}, "entry_limit", {}, limits);
        limits = {};
        limits.maximumFieldBytes = 4;
        Check(bool(playlist::Encode(format, Make({header, {"aaaa", "", "", "", ""}}), {}, limits)), name + ": field at the limit");
        Refuses(format, {header, {"aaaaa", "", "", "", ""}}, "field_limit", {}, limits);
        limits = {};
        limits.maximumOutputBytes = text.size();
        Check(bool(playlist::Encode(format, Make(odd), {}, limits)), name + ": output at the limit");
        --limits.maximumOutputBytes;
        Refuses(format, odd, "output_limit", {}, limits);

        // Hostile but legal text survives every format, except for what the format's profile gives up.
        const Rows full{header, {"http://h/a?b=1&c=<d>'", "T & <t> ]]> ' ; = , #", "A & Co", "L <1>", "61"}, {"b \xC3\xA9 \xF0\x9F\x98\x80.mp3", "Solo", "", "", ""}, {"[c]", "x - y", "z - w", "L", "0"}};
        const auto back = playlist::Decode(format, Bytes(Writes(format, full)));
        Check(bool(back), name + ": own output rejected");
        const auto rows = Data(back);
        Check(rows.size() == 3, name + ": lost rows");
        for (std::size_t r = 0; r < rows.size(); ++r)
            for (std::size_t c = 0; c < 5; ++c) {
                if (format == Format::pls && (c == 3 || r == 2)) continue;
                if (format == Format::cue && c >= 3) continue;
                Check(rows[r][c] == full[r + 1][c], name + ": round trip changed '" + full[r + 1][c] + "' to '" + rows[r][c] + "'");
            }
    }
}
registry::Registry Formats() {
    registry::Registry out;
    arken_fmt_playlist_register(out);
    return out;
}
void Registry() {
    const auto r = Formats();
    Check(r.formats().size() == 6 && r.decoders().size() == 6 && r.encoders().size() == 6, "registrations");
    Check(r.formatForFileName("List.M3U8") == r.format("m3u") && r.formatForFileName("a.wax") == r.format("asx"), "extensions");
    for (const auto& sample : r.samples()) {
        std::string sniffed;
        for (const auto& info : r.formats())
            if (info.sniff(sample.bytes)) sniffed += info.id + " ";
        // A bare list of locations has no signature.
        Check(sniffed == (sample.name == "plain-windows-1252" ? "" : sample.format + " "), sample.name + " sniffed as " + sniffed);
        const auto source = Data(r.decoders()[static_cast<std::size_t>(r.format(sample.format) - r.formats().data())].run(sample.bytes, {}, {}));
        for (const auto& target : r.formats()) {
            const auto one = r.convert(sample.format, target.id, sample.bytes);
            Check(bool(one), sample.format + " to " + target.id + ": " + (one.failure ? one.failure->message : ""));
            Check(one.bytes == r.convert(sample.format, target.id, sample.bytes).bytes && one.mediaType == target.mediaType, "unstable conversion");
            const auto again = r.convert(target.id, "xspf", one.bytes);
            Check(bool(again), target.id + ": converted sample rejected");
            const auto rows = Data(playlist::Decode(Format::xspf, again.bytes));
            Check(rows.size() == source.size(), target.id + ": converted sample lost rows");
            for (std::size_t i = 0; i < rows.size(); ++i) Check(rows[i][0] == source[i][0] && rows[i][1] == source[i][1], target.id + ": converted sample changed a row");
        }
    }
    const auto& sample = r.samples().front();
    const auto with = [&](const char* name, const char* value, const char* to) {
        registry::Options options;
        options.set(name, value);
        return r.convert("m3u", to, sample.bytes, options);
    };
    Check(with("quality", "5", "pls").failure->code == "invalid_options" && with("extended", "maybe", "m3u").failure->code == "invalid_options"
        && with("encoding", "koi8-r", "pls").failure->code == "invalid_options" && with("split_artist", "1", "pls").failure->code == "invalid_options"
        && with("playlist_title", "x", "pls").failure->code == "invalid_options", "bad options accepted");
    Check(Text(with("extended", "false", "m3u").bytes) == "music/northern-line.mp3\nhttp://radio.example/live\n", "extended=false");
    Check(Text(with("playlist_title", "My mix", "asx").bytes).find("<TITLE>My mix</TITLE>") != std::string::npos, "playlist_title");
    Check(Text(with("split_artist", "false", "xspf").bytes).find("<title>Ada Byrne - Northern Line</title>") != std::string::npos, "split_artist=false");
    registry::Limits limits;
    limits.maximumItems = 1;
    Check(r.convert("m3u", "pls", sample.bytes, {}, limits).failure->code == "entry_limit", "registry item limit ignored");
}
void Boundaries() {
    const auto r = Formats();
    for (const auto& sample : r.samples()) {
        const auto format = std::find_if(formats.begin(), formats.end(), [&](const auto& item) { return sample.format == item.first; })->second;
        const auto text = Text(sample.bytes);
        const auto count = Data(playlist::Decode(format, sample.bytes)).size();
        playlist::Limits limits;
        limits.maximumSourceBytes = text.size();
        limits.maximumEntries = count;
        Check(bool(playlist::Decode(format, sample.bytes, {}, limits)), "sample at the limits");
        --limits.maximumSourceBytes;
        Rejects(format, text, "source_limit", {}, limits);
        limits = {};
        limits.maximumEntries = count - 1;
        Rejects(format, text, "entry_limit", {}, limits);
        limits = {};
        limits.maximumModelBytes = 256;
        Rejects(format, text, "model_limit", {}, limits);
        limits = {};
        limits.maximumFieldBytes = 3;
        Rejects(format, text, "field_limit", {}, limits);
        // Every prefix: a typed failure, or for the line formats a shorter valid list.
        const bool markup = format == Format::xspf || format == Format::wpl || format == Format::asx;
        const auto end = text.find_last_not_of("\r\n") + 1;
        for (std::size_t cut = 0; cut < text.size(); ++cut) {
            // A heap copy, so that a read past the end is visible to AddressSanitizer.
            const std::vector<std::byte> part(sample.bytes.begin(), sample.bytes.begin() + static_cast<std::ptrdiff_t>(cut));
            const auto decoded = playlist::Decode(format, part);
            Check(bool(decoded) == bool(decoded.model.value) && (decoded || !decoded.failure->code.empty()), "untyped result");
            if (markup && cut < end) Check(!decoded, sample.format + ": truncated markup accepted at " + std::to_string(cut));
            if (decoded) Check(Data(decoded).size() <= count, "a prefix holds more entries than the whole");
        }
    }
    // Copies of a list-wide album line count against the memory budget.
    std::string wide = "#EXTM3U\n#EXTALB:" + std::string(1000, 'x') + "\n";
    for (int i = 0; i < 1000; ++i) wide += "a\n";
    playlist::Limits limits;
    limits.maximumModelBytes = 1'200'000; // below what 1000 copies need with either standard library's string size
    Rejects(Format::m3u, wide, "model_limit", {}, limits);
    // About 15 GiB of copies: refused before any is made.
    wide = "#EXTM3U\n#EXTALB:" + std::string(64 * 1024, 'x') + "\n";
    for (int i = 0; i < 240'000; ++i) wide += "a\n";
    Rejects(Format::m3u, wide, "model_limit");
}
void Mutations() {
    const auto r = Formats();
    std::uint64_t state = 0x9E3779B97F4A7C15ull, accepted = 0, rejected = 0;
    const auto random = [&](std::size_t below) {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return static_cast<std::size_t>(state % below);
    };
    constexpr std::string_view tokens[] = {"<", ">", "&", "\"", "'", "/>", "</", "<!--", "]]>", "&#x", "#EXTINF:", ",", "\n", "\r", " - ", "=", "File", "TRACK ", "INDEX 01 ", ":", "<entry>", "<ref href=", "\xFF", "\xC3", "[", "99999999999"};
    for (const auto& sample : r.samples()) {
        const auto format = std::find_if(formats.begin(), formats.end(), [&](const auto& item) { return sample.format == item.first; })->second;
        for (int round = 0; round < 6000; ++round) {
            auto text = Text(sample.bytes);
            for (std::size_t edits = 1 + random(4); edits > 0 && !text.empty(); --edits) {
                const auto at = random(text.size());
                switch (random(5)) {
                    case 0: text[at] = static_cast<char>(random(256)); break;
                    case 1: text.erase(at, 1 + random(12)); break;
                    case 2: text.insert(at, tokens[random(std::size(tokens))]); break;
                    case 3: text.insert(at, text.substr(random(text.size()), random(60))); break;
                    default: text[at] = static_cast<char>(text[at] ^ (1 << random(8))); break;
                }
            }
            const std::vector<std::byte> bytes(std::as_bytes(std::span(text)).begin(), std::as_bytes(std::span(text)).end());
            (void)playlist::Sniff(format, bytes);
            const auto decoded = playlist::Decode(format, bytes);
            Check(bool(decoded) == bool(decoded.model.value), "untyped result");
            if (!decoded) {
                ++rejected;
                continue;
            }
            ++accepted;
            // Whatever was read can be written to every format, and the readers accept it.
            const auto& table = registry::ModelAs<playlist::Table>(decoded.model);
            for (const auto& [name, target] : formats) {
                const auto encoded = playlist::Encode(target, table);
                if (!encoded) {
                    const auto& code = encoded.failure->code;
                    Check(code == "unrepresentable_location" || code == "no_entries" || (target == Format::cue && code == "no_tracks"), std::string(name) + " writer refused a read table: " + code);
                    continue;
                }
                const auto back = playlist::Decode(target, encoded.bytes);
                Check(bool(back), std::string(name) + " writer output rejected: " + (back.failure ? back.failure->message : "") + "\n" + Text(encoded.bytes));
                auto before = Data(decoded);
                const auto after = Data(back);
                // Rows without any content are skipped (and counted) by every writer.
                std::erase_if(before, [](const auto& row) { return std::all_of(row.begin(), row.end(), [](const auto& cell) { return cell.empty(); }); });
                if (target != Format::xspf) continue;
                Check(before.size() == after.size(), "XSPF lost rows");
                for (std::size_t i = 0; i < before.size(); ++i)
                    for (std::size_t c = 0; c < 4; ++c) Check(before[i][c] == after[i][c], "XSPF changed a field from '" + before[i][c] + "' to '" + after[i][c] + "'");
            }
        }
    }
    Check(accepted > 1000 && rejected > 1000, "the mutation sweep is one-sided");
}

// ---- Tools for the reference parsers ----
std::string Quote(std::string_view text) {
    std::string out = "\"";
    for (const char c : text) {
        char escaped[8];
        if (static_cast<unsigned char>(c) < 0x20) {
            std::snprintf(escaped, sizeof escaped, "\\u%04x", static_cast<unsigned>(static_cast<unsigned char>(c)));
            out += escaped;
        } else {
            if (c == '"' || c == '\\') out += '\\';
            out += c;
        }
    }
    return out + "\"";
}
std::vector<std::byte> Load(const char* path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open a file");
    const std::string text{std::istreambuf_iterator<char>(in), {}};
    const auto bytes = Bytes(text);
    return {bytes.begin(), bytes.end()};
}
Format Named(std::string_view id) {
    for (const auto& [name, format] : formats)
        if (id == name) return format;
    throw std::runtime_error("unknown format");
}
int Dump(int count, char** arguments) {
    const auto format = Named(arguments[0]);
    for (int i = 1; i < count; ++i) {
        const auto bytes = Load(arguments[i]);
        const auto decoded = playlist::Decode(format, bytes);
        std::string out = "{\"sniff\":" + std::string(playlist::Sniff(format, bytes) ? "true" : "false");
        if (!decoded) {
            out += ",\"failure\":" + Quote(decoded.failure->code);
        } else {
            out += ",\"rows\":[";
            const char* outer = "";
            for (const auto& row : Data(decoded)) {
                out += std::string(outer) + "[";
                outer = ",";
                const char* inner = "";
                for (const auto& cell : row) {
                    out += inner + Quote(cell);
                    inner = ",";
                }
                out += "]";
            }
            out += "],\"report\":{";
            const char* separator = "";
            for (const auto& [name, value] : decoded.report) {
                out += separator + Quote(name) + ":" + Quote(value);
                separator = ",";
            }
            out += "}";
        }
        std::cout << out << "}\n";
    }
    return 0;
}
int Recode(char** arguments) {
    const auto r = Formats();
    const auto result = r.convert(arguments[0], arguments[1], Load(arguments[2]));
    if (!result) {
        std::cerr << result.failure->code << '\n';
        return 3;
    }
    std::cout << Text(result.bytes);
    return 0;
}
}
int main(int argc, char** argv) {
    try {
        if (argc > 1 && !std::strcmp(argv[1], "--version")) {
            std::printf("%s\n", std::string(playlist::revision).c_str());
            return 0;
        }
        if (argc > 2 && !std::strcmp(argv[1], "--dump")) return Dump(argc - 2, argv + 2);
        if (argc == 5 && !std::strcmp(argv[1], "--recode")) return Recode(argv + 2);
        M3u();
        Pls();
        Xspf();
        Wpl();
        Asx();
        Cue();
        Writers();
        Registry();
        Boundaries();
        Mutations();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("Playlist format checks passed: %u\n", checks);
    return 0;
}
