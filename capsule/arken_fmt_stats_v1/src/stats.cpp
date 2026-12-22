#include "arken_fmt_stats_v1/stats.hpp"
#include "arken_format_contract_v1/number_text.hpp"
#include "dates.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstring>
#include <iterator>
#include <limits>
#include <memory>
#include <unordered_map>
#include <unordered_set>

#include <readstat.h>

namespace arken::fmt::stats {
namespace {
using Bytes = std::span<const std::byte>;
using detail::Temporal;
using tabular::CellKind;
using tabular::TableCell;

constexpr std::array<std::string_view, 31> encodings = {"utf-8", "us-ascii", "windows-1250", "windows-1251", "windows-1252",
    "windows-1253", "windows-1254", "windows-1255", "windows-1256", "windows-1257", "windows-1258", "windows-874",
    "iso-8859-1", "iso-8859-2", "iso-8859-5", "iso-8859-7", "iso-8859-9", "iso-8859-15", "cp437", "cp850", "cp852", "cp866",
    "macintosh", "koi8-r", "koi8-u", "shift_jis", "euc-jp", "euc-kr", "big5", "gbk", "gb18030"};

std::string_view View(Bytes bytes) { return {reinterpret_cast<const char*>(bytes.data()), bytes.size()}; }
bool StartsWith(std::string_view text, std::string_view prefix) { return text.substr(0, prefix.size()) == prefix; }

// ---- source access -----------------------------------------------------------------------
// The only input ReadStat has. A transport library with several members is presented as its
// 240-byte library header followed by the selected member.
struct Source {
    std::string_view head, body;
    std::uint64_t at = 0;
    std::uint64_t budget = 0; // total bytes the reader may ask for, against repeated re-reading
    bool exhausted = false;
    [[nodiscard]] std::uint64_t size() const noexcept { return head.size() + body.size(); }
};
int OnOpen(const char*, void*) { return 0; }
int OnClose(void*) { return 0; }
readstat_off_t OnSeek(readstat_off_t offset, readstat_io_flags_t whence, void* context) {
    auto& source = *static_cast<Source*>(context);
    const auto size = static_cast<std::int64_t>(source.size());
    const std::int64_t base = whence == READSTAT_SEEK_SET ? 0
        : whence == READSTAT_SEEK_CUR ? static_cast<std::int64_t>(source.at) : size;
    if (offset < -base || offset > size - base) return -1; // never outside the source
    source.at = static_cast<std::uint64_t>(base + offset);
    return static_cast<readstat_off_t>(source.at);
}
ssize_t OnRead(void* target, std::size_t count, void* context) {
    auto& source = *static_cast<Source*>(context);
    const std::size_t wanted = static_cast<std::size_t>(std::min<std::uint64_t>(count, source.size() - source.at));
    if (wanted > source.budget) {
        source.exhausted = true;
        return 0;
    }
    source.budget -= wanted;
    std::size_t done = 0;
    if (source.at < source.head.size()) {
        done = std::min<std::size_t>(wanted, source.head.size() - static_cast<std::size_t>(source.at));
        std::memcpy(target, source.head.data() + source.at, done);
    }
    if (done < wanted)
        std::memcpy(static_cast<char*>(target) + done, source.body.data() + (source.at + done - source.head.size()), wanted - done);
    source.at += wanted;
    return static_cast<ssize_t>(wanted);
}
readstat_error_t OnUpdate(long, readstat_progress_handler, void*, void*) { return READSTAT_OK; }

// ---- text --------------------------------------------------------------------------------
// Length of the longest valid UTF-8 prefix; `cut` is set when the rest is one sequence that
// the end of the text interrupts.
std::size_t ValidUtf8(std::string_view text, bool& cut) {
    cut = false;
    std::size_t at = 0;
    while (at < text.size()) {
        const auto lead = static_cast<unsigned char>(text[at]);
        if (lead < 0x80) { ++at; continue; }
        const std::size_t length = lead >= 0xc2 && lead <= 0xdf ? 2 : lead >= 0xe0 && lead <= 0xef ? 3
            : lead >= 0xf0 && lead <= 0xf4 ? 4 : 0;
        if (length == 0) return at;
        for (std::size_t i = 1; i < length; ++i) {
            if (at + i == text.size()) { cut = true; return at; }
            const auto next = static_cast<unsigned char>(text[at + i]);
            unsigned low = 0x80, high = 0xbf;
            if (i == 1) {
                if (lead == 0xe0) low = 0xa0;
                if (lead == 0xed) high = 0x9f;
                if (lead == 0xf0) low = 0x90;
                if (lead == 0xf4) high = 0x8f;
            }
            if (next < low || next > high) return at;
        }
        at += length;
    }
    return at;
}
std::string FromWindows1252(std::string_view text) {
    static constexpr std::uint16_t high[32] = {0x20ac, 0x81, 0x201a, 0x192, 0x201e, 0x2026, 0x2020, 0x2021, 0x2c6, 0x2030,
        0x160, 0x2039, 0x152, 0x8d, 0x17d, 0x8f, 0x90, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014, 0x2dc, 0x2122,
        0x161, 0x203a, 0x153, 0x9d, 0x17e, 0x178};
    std::string out;
    out.reserve(text.size() + 16);
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        const std::uint16_t code = byte >= 0x80 && byte < 0xa0 ? high[byte - 0x80] : byte;
        if (code < 0x80) out += static_cast<char>(code);
        else if (code < 0x800) {
            out += static_cast<char>(0xc0 | (code >> 6));
            out += static_cast<char>(0x80 | (code & 0x3f));
        } else {
            out += static_cast<char>(0xe0 | (code >> 12));
            out += static_cast<char>(0x80 | ((code >> 6) & 0x3f));
            out += static_cast<char>(0x80 | (code & 0x3f));
        }
    }
    return out;
}
// Shortest text that reads back as the same binary64 value: plain digits in the everyday range
// (100000, not 1e+05), scientific notation outside it.
std::string NumberText(double value) {
    char text[64];
    const double size = std::fabs(value);
    const bool plain = size == 0 || (size >= 1e-4 && size < 1e15);
    const auto end = (plain ? arken::number_text::ToChars(text, text + sizeof(text), value, std::chars_format::fixed)
                            : arken::number_text::ToChars(text, text + sizeof(text), value)).ptr;
    return {text, end};
}

// ---- collector ---------------------------------------------------------------------------
struct Column {
    std::string name, label, labelSet;
    Temporal temporal = Temporal::none;
    bool text = false;
};
struct Collector {
    Format format = Format::sav;
    const Options* options = nullptr;
    const Limits* limits = nullptr;
    Error error = Error::none; // sticky: once set every handler aborts
    std::vector<Column> columns;
    std::vector<std::vector<TableCell>> rows;
    Report report;
    std::uint64_t declaredColumns = 0;
    std::uint64_t textBytes = 0, labelBytes = 0, recordBytes = 0;
    std::unordered_map<std::string, std::unordered_map<std::string, std::string>> labels;
    std::unordered_set<std::string> labelSets;
    std::string weight;
    bool encodingDeclared = false;
    const Source* source = nullptr;
    std::uint64_t lastRowEnd = 0; // source position after the newest stored row

