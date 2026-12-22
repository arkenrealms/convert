#include "arken_fmt_vcard_v1/vcard.hpp"
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>

namespace {
namespace vcard = arken::fmt::vcard;
namespace registry = arken::file_conversion::v1::registry;
namespace models = arken::file_conversion::v1::models;
using vcard::Value;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
void Same(const std::string& actual, const std::string& expected, const std::string& what) {
    Check(actual == expected, what + "\n--- actual\n" + actual + "\n--- expected\n" + expected);
}
registry::Bytes Raw(std::string_view s) { return {reinterpret_cast<const std::byte*>(s.data()), s.size()}; }
std::string Show(const Value& v) {
    switch (v.kind) {
        case models::ValueKind::array: {
            std::string out = "[";
            for (std::size_t i = 0; i < v.array.size(); ++i) out += (i ? ", " : "") + Show(v.array[i]);
            return out + "]";
        }
        case models::ValueKind::object: {
            std::string out;
            for (const auto& member : v.object) out += member.name + "=" + Show(member.value) + "\n";
            return out;
        }
        case models::ValueKind::integer: return std::to_string(v.integer);
        case models::ValueKind::boolean: return v.boolean ? "true" : "false";
        case models::ValueKind::timestamp: return "@" + v.text;
        default: return v.text;
    }
}
std::string Reported(const registry::Report& report, std::string_view name) {
    std::string out;
    for (const auto& [key, value] : report)
        if (key == name) out += (out.empty() ? "" : ",") + value;
    return out;
}
std::string Card(std::string_view version, std::string_view body) {
    return "BEGIN:VCARD\r\nVERSION:" + std::string(version) + "\r\n" + std::string(body) + "END:VCARD\r\n";
}
std::string Event(std::string_view body) {
    return "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:x\r\nBEGIN:VEVENT\r\n" + std::string(body) + "END:VEVENT\r\nEND:VCALENDAR\r\n";
}
vcard::ReadResult Contacts(std::string_view text, const vcard::ReadOptions& options = {}) {
    auto read = vcard::ReadContacts(Raw(text), options);
    if (!read) throw std::runtime_error("contacts rejected: " + read.failure->code + "\n" + std::string(text));
    return read;
}
vcard::ReadResult Calendar(std::string_view text, const vcard::ReadOptions& options = {}) {
    auto read = vcard::ReadCalendar(Raw(text), options);
    if (!read) throw std::runtime_error("calendar rejected: " + read.failure->code + "\n" + std::string(text));
    return read;
}
std::string ContactFailure(std::string_view text, const registry::Limits& limits = {}) {
    const auto read = vcard::ReadContacts(Raw(text), {}, limits);
    Check(read || (read.rows.array.empty() && read.report.empty()), "a failed read left a partial result");
    return read ? "none" : read.failure->code;
}
std::string CalendarFailure(std::string_view text, const registry::Limits& limits = {}) {
    const auto read = vcard::ReadCalendar(Raw(text), {}, limits);
    Check(read || (read.rows.array.empty() && read.report.empty()), "a failed read left a partial result");
    return read ? "none" : read.failure->code;
}
Value Row(std::initializer_list<std::pair<const char*, const char*>> cells) {
    auto row = Value::Object();
    for (const auto& [name, value] : cells) row.object.push_back({name, Value::Text(value)});
    return row;
}
Value Rows(std::vector<Value> rows) {
    auto out = Value::Array();
    out.array = std::move(rows);
    return out;
}
std::string Strip(std::string text, std::string_view open, std::string_view close) {
    Check(text.starts_with(open) && text.ends_with(close), "unexpected frame:\n" + text);
    return text.substr(open.size(), text.size() - open.size() - close.size());
}
std::string Written(const Value& row, bool version3 = false) {
    const auto written = vcard::WriteContacts(Rows({row}), {version3});
    if (!written) return "!" + written.failure->code;
    return Strip(written.text, version3 ? "BEGIN:VCARD\r\nVERSION:3.0\r\n" : "BEGIN:VCARD\r\nVERSION:4.0\r\n", "END:VCARD\r\n");
}
std::string Entry(const Value& row, const vcard::CalendarWriteOptions& options = {}) {
    const auto written = vcard::WriteCalendar(Rows({row}), options);
    if (!written) return "!" + written.failure->code;
    return Strip(written.text, "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//Arken//Convert//EN\r\nCALSCALE:GREGORIAN\r\n", "END:VCALENDAR\r\n");
}

void ReadsVcard4() {
    const auto read = Contacts(Card("4.0",
        "UID:urn:uuid:1\r\nKIND:individual\r\nFN:Simon Perreault\r\nN;SORT-AS=\"Perreault,Simon\":Perreault;Simon;A.,B.;;ing. jr,M.Sc.\r\n"
        "BDAY:--0203\r\nANNIVERSARY:20090808T1430-0500\r\nGENDER:M;Fellow\r\nLANG;TYPE=work;PREF=2:fr\r\nORG;TYPE=work:Viagenie;Lab\\, A;B\r\n"
        "ADR;TYPE=work;LABEL=\"Suite ^'D2^'^nQu^^bec\":;Suite D2-630;2875 Laurier;Quebec;QC;G1V 2M2;Canada\r\n"
        "TEL;VALUE=uri;TYPE=\"work,voice\";PREF=1:tel:+1-418-656-9254;ext=102\r\nTEL;TYPE=cell:+1 418\r\nEMAIL;TYPE=work:simon@example.com\r\n"
        "item1.URL:http://example.com/a,b\r\nitem1.X-ABLabel:_$!<HomePage>!$_\r\nGEO;TYPE=work:geo:46.772673,-71.282945\r\nTZ:-0500\r\n"
        "NOTE:a\\nb\\, c\\; d \\\\ e\\N\r\nCATEGORIES:x,y\\,z\r\nNICKNAME:Si,Mon\r\nRELATED;TYPE=friend:urn:uuid:2\r\nREV:20200101T000000Z\r\n"
        "PHOTO:data:image/png;base64,AAAA\r\nLOGO:http://example.com/l.png\r\nXML:<a/>\r\nX-FOO;P=1:bar\r\n"));
    Same(Show(read.rows.array.at(0)),
        "uid=urn:uuid:1\nkind=individual\nfull_name=Simon Perreault\nfamily_name=Perreault\ngiven_name=Simon\nadditional_names=A., B.\n"
        "name_suffix=ing. jr, M.Sc.\nsort_name=Perreault,Simon\nnickname=Si, Mon\norganization=Viagenie\norganization_unit=Lab, A;B\n"
        "phone=+1-418-656-9254;ext=102\nphone_type=pref,work,voice\nphone_2=+1 418\nphone_2_type=cell\nemail=simon@example.com\nemail_type=work\n"
        "address_extended=Suite D2-630\naddress_street=2875 Laurier\naddress_city=Quebec\naddress_region=QC\naddress_postal_code=G1V 2M2\n"
        "address_country=Canada\naddress_type=work\naddress_formatted=Suite \"D2\"\nQu^bec\nurl=http://example.com/a,b\nurl_label=HomePage\n"
        "birthday=--02-03\nanniversary=@2009-08-08T14:30:00-05:00\ngender=M\ngender_identity=Fellow\nlanguage=fr\nlanguage_type=pref=2,work\n"
        "note=a\nb, c; d \\ e\n\ncategories=x, y,z\nrelated=urn:uuid:2\nrelated_type=friend\ngeo=46.772673,-71.282945\ntime_zone=-0500\n"
        "logo_url=http://example.com/l.png\nrevision=@2020-01-01T00:00:00Z\n", "vCard 4.0 columns");
    Same(Reported(read.report, "binary_properties_dropped"), "1", "photo not counted");
    Same(Reported(read.report, "dropped_property"), "PHOTO,X-FOO,XML", "dropped names");
    Same(Reported(read.report, "properties_dropped"), "2", "dropped count");
    Same(Reported(read.report, "parameters_dropped"), "2", "dropped parameters");
    Same(Reported(read.report, "list_values_containing_commas"), "1", "ambiguous list value");
}
void ReadsVcard21And3() {
    auto read = Contacts(Card("2.1",
        "N;CHARSET=ISO-8859-1;ENCODING=QUOTED-PRINTABLE:M=FCller;J=F6rg;;Dr.\nFN;ENCODING=QUOTED-PRINTABLE;CHARSET=WINDOWS-1252:=80uro =\nM=99\n"
        "ORG:A, B\\;C;D\nTEL;HOME;VOICE;PREF:1\nTEL;WORK;FAX:2\nEMAIL;INTERNET:a@b.c\nADR;DOM;HOME:;;Street, 1;Town;;9;DE\n"
        "LABEL;DOM;HOME;ENCODING=QUOTED-PRINTABLE:Street=0D=0ATown\nLABEL;WORK:Only label\nNOTE;CHARSET=UTF-8;ENCODING=QUOTED-PRINTABLE:=C3=A9=\n=C3=A8\n"
        "NOTE;ENCODING=BASE64:aGVs\n bG8=\n\nPHOTO;JPEG;ENCODING=BASE64:\n /9j/4AAQ\n SkZJRg==\n\nPHOTO;ENCODING=BASE64;PNG:iVBORw0K\niVBORw0K\n\n"
        "BDAY:19960415\nX-SKYPE:joe\nTITLE:Caf\xE9\nAGENT:\nBEGIN:VCARD\nVERSION:2.1\nFN:Nested\nEND:VCARD\n"));
    Same(Show(read.rows), "[full_name=\xE2\x82\xACuro M\xE2\x84\xA2\nfamily_name=M\xC3\xBCller\ngiven_name=J\xC3\xB6rg\nname_prefix=Dr.\n"
        "organization=A, B;C\norganization_unit=D\ntitle=Caf\xC3\xA9\nphone=1\nphone_type=pref,home,voice\nphone_2=2\nphone_2_type=work,fax\nemail=a@b.c\n"
        "address_street=Street, 1\naddress_city=Town\naddress_postal_code=9\naddress_country=DE\naddress_type=dom,home\naddress_formatted=Street\nTown\n"
        "address_2_type=work\naddress_2_formatted=Only label\nimpp=skype:joe\nbirthday=@1996-04-15\nnote=\xC3\xA9\xC3\xA8\nnote_2=hello\n]", "vCard 2.1 columns");
    Same(Reported(read.report, "binary_properties_dropped") + Reported(read.report, "nested_cards_dropped") + Reported(read.report, "charset_converted_values")
        + Reported(read.report, "windows_1252_assumed_values"), "2121", "vCard 2.1 report");
    read = Contacts(Card("3.0", "FN:A \r\n B\r\n\tC\r\nN:;;;;\r\nURL:http\\://a.b\r\nTEL;TYPE=home,voice;TYPE=pref:1\r\nBDAY;X-APPLE-OMIT-YEAR=1604:1604-02-29\r\n"
        "BDAY:x\r\nX-ABShowAs:COMPANY\r\nPHOTO;VALUE=uri:http://a/b.jpg\r\nPHOTO;ENCODING=b;TYPE=JPEG:AAAA\r\nX-JABBER:a@b\r\nSORT-STRING:s\r\n"));
    Same(Show(read.rows), "[kind=org\nfull_name=A BC\nsort_name=s\nphone=1\nphone_type=pref,home,voice\nurl=http://a.b\nimpp=xmpp:a@b\n"
        "birthday=--02-29\nbirthday_2=x\nphoto_url=http://a/b.jpg\n]", "vCard 3.0 columns");
    vcard::ReadOptions options;
    options.arrays = options.keepOther = true;
    read = Contacts(Card("3.0", "FN:A\r\nTEL;TYPE=home:1\r\nTEL:2\r\nCATEGORIES:x,y\\,z\r\nX-FOO:1\r\nX-FOO:2\r\n"), options);
    Same(Show(read.rows), "[full_name=[A]\nphone=[value=1\ntype=home\n, value=2\n]\ncategories=[x, y,z]\nX-FOO=1\nX-FOO_2=2\n]", "arrays");
    // The array form is exact: the comma inside a category survives.
    const auto again = vcard::WriteContacts(read.rows, {true});
    Check(again && again.text.find("CATEGORIES:x,y\\,z\r\n") != std::string::npos && again.text.find("X-FOO:1\r\nX-FOO:2\r\n") != std::string::npos, "array list values");
    // UTF-16, byte order marks, lone CR and CR CR LF line ends.
    const auto text = Card("3.0", "FN:Z\xC3\xA9\xF0\x9F\x98\x80\r\n");
    std::string little = "\xFF\xFE", big = "\xFE\xFF";
    for (const char32_t c : std::u32string(U"BEGIN:VCARD\r\nVERSION:3.0\r\nFN:Z\u00E9\U0001F600\r\nEND:VCARD\r\n")) {
        const auto unit = [&](unsigned u) {
            little += {static_cast<char>(u & 255), static_cast<char>(u >> 8)};
            big += {static_cast<char>(u >> 8), static_cast<char>(u & 255)};
        };
        if (c < 0x10000) unit(c);
        else { unit(0xD800 + ((c - 0x10000) >> 10)); unit(0xDC00 + ((c - 0x10000) & 0x3FF)); }
    }
    for (const auto& source : {text, "\xEF\xBB\xBF" + text, little, big}) Same(Show(Contacts(source).rows), "[full_name=Z\xC3\xA9\xF0\x9F\x98\x80\n]", "encodings");
    Same(ContactFailure(little.substr(0, little.size() - 1)), "truncated", "odd UTF-16");
    Same(Show(Contacts("BEGIN:VCARD\rVERSION:3.0\rFN:A\r B\rEND:VCARD").rows), "[full_name=AB\n]", "CR line ends");
    Same(Show(Contacts("BEGIN:VCARD\r\r\nVERSION:3.0\r\r\nFN:A\r\r\n B\r\r\nEND:VCARD\r\r\n").rows), "[full_name=AB\n]", "CR CR LF line ends");
}
void WritesVcard() {
    const auto row = Row({{"Full Name", "Ada; L, \\x"}, {"family_name", "Lovelace"}, {"given_name", "Ada"}, {"name_suffix", "Jr., PhD"}, {"mobile", "+44 1"},
        {"phone", "2"}, {"phone_type", "work,pref"}, {"email", "a@b.c"}, {"address_city", "London"}, {"address_formatted", "1 \"Road\"\nLondon"},
        {"birthday", "1815-12-10"}, {"anniversary", "--07-08"}, {"url", "http://a/b;c,d"}, {"url_label", "Home"}, {"uid", "abc"}, {"geo", "1.5, -2"},
        {"revision", "2020-01-01"}, {"kind", "individual"}, {"gender", "female"}, {"organization_unit", "R;D"}, {"company", "Acme"}, {"sort_name", "Lovelace,Ada"},
        {"note", "x\ny"}, {"language", "en"}, {"shoe size", "38"}});
    Same(Written(row), "FN:Ada\\; L\\, \\\\x\r\nN;SORT-AS=Lovelace,Ada:Lovelace;Ada;;;Jr.,PhD\r\nKIND:individual\r\nORG:Acme;R;D\r\nTEL;PREF=1;TYPE=work:2\r\n"
        "TEL;TYPE=cell:+44 1\r\nEMAIL:a@b.c\r\nADR;LABEL=\"1 ^'Road^'^nLondon\":;;;London;;;\r\nitem1.X-ABLabel:Home\r\nitem1.URL:http://a/b;c,d\r\n"
        "BDAY:18151210\r\nANNIVERSARY:--0708\r\nGENDER:F\r\nLANG:en\r\nNOTE:x\\ny\r\nGEO:geo:1.5,-2\r\nUID;VALUE=text:abc\r\nREV:20200101T000000Z\r\n", "vCard 4.0 output");
    Same(Written(row, true), "FN:Ada\\; L\\, \\\\x\r\nN:Lovelace;Ada;;;Jr.,PhD\r\nSORT-STRING:Lovelace\\,Ada\r\nX-ADDRESSBOOKSERVER-KIND:individual\r\nORG:Acme;R;D\r\n"
        "TEL;TYPE=work,pref:2\r\nTEL;TYPE=cell:+44 1\r\nEMAIL;TYPE=internet:a@b.c\r\nADR:;;;London;;;\r\nLABEL:1 \"Road\"\\nLondon\r\nitem1.X-ABLabel:Home\r\n"
        "item1.URL:http://a/b;c,d\r\nBDAY:1815-12-10\r\nX-ANNIVERSARY;X-APPLE-OMIT-YEAR=1604:1604-07-08\r\nX-GENDER:F\r\nNOTE:x\\ny\r\nGEO:1.5;-2\r\nUID:abc\r\nREV:2020-01-01\r\n",
        "vCard 3.0 output");
    const auto written = vcard::WriteContacts(Rows({row}));
    Same(Reported(written.report, "fields_ignored") + Reported(written.report, "ignored_field"), "1shoe size", "ignored columns");
    Same(Written(Row({{"address", "1 Road"}, {"zip", "9"}, {"email", "a@b"}})), "FN:a@b\r\nEMAIL:a@b\r\nADR:;;1 Road;;;9;\r\n", "plain address column");
    Same(Written(Row({{"phone_type", "cell"}, {"name", "A"}})), "FN:A\r\n", "type without a value");
    Same(Written(Row({{"birthday", "spring 1970"}, {"name", "A"}})), "FN:A\r\nBDAY;VALUE=text:spring 1970\r\n", "text date");
    Same(Written(Row({{"address_city", "Rome"}})), "!missing_name", "nameless contact");
    Same(Written(Row({{"colour", "red"}})), "!no_contact_fields", "foreign columns");
    Same(Written(Row({{"name", "a\x01"}})), "!unrepresentable_text", "control character");
    Same(Written(Row({{"name", "a\xFF"}})), "!invalid_utf8", "invalid UTF-8");
    Same(vcard::WriteContacts(Value::Text("x")).failure->code, "unsupported_structure", "scalar model");
    Same(vcard::WriteContacts(Rows({Value::Integer(1)})).failure->code, "unsupported_structure", "array of scalars");
    Same(vcard::WriteContacts(Rows({})).failure->code, "no_entries", "empty array");
    auto numbers = Value::Object();
    numbers.object = {{"name", Value::Text("N")}, {"phone", Value::Integer(15551234567)}, {"phone_2", Value::Real(5551234.0)}, {"title", Value::Null()}, {"photo_url", Value::Bytes({})}};
    Same(Written(numbers), "FN:N\r\nTEL:15551234567\r\nTEL:5551234\r\n", "numeric cells");
    // Folding: at most 75 octets per line, never inside a UTF-8 sequence, and lossless.
    for (std::size_t lead = 0; lead < 80; ++lead) {
        std::string note(lead, 'x');
        for (int i = 0; i < 60; ++i) note += i % 2 ? "\xE2\x82\xAC" : "\xF0\x9F\x98\x80";
        const auto text = Written(Row({{"name", "A"}, {"note", note.c_str()}}));
        for (std::size_t start = 0; start < text.size();) {
            const auto end = text.find("\r\n", start);
            Check(end - start <= 75 && (static_cast<unsigned char>(text[start]) & 0xC0) != 0x80 && (text[start] != ' ' || (static_cast<unsigned char>(text[start + 1]) & 0xC0) != 0x80), "bad fold");
            start = end + 2;
        }
        Same(Show(Contacts(Card("4.0", text)).rows), "[full_name=A\nnote=" + note + "\n]", "fold round trip");
    }
}
void ReadsCalendar() {
    const auto read = Calendar("BEGIN:VCALENDAR\r\nVERSION:2.0\r\nMETHOD:REQUEST\r\nBEGIN:VTIMEZONE\r\nTZID:Europe/Berlin\r\nBEGIN:STANDARD\r\nDTSTART:19701025T030000\r\nEND:STANDARD\r\nEND:VTIMEZONE\r\n"
        "BEGIN:VEVENT\r\nUID:1\r\nDTSTAMP:20260101T000000Z\r\nDTSTART;TZID=Europe/Berlin:20260105T093000\r\nDTEND;TZID=Europe/Berlin:20260105T100000\r\nRRULE:FREQ=WEEKLY;BYDAY=MO,WE\r\n"
        "EXDATE;TZID=Europe/Berlin:20260112T093000\r\nEXDATE;TZID=Europe/Berlin:20260119T093000,20260126T093000\r\nRDATE;VALUE=PERIOD:20260201T100000Z/PT1H,20260202T100000Z/20260202T110000Z\r\n"
        "SUMMARY;LANGUAGE=en:Stand\\, up\r\nLOCATION:Room\r\nDESCRIPTION:a\\nb\r\nORGANIZER;CN=\"Doe, J\":MAILTO:j@d.e\r\nATTENDEE;CN=A;ROLE=REQ-PARTICIPANT;PARTSTAT=ACCEPTED;CUTYPE=INDIVIDUAL;RSVP=TRUE:mailto:a@d.e\r\n"
        "ATTENDEE:mailto:b@d.e\r\nSTATUS:CONFIRMED\r\nCATEGORIES:x,y\r\nCATEGORIES:z\r\nPRIORITY:5\r\nCLASS:PRIVATE\r\nTRANSP:OPAQUE\r\nGEO:1.5;2.5\r\nSEQUENCE:2\r\nATTACH;FMTTYPE=text/plain:http://a/b\r\n"
        "ATTACH;ENCODING=BASE64;VALUE=BINARY:AAAA\r\nRECURRENCE-ID;RANGE=THISANDFUTURE:20260105T083000Z\r\nBEGIN:VALARM\r\nTRIGGER:-PT5M\r\nACTION:DISPLAY\r\nEND:VALARM\r\nEND:VEVENT\r\n"
        "BEGIN:VTODO\r\nUID:2\r\nDTSTART;VALUE=DATE:20260101\r\nDUE;VALUE=DATE:20260102\r\nPERCENT-COMPLETE:40\r\nSTATUS:IN-PROCESS\r\nCOMPLETED:20260103T000000Z\r\nEND:VTODO\r\n"
        "BEGIN:VJOURNAL\r\nUID:3\r\nDTSTART:20260101T080000\r\nDESCRIPTION:p\r\nDESCRIPTION:q\r\nEND:VJOURNAL\r\nBEGIN:VFREEBUSY\r\nUID:4\r\nEND:VFREEBUSY\r\nEND:VCALENDAR\r\n");
    Same(Show(read.rows), "[component=event\nuid=1\nsummary=Stand, up\nstart=@2026-01-05T09:30:00\nstart_time_zone=Europe/Berlin\nend=@2026-01-05T10:00:00\nend_time_zone=Europe/Berlin\n"
        "location=Room\ndescription=a\nb\nstatus=confirmed\norganizer=j@d.e\norganizer_name=Doe, J\nattendee=a@d.e\nattendee_name=A\nattendee_role=req-participant\nattendee_status=accepted\n"
        "attendee_type=individual\nattendee_rsvp=true\nattendee_2=b@d.e\ncategories=x, y, z\npriority=5\nclass=private\ntransparency=opaque\ngeo=1.5,2.5\nrecurrence_rule=FREQ=WEEKLY;BYDAY=MO,WE\n"
        "recurrence_dates=2026-02-01T10:00:00Z/PT1H, 2026-02-02T10:00:00Z/2026-02-02T11:00:00Z\nexception_dates=2026-01-12T09:30:00, 2026-01-19T09:30:00, 2026-01-26T09:30:00\n"
        "exception_dates_time_zone=Europe/Berlin\nrecurrence_id=@2026-01-05T08:30:00Z\nrecurrence_id_range=THISANDFUTURE\nattachment=http://a/b\nattachment_type=text/plain\nsequence=2\ntimestamp=@2026-01-01T00:00:00Z\n"
        ", component=todo\nuid=2\nstart=@2026-01-01\ndue=@2026-01-02\nstatus=in-process\ncompleted=@2026-01-03T00:00:00Z\npercent_complete=40\n"
        ", component=journal\nuid=3\nstart=@2026-01-01T08:00:00\ndescription=p\ndescription_2=q\n]", "calendar columns");
    for (const auto& [name, value] : std::vector<std::pair<std::string, std::string>>{{"events", "1"}, {"todos", "1"}, {"journals", "1"}, {"alarms_dropped", "1"},
            {"time_zone_definitions_not_evaluated", "1"}, {"recurrence_rules_not_expanded", "1"}, {"binary_properties_dropped", "1"}, {"dropped_component", "VFREEBUSY"},
            {"calendar_properties_dropped", "1"}, {"dropped_parameter", "LANGUAGE"}, {"floating_times", "1"}, {"local_times_with_time_zone", "2"}})
        Same(Reported(read.report, name), value, name);
    // What was read is written back unchanged, and reading it again gives the same rows.
    vcard::CalendarWriteOptions options;
    options.stamp = "2026-01-01T01:00:00+01:00";
    const auto written = vcard::WriteCalendar(read.rows, options);
    Check(bool(written), "calendar not written");
    auto expected = read.rows;
    for (std::size_t i = 1; i < 3; ++i) expected.array[i].object.push_back({"timestamp", Value::Timestamp("2026-01-01T00:00:00Z")});
    Same(Show(Calendar(written.text).rows), Show(expected), "calendar round trip");
    vcard::ReadOptions lenient;
    lenient.lenient = true;
    Same(Show(Calendar("BEGIN:VEVENT\nDTSTART:nonsense\ngarbage\nSUMMARY:x\xFF\nEND:VEVENT\n", lenient).rows), "[component=event\nsummary=x\xEF\xBF\xBD\nstart=nonsense\n]", "lenient");
    lenient.lenient = false;
    lenient.charset = vcard::Charset::latin1;
    Same(Show(Calendar(Event("SUMMARY:\xE9\r\n"), lenient).rows), "[component=event\nsummary=\xC3\xA9\n]", "source_charset");
}
void WritesCalendar() {
    const auto derived = Entry(Row({{"Title", "Lunch"}, {"start_date", "2026-01-31 12:00"}, {"end_date", "2026-01-31T13:00:00.5"}, {"time_zone", "Europe/Paris"}, {"status", "Confirmed"}, {"rrule", "RRULE:freq=daily;count=3"}, {"attendee", "a@b.c"}, {"attendee_2_name", "Bob \"B\""}}));
    const auto uid = derived.find("UID:");
    Check(uid != std::string::npos && derived[uid + 18] == '8', "no version 8 UUID");
    auto text = derived;
    text.erase(uid + 4, 36);
    Same(text, "BEGIN:VEVENT\r\nUID:\r\nDTSTAMP:20260131T120000Z\r\nDTSTART;TZID=Europe/Paris:20260131T120000\r\nDTEND;TZID=Europe/Paris:20260131T130000\r\nRRULE:FREQ=DAILY;COUNT=3\r\n"
        "SUMMARY:Lunch\r\nSTATUS:CONFIRMED\r\nATTENDEE:mailto:a@b.c\r\nATTENDEE;CN=\"Bob ^'B^'\":invalid:nomail\r\nEND:VEVENT\r\n", "event from a table");
    Same(Entry(Row({{"uid", "u"}, {"component", "todo"}, {"summary", "s"}, {"due", "2026-02-01"}, {"priority", "11"}, {"location", "x"}, {"end", "2026-01-01"}}), {"2026-01-01T00:00:00Z", ""}),
        "BEGIN:VTODO\r\nUID:u\r\nDTSTAMP:20260101T000000Z\r\nDUE;VALUE=DATE:20260201\r\nSUMMARY:s\r\nLOCATION:x\r\nEND:VTODO\r\n", "to-do");
    Same(Entry(Row({{"uid", "u"}, {"start", "2026-01-01T00:30:00+01:00"}, {"end", "2026-01-01T01:00"}, {"end_time_zone", "UTC"}, {"exdate", "2026-01-02, 2026-01-03T00:00:00Z,2026-01-04T00:00:00Z"}})),
        "BEGIN:VEVENT\r\nUID:u\r\nDTSTAMP:20251231T233000Z\r\nDTSTART:20251231T233000Z\r\nDTEND:20260101T010000Z\r\nEXDATE;VALUE=DATE:20260102\r\nEXDATE:20260103T000000Z,20260104T000000Z\r\nEND:VEVENT\r\n", "offsets and UTC");
    const auto same = Row({{"start", "2026-01-01"}, {"summary", "x"}});
    const auto twice = vcard::WriteCalendar(Rows({same, same}));
    Check(twice.text == vcard::WriteCalendar(Rows({same, same})).text, "generated UIDs are not deterministic");
    const auto rows = Calendar(twice.text).rows;
    Check(Show(rows.array[0]) != Show(rows.array[1]), "identical rows share a UID");
    Same(Entry(Row({{"summary", "x"}})), "!missing_start", "event without start");
    Same(Entry(Row({{"start", "tomorrow"}})), "!invalid_date_time", "bad date");
    Same(Entry(Row({{"start", "2026-02-29"}})), "!invalid_date_time", "impossible date");
    Same(Entry(Row({{"start", "2026-01-01"}, {"end", "2026-01-01T10:00"}})), "!mixed_date_types", "mixed types");
    Same(Entry(Row({{"start", "2026-01-01"}, {"rrule", "every day"}})), "!invalid_recurrence_rule", "bad rule");
    Same(Entry(Row({{"start", "2026-01-01"}, {"component", "meeting"}})), "!unknown_component", "bad component");
    Same(Entry(Row({{"phone", "1"}})), "!no_calendar_fields", "foreign columns");
    Same(Entry(Row({{"start", "2026-01-01"}}), {"now", ""}), "!invalid_options", "bad dtstamp option");
    Same(Entry(Row({{"start", "0000-01-01T00:00:00+01:00"}})), "!invalid_date_time", "UTC before year 0");
}
void Rejections() {
    const auto good = Card("3.0", "FN:A\r\n");
    Same(ContactFailure("hello"), "wrong_format", "text");
    Same(ContactFailure("FN:A\r\n"), "wrong_format", "no card");
    Same(ContactFailure("\r\n"), "wrong_format", "blank");
    Same(ContactFailure(Card("1.0", "")), "unsupported_version", "version 1.0");
    Same(ContactFailure(Card("3.0", "nonsense\r\n")), "malformed_line", "malformed line");
    Same(ContactFailure(Card("3.0", "FN;A=\"x:1\r\n")), "malformed_line", "open quote");
    Same(ContactFailure(good + "FN:B\r\n"), "unexpected_content", "content after cards");
    Same(ContactFailure(Card("3.0", "FN:\xE9\r\n")), "invalid_utf8", "Latin-1 in 3.0");
    Same(ContactFailure(Card("2.1", "FN;CHARSET=UTF-8:\xE9\r\n")), "invalid_utf8", "false UTF-8");
    Same(ContactFailure(Card("2.1", "FN;CHARSET=SHIFT_JIS:\x82\xA0\r\n")), "unsupported_charset", "Shift JIS");
    Same(ContactFailure(Card("2.1", "FN;CHARSET=SHIFT_JIS:ascii\r\n")), "none", "ASCII content in Shift JIS");
    Same(ContactFailure(Card("2.1", "FN;CHARSET=WINDOWS-1252:\x81\r\n")), "invalid_charset_data", "undefined byte");
    Same(ContactFailure(Card("2.1", "FN;ENCODING=QUOTED-PRINTABLE:=XY\r\n")), "invalid_quoted_printable", "bad escape");
    Same(ContactFailure(Card("3.0", "NOTE;ENCODING=b:a*b\r\n")), "invalid_base64", "bad base64");
    Same(ContactFailure(Card("3.0", "NOTE;ENCODING=uuencode:a\r\n")), "unsupported_encoding", "uuencode");
    Same(CalendarFailure(good), "wrong_format", "vCard as calendar");
    Same(CalendarFailure("BEGIN:VEVENT\r\nEND:VEVENT\r\n"), "wrong_format", "bare event");
    Same(CalendarFailure("BEGIN:VCALENDAR\r\nVERSION:1.0\r\nEND:VCALENDAR\r\n"), "unsupported_version", "vCalendar 1.0");
    Same(CalendarFailure("BEGIN:VCALENDAR\r\nVERSION:2.0\r\nCALSCALE:HEBREW\r\nEND:VCALENDAR\r\n"), "unsupported_calendar_scale", "calendar scale");
    Same(CalendarFailure("BEGIN:VCALENDAR\r\nVERSION:2.0\r\nEND:VCALENDAR\r\n"), "no_entries", "empty calendar");
    Same(CalendarFailure("BEGIN:VCALENDAR\r\nBEGIN:VEVENT\r\nEND:VTODO\r\n"), "mismatched_component", "mismatched end");
    Same(CalendarFailure(Event("DTSTART:20260230\r\n")), "invalid_date_time", "February 30");
    Same(CalendarFailure(Event("DURATION:1H\r\n")), "invalid_duration", "duration");
    for (const auto duration : {"P1W", "PT1H30M", "P1DT2S", "-PT15M", "+P2D"}) Same(CalendarFailure(Event("DURATION:" + std::string(duration) + "\r\n")), "none", duration);
    for (const auto duration : {"P", "PT", "P1H", "PT1M1H", "P1", "1D", "P1DT"}) Same(CalendarFailure(Event("DURATION:" + std::string(duration) + "\r\n")), "invalid_duration", duration);
}
void LimitBoundaries() {
    const auto text = Card("3.0", "FN:A\r\nTEL:1\r\n"); // one object with two cells
    registry::Limits limits;
    limits.maximumSourceBytes = text.size();
    Same(ContactFailure(text, limits), "none", "source limit");
    --limits.maximumSourceBytes;
    Same(ContactFailure(text, limits), "source_limit", "source limit");
    limits = {};
    limits.maximumItems = 3;
    Same(ContactFailure(text, limits), "none", "item limit");
    limits.maximumItems = 2;
    Same(ContactFailure(text, limits), "item_limit", "item limit");
    limits = {};
    limits.maximumModelBytes = 100;
    Same(ContactFailure(text, limits), "model_limit", "model limit");
    const auto rows = Contacts(text).rows;
    const auto size = vcard::WriteContacts(rows).text.size();
    limits = {};
    limits.maximumOutputBytes = size + 8;
    Check(bool(vcard::WriteContacts(rows, {}, limits)), "output limit");
    limits.maximumOutputBytes = size - 1;
    Same(vcard::WriteContacts(rows, {}, limits).failure->code, "output_limit", "output limit");
    limits = {};
    limits.maximumItems = 1;
    Same(vcard::WriteContacts(rows, {}, limits).failure->code, "item_limit", "written item limit");
    const auto repeat = [](std::string_view part, std::size_t count) {
        std::string out;
        for (std::size_t i = 0; i < count; ++i) out += part;
        return out;
    };
    Same(ContactFailure(Card("3.0", "TEL" + repeat(";A=1", 64) + ":1\r\n")), "none", "parameters");
    Same(ContactFailure(Card("3.0", "TEL" + repeat(";A=1", 65) + ":1\r\n")), "parameter_limit", "parameters");
    Same(ContactFailure(Card("3.0", "TEL;A=1" + repeat(",1", 1023) + ":1\r\n")), "none", "parameter values");
    Same(ContactFailure(Card("3.0", "TEL;A=1" + repeat(",1", 1024) + ":1\r\n")), "parameter_limit", "parameter values");
    Same(ContactFailure(Card("3.0", repeat("X:\r\n", 99'999))), "none", "properties per card");
    Same(ContactFailure(Card("3.0", repeat("X:\r\n", 100'000))), "item_limit", "properties per card");
    Same(ContactFailure(repeat("BEGIN:VCARD\r\n", 32) + repeat("END:VCARD\r\n", 32)), "none", "nesting");
    Same(ContactFailure(repeat("BEGIN:VCARD\r\n", 33) + repeat("END:VCARD\r\n", 33)), "nesting_limit", "nesting");
    Same(CalendarFailure("BEGIN:VCALENDAR\r\n" + repeat("BEGIN:X\r\n", 32)), "nesting_limit", "calendar nesting");
    Same(ContactFailure(Card("3.0", "ORG:" + repeat(";", 200'000) + "\r\n")), "value_limit", "value parts");
}
// Defects found by the independent review.
void ReviewRegressions() {
    // A soft break followed by a line that starts with a blank is not a fold: "=\r\n ad" is " ad", not byte AD.
    Same(Show(Contacts(Card("2.1", "NOTE;ENCODING=QUOTED-PRINTABLE:Hello=\r\n ad=\r\n\tworld=21\r\nTEL:1\r\n")).rows), "[phone=1\nnote=Hello ad\tworld!\n]", "soft break before a blank");
    Same(Show(Contacts(Card("2.1", "NOTE;\r\n ENCODING=QUOTED-PRINTABLE:a=\r\nb=\r\n c\r\n")).rows), "[note=ab c\n]", "soft breaks after a folded header");
    Same(Show(Contacts(Card("3.0", "NOTE:a=\r\n b\r\n")).rows), "[note=a=b\n]", "a fold after an equals sign");
    // Report names never carry raw source bytes.
    Same(Reported(Calendar("BEGIN:VCALENDAR\r\nVERSION:2.0\r\nBEGIN:\xFF\x01Q\r\nEND:\xFF\x01Q\r\n" + Event("DTSTART;\xFE=1:20260101\r\n").substr(17)).report, "dropped_component"), "??Q", "component name");
    Same(Reported(Contacts(Card("3.0", "FN;\xFE=1:A\r\n")).report, "dropped_parameter"), "?", "parameter name");
    // A list given as an array and again under an alias: the second one is counted, not lost.
    auto row = Row({{"summary", "s"}, {"start", "2026-01-01"}});
    auto list = Value::Array();
    list.array.push_back(Value::Text("a"));
    row.object.push_back({"categories", list});
    row.object.push_back({"tags", list});
    row.object.push_back({"Categories", Value::Text("b")});
    const auto written = vcard::WriteCalendar(Rows({row}));
    Check(bool(written) && written.text.find("CATEGORIES:a\r\n") != std::string::npos, "list array");
    Same(Reported(written.report, "fields_ignored"), "2", "repeated list columns");
    Same(Reported(Contacts(Card("3.0", "N:A;B;;;Jr.\\, M.D.\r\n")).report, "list_values_containing_commas"), "1", "comma inside a suffix");
    Same(Written(Row({{"full_name", "A"}, {"geo", "91,10"}})), "FN:A\r\n", "latitude outside its domain");
    Same(Written(Row({{"full_name", "A"}, {"geo", "-90,180"}})), "FN:A\r\nGEO:geo:-90,180\r\n", "extreme coordinates");
    const auto repeat = [](std::string_view part, std::size_t count) {
        std::string out;
        for (std::size_t i = 0; i < count; ++i) out += part;
        return out;
    };
    const auto many = repeat("a,", 60'000);
    Same(ContactFailure(Card("3.0", "NICKNAME:" + many + "\r\nNICKNAME:" + many + "\r\n")), "value_limit", "list values of a contact");
    Same(CalendarFailure(Event("CATEGORIES:" + many + "\r\nCATEGORIES:" + many + "\r\n")), "value_limit", "list values of an entry");
    // Linear, not a copy of every long name per line (minutes before the fix).
    std::string card, event;
    for (int i = 0; i < 256; ++i) card += "ADR;TYPE=" + std::string(20'000, 'a') + std::to_string(i) + ":;;x\r\n";
    Same(ContactFailure(Card("3.0", card + repeat("LABEL:x\r\n", 50'000))), "none", "labels against long address types");
    for (int i = 0; i < 16; ++i) event += "EXDATE;TZID=" + std::string(300'000, 'a') + std::to_string(i) + ":20260101\r\n";
    Same(CalendarFailure(Event(event + repeat("EXDATE;TZID=a:20260101\r\n", 50'000))), "none", "dates against long zone names");
}
// Every prefix and thousands of seeded mutations: a typed failure, or rows that can be
// written (or refused with a type) and whose output reads back.
void Robustness() {
    registry::Registry formats;
    arken_fmt_vcard_register(formats);
    std::vector<std::pair<bool, std::string>> seeds;
    for (const auto& sample : formats.samples()) seeds.emplace_back(sample.format == "ical", std::string(reinterpret_cast<const char*>(sample.bytes.data()), sample.bytes.size()));
    seeds.emplace_back(false, Card("2.1", "FN;ENCODING=QUOTED-PRINTABLE;CHARSET=ISO-8859-1:=E9=\r\nab\r\nLABEL;HOME:x\r\nitem1.TEL;HOME:1\r\nitem1.X-ABLabel:_$!<A>!$_\r\nPHOTO;ENCODING=BASE64:AAAA\r\nAAAA\r\n\r\nGEO:1;2\r\n"));
    seeds.emplace_back(true, Event("DTSTART;VALUE=DATE:20260101\r\nDUE:20260101T000000Z\r\nEXDATE:20260101,20260102T000000Z\r\nRDATE;VALUE=PERIOD:20260101T000000Z/PT1H\r\nORGANIZER;CN=\"a^nb\":x\r\nGEO:1;2\r\nBEGIN:VALARM\r\nEND:VALARM\r\n"));
    const auto exercise = [](bool calendar, std::string_view text, const vcard::ReadOptions& options) {
        const auto read = calendar ? vcard::ReadCalendar(Raw(text), options) : vcard::ReadContacts(Raw(text), options);
        Check(read || !read.failure->code.empty(), "untyped failure");
        if (!read) return false;
        for (const bool alternative : {false, true}) {
            const auto written = calendar ? vcard::WriteCalendar(read.rows, {alternative ? "20260101T000000Z" : "", ""}) : vcard::WriteContacts(read.rows, {alternative});
            if (!written) { Check(!written.failure->code.empty(), "untyped write failure"); continue; }
            const auto again = calendar ? vcard::ReadCalendar(Raw(written.text)) : vcard::ReadContacts(Raw(written.text));
            Check(bool(again), "output does not read back: " + (again ? "" : again.failure->code) + "\n" + written.text);
            Check(again.rows.array.size() <= read.rows.array.size(), "output has more rows");
        }
        return true;
    };
    std::uint32_t seed = 20260131;
    const auto random = [&](std::size_t below) {
        seed = seed * 1664525u + 1013904223u;
        return static_cast<std::size_t>(seed >> 8) % below;
    };
    constexpr std::string_view interesting = ":;,=\"\\\r\n \t.^\xFF\xC3\x80-TZ/019";
    for (const auto& [calendar, text] : seeds) {
        Check(exercise(calendar, text, {}), "seed rejected");
        for (std::size_t cut = 0; cut + 2 < text.size(); ++cut) Check(!exercise(calendar, std::string_view(text).substr(0, cut), {}), "truncated file accepted");
        for (int i = 0; i < 6000; ++i) {
            auto mutated = text;
            for (std::size_t edits = 1 + random(3); edits; --edits) {
                const auto at = random(mutated.size());
                switch (random(4)) {
                    case 0: mutated[at] = static_cast<char>(random(256)); break;
                    case 1: mutated[at] = interesting[random(interesting.size())]; break;
                    case 2: mutated.erase(at, 1 + random(8)); break;
                    default: mutated.insert(at, 1 + random(3), interesting[random(interesting.size())]); break;
                }
                if (mutated.empty()) mutated = "x";
            }
            vcard::ReadOptions options;
            options.arrays = i % 3 == 0;
            options.lenient = i % 2 == 0;
            options.keepOther = i % 5 == 0;
            (void)exercise(calendar, mutated, options);
        }
    }
}
void RegistryRoutes() {
    registry::Registry formats;
    arken_fmt_vcard_register(formats);
    Check(formats.formatForFileName("A.VCF") == formats.format("vcard") && formats.formatForFileName("a.vcard") == formats.format("vcard")
        && formats.formatForFileName("b.ics") == formats.format("ical") && formats.formatForFileName("b.ical") == formats.format("ical"), "file names");
    for (const auto& sample : formats.samples()) {
        const auto converted = formats.convert(sample.format, sample.format, sample.bytes);
        Check(bool(converted) && converted.route == "decode:data:encode" && converted.mediaType == formats.format(sample.format)->mediaType, "sample route");
        Check(converted.bytes == formats.convert(sample.format, sample.format, sample.bytes).bytes, "sample output is not deterministic");
        for (const auto& info : formats.formats()) Check(info.sniff(sample.bytes) == (info.id == sample.format), "sniffing " + sample.name);
    }
    const auto& contact = formats.samples().front();
    const auto run = [&](const char* name, const char* value) {
        registry::Options options;
        options.set(name, value);
        const auto result = formats.convert("vcard", "vcard", contact.bytes, options);
        return result ? std::string(reinterpret_cast<const char*>(result.bytes.data()), 40) : result.failure->code;
    };
    Check(run("vcard_version", "3.0").find("VERSION:3.0") != std::string::npos, "vcard_version");
    Same(run("vcard_version", "2.1"), "invalid_options", "vcard_version 2.1");
    Same(run("repeats", "maybe"), "invalid_options", "repeats");
    Same(run("quality", "5"), "invalid_options", "unknown option");
    Check(run("repeats", "arrays") == run("lenient", "true"), "read options");
    registry::Options options;
    options.set("calendar_name", "Team; A");
    options.set("dtstamp", "20260101T000000Z");
    const auto calendar = formats.convert("ical", "ical", formats.samples().back().bytes, options);
    Check(bool(calendar) && std::string(reinterpret_cast<const char*>(calendar.bytes.data()), calendar.bytes.size()).find("X-WR-CALNAME:Team\\; A\r\n") != std::string::npos, "calendar_name");
    Same(formats.convert("vcard", "ical", contact.bytes).failure->code, "missing_start", "contacts are not calendar entries");
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(vcard::revision).c_str()); return 0; }
    try {
        ReadsVcard4();
        ReadsVcard21And3();
        WritesVcard();
        ReadsCalendar();
        WritesCalendar();
        Rejections();
        LimitBoundaries();
        ReviewRegressions();
        Robustness();
        RegistryRoutes();
    } catch (const std::exception& error) { std::fprintf(stderr, "FAILED: %s\n", error.what()); return 1; }
    std::printf("vCard and iCalendar checks passed: %u\n", checks);
    return 0;
}
