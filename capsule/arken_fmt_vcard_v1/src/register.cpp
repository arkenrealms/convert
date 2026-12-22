#include "arken_fmt_vcard_v1/vcard.hpp"

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace vcard = arken::fmt::vcard;

const std::vector<registry::OptionSpec> readOptions = {
    {"repeats", "choice:numbered|arrays", "numbered", "Repeated properties as numbered columns (phone, phone_2) or as arrays (not flat)."},
    {"extensions", "choice:drop|keep", "drop", "Keep unmapped X- text properties as columns named after the property instead of dropping and counting them."},
    {"lenient", "boolean", "false", "Skip and count malformed lines, and keep malformed dates as text, instead of failing."},
    {"source_charset", "choice:auto|utf-8|iso-8859-1|windows-1252", "auto", "Character set of values that do not declare one."}};

bool ParseRead(const registry::Options& options, vcard::ReadOptions& out) {
    std::string repeats = "numbered", extensions = "drop", charset = "auto";
    if (!options.choice("repeats", {"numbered", "arrays"}, repeats) || !options.choice("extensions", {"drop", "keep"}, extensions)
        || !options.boolean("lenient", out.lenient) || !options.choice("source_charset", {"auto", "utf-8", "iso-8859-1", "windows-1252"}, charset))
        return false;
    out.arrays = repeats == "arrays";
    out.keepOther = extensions == "keep";
    out.charset = charset == "utf-8" ? vcard::Charset::utf8 : charset == "iso-8859-1" ? vcard::Charset::latin1
                : charset == "windows-1252" ? vcard::Charset::windows1252 : vcard::Charset::automatic;
    return true;
}
template <class Read> registry::Decoder MakeDecoder(std::string format, std::string notes, Read read) {
    registry::Decoder decoder;
    decoder.format = std::move(format);
    decoder.model = std::string(registry::kind::data);
    decoder.options = readOptions;
    decoder.notes = std::move(notes);
    decoder.run = [read](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        vcard::ReadOptions parsed;
        if (!ParseRead(options, parsed)) return registry::DecodeFailure("invalid_options", "A contact or calendar reading option has an invalid value.");
        auto read_ = read(source, parsed, limits);
        if (!read_) return registry::DecodeFailure(read_.failure->code, read_.failure->message);
        registry::Decoded result;
        result.report = std::move(read_.report);
        result.model = registry::MakeModel(registry::kind::data, std::move(read_.rows));
        return result;
    };
    return decoder;
}
registry::Encoded Finish(vcard::WriteResult written) {
    if (!written) return registry::EncodeFailure(written.failure->code, written.failure->message);
    registry::Encoded result;
    const auto* data = reinterpret_cast<const std::byte*>(written.text.data());
    result.bytes.assign(data, data + written.text.size());
    result.report = std::move(written.report);
    return result;
}
std::function<bool(registry::Bytes)> StartsWith(std::string_view keyword) {
    return [keyword](registry::Bytes bytes) {
        std::size_t matched = 0;
        for (std::size_t i = 0; i < bytes.size() && i < 256; ++i) {
            const auto c = std::to_integer<unsigned char>(bytes[i]);
            if (c == 0 || (i < 3 && (c == 0xEF || c == 0xBB || c == 0xBF || c == 0xFF || c == 0xFE))) continue; // UTF-16 and byte order marks
            if (matched == 0 && (c == ' ' || c == '\t' || c == '\r' || c == '\n')) continue;
            const auto upper = c >= 'a' && c <= 'z' ? c - 32 : c;
            if (upper != static_cast<unsigned char>(keyword[matched])) return false;
            if (++matched == keyword.size()) return true;
        }
        return false;
    };
}
void AddSample(registry::Registry& target, std::string format, std::string name, std::string_view text) {
    registry::Sample sample;
    sample.format = std::move(format);
    sample.name = std::move(name);
    const auto* data = reinterpret_cast<const std::byte*>(text.data());
    sample.bytes.assign(data, data + text.size());
    target.addSample(std::move(sample));
}
}