    int fail(Error value) {
        if (error == Error::none) error = value;
        return READSTAT_HANDLER_ABORT;
    }
    // Makes library text safe to store: valid UTF-8, or a sticky failure.
    bool text(const char* raw, std::string& out) {
        out.clear();
        if (!raw) return true;
        const std::string_view given(raw);
        bool cut = false;
        const auto valid = ValidUtf8(given, cut);
        if (valid == given.size()) { out = given; return true; }
        if (!encodingDeclared) {
            ++report.assumedEncodingStrings;
            out = FromWindows1252(given);
            return true;
        }
        if (cut) {
            ++report.repairedStrings;
            out = given.substr(0, valid);
            return true;
        }
        fail(Error::encoding_invalid);
        return false;
    }
    bool admit(const TableCell& cell) {
        const auto bytes = cell.value.size() + cell.formatted.size();
        if (bytes > limits->maximumCellBytes) { fail(Error::cell_size_limit); return false; }
        textBytes += bytes;
        if (textBytes > limits->maximumTextBytes) { fail(Error::text_limit); return false; }
        return true;
    }
    bool shape(std::uint64_t dataRows, std::uint64_t columnCount) {
        if (columnCount > limits->maximumColumns) { fail(Error::column_limit); return false; }
        if (dataRows > limits->maximumRows) { fail(Error::row_limit); return false; }
        if (columnCount != 0 && dataRows + 1 > limits->maximumCells / columnCount) { fail(Error::cell_limit); return false; }
        return true;
    }
    int metadata(const readstat_metadata_t& data) {
        if (error != Error::none) return READSTAT_HANDLER_ABORT;
        if (data.var_count <= 0) return fail(Error::no_variables);
        declaredColumns = static_cast<std::uint64_t>(data.var_count);
        const std::uint64_t count = data.row_count > 0 ? static_cast<std::uint64_t>(data.row_count) : 0;
        if (!shape(count, declaredColumns)) return READSTAT_HANDLER_ABORT;
        if (count != 0 && data.row_length > limits->maximumExpandedBytes / count) return fail(Error::work_limit);
        report.formatVersion = static_cast<int>(data.file_format_version);
        report.compression = data.compression == READSTAT_COMPRESS_ROWS ? "rows"
            : data.compression == READSTAT_COMPRESS_BINARY ? "binary" : "none";
        if (data.file_encoding) {
            encodingDeclared = true;
            report.encoding = data.file_encoding;
        }
        if (data.deleted_row_count > 0) report.deletedRows = static_cast<std::uint64_t>(data.deleted_row_count);
        if (data.dropped_record_count > 0) report.droppedRecords = static_cast<std::uint64_t>(data.dropped_record_count);
        if (!text(data.table_name, report.tableName) || !text(data.file_label, report.fileLabel)) return READSTAT_HANDLER_ABORT;
        columns.reserve(static_cast<std::size_t>(declaredColumns));
        return READSTAT_HANDLER_OK;
    }
    int variable(int index, const readstat_variable_t& source, const char* labelSet) {
        if (error != Error::none) return READSTAT_HANDLER_ABORT;
        if (index < 0 || static_cast<std::size_t>(index) != columns.size() || columns.size() >= declaredColumns)
            return fail(Error::malformed);
        Column column;
        if (!text(source.name, column.name) || !text(source.label, column.label)) return READSTAT_HANDLER_ABORT;
        if (column.name.empty()) {
            column.name = "VAR" + std::to_string(index + 1);
            ++report.unnamedColumns;
        }
        if (!column.label.empty()) ++report.variableLabels;
        column.text = source.type == READSTAT_TYPE_STRING;
        recordBytes += source.storage_width;
        if (!column.text)
            column.temporal = format == Format::sav || format == Format::por ? detail::ClassifySpss(source.format)
                : format == Format::dta ? detail::ClassifyStata(source.format) : detail::ClassifySas(source.format);
        // SAS passes the display format here; its labels live in a separate catalog file.
        if (labelSet && *labelSet && format != Format::sas7bdat && format != Format::xpt) {
            column.labelSet = labelSet;
            ++report.labelledColumns;
        }
        columns.push_back(std::move(column));
        return READSTAT_HANDLER_OK;
    }
    static bool userMissing(const readstat_variable_t& variable, const readstat_value_t& value, double number) {
        const auto count = std::clamp<long>(variable.missingness.missing_ranges_count, 0, 16);
        for (long i = 0; i < count; ++i) {
            const auto& low = variable.missingness.missing_ranges[2 * i];
            const auto& high = variable.missingness.missing_ranges[2 * i + 1];
            if (value.type == READSTAT_TYPE_STRING) {
                if (low.type != READSTAT_TYPE_STRING || !low.v.string_value || !high.v.string_value || !value.v.string_value) continue;
                if (std::strcmp(value.v.string_value, low.v.string_value) >= 0
                    && std::strcmp(value.v.string_value, high.v.string_value) <= 0) return true;
            } else if (low.type == READSTAT_TYPE_DOUBLE && number >= low.v.double_value && number <= high.v.double_value) return true;
        }
        return false;
    }
    static double number(const readstat_value_t& value) {
        switch (value.type) {
            case READSTAT_TYPE_INT8: return value.v.i8_value;
            case READSTAT_TYPE_INT16: return value.v.i16_value;
            case READSTAT_TYPE_INT32: return value.v.i32_value;
            case READSTAT_TYPE_FLOAT: return static_cast<double>(value.v.float_value);
            case READSTAT_TYPE_DOUBLE: return value.v.double_value;
            default: return std::numeric_limits<double>::quiet_NaN();
        }
    }
    int value(const readstat_variable_t& variable, const readstat_value_t& source) {
        if (error != Error::none) return READSTAT_HANDLER_ABORT;
        const auto index = static_cast<std::size_t>(variable.index);
        if (columns.size() != declaredColumns || index >= columns.size()) return fail(Error::malformed);
        if (index == 0) {
            if (!rows.empty() && rows.back().size() != columns.size()) return fail(Error::malformed);
            if (!shape(rows.size() + 1, columns.size())) return READSTAT_HANDLER_ABORT;
            rows.emplace_back().reserve(columns.size());
            lastRowEnd = this->source->at;
        }
        if (rows.empty() || rows.back().size() != index) return fail(Error::malformed);
        TableCell cell;
        const auto& column = columns[index];
        if (source.is_tagged_missing) ++report.taggedMissing;
        else if (source.is_system_missing) ++report.systemMissing;
        else if (source.type == READSTAT_TYPE_STRING) {
            bool cut = false;
            if (source.tag == 'B' || (source.tag == 'T' && source.v.string_value
                    && ValidUtf8(source.v.string_value, cut) != std::strlen(source.v.string_value))) ++report.binaryStrings;
            else {
                if (!text(source.v.string_value, cell.value)) return READSTAT_HANDLER_ABORT;
                if (!cell.value.empty()) cell.kind = CellKind::text;
                if (userMissing(variable, source, 0)) ++report.userMissingKept;
            }
        } else {
            const double number = Collector::number(source);
            // Stata up to format 105 stores a missing double as 2^333, which ReadStat passes on.
            const bool oldMissing = format == Format::dta && report.formatVersion <= 105
                && source.type == READSTAT_TYPE_DOUBLE && number == 0x1p333;
            if (std::isnan(number) || oldMissing) ++report.systemMissing;
            else if (std::isinf(number)) {
                ++report.nonFinite;
                cell.kind = CellKind::text;
                cell.value = number > 0 ? "Infinity" : "-Infinity";
            } else {
                if (userMissing(variable, source, number)) ++report.userMissingKept;
                cell.kind = CellKind::number;
                cell.value = NumberText(number);
                if (column.temporal != Temporal::none) {
                    std::string rendered;
                    if (detail::RenderTemporal(column.temporal, number, rendered)) {
                        ++report.dates;
                        cell.kind = CellKind::date;
                        cell.formatted = std::move(cell.value);
                        cell.value = std::move(rendered);
                    } else ++report.datesLeftNumeric;
                }
            }
        }
        if (!admit(cell)) return READSTAT_HANDLER_ABORT;
        rows.back().push_back(std::move(cell));
        return READSTAT_HANDLER_OK;
    }
    int valueLabel(const char* set, const readstat_value_t& key, const char* label) {
        if (error != Error::none) return READSTAT_HANDLER_ABORT;
        if (!set || !label) return READSTAT_HANDLER_OK;
        if (++report.valueLabels > limits->maximumValueLabels) return fail(Error::value_label_limit);
        labelBytes += std::strlen(label) + std::strlen(set);
        if (labelBytes > limits->maximumValueLabelBytes) return fail(Error::value_label_limit);
        labelSets.emplace(set);
        if (key.is_system_missing || key.is_tagged_missing) {
            ++report.valueLabelsOnMissing;
            return READSTAT_HANDLER_OK;
        }
        if (!options->valueLabels) return READSTAT_HANDLER_OK;
        std::string code, shown;
        if (!text(label, shown)) return READSTAT_HANDLER_ABORT;
        if (key.type == READSTAT_TYPE_STRING) {
            if (!text(key.v.string_value, code)) return READSTAT_HANDLER_ABORT;
        } else code = NumberText(number(key) + 0.0); // + 0.0: a key of -0 is 0
        labels[set].insert_or_assign(std::move(code), std::move(shown));
        return READSTAT_HANDLER_OK;
    }
    // Stata stores its label tables after the rows, so labels are applied once all are known.
    bool applyLabels() {
        for (std::size_t c = 0; c < columns.size(); ++c) {
            if (columns[c].labelSet.empty()) continue;
            const auto set = labels.find(columns[c].labelSet);
            if (set == labels.end()) continue;
            for (auto& row : rows) {
                auto& cell = row[c];
                const bool negativeZero = !columns[c].text && cell.Display() == "-0"; // equals the key 0
                const auto found = cell.kind == CellKind::empty ? set->second.end()
                    : set->second.find(negativeZero ? std::string("0") : cell.Display());
                if (found == set->second.end() || found->second.empty()) continue;
                textBytes -= cell.value.size() + cell.formatted.size();
                std::string code = cell.Display();
                cell.kind = CellKind::text;
                cell.value = found->second;
                cell.formatted = code == cell.value ? std::string() : std::move(code);
                if (!admit(cell)) return false;
                ++report.labelledCells;
            }
        }
        return true;
    }
};
// C calls these: nothing may be thrown through them.
template <class Function> int Guard(void* context, Function&& function) noexcept {
    auto& collector = *static_cast<Collector*>(context);
    try { return function(collector); }
    catch (...) { return collector.fail(Error::allocation_failed); }
}
int OnMetadata(readstat_metadata_t* data, void* context) {
    return Guard(context, [&](Collector& c) { return c.metadata(*data); });
}
int OnVariable(int index, readstat_variable_t* variable, const char* labels, void* context) {
    return Guard(context, [&](Collector& c) { return c.variable(index, *variable, labels); });
}
int OnValue(int, readstat_variable_t* variable, readstat_value_t value, void* context) {
    return Guard(context, [&](Collector& c) { return c.value(*variable, value); });
}
int OnValueLabel(const char* set, readstat_value_t key, const char* label, void* context) {
    return Guard(context, [&](Collector& c) { return c.valueLabel(set, key, label); });
}
int OnNote(int, const char*, void* context) {
    return Guard(context, [](Collector& c) { ++c.report.notes; return static_cast<int>(READSTAT_HANDLER_OK); });
}
int OnWeight(readstat_variable_t* variable, void* context) {
    return Guard(context, [&](Collector& c) {
        return variable && !c.text(variable->name, c.report.weightVariable) ? READSTAT_HANDLER_ABORT : READSTAT_HANDLER_OK;
    });
}

Error FromLibrary(readstat_error_t error) {
    switch (error) {
        case READSTAT_OK: return Error::none;
        case READSTAT_ERROR_OPEN: case READSTAT_ERROR_READ: case READSTAT_ERROR_SEEK:
        case READSTAT_ERROR_ROW_COUNT_MISMATCH: return Error::truncated;
        case READSTAT_ERROR_MALLOC: return Error::memory_limit;
        case READSTAT_ERROR_UNSUPPORTED_COMPRESSION: return Error::unsupported_compression;
        case READSTAT_ERROR_UNSUPPORTED_CHARSET: return Error::unsupported_encoding;
        case READSTAT_ERROR_CONVERT: case READSTAT_ERROR_CONVERT_BAD_STRING: case READSTAT_ERROR_CONVERT_SHORT_STRING:
        case READSTAT_ERROR_CONVERT_LONG_STRING: return Error::encoding_invalid;
        case READSTAT_ERROR_UNSUPPORTED_FILE_FORMAT_VERSION: return Error::unsupported_version;
        case READSTAT_ERROR_TOO_MANY_COLUMNS: return Error::column_limit;
        default: return Error::malformed;
    }
}

// ---- recognition -------------------------------------------------------------------------
constexpr unsigned char sasMagic[32] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xc2, 0xea, 0x81, 0x60,
    0xb3, 0x14, 0x11, 0xcf, 0xbd, 0x92, 0x08, 0x00, 0x09, 0xc7, 0x31, 0x8c, 0x18, 0x1f, 0x10, 0x11};
