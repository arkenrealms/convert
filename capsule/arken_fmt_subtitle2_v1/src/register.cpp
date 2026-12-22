#include "arken_fmt_subtitle2_v1/subtitle2.hpp"
#include <algorithm>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace codec = arken::fmt::subtitle2;
constexpr std::int64_t maximumShift = 86'400'000;

codec::Limits Bounded(const registry::Limits& limits) {
    codec::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumModelBytes = limits.maximumModelBytes;
    bounded.maximumCues = limits.maximumItems;
    return bounded;
}
std::string Message(codec::Error error, const char* unit, std::uint64_t where) {
    std::string text(codec::ErrorMessage(error));
    if (where) {
        text.pop_back();
        text += " (" + std::string(unit) + " " + std::to_string(where) + ").";
    }
    return text;
}
using Decode = codec::DecodeResult (*)(codec::Bytes, const codec::DecodeOptions&, const codec::Limits&) noexcept;
using Encode = codec::EncodeResult (*)(const codec::Track&, const codec::EncodeOptions&, const codec::Limits&) noexcept;
using Sniff = bool (*)(codec::Bytes) noexcept;

void AddDecoder(registry::Registry& target, std::string format, Decode decode, std::vector<registry::OptionSpec> options, std::string notes) {
    registry::Decoder decoder;
    decoder.format = std::move(format);
    decoder.model = std::string(registry::kind::subtitle);
    decoder.options = std::move(options);
    decoder.options.push_back({"shift_ms", "integer:-86400000..86400000", "0",
        "Milliseconds added to every cue time; cues that end at or before zero are dropped and counted."});
    decoder.notes = std::move(notes);
    decoder.run = [decode](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        codec::DecodeOptions settings;
        std::int64_t channel = 1;
        std::string encoding = "auto", times = "relative";
        if (!options.integer("shift_ms", -maximumShift, maximumShift, settings.shiftMilliseconds) || !options.integer("channel", 1, 2, channel)
            || !options.boolean("allow_truncated", settings.allowTruncated)
            || !options.choice("encoding", {"auto", "utf-8", "windows-1252"}, encoding) || !options.choice("times", {"relative", "absolute"}, times))
            return registry::DecodeFailure("invalid_options", "A caption option has an invalid value.");
        settings.channel = static_cast<std::uint32_t>(channel);
        settings.encoding = encoding == "auto" ? codec::TextEncoding::automatic : encoding == "utf-8" ? codec::TextEncoding::utf8 : codec::TextEncoding::windows1252;
        settings.relativeToProgrammeStart = times == "relative";
        if (const auto language = options.text("language")) settings.language = std::string(*language);
        auto decoded = decode(source, settings, Bounded(limits));
        if (!decoded) return registry::DecodeFailure(std::string(codec::ErrorCode(decoded.error)), Message(decoded.error, "line", decoded.line));
        registry::Decoded result;
        result.report = std::move(decoded.report);
        result.model = registry::MakeModel(registry::kind::subtitle, std::move(decoded.track));
        return result;
    };
    target.addDecoder(std::move(decoder));
}
void AddEncoder(registry::Registry& target, std::string format, Encode encode, std::vector<registry::OptionSpec> options, std::string notes, bool lossy) {
    registry::Encoder encoder;
    encoder.format = std::move(format);
    encoder.model = std::string(registry::kind::subtitle);
    encoder.options = std::move(options);
    encoder.notes = std::move(notes);
    encoder.lossy = lossy;
    encoder.run = [encode](const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
        codec::EncodeOptions settings;
        if (!options.boolean("lossy", settings.lossy) || !options.boolean("drop_frame", settings.dropFrame))
            return registry::EncodeFailure("invalid_options", "A caption option has an invalid value.");
        auto encoded = encode(registry::ModelAs<codec::Track>(model), settings, Bounded(limits));
        if (!encoded) return registry::EncodeFailure(std::string(codec::ErrorCode(encoded.error)), Message(encoded.error, "cue", encoded.cue));
        registry::Encoded result;
        result.bytes = std::move(encoded.bytes);
        result.report = std::move(encoded.report);
        if (std::any_of(result.report.begin(), result.report.end(), [](const auto& entry) {
                return entry.first == "speakers_dropped" || entry.first == "overlapping_cues_merged" || entry.first == "language_dropped"
                    || entry.first == "blank_cues_dropped" || entry.first == "control_characters_dropped"; }))
            result.report.push_back({"lossy_output", "true"});
        return result;
    };
    target.addEncoder(std::move(encoder));
}
void AddFormat(registry::Registry& target, std::string id, std::string name, std::vector<std::string> extensions, std::string mediaType, Sniff sniff) {
    registry::FormatInfo info;
    info.id = std::move(id);
    info.name = std::move(name);
    info.family = "subtitle";
    info.extensions = std::move(extensions);
    info.mediaType = std::move(mediaType);
    info.sniff = [sniff](registry::Bytes bytes) { return sniff(bytes); };
    target.addFormat(std::move(info));
}
void AddSample(registry::Registry& target, std::string format, std::string name, std::string_view text) {
    const auto* first = reinterpret_cast<const std::byte*>(text.data());
    target.addSample({std::move(format), std::move(name), {first, first + text.size()}});
}
// One programme, 25 frames per second, ISO 6937 text: "Voila <accents>" from 1 s to 3 s.
std::string EbuSample() {
    std::string gsi(1024, ' ');
    const auto put = [&](std::size_t at, std::string_view text) { gsi.replace(at, text.size(), text); };
    put(0, "850STL25.0110009Sample");
    put(224, "260101260101010000100001001402310000000000000000");
    put(272, "11");
    std::string tti(128, '\x8f');
    const unsigned char head[16] = {0, 0, 0, 0xff, 0, 0, 0, 1, 0, 0, 0, 3, 0, 20, 2, 0};
    for (std::size_t i = 0; i < sizeof head; ++i) tti[i] = static_cast<char>(head[i]);
    tti.replace(16, 17, "Caf\xc2" "e \x80now\x81\x8aopen!");
    return gsi + tti;
}
}

