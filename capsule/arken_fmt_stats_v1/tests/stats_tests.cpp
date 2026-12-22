#include "arken_fmt_stats_v1/stats.hpp"
#include "../src/dates.hpp"
#include "../src/samples.hpp"
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace {
namespace stats = arken::fmt::stats;
namespace registry = arken::file_conversion::v1::registry;
namespace detail = arken::fmt::stats::detail;
using stats::Error;
using stats::Format;
using stats::tabular::CellKind;
using File = std::vector<std::byte>;
unsigned long checks = 0;
void Check(bool ok, const std::string& what) { ++checks; if (!ok) throw std::runtime_error(what); }
void Fails(const stats::DecodeResult& result, Error error, const std::string& what) {
    Check(result.error == error, what + ": got " + std::string(stats::ErrorCode(result.error)));
    Check(result.table.rows.empty() && result.table.columns == 0 && result.report.rows == 0, what + ": failure carries a table");
}
Format FormatOf(std::string_view id) {
    if (id == "sav") return Format::sav;
    if (id == "por") return Format::por;
    if (id == "dta") return Format::dta;
    if (id == "sas7bdat") return Format::sas7bdat;
    if (id == "xpt") return Format::xpt;
    throw std::runtime_error("unknown format");
}
std::string Json(std::string_view text) {
    std::string out = "\"";
    char escape[8];
    for (const char c : text) {
        if (c == '"' || c == '\\') { out += '\\'; out += c; }
        else if (static_cast<unsigned char>(c) < 0x20) {
            std::snprintf(escape, sizeof(escape), "\\u%04x", static_cast<unsigned>(c));
            out += escape;
        } else out += c;
    }
    return out + "\"";
}
// One line per row: [[kind, value, formatted], ...]
std::string Dump(const stats::tabular::Table& table) {
    static const char* kinds[] = {"empty", "text", "number", "boolean", "date", "error"};
    std::string out;
    for (const auto& row : table.rows) {
        out += '[';
        for (std::size_t i = 0; i < row.size(); ++i) {
            if (i) out += ',';
            out += std::string("[\"") + kinds[static_cast<int>(row[i].kind)] + "\"," + Json(row[i].value) + "," + Json(row[i].formatted) + "]";
        }
        out += "]\n";
    }
    return out;
}
detail::SampleFile Sample(std::string_view format, std::string_view name) {
    for (auto& sample : detail::Samples())
        if (sample.format == format && sample.name == name) return sample;
    throw std::runtime_error("sample missing");
}
bool Rectangular(const stats::DecodeResult& result) {
    if (result.table.rows.size() != result.report.rows + 1) return false;
    for (const auto& row : result.table.rows)
        if (row.size() != result.table.columns) return false;
    return true;
}
// Offset of a byte pattern, for edits of known samples.
std::size_t Find(const File& file, std::string_view text, std::size_t from = 0) {
    const std::string_view all(reinterpret_cast<const char*>(file.data()), file.size());
    const auto at = all.find(text, from);
    if (at == std::string_view::npos) throw std::runtime_error("pattern not found: " + std::string(text));
    return at;
}
void Put(File& file, std::size_t at, std::string_view text) { std::memcpy(file.data() + at, text.data(), text.size()); }
void PutLe(File& file, std::size_t at, std::uint64_t value, int bytes) {
    for (int i = 0; i < bytes; ++i) file[at + static_cast<std::size_t>(i)] = static_cast<std::byte>(value >> (8 * i));
}

void SamplesDecode() {
    for (const auto& sample : detail::Samples()) {
        const auto what = sample.format + "/" + sample.name;
        const auto format = FormatOf(sample.format);
        Check(stats::Recognize(format, sample.bytes), what + ": not recognised");
        for (const auto other : {Format::sav, Format::por, Format::dta, Format::sas7bdat, Format::xpt})
            if (other != format) {
                Check(!stats::Recognize(other, sample.bytes), what + ": recognised as another format");
                Fails(stats::Decode(other, sample.bytes), Error::wrong_magic, what + ": decoded as another format");
            }
        const auto result = stats::Decode(format, sample.bytes);
        Check(bool(result), what + ": " + std::string(stats::ErrorCode(result.error)));
        Check(Rectangular(result) && result.report.rows == 3, what + ": shape");
        Check(Dump(stats::Decode(format, sample.bytes).table) == Dump(result.table), what + ": not deterministic");
        std::string expected;
        if (sample.format == "sas7bdat")
            expected = "[[\"text\",\"ID\",\"\"],[\"text\",\"NAME\",\"\"],[\"text\",\"DAY\",\"\"]]\n"
                "[[\"number\",\"0.5\",\"\"],[\"text\",\"Ana\",\"\"],[\"date\",\"2020-01-01\",\"21915\"]]\n"
                "[[\"number\",\"1.5\",\"\"],[\"text\",\"Jos\xc3\xa9\",\"\"],[\"date\",\"2020-01-02\",\"21916\"]]\n"
                "[[\"number\",\"2.5\",\"\"],[\"empty\",\"\",\"\"],[\"empty\",\"\",\"\"]]\n";
        else {
            const bool upper = sample.format == "por", unnamed = sample.name == "uncompressed";
            const bool spss = sample.format == "sav" || upper;
            const auto column = [&](const char* low, const char* high) {
                return std::string("[\"text\",\"") + (upper ? high : low) + "\",\"\"]";
            };
            const auto text = [&](const char* value) { return unnamed ? std::string() : std::string(",[\"text\",\"") + value + "\",\"\"]"; };
            expected = "[" + column("id", "ID") + (unnamed ? "" : "," + column("name", "NAME")) + "," + column("sex", "SEX") + "," + column("day", "DAY") + "]\n"
                "[[\"number\",\"1\",\"\"]" + text("Ana") + ",[\"number\",\"1\",\"\"],[\"date\",\"2020-01-01\",\"" + (spss ? "13797216000" : "21915") + "\"]]\n"
                "[[\"number\",\"2.5\",\"\"]" + text(upper || sample.name == "format-113" ? "Jose" : "Jos\xc3\xa9") + ",[\"number\",\"2\",\"\"],[\"date\",\"1999-12-31\",\"" + (spss ? "13165977600" : "14609") + "\"]]\n"
                "[[\"empty\",\"\",\"\"]" + (unnamed ? "" : ",[\"empty\",\"\",\"\"]") + ",[\"number\",\"1\",\"\"],[\"empty\",\"\",\"\"]]\n";
        }
        Check(Dump(result.table) == expected, what + ": unexpected table\n" + Dump(result.table));
        const bool sas = sample.format == "sas7bdat";
        Check(result.report.dates == 2 && result.report.systemMissing + result.report.taggedMissing == (sas ? 1u : 2u), what + ": report");
    }
}
void OptionsApply() {
    stats::Options options;
    options.headerLabels = true;
    auto result = stats::Decode(Format::sas7bdat, Sample("sas7bdat", "uncompressed").bytes, options);
    Check(result.table.rows[0][0].value == "ID" && result.table.rows[0][1].value == "Full name", "label header");
    options = {};
    options.valueLabels = true;
    for (const auto& [format, name] : {std::pair{"sav", "compressed-labels"}, {"sav", "uncompressed"}, {"dta", "format-118"}, {"dta", "format-113"}}) {
        result = stats::Decode(FormatOf(format), Sample(format, name).bytes, options);
        Check(bool(result) && result.report.valueLabelSets == 1 && result.report.valueLabels == 2 && result.report.labelledColumns == 1
            && result.report.labelledCells == 3, std::string(name) + ": label report");
        const auto column = result.table.columns - 2;
        Check(result.table.rows[1][column].value == "male" && result.table.rows[2][column].value == "female"
            && result.table.rows[2][column].formatted == "2" && result.table.rows[2][column].kind == CellKind::text, std::string(name) + ": labels");
    }
    options = {};
    options.encoding = "windows-1251";
    result = stats::Decode(Format::sav, Sample("sav", "compressed-labels").bytes, options);
    Check(bool(result) && result.table.rows[2][1].value == "Jos\xd0\x93\xc2\xa9" && result.report.encoding == "WINDOWS-1251", "encoding override");
    options.encoding = "../../etc/passwd";
    Fails(stats::Decode(Format::sav, Sample("sav", "uncompressed").bytes, options), Error::invalid_options, "unknown encoding");
    options.encoding = "utf-8";
    Fails(stats::Decode(Format::por, Sample("por", "portable").bytes, options), Error::invalid_options, "por encoding");
    options = {};
    options.dataset = 2;
    Fails(stats::Decode(Format::sav, Sample("sav", "uncompressed").bytes, options), Error::invalid_options, "sav dataset");
    Fails(stats::Decode(Format::xpt, Sample("xpt", "version-5").bytes, options), Error::dataset_not_found, "missing dataset");
}
// A little-endian Stata format 105 file with one double variable "x".
File Stata105(const std::vector<double>& values) {
    std::string raw("\x69\x02\x01\x00\x01\x00", 6);
    raw += static_cast<char>(values.size());
    raw.append(3 + 32 + 18, '\0'); // count, dataset label, time stamp
    raw += 'd';
    for (const auto& [text, width] : {std::pair{"x", 9}, {"", 4}, {"%9.0g", 12}, {"", 9}, {"", 32}, {"", 3}}) { // names, sort, formats, label names, labels, end of notes
        std::string field(text);
        field.resize(static_cast<std::size_t>(width));
        raw += field;
    }
    File file(raw.size() + 8 * values.size());
    Put(file, 0, raw);
    for (std::size_t i = 0; i < values.size(); ++i) PutLe(file, raw.size() + 8 * i, std::bit_cast<std::uint64_t>(values[i]), 8);
    return file;
}
void Numbers() {
    // Plain digits in the everyday range; 2^333 is the missing double up to format 105.
    const auto result = stats::Decode(Format::dta, Stata105({100000, -2000000, 0.0001, 1e15, 0x1p333, 1e-5, 123456.5}));
    Check(bool(result), "format 105: " + std::string(stats::ErrorCode(result.error)));
    std::string seen;
    for (const auto& row : result.table.rows) seen += row[0].value + ";";
    Check(seen == "x;100000;-2000000;0.0001;1e+15;;1e-05;123456.5;", "format 105 numbers: " + seen);
    Check(result.table.rows[5][0].kind == CellKind::empty && result.report.systemMissing == 1, "format 105 missing double");
    // A code of -0 carries the label of 0. The file ends with three rows of id, sex and day.
    auto file = Sample("sav", "uncompressed").bytes;
    PutLe(file, Find(file, "\x04male") - 8, 0, 8);
    PutLe(file, file.size() - 64, 0x8000000000000000ull, 8);
    stats::Options options;
    options.valueLabels = true;
    const auto labelled = stats::Decode(Format::sav, file, options);
    Check(bool(labelled) && labelled.table.rows[1][1].value == "male" && labelled.table.rows[1][1].formatted == "-0", "label of -0");
}
void Transport() {
    // Two members: the second is the first again with another first value.
    const auto one = Sample("xpt", "version-5").bytes;
    auto library = one;
    library.insert(library.end(), one.begin() + 240, one.end());
    const auto single = stats::Decode(Format::xpt, one);
    stats::Options options;
    auto result = stats::Decode(Format::xpt, library);
    Check(bool(result) && result.report.datasets == 2 && result.report.rows == 3 && Dump(result.table) == Dump(single.table), "first member");
    options.dataset = 2;
    result = stats::Decode(Format::xpt, library, options);
    Check(bool(result) && result.report.selectedDataset == 2 && Dump(result.table) == Dump(single.table), "second member");
    options.dataset = 3;
    Fails(stats::Decode(Format::xpt, library, options), Error::dataset_not_found, "third member");
    // No declared encoding: bytes that are not UTF-8 are read as windows-1252 and counted.
    auto legacy = one;
    const auto at = Find(legacy, "Jos\xc3\xa9");
    Put(legacy, at, "Jos\xe9 ");
    result = stats::Decode(Format::xpt, legacy);
    Check(bool(result) && result.table.rows[2][1].value == "Jos\xc3\xa9" && result.report.assumedEncodingStrings == 1, "assumed encoding");
    options = {};
    options.encoding = "windows-1252";
    result = stats::Decode(Format::xpt, legacy, options);
    Check(bool(result) && result.table.rows[2][1].value == "Jos\xc3\xa9" && result.report.assumedEncodingStrings == 0, "declared encoding");
    // A cut inside the last record leaves data that is not padding.
    auto cut = one;
    cut.resize(Find(cut, "Jos\xc3\xa9") + 2);
    Fails(stats::Decode(Format::xpt, cut), Error::truncated, "xpt cut inside a row");
    // The format is made of 80-byte records: another length is a cut, wherever it falls.
    for (std::size_t less = 1; less < 80; ++less) {
        cut = one;
        cut.resize(one.size() - less);
        Fails(stats::Decode(Format::xpt, cut), Error::truncated, "xpt cut inside a record");
    }
    // Blanks: padding is not counted as rows, nor are rows that version 8 counts.
    auto padded = one;
    padded.resize(padded.size() + 160, std::byte{' '});
    Check(stats::Decode(Format::xpt, one).report.blankTailRows == 0, "padding is no row");
    Check(stats::Decode(Format::xpt, padded).report.blankTailRows > 0, "blank rows at the end are reported");
    padded = Sample("xpt", "version-8").bytes;
    padded.resize(padded.size() + 160, std::byte{' '});
    Check(stats::Decode(Format::xpt, padded).report.blankTailRows == 0, "version 8 states its rows");
    File cport(200, std::byte{' '});
    Put(cport, 0, "**COMPRESSED** **COMPRESSED**");
    Fails(stats::Decode(Format::xpt, cport), Error::unsupported_variant, "cport");
}
void Dates() {
    using T = detail::Temporal;
    const auto render = [](T kind, double value) { std::string out; return detail::RenderTemporal(kind, value, out) ? out : std::string("-"); };
    const struct { T kind; double value; const char* text; } cases[] = {
        {T::spss_date, 0, "1582-10-14"}, {T::spss_date, 86400, "1582-10-15"}, {T::spss_date, 13797216000, "2020-01-01"},
        {T::spss_date, 13797216000 + 3600, "2020-01-01T01:00:00"}, {T::spss_datetime, 13797216000, "2020-01-01T00:00:00"},
        {T::spss_datetime, 13797216000.123, "2020-01-01T00:00:00.123"}, {T::spss_datetime, -86400, "1582-10-13T00:00:00"},
        {T::seconds, 0, "00:00:00"}, {T::seconds, 86399.5, "23:59:59.5"}, {T::seconds, 86400, "-"}, {T::seconds, -1, "-"},
        {T::stata_days, 0, "1960-01-01"}, {T::stata_days, -1, "1959-12-31"}, {T::stata_days, 59, "1960-02-29"},
        {T::stata_days, 21915.5, "2020-01-01T12:00:00"}, {T::stata_days, 2936549, "9999-12-31"}, {T::stata_days, 2936550, "-"},
        {T::stata_days, -715510, "-"}, {T::stata_days, -715509, "0001-01-01"},
        {T::stata_milliseconds, 1893456000000, "2020-01-01T00:00:00"}, {T::stata_milliseconds, 1893456000001, "2020-01-01T00:00:00.001"},
        {T::stata_milliseconds, -1, "1959-12-31T23:59:59.999"},
        // Stata: clock("2016-12-31 23:59:59") + 1000 is the leap second in %tC; %tC runs 27 s ahead after it.
        {T::stata_milliseconds_utc, 1893456000000 + 27000, "2020-01-01T00:00:00"},
        {T::stata_milliseconds_utc, 1798848000000 + 26000, "2016-12-31T23:59:60"},
        {T::stata_milliseconds_utc, 1798848000000 + 25000, "2016-12-31T23:59:59"},
        {T::stata_milliseconds_utc, 1798848000000 + 27000, "2017-01-01T00:00:00"}, {T::stata_milliseconds_utc, 0, "1960-01-01T00:00:00"},
        {T::stata_weeks, 0, "1960-01-01"}, {T::stata_weeks, 3130, "2020-03-11"}, {T::stata_months, 720, "2020-01-01"}, {T::stata_months, -1, "1959-12-01"},
        {T::stata_quarters, 243, "2020-10-01"}, {T::stata_halves, 121, "2020-07-01"}, {T::stata_months, 0.5, "-"}, {T::stata_business, 1, "-"},
        {T::sas_date, 21915, "2020-01-01"}, {T::sas_datetime, 1893456000, "2020-01-01T00:00:00"}, {T::sas_datetime, 1893456000.25, "2020-01-01T00:00:00.25"},
        {T::sas_time_of_datetime, 60, "00:01:00"}, {T::sas_time_of_datetime, 1893456060, "2020-01-01T00:01:00"},
        {T::sas_datetime, 1e300, "-"}, {T::sas_date, -1e300, "-"}, {T::sas_datetime, 1e14, "-"}};
    for (const auto& c : cases)
        Check(render(c.kind, c.value) == c.text, std::string("date: expected ") + c.text + " got " + render(c.kind, c.value));
    const struct { T kind; const char* spss; } spss[] = {{T::spss_date, "DATE11"}, {T::spss_date, "ADATE10"}, {T::spss_date, "JDATE7"},
        {T::spss_datetime, "DATETIME20"}, {T::spss_datetime, "YMDHMS19.2"}, {T::seconds, "TIME8"}, {T::seconds, "DTIME11.2"}, {T::none, "F8.2"},
        {T::none, "WKDAY9"}, {T::none, "MONTH9"}, {T::none, "A10"}, {T::spss_date, "MOYR8"}, {T::none, ""}};
    for (const auto& c : spss) Check(detail::ClassifySpss(c.spss) == c.kind, std::string("SPSS format ") + c.spss);
    const struct { T kind; const char* stata; } stata[] = {{T::stata_days, "%td"}, {T::stata_days, "%-tdD_m_Y"}, {T::stata_days, "%d"}, {T::stata_days, "%dN/D/Y"},
        {T::stata_milliseconds, "%tcHH:MM"}, {T::stata_milliseconds_utc, "%tC"}, {T::stata_weeks, "%tw"}, {T::stata_months, "%tm"}, {T::stata_quarters, "%tq"},
        {T::stata_halves, "%th"}, {T::none, "%ty"}, {T::stata_business, "%tbnyse"}, {T::none, "%9.0g"}, {T::none, "%-20s"}, {T::none, "%"}, {T::none, ""}};
    for (const auto& c : stata) Check(detail::ClassifyStata(c.stata) == c.kind, std::string("Stata format ") + c.stata);
    const struct { T kind; const char* sas; } sas[] = {{T::sas_date, "DATE9."}, {T::sas_date, "DATE9"}, {T::sas_date, "YYMMDD10."}, {T::sas_date, "ddmmyyb10."},
        {T::sas_date, "E8601DA."}, {T::sas_date, "MONYY7"}, {T::sas_date, "YYMMDDN8."}, {T::sas_datetime, "DATETIME22.3"}, {T::sas_datetime, "E8601DT26.6"},
        {T::sas_datetime, "NLDATM21."}, {T::sas_date, "NLDATE20."}, {T::seconds, "TIME8."}, {T::seconds, "HHMM."}, {T::sas_time_of_datetime, "TOD5."},
        {T::none, "BEST12."}, {T::none, "8.2"}, {T::none, "$CHAR10."}, {T::none, "COMMA9.2"}, {T::none, "DATEX."}, {T::none, "TIMELY."}, {T::none, ""}};
    for (const auto& c : sas) Check(detail::ClassifySas(c.sas) == c.kind, std::string("SAS format ") + c.sas);
}
void Rejections() {
    for (const auto format : {Format::sav, Format::por, Format::dta, Format::sas7bdat, Format::xpt}) {
        Fails(stats::Decode(format, {}), Error::wrong_magic, "empty source");
        Fails(stats::Decode(format, File(4096, std::byte{0x41})), Error::wrong_magic, "letters");
        Fails(stats::Decode(format, File(4096, std::byte{0})), Error::wrong_magic, "zeros");
    }
    auto file = Sample("sav", "uncompressed").bytes;
    Put(file, 0, "$FL3");
    Fails(stats::Decode(Format::sav, file), Error::unsupported_variant, "zsav");
    file = Sample("sav", "uncompressed").bytes;
    PutLe(file, 72, 2, 4);
    Fails(stats::Decode(Format::sav, file), Error::unsupported_compression, "sav compression 2");
    PutLe(file, 72, 0, 4);
    PutLe(file, 80, 1'000'000'000, 4); // cases
    Fails(stats::Decode(Format::sav, file), Error::row_limit, "sav absurd row count");
    PutLe(file, 80, 4, 4);
    Fails(stats::Decode(Format::sav, file), Error::truncated, "sav one row too many");
    PutLe(file, 80, 0xffffffff, 4); // unknown
    auto result = stats::Decode(Format::sav, file);
    Check(bool(result) && result.report.rows == 3, "sav unknown row count");
    file.pop_back();
    Fails(stats::Decode(Format::sav, file), Error::truncated, "sav unknown row count, cut row");

    file = Sample("sas7bdat", "uncompressed").bytes;
    file[15] = std::byte{0x63};
    Fails(stats::Decode(Format::sas7bdat, file), Error::unsupported_variant, "sas catalog");
    file = Sample("sas7bdat", "uncompressed").bytes;
    file[70] = std::byte{0xfe}; // no such encoding, and a name beyond ASCII
    Fails(stats::Decode(Format::sas7bdat, file), Error::unsupported_encoding, "sas unknown encoding");
    Put(file, Find(file, "Jos\xc3\xa9"), "Jose ");
    result = stats::Decode(Format::sas7bdat, file);
    Check(bool(result) && result.table.rows[2][1].value == "Jose" && result.report.encoding == "US-ASCII", "sas unknown encoding, plain ASCII");
    file = Sample("dta", "format-113").bytes;
    file[0] = std::byte{112};
    Fails(stats::Decode(Format::dta, file), Error::unsupported_version, "dta 112");
    file[0] = std::byte{103};
    Fails(stats::Decode(Format::dta, file), Error::unsupported_version, "dta 103");
    file = Sample("dta", "format-113").bytes;
    PutLe(file, 6, 0x7fffffff, 4);
    Fails(stats::Decode(Format::dta, file), Error::row_limit, "dta absurd row count");
    file = Sample("dta", "format-118").bytes;
    Put(file, Find(file, "<release>118") + 9, "120");
    Fails(stats::Decode(Format::dta, file), Error::unsupported_version, "dta 120");
    file = Sample("dta", "format-118").bytes;
    PutLe(file, Find(file, "<K>") + 3, 0xffff, 2);
    Fails(stats::Decode(Format::dta, file), Error::malformed, "dta absurd variable count");
    file = Sample("dta", "format-118").bytes;
    file[Find(file, "</K><N>") + 7 + 7] = std::byte{0x80};
    Fails(stats::Decode(Format::dta, file), Error::malformed, "dta negative row count");
}
void LimitsHold() {
    for (const auto& sample : detail::Samples()) {
        const auto format = FormatOf(sample.format);
        const auto full = stats::Decode(format, sample.bytes);
        const auto columns = full.report.columns;
        std::uint64_t text = 0, longest = 0;
        for (const auto& row : full.table.rows)
            for (const auto& cell : row) {
                text += cell.value.size() + cell.formatted.size();
                longest = std::max<std::uint64_t>(longest, cell.value.size() + cell.formatted.size());
            }
        const auto bound = [&](std::uint64_t stats::Limits::*field, std::uint64_t exact, Error error, const char* what) {
            stats::Limits limits;
            limits.*field = exact;
            Check(bool(stats::Decode(format, sample.bytes, {}, limits)), sample.format + ": at the " + what);
            limits.*field = exact - 1;
            Fails(stats::Decode(format, sample.bytes, {}, limits), error, sample.format + ": beyond the " + what);
        };
        bound(&stats::Limits::maximumSourceBytes, sample.bytes.size(), Error::source_limit, "source limit");
        bound(&stats::Limits::maximumRows, 3, Error::row_limit, "row limit");
        bound(&stats::Limits::maximumColumns, columns, Error::column_limit, "column limit");
        bound(&stats::Limits::maximumCells, 4 * columns, Error::cell_limit, "cell limit");
        bound(&stats::Limits::maximumCellBytes, longest, Error::cell_size_limit, "cell size limit");
        bound(&stats::Limits::maximumTextBytes, text, Error::text_limit, "text limit");
        if (full.report.valueLabels)
            bound(&stats::Limits::maximumValueLabels, full.report.valueLabels, Error::value_label_limit, "value label limit");
        if (sample.format == "sas7bdat" || sample.format == "sav") {
            stats::Limits limits;
            limits.maximumExpandedBytes = 30;
            Fails(stats::Decode(format, sample.bytes, {}, limits), Error::work_limit, sample.format + ": expansion limit");
        }
    }
}
void Truncation() {
    for (const auto& sample : detail::Samples()) {
        const auto format = FormatOf(sample.format);
        const auto full = stats::Decode(format, sample.bytes);
        std::size_t accepted = 0;
        for (std::size_t cut = 0; cut < sample.bytes.size(); ++cut) {
            const File part(sample.bytes.begin(), sample.bytes.begin() + static_cast<std::ptrdiff_t>(cut)); // exact heap block, for ASan
            const auto result = stats::Decode(format, part);
            ++checks;
            if (!result) {
                if (!result.table.rows.empty()) throw std::runtime_error("partial table");
                continue;
            }
            ++accepted;
            // Only two kinds of cut may pass: the padding or end mark after complete data, and, where the
            // format states no row count (xpt) or no end of its label section (old dta), a clean boundary.
            const auto a = Dump(result.table), b = Dump(full.table);
            if (a != b && !(sample.format == "xpt" && b.starts_with(a)))
                throw std::runtime_error(sample.format + "/" + sample.name + ": a cut at " + std::to_string(cut) + " was accepted");
        }
        if (sample.format == "sas7bdat") {
            // One more, empty page: the header counts it, so a cut inside it is still a cut.
            auto file = sample.bytes;
            const std::size_t page = 4096;
            file.resize(file.size() + page);
            PutLe(file, 204, (file.size() - 8192) / page, 4); // after an 8,192-byte header
            Check(bool(stats::Decode(format, file)), sample.name + ": an empty last page");
            file.resize(file.size() - 1);
            Fails(stats::Decode(format, file), Error::truncated, sample.name + ": cut in an empty last page");
        }
        Check(accepted == 0 || sample.format == "por" || sample.format == "xpt" || sample.name == "compressed-labels" || sample.name == "format-113",
              sample.format + "/" + sample.name + ": " + std::to_string(accepted) + " cuts accepted");
    }
}
void Mutations(const std::vector<detail::SampleFile>& files, unsigned perSample) {
    std::uint64_t seed = 0x9e3779b97f4a7c15ull;
    const auto next = [&] { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return seed; };
    stats::Options labels;
    labels.valueLabels = true;
    stats::Limits limits; // small, so that a mutated count costs little
    limits.maximumRows = 20000; limits.maximumCells = 100000; limits.maximumExpandedBytes = 16 << 20;
    unsigned long accepted = 0, rejected = 0;
    for (const auto& sample : files) {
        const auto format = FormatOf(sample.format);
        // Most of a SAS file is unused page space: aim where the bytes are.
        std::vector<std::size_t> used;
        for (std::size_t i = 0; i < sample.bytes.size(); ++i)
            if (sample.bytes[i] != std::byte{0}) for (std::size_t j = i ? i - 1 : i; j < std::min(i + 3, sample.bytes.size()); ++j) used.push_back(j);
        for (unsigned round = 0; round < perSample; ++round) {
            auto file = sample.bytes;
            const auto edits = 1 + next() % 4;
            for (std::uint64_t e = 0; e < edits; ++e) {
                const auto at = used[next() % used.size()];
                switch (next() % 6) {
                    case 0: file[at] = static_cast<std::byte>(next()); break;
                    case 1: file[at] ^= static_cast<std::byte>(1u << (next() % 8)); break;
                    case 2: file[at] = std::byte{0xff}; break;
                    case 3: file[at] = std::byte{0}; break;
                    case 4: for (std::size_t i = at; i < std::min(at + 4, file.size()); ++i) file[i] = static_cast<std::byte>(next() % 2 ? 0xff : next()); break;
                    default: {
                        const auto from = used[next() % used.size()], count = static_cast<std::size_t>(next() % 24);
                        for (std::size_t i = 0; i < count && at + i < file.size() && from + i < file.size(); ++i) file[at + i] = sample.bytes[from + i];
                    }
                }
            }
            if (next() % 16 == 0) file.resize(next() % file.size());
            file.shrink_to_fit();
            const auto result = stats::Decode(format, file, round % 2 ? labels : stats::Options{}, limits);
            ++checks;
            if (result) {
                ++accepted;
                if (!Rectangular(result)) throw std::runtime_error("mutated file gave a ragged table");
            } else {
                ++rejected;
                if (!result.table.rows.empty()) throw std::runtime_error("mutated file gave a partial table");
            }
        }
    }
    std::printf("mutations: %lu rejected, %lu accepted\n", rejected, accepted);
}
void Registry() {
    registry::Registry formats;
    arken_fmt_stats_register(formats);
    // A test-only target, so that every sample runs through the registry's own route.
    registry::FormatInfo dump;
    dump.id = "dump"; dump.name = "Dump"; dump.family = "table"; dump.extensions = {"dump"}; dump.mediaType = "text/plain";
    formats.addFormat(dump);
    registry::Encoder encoder;
    encoder.format = "dump"; encoder.model = std::string(registry::kind::table);
    encoder.run = [](const registry::Model& model, const registry::Options&, const registry::Limits&) {
        registry::Encoded out;
        const auto text = Dump(registry::ModelAs<stats::tabular::Table>(model));
        for (const char c : text) out.bytes.push_back(static_cast<std::byte>(c));
        return out;
    };
    formats.addEncoder(encoder);
    for (const char* id : {"sav", "por", "dta", "sas7bdat", "xpt"}) {
        Check(formats.format(id) && formats.formatForFileName(std::string("Study.") + id) == formats.format(id), "format lookup");
        Check(formats.format(id)->family == "table" && !formats.format(id)->mediaType.empty(), "format info");
    }
    Check(formats.samples().size() == 9, "samples");
    for (const auto& sample : formats.samples()) {
        const auto converted = formats.convert(sample.format, "dump", sample.bytes);
        Check(bool(converted) && converted.route == "decode:table:encode" && !converted.report.empty(), sample.format + ": registry route");
        Check(formats.format(sample.format)->sniff(sample.bytes), "sniff rejected its sample");
        for (const auto& decoder : formats.decoders()) {
            if (decoder.format != sample.format) continue;
            for (const auto& option : decoder.options) {
                registry::Options options;
                options.set(option.name, option.defaultValue);
                const auto same = formats.convert(sample.format, "dump", sample.bytes, options);
                Check(bool(same) && same.bytes == converted.bytes, sample.format + ": default of " + option.name);
                options.set(option.name, "nonsense");
                Check(formats.convert(sample.format, "dump", sample.bytes, options).failure->code == "invalid_options", option.name + ": nonsense accepted");
            }
        }
    }
    registry::Options options;
    options.set("value_labels", "true");
    Check(formats.convert("sas7bdat", "dump", Sample("sas7bdat", "uncompressed").bytes, options).failure->code == "invalid_options", "SAS value labels");
    registry::Limits limits;
    limits.maximumItems = 2;
    Check(formats.convert("sav", "dump", Sample("sav", "uncompressed").bytes, {}, limits).failure->code == "row_limit", "registry item limit");
}
File Load(const char* path) {
    std::ifstream in(path, std::ios::binary);
    const std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    File file(raw.size());
    if (!raw.empty()) std::memcpy(file.data(), raw.data(), raw.size());
    return file;
}
int RunDump(int argc, char** argv) {
    if (argc < 4) return 2;
    const File file = Load(argv[3]);
    stats::Options options;
    for (int i = 4; i < argc; ++i) {
        const std::string_view argument(argv[i]);
        if (argument == "labels") options.valueLabels = true;
        else if (argument == "header") options.headerLabels = true;
        else if (argument.starts_with("encoding=")) options.encoding = argument.substr(9);
        else if (argument.starts_with("dataset=")) options.dataset = static_cast<std::uint32_t>(std::atoi(argv[i] + 8));
    }
    const auto result = stats::Decode(FormatOf(argv[2]), file, options);
    if (!result) { std::printf("%s\n", std::string(stats::ErrorCode(result.error)).c_str()); return 3; }
    const auto& r = result.report;
    std::printf("{\"encoding\":%s,\"version\":%d,\"system_missing\":%llu,\"tagged_missing\":%llu,\"user_missing\":%llu,\"dates\":%llu,\"left\":%llu,\"labels\":%llu,"
        "\"notes\":%llu,\"dropped\":%llu,\"deleted\":%llu,\"assumed\":%llu,\"repaired\":%llu,\"binary\":%llu,\"datasets\":%llu,\"blank_tail\":%llu}\n%s",
        Json(r.encoding).c_str(), r.formatVersion, static_cast<unsigned long long>(r.systemMissing), static_cast<unsigned long long>(r.taggedMissing),
        static_cast<unsigned long long>(r.userMissingKept), static_cast<unsigned long long>(r.dates), static_cast<unsigned long long>(r.datesLeftNumeric),
        static_cast<unsigned long long>(r.valueLabels), static_cast<unsigned long long>(r.notes), static_cast<unsigned long long>(r.droppedRecords),
        static_cast<unsigned long long>(r.deletedRows), static_cast<unsigned long long>(r.assumedEncodingStrings), static_cast<unsigned long long>(r.repairedStrings),
        static_cast<unsigned long long>(r.binaryStrings), static_cast<unsigned long long>(r.datasets), static_cast<unsigned long long>(r.blankTailRows), Dump(result.table).c_str());
    return 0;
}
// pyreadstat and pandas write files now and read the same values. Skipped, and said so, where
// they are not installed: they are oracles, never dependencies.
void Oracle(const char* self) {
    std::fflush(stdout);
    if (std::system("python3 -c 'import pyreadstat, pandas' >/dev/null 2>&1") != 0) {
        std::printf("oracle: skipped (python3 with pyreadstat and pandas is not installed)\n");
        return;
    }
    const std::string command = "python3 '" ARKEN_FMT_CAPSULE_DIR "/tests/oracle.py' '" + std::string(self) + "'";
    Check(std::system(command.c_str()) == 0, "the oracle disagrees");
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(stats::revision).c_str()); return 0; }
    try {
        if (argc > 1 && !std::strcmp(argv[1], "--dump")) return RunDump(argc, argv);
        // --mutations COUNT [FILE...]: a longer sweep over the samples or over given files.
        if (argc > 2 && !std::strcmp(argv[1], "--mutations")) {
            std::vector<detail::SampleFile> files;
            for (int i = 3; i < argc; ++i) {
                const std::string path(argv[i]);
                files.push_back({path.substr(path.rfind('.') + 1), path, Load(argv[i])});
            }
            Mutations(files.empty() ? detail::Samples() : files, static_cast<unsigned>(std::atoi(argv[2])));
            return 0;
        }
        SamplesDecode(); OptionsApply(); Numbers(); Transport(); Dates(); Rejections(); LimitsHold(); Truncation(); Mutations(detail::Samples(), 4000); Registry();
        Oracle(argv[0]);
    } catch (const std::exception& error) { std::fprintf(stderr, "FAILED: %s\n", error.what()); return 1; }
    std::printf("Statistical format checks passed: %lu\n", checks);
    return 0;
}