bool SasMagic(std::string_view text, unsigned char kind) {
    unsigned char expected[32];
    std::memcpy(expected, sasMagic, 32);
    expected[15] = kind;
    return text.size() >= 32 && std::memcmp(text.data(), expected, 32) == 0;
}
// Some writers leave the unique part of the identifier zero.
bool SasMagicAlternative(std::string_view text) {
    return text.size() >= 32 && std::all_of(text.begin(), text.begin() + 28, [](char c) { return c == 0; })
        && std::memcmp(text.data() + 28, sasMagic + 28, 4) == 0;
}
// The header states how many pages follow it. ReadStat stops at the last row, so without this
// a file cut in a page after it would pass.
bool SasPagesMissing(std::string_view text) {
    if (text.size() < 224) return true;
    const bool wide = text[32] == '3', little = text[37] == 1;
    const std::size_t at = text[35] == '3' ? 200 : 196;
    const auto read = [&](std::size_t from, int bytes) {
        std::uint64_t value = 0;
        for (int i = 0; i < bytes; ++i)
            value = value << 8 | static_cast<unsigned char>(text[from + static_cast<std::size_t>(little ? bytes - 1 - i : i)]);
        return value;
    };
    const auto header = read(at, 4), page = read(at + 4, 4), pages = read(at + 8, wide ? 8 : 4);
    return header > text.size() || (page != 0 && pages > (text.size() - header) / page);
}
constexpr std::string_view xptLibrary = "HEADER RECORD*******LIBRARY HEADER RECORD!!!!!!!";
constexpr std::string_view xptLibrary8 = "HEADER RECORD*******LIBV8   HEADER RECORD!!!!!!!";
constexpr std::string_view xptMember = "HEADER RECORD*******MEMBER  HEADER RECORD!!!!!!!";
constexpr std::string_view xptMember8 = "HEADER RECORD*******MEMBV8  HEADER RECORD!!!!!!!";