void arken_fmt_vcard_register(registry::Registry& target) {
    registry::FormatInfo contacts;
    contacts.id = "vcard"; contacts.name = "vCard contacts"; contacts.family = "contacts";
    contacts.extensions = {"vcf", "vcard"}; contacts.mediaType = "text/vcard";
    contacts.sniff = StartsWith("BEGIN:VCARD");
    target.addFormat(std::move(contacts));
    registry::FormatInfo calendar;
    calendar.id = "ical"; calendar.name = "iCalendar"; calendar.family = "calendar";
    calendar.extensions = {"ics", "ical"}; calendar.mediaType = "text/calendar";
    calendar.sniff = StartsWith("BEGIN:VCALENDAR");
    target.addFormat(std::move(calendar));

    target.addDecoder(MakeDecoder("vcard", "vCard 2.1, 3.0 and 4.0 as an array of flat objects, one per contact. Embedded pictures, sounds and keys are dropped and counted; so are properties without a column.", vcard::ReadContacts));
    target.addDecoder(MakeDecoder("ical", "iCalendar 2.0 events, to-dos and journal entries as an array of flat objects. Recurrence rules stay text, time zone definitions are not evaluated, alarms are dropped and counted. vCalendar 1.0 is rejected.", vcard::ReadCalendar));

    registry::Encoder cards;
    cards.format = "vcard"; cards.model = std::string(registry::kind::data); cards.lossy = true;
    cards.options = {{"vcard_version", "choice:4.0|3.0", "4.0", "vCard version to write."}};
    cards.notes = "vCard 4.0 (3.0 by option) from an array of objects with the columns the reader produces and common aliases (first_name, company, mobile). Unknown columns are ignored and counted.";
    cards.run = [](const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
        std::string version = "4.0";
        if (!options.choice("vcard_version", {"4.0", "3.0"}, version)) return registry::EncodeFailure("invalid_options", "The vcard_version option must be 4.0 or 3.0.");
        return Finish(vcard::WriteContacts(registry::ModelAs<vcard::Value>(model), {version == "3.0"}, limits));
    };
    target.addEncoder(std::move(cards));
    registry::Encoder events;
    events.format = "ical"; events.model = std::string(registry::kind::data); events.lossy = true;
    events.options = {{"dtstamp", "text", "", "DTSTAMP for entries without a timestamp column (2026-01-31T12:00:00Z); otherwise derived from the entry's start."},
        {"calendar_name", "text", "", "Name of the calendar."}};
    events.notes = "iCalendar 2.0 from an array of objects with the columns the reader produces and common aliases (title, start_date, rrule). Missing UIDs are content hashes; the clock is never read. Time zones are named, not defined.";
    events.run = [](const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
        vcard::CalendarWriteOptions write;
        write.stamp = std::string(options.text("dtstamp").value_or(""));
        write.calendarName = std::string(options.text("calendar_name").value_or(""));
        return Finish(vcard::WriteCalendar(registry::ModelAs<vcard::Value>(model), write, limits));
    };
    target.addEncoder(std::move(events));

    AddSample(target, "vcard", "contact-4.0",
        "BEGIN:VCARD\r\nVERSION:4.0\r\nFN:Ada Lovelace\r\nN:Lovelace;Ada;King;;\r\nORG:Analytical Engines;Research\r\n"
        "TEL;TYPE=\"work,voice\":+44 20 5550 0100\r\nTEL;TYPE=cell:+44 7700 900100\r\nEMAIL;PREF=1:ada@example.org\r\n"
        "ADR;TYPE=work:;;12 St James's Sq;London;;SW1Y 4JH;United Kingdom\r\nBDAY:18151210\r\nNOTE:First\\, and foremost.\r\nEND:VCARD\r\n");
    AddSample(target, "vcard", "contact-2.1",
        "BEGIN:VCARD\r\nVERSION:2.1\r\nN;CHARSET=ISO-8859-1;ENCODING=QUOTED-PRINTABLE:M=FCller;J=F6rg\r\nFN;CHARSET=ISO-8859-1;ENCODING=QUOTED-PRINTABLE:J=F6rg M=FCller\r\n"
        "TEL;HOME;VOICE:+49 30 5550100\r\nEMAIL;INTERNET:joerg@example.org\r\nEND:VCARD\r\n");
    AddSample(target, "ical", "event",
        "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//Example//EN\r\nBEGIN:VEVENT\r\nUID:standup@example.org\r\nDTSTAMP:20260105T080000Z\r\n"
        "DTSTART;TZID=Europe/Berlin:20260105T093000\r\nDURATION:PT15M\r\nRRULE:FREQ=WEEKLY;BYDAY=MO,WE;COUNT=10\r\nSUMMARY:Stand-up\r\n"
        "LOCATION:Room 1\\, Berlin\r\nORGANIZER;CN=Ada:mailto:ada@example.org\r\nATTENDEE;CN=Joerg;PARTSTAT=ACCEPTED:mailto:joerg@example.org\r\n"
        "STATUS:CONFIRMED\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n");
}
