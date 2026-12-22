#pragma once
#include "arken_fmt_xlsb_v1/xlsb.hpp"

// BIFF12 record framing and the scalar structures shared by the parts ([MS-XLSB] 2.1.4, 2.5).
namespace arken::fmt::xlsb::detail {
using Bytes = std::span<const std::byte>;
struct Failure { Error error; };
[[noreturn]] void Fail(Error);

// Record types ([MS-XLSB] 2.3.2).
namespace brt {
inline constexpr std::uint32_t RowHdr = 0, CellBlank = 1, CellRk = 2, CellError = 3, CellBool = 4, CellReal = 5, CellSt = 6,
    CellIsst = 7, FmlaString = 8, FmlaNum = 9, FmlaBool = 10, FmlaError = 11, ShortBlank = 12, ShortRk = 13, ShortError = 14,
    ShortBool = 15, ShortReal = 16, ShortSt = 17, ShortIsst = 18, SSTItem = 19, FRTBegin = 35, FRTEnd = 36, Name = 39, Fmt = 44,
    XF = 47, ColInfo = 60, CellRString = 62, BeginSheet = 129, EndSheet = 130, BeginBook = 131, EndBook = 132,
    BeginSheetData = 145, EndSheetData = 146, WbProp = 153, BundleSh = 156, BeginSst = 159, EndSst = 160, MergeCell = 176,
    BeginStyleSheet = 278, EndStyleSheet = 279, HLink = 494, BeginCellXFs = 617, EndCellXFs = 618, BeginComment = 635;
}

struct Record {
    std::uint32_t type = 0;
    Bytes data;
};
// Reads the records of one part in order. A type is one byte, or two when bit 7 of the
// first is set; a size is one to four bytes of seven bits. Overlong forms and data that
// passes the end of the part are malformed_record.
class Records {
public:
    explicit Records(Bytes part) : part_(part) {}
    [[nodiscard]] bool Next(Record&);
private:
    std::uint8_t Byte();
    Bytes part_;
    std::size_t at_ = 0;
};
// Visits the records between `begin` (which must be first) and `end` (which must be last),
// both excluded, skipping future-record blocks (BrtFRTBegin/BrtFRTEnd). Anything else is
// `malformed`: a part that merely stops is never accepted.
template <class F> void EachRecord(Bytes part, std::uint32_t begin, std::uint32_t end, Error malformed, F&& visit) {
    Records records(part);
    Record record;
    if (!records.Next(record) || record.type != begin) Fail(malformed);
    std::uint64_t future = 0;
    while (records.Next(record)) {
        if (record.type == brt::FRTBegin) { ++future; continue; }
        if (record.type == brt::FRTEnd) {
            if (!future) Fail(malformed);
            --future;
            continue;
        }
        if (future) continue;
        if (record.type == end) {
            if (records.Next(record)) Fail(malformed);
            return;
        }
        visit(record);
    }
    Fail(malformed);
}

// UTF-16LE code units inside a record.
struct WideText { const std::byte* units = nullptr; std::uint32_t count = 0; };
struct RichText { WideText text; bool runs = false, phonetic = false; };

// Bounded little-endian field reader; running out fails with `malformed`.
class Fields {
public:
    Fields(Bytes data, Error malformed) : data_(data), malformed_(malformed) {}
    [[nodiscard]] std::uint8_t U8();
    [[nodiscard]] std::uint16_t U16();
    [[nodiscard]] std::uint32_t U32();
    [[nodiscard]] double F64();
    [[nodiscard]] WideText Wide();                 // XLWideString
    [[nodiscard]] bool NullableWide(WideText&);    // XLNullableWideString; false for null
    [[nodiscard]] RichText Rich();                 // RichStr: text, formatting runs, phonetic data
    void Formula();                                // GrbitFmla and CellParsedFormula, skipped
    void Skip(std::uint64_t bytes);
    [[nodiscard]] bool Done() const { return at_ == data_.size(); }
private:
    Bytes data_;
    std::size_t at_ = 0;
    Error malformed_;
};
// UTF-8 length and conversion; an unpaired surrogate counts as U+FFFD.
struct Utf8Size { std::uint64_t bytes = 0, replaced = 0; };
[[nodiscard]] Utf8Size MeasureUtf8(WideText);
[[nodiscard]] std::string ToUtf8(WideText);
[[nodiscard]] double DecodeRk(std::uint32_t) noexcept;

// ---- dates.cpp ----
// elapsed: [h], [mm] or [ss], a duration rather than a time of day. mixed: built-in ids whose
// meaning (date or time) depends on the user's locale.
enum class DateClass : std::uint8_t { none, date, time, datetime, elapsed, mixed };
[[nodiscard]] DateClass BuiltinFormatClass(std::uint32_t id) noexcept;
[[nodiscard]] DateClass ClassifyFormatCode(std::string_view code) noexcept;
// A time of day is hh:mm:ss[.fff] and a duration the same with any number of hours.
// False (keep the number): negative serials, day 0 and the fictitious 1900-02-29 of a date
// format, and dates after 9999-12-31.
[[nodiscard]] bool SerialToIso(double serial, DateClass, bool date1904, std::string& out);
// Shortest text that reads back as the same binary64; plain digits for ordinary magnitudes.
[[nodiscard]] std::string NumberText(double value);
} // namespace arken::fmt::xlsb::detail