// Offsets of the member headers of a transport library; every header record is 80-aligned.
std::vector<std::size_t> Members(std::string_view text) {
    std::vector<std::size_t> found;
    const bool eight = StartsWith(text, xptLibrary8);
    for (std::size_t at = 240; at + 80 <= text.size(); at += 80)
        if (StartsWith(text.substr(at, 80), eight ? xptMember8 : xptMember)) found.push_back(at);
    return found;
}
// A version 8 member may state its row count; then none of its rows is taken for padding.
bool StatesRows(std::string_view member) {
    for (std::size_t at = 0; at + 80 <= member.size(); at += 80) {
        const auto record = member.substr(at, 80);
        if (StartsWith(record, "HEADER RECORD*******OBSV8   HEADER RECORD!!!!!!!"))
            return record.substr(48, 15).find_first_of("123456789") != std::string_view::npos;
    }
    return false;
}
struct ParserFree { void operator()(readstat_parser_t* p) const noexcept { readstat_parser_free(p); } };
}

bool Recognize(Format format, Bytes source) noexcept {
    const auto text = View(source);
    switch (format) {
        case Format::sav: return StartsWith(text, "$FL2") || StartsWith(text, "$FL3");
        // The signature follows five 40-byte texts and the 256-byte translation table; line
        // ends move it. It is spelled with that table, which is ASCII in every known writer.
        case Format::por: return text.substr(0, 520).find("SPSSPORT") != std::string_view::npos;
        case Format::dta: {
            if (StartsWith(text, "<stata_dta>")) return true;
            if (text.size() < 10) return false;
            const auto version = static_cast<unsigned char>(text[0]);
            return version >= 102 && version <= 116 && static_cast<unsigned char>(text[1]) <= 2 && text[2] == 1; // byte 3 is unused, not always zero
        }
        case Format::sas7bdat: return SasMagic(text, 0x60) || SasMagicAlternative(text);
        case Format::xpt: return StartsWith(text, xptLibrary) || StartsWith(text, xptLibrary8);
    }
    return false;
}
std::span<const std::string_view> Encodings() noexcept { return encodings; }