void arken_fmt_subtitle2_register(registry::Registry& target) {
    const registry::OptionSpec encoding{"encoding", "choice:auto|utf-8|windows-1252", "auto",
        "Text encoding. auto reads UTF-8 and UTF-16; other bytes are rejected unless windows-1252 is chosen."};

    AddFormat(target, "scc", "Scenarist closed captions", {"scc"}, "text/x-scc", &codec::SniffScc);
    AddDecoder(target, "scc", &codec::DecodeScc,
        {{"channel", "integer:1..2", "1", "Caption channel of the field to read (CC1 or CC2)."}},
        "CEA-608 pop-on, roll-up and paint-on captions of one channel with the standard, special and extended characters, italics and underline. "
        "Drop-frame and non-drop time codes at 29.97 frames per second. Positions, colours, text mode and other channels are dropped and counted; "
        "each roll-up row becomes one cue.");
    AddEncoder(target, "scc", &codec::EncodeScc,
        {{"lossy", "boolean", "false", "Replace characters outside the CEA-608 sets instead of failing."},
         {"drop_frame", "boolean", "true", "Write drop-frame time codes; false writes non-drop time codes."}},
        "Pop-on captions on channel 1 with odd parity, wrapped at 32 columns, centred on the bottom rows. Times are rounded to frames and a caption "
        "waits when the line 21 data rate cannot load it in time (reported). Bold, speakers and language are not carried.", true);
    AddSample(target, "scc", "pop-on", "Scenarist_SCC V1.0\n\n00:00:01;00\t94ae 94ae 9420 9420 9470 9470 c845 4c4c 4f80 942f 942f\n\n00:00:03;00\t942c 942c\n");
    AddSample(target, "scc", "roll-up", "Scenarist_SCC V1.0\n\n00:00:01:00\t9425 9425 94ad 94ad 9470 9470 c845 4c4c 4f80\n\n"
        "00:00:03:00\t94ad 94ad 9470 9470 91ae 91ae 57cf 524c c480\n\n00:00:05:00\t942c 942c\n");

    AddFormat(target, "sami", "SAMI captions", {"smi", "sami"}, "application/x-sami", &codec::SniffSami);
    AddDecoder(target, "sami", &codec::DecodeSami,
        {{"language", "text", "", "Class name or language tag to read; the first class with text when empty."}, encoding,
         {"allow_truncated", "boolean", "false", "Accept a file that ends without a closing BODY or SAMI tag."}},
        "SYNC Start blocks with one class per language, blank clears, source paragraphs as speakers; tags and inline CSS reduced to bold, italic and "
        "underline. UTF-8, UTF-16 and, by option, Windows-1252; other legacy encodings (for example CP949) are rejected.");
    AddEncoder(target, "sami", &codec::EncodeSami, {},
        "One class named after the language, UTF-8. Overlapping cues are merged because a SYNC block replaces the previous caption.", false);
    AddSample(target, "sami", "english", "<SAMI><HEAD><STYLE TYPE=\"text/css\"><!--\n.ENUSCC { Name: English; lang: en-US; SAMIType: CC; }\n--></STYLE></HEAD><BODY>\n"
        "<SYNC Start=1000><P Class=ENUSCC>Hello,<br><i>world</i> &amp; all.\n<SYNC Start=2500><P Class=ENUSCC>&nbsp;\n</BODY></SAMI>\n");

    AddFormat(target, "ytjson", "YouTube json3 captions", {"json3"}, "application/json", &codec::SniffYouTubeJson);
    AddDecoder(target, "ytjson", &codec::DecodeYouTubeJson, {},
        "json3 (wireMagic pb3) events with segments; pens give bold, italic and underline. Window definitions, blank append events and word times are dropped and counted.");
    AddEncoder(target, "ytjson", &codec::EncodeYouTubeJson, {}, "One event per cue with pens for bold, italic and underline. Speakers and language are not carried.", false);
    AddSample(target, "ytjson", "events", "{\"wireMagic\":\"pb3\",\"pens\":[{},{\"iAttr\":1}],\"events\":[{\"tStartMs\":1000,\"dDurationMs\":1500,"
        "\"segs\":[{\"utf8\":\"Hello \"},{\"utf8\":\"world\",\"pPenId\":1}]},{\"tStartMs\":3000,\"dDurationMs\":1000,\"segs\":[{\"utf8\":\"Bye\\n\\u266a\"}]}]}\n");

    AddFormat(target, "ytxml", "YouTube timedtext XML captions", {"srv3", "srv2", "srv1"}, "text/xml", &codec::SniffYouTubeXml);
    AddDecoder(target, "ytxml", &codec::DecodeYouTubeXml, {},
        "srv1 (transcript/text with seconds), srv2 (timedtext/text) and srv3 (timedtext format 3 with pens and word spans). Document type declarations are rejected.");
    AddSample(target, "ytxml", "srv3", "<?xml version=\"1.0\" encoding=\"utf-8\" ?><timedtext format=\"3\"><head><pen id=\"1\" i=\"1\"/></head><body>"
        "<p t=\"1000\" d=\"1500\">Hello <s p=\"1\">world</s></p><p t=\"3000\" d=\"1000\">Q&amp;A</p></body></timedtext>\n");
    AddSample(target, "ytxml", "srv1", "<?xml version=\"1.0\" encoding=\"utf-8\" ?><transcript><text start=\"1\" dur=\"1.5\">It&amp;#39;s &lt;i&gt;fine&lt;/i&gt;</text></transcript>\n");

    AddFormat(target, "subviewer", "SubViewer 2.0 subtitles", {"subviewer.sub", "subviewer"}, "text/x-subviewer", &codec::SniffSubViewer);
    AddDecoder(target, "subviewer", &codec::DecodeSubViewer, {encoding},
        "Lines HH:MM:SS.cc,HH:MM:SS.cc followed by text with [br] breaks and {\\b1}, {\\i1}, {\\u1} codes. Header fields are dropped and counted. "
        "Millisecond times (YouTube SBV) are rejected.");
    AddEncoder(target, "subviewer", &codec::EncodeSubViewer, {}, "SubViewer 2.0 with a default header; times are rounded to centiseconds. Speakers and language are not carried.", true);
    AddSample(target, "subviewer", "plain", "[INFORMATION]\n[TITLE]Sample\n[END INFORMATION]\n[SUBTITLE]\n[COLF]&HFFFFFF,[STYLE]bd,[SIZE]18,[FONT]Arial\n"
        "00:00:01.00,00:00:02.50\nHello,[br]world.\n\n00:00:03.00,00:00:04.00\nBye.\n");

    // Last: 3D model capsules own the plain .stl extension.
    AddFormat(target, "ebustl", "EBU STL subtitles", {"ebu.stl"}, "application/x-ebu-stl", &codec::SniffEbuStl);
    AddDecoder(target, "ebustl", &codec::DecodeEbuStl,
        {{"times", "choice:relative|absolute", "relative", "relative subtracts the programme start time code of the header; absolute keeps the time codes."}},
        "EBU Tech 3264 at 24, 25, 30 or 50 frames per second with ISO 6937, Cyrillic, Arabic, Greek or Hebrew text, extension blocks and cumulative sets. "
        "Italic and underline are kept; teletext colours, boxing and positions are dropped. Name a file *.ebu.stl or select the format explicitly.");
    AddSample(target, "ebustl", "latin", EbuSample());
}