static DecodeResult DecodeOnce(Format format, Bytes bytes, const Options& options, const Limits& limits) noexcept {
    DecodeResult result;
    const auto fail = [&](Error error) {
        result = DecodeResult{};
        result.error = error;
        return std::move(result);
    };
    try {
        if (bytes.size() > limits.maximumSourceBytes) return fail(Error::source_limit);
        if (options.dataset == 0 || (options.dataset != 1 && format != Format::xpt)
            || (!options.encoding.empty() && (format == Format::por
                || std::find(encodings.begin(), encodings.end(), options.encoding) == encodings.end())))
            return fail(Error::invalid_options);
        const auto text = View(bytes);
        if (format == Format::sas7bdat && SasMagic(text, 0x63)) return fail(Error::unsupported_variant); // format catalog
        if (format == Format::xpt && StartsWith(text, "**COMPRESSED**")) return fail(Error::unsupported_variant); // CPORT
        if (!Recognize(format, bytes)) return fail(Error::wrong_magic);
        if (format == Format::sav && StartsWith(text, "$FL3")) return fail(Error::unsupported_variant); // zlib-compressed

        Collector collector;
        collector.format = format;
        collector.options = &options;
        collector.limits = &limits;
        Source source;
        source.body = text;
        collector.source = &source;
        if (format == Format::sas7bdat && SasPagesMissing(text)) return fail(Error::truncated);
        if (format == Format::xpt) {
            if (text.size() < 240) return fail(Error::truncated);
            const auto members = Members(text);
            if (members.empty()) return fail(text.size() < 320 ? Error::truncated : Error::no_variables);
            if (members.front() != 240) return fail(Error::malformed);
            if (text.size() % 80 != 0) return fail(Error::truncated); // the format consists of whole 80-byte records
            if (options.dataset > members.size()) return fail(Error::dataset_not_found);
            const auto begin = members[options.dataset - 1];
            const auto end = options.dataset < members.size() ? members[options.dataset] : text.size();
            source.head = text.substr(0, 240);
            source.body = text.substr(begin, end - begin);
            collector.report.datasets = members.size();
            collector.report.selectedDataset = options.dataset;
        }
        source.budget = 64 * source.size() + (std::uint64_t(64) << 20);

        const std::unique_ptr<readstat_parser_t, ParserFree> parser(readstat_parser_init());
        if (!parser) return fail(Error::allocation_failed);
        *parser->io = readstat_io_t{OnOpen, OnClose, OnSeek, OnRead, OnUpdate, &source, 0};
        parser->handlers.metadata = OnMetadata;
        parser->handlers.variable = OnVariable;
        parser->handlers.value = OnValue;
        parser->handlers.value_label = OnValueLabel;
        parser->handlers.note = OnNote;
        parser->handlers.fweight = OnWeight;
        parser->output_encoding = "UTF-8";
        std::string encoding;
        if (!options.encoding.empty()) {
            for (const char c : options.encoding) encoding += c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
            parser->input_encoding = encoding.c_str();
        }
        if (format == Format::xpt && !encoding.empty()) collector.encodingDeclared = true;
        if (format == Format::dta || format == Format::por) collector.encodingDeclared = true; // fixed by the format version

        const auto parse = format == Format::sav ? readstat_parse_sav : format == Format::por ? readstat_parse_por
            : format == Format::dta ? readstat_parse_dta : format == Format::sas7bdat ? readstat_parse_sas7bdat : readstat_parse_xport;
        const auto status = parse(parser.get(), "", &collector);
        if (collector.error != Error::none) return fail(collector.error);
        if (source.exhausted) return fail(Error::work_limit);
        if (status != READSTAT_OK) return fail(FromLibrary(status));
        if (collector.declaredColumns == 0) return fail(Error::no_variables);
        if (collector.columns.size() != collector.declaredColumns
            || (!collector.rows.empty() && collector.rows.back().size() != collector.columns.size()))
            return fail(Error::malformed);

        auto& report = collector.report;
        report.rows = collector.rows.size();
        report.columns = collector.columns.size();
        report.valueLabelSets = collector.labelSets.size();
        if (report.encoding.empty()) {
            if (!encoding.empty()) report.encoding = encoding;
            else if (format == Format::sas7bdat) report.encoding = "WINDOWS-1252"; // the file names none
            else if (format == Format::dta) report.encoding = report.formatVersion < 118 ? "WINDOWS-1252" : "UTF-8";
        }
        if (format == Format::xpt && collector.recordBytes != 0 && collector.recordBytes < 80
            && !StatesRows(source.body)) {
            // Padding is shorter than one 80-byte record: any more blanks were rows of blanks.
            // The blanks that end the last stored row are not among them.
            const auto last = source.body.find_last_not_of(' ');
            const std::uint64_t blanks = collector.rows.empty()
                ? source.body.size() - (last == std::string_view::npos ? 0 : last + 1) : source.size() - collector.lastRowEnd;
            if (blanks >= 80) report.blankTailRows = blanks / collector.recordBytes;
        }
        if (options.valueLabels && !collector.applyLabels()) return fail(collector.error);

        std::vector<TableCell> header;
        header.reserve(collector.columns.size());
        for (const auto& column : collector.columns) {
            TableCell cell;
            cell.kind = CellKind::text;
            cell.value = options.headerLabels && !column.label.empty() ? column.label : column.name;
            if (!collector.admit(cell)) return fail(collector.error);
            header.push_back(std::move(cell));
        }
        result.table.columns = collector.columns.size();
        result.table.rows.reserve(collector.rows.size() + 1);
        result.table.rows.push_back(std::move(header));
        std::move(collector.rows.begin(), collector.rows.end(), std::back_inserter(result.table.rows));
        result.report = std::move(report);
        return result;
    } catch (...) { return fail(Error::allocation_failed); }
}

DecodeResult Decode(Format format, Bytes bytes, const Options& options, const Limits& limits) noexcept {
    auto result = DecodeOnce(format, bytes, options, limits);
    if (result.error != Error::unsupported_encoding || !options.encoding.empty() || (format != Format::sav && format != Format::sas7bdat))
        return result;
    // The C library lacks the declared code page. Every one of them extends ASCII, so a file
    // that holds nothing else reads exactly; anything beyond ASCII keeps the failure.
    try {
        Options ascii = options;
        ascii.encoding = "us-ascii";
        auto plain = DecodeOnce(format, bytes, ascii, limits);
        if (plain.error != Error::encoding_invalid) return plain;
    } catch (...) { result.error = Error::allocation_failed; }
    return result;
}

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::invalid_options: return "invalid_options";
        case Error::source_limit: return "source_limit";
        case Error::wrong_magic: return "wrong_magic";
        case Error::unsupported_variant: return "unsupported_variant";
        case Error::unsupported_version: return "unsupported_version";
        case Error::unsupported_compression: return "unsupported_compression";
        case Error::unsupported_encoding: return "unsupported_encoding";
        case Error::encoding_invalid: return "encoding_invalid";
        case Error::truncated: return "truncated";
        case Error::malformed: return "malformed";
        case Error::no_variables: return "no_variables";
        case Error::dataset_not_found: return "dataset_not_found";
        case Error::row_limit: return "row_limit";
        case Error::column_limit: return "column_limit";
        case Error::cell_limit: return "cell_limit";
        case Error::cell_size_limit: return "cell_size_limit";
        case Error::text_limit: return "text_limit";
        case Error::value_label_limit: return "value_label_limit";
        case Error::work_limit: return "work_limit";
        case Error::memory_limit: return "memory_limit";
        case Error::allocation_failed: return "allocation_failed";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "";
        case Error::invalid_options: return "An option value is not valid for this format.";
        case Error::source_limit: return "The data file is larger than this conversion admits.";
        case Error::wrong_magic: return "The file does not carry the signature of this statistical data format.";
        case Error::unsupported_variant: return "This variant is not read: a zlib-compressed SPSS file (.zsav), a SAS format catalog (.sas7bcat) or a SAS CPORT file.";
        case Error::unsupported_version: return "This version of the format is not read.";
        case Error::unsupported_compression: return "The data use a compression method that is not read.";
        case Error::unsupported_encoding: return "The file declares a character encoding that is not available; set the encoding option.";
        case Error::encoding_invalid: return "A text does not fit the character encoding of the file; set the encoding option.";
        case Error::truncated: return "The file ends before its declared content does.";
        case Error::malformed: return "The file is damaged or does not follow its format.";
        case Error::no_variables: return "The file holds no variables.";
        case Error::dataset_not_found: return "The transport file has no dataset with this number.";
        case Error::row_limit: return "The dataset has more rows than this conversion admits.";
        case Error::column_limit: return "The dataset has more variables than this conversion admits.";
        case Error::cell_limit: return "The dataset has more cells than this conversion admits.";
        case Error::cell_size_limit: return "One value is longer than this conversion admits.";
        case Error::text_limit: return "The dataset holds more text than this conversion admits.";
        case Error::value_label_limit: return "The file defines more value labels than this conversion admits.";
        case Error::work_limit: return "The file expands to more data than this conversion admits.";
        case Error::memory_limit: return "A structure of the file is larger than the reader admits.";
        case Error::allocation_failed: return "The conversion ran out of memory.";
    }
    return "";
}
}
