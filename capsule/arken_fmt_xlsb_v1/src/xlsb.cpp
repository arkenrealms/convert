#include "arken_fmt_xlsb_v1/xlsb.hpp"
#include "arken_document_extraction_v1/kit.hpp"
#include "biff12.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace arken::fmt::xlsb {
namespace {
using namespace detail;
namespace document = arken::document::v1;
namespace kit = document::kit;
using tabular::CellKind;
using tabular::TableCell;

struct PackageFailure { document::Error error; };
void Check(document::Error error) {
    if (error == document::Error::allocation_failed) Fail(Error::allocation_failed);
    if (error != document::Error::none) throw PackageFailure{error};
}

constexpr std::uint32_t gridRows = 1'048'576, gridColumns = 16'384;
constexpr std::string_view relationshipsNamespace = "http://schemas.openxmlformats.org/package/2006/relationships";
constexpr std::string_view relationshipBases[] = {
    "http://schemas.openxmlformats.org/officeDocument/2006/relationships/",
    "http://purl.oclc.org/ooxml/officeDocument/relationships/",
    "http://schemas.microsoft.com/office/2006/relationships/"};

struct Relationship {
    std::string type;   // Last segment of a known type URI; empty for an unknown one.
    std::string target; // Resolved part name without the leading slash; empty when external.
};
using Relationships = std::map<std::string, Relationship, std::less<>>;

std::string ResolvePart(std::string_view source, std::string_view target) {
    target = target.substr(0, target.find('#'));
    if (target.empty() || target.find('\\') != std::string_view::npos || target.find("://") != std::string_view::npos) Fail(Error::package_invalid);
    std::string path;
    if (target.front() != '/') path = source.substr(0, source.rfind('/') + 1); // npos + 1 is 0.
    path += target;
    std::vector<std::string_view> segments;
    for (std::string_view rest = path; !rest.empty();) {
        const auto slash = rest.find('/');
        const auto segment = rest.substr(0, slash);
        rest = slash == std::string_view::npos ? std::string_view() : rest.substr(slash + 1);
        if (segment == "..") {
            if (segments.empty()) Fail(Error::package_invalid);
            segments.pop_back();
        } else if (!segment.empty() && segment != ".") {
            segments.push_back(segment);
        }
    }
    std::string part;
    for (const auto segment : segments) {
        if (!part.empty()) part.push_back('/');
        part += segment;
    }
    if (part.empty()) Fail(Error::package_invalid);
    return part;
}

class Package {
public:
    Package(Bytes source, const Limits& limits) {
        Check(zip_.Open(source, kit::ZipLimitsFor(limits.maximumSourceBytes, limits.maximumExpandedBytes, limits.maximumPackageEntries)));
    }
    [[nodiscard]] const std::vector<kit::ZipMember>& Members() const { return zip_.Members(); }
    [[nodiscard]] bool Has(std::string_view part) const { return zip_.FindIgnoringCase(part) != nullptr; }
    [[nodiscard]] std::vector<std::byte> Read(std::string_view part) {
        const auto* member = zip_.FindIgnoringCase(part);
        if (!member) Fail(Error::missing_part);
        auto read = zip_.Read(*member);
        Check(read.error);
        return std::move(read.bytes);
    }
    // The relationships of `part`; of the package itself for an empty name. Absent: empty.
    [[nodiscard]] Relationships Related(std::string_view part) {
        const auto name = part.rfind('/') + 1; // npos + 1 is 0.
        const auto file = std::string(part.substr(0, name)) + "_rels/" + std::string(part.substr(name)) + ".rels";
        Relationships result;
        if (!Has(file)) return result;
        const auto bytes = Read(file);
        kit::XmlTree tree;
        document::XmlLimits limits;
        limits.maximumNodes = 1'000'000;
        Check(tree.Parse(bytes, limits));
        if (!tree.Root().Is("Relationships", relationshipsNamespace)) Fail(Error::package_invalid);
        for (const auto& element : tree.Root().Children()) {
            if (!element.Is("Relationship", relationshipsNamespace)) Fail(Error::package_invalid);
            const auto id = element.Attribute("Id", ""), type = element.Attribute("Type", ""), target = element.Attribute("Target", "");
            const auto mode = element.Attribute("TargetMode", "").value_or("Internal");
            if (!id || id->empty() || !type || !target || (mode != "Internal" && mode != "External")) Fail(Error::package_invalid);
            Relationship relationship;
            for (const auto base : relationshipBases)
                if (type->substr(0, base.size()) == base) relationship.type = type->substr(base.size());
            // Targets of types this reader does not follow are not judged.
            if (mode == "Internal" && !relationship.type.empty()) {
                if (Followed(relationship.type)) relationship.target = ResolvePart(part, *target);
            } else if (Followed(relationship.type)) {
                Fail(Error::package_invalid); // The workbook's own content may not live outside.
            }
            if (!result.emplace(std::string(*id), std::move(relationship)).second) Fail(Error::package_invalid);
        }
        return result;
    }
    [[nodiscard]] static SheetKind Kind(std::string_view type) {
        if (type == "worksheet") return SheetKind::worksheet;
        if (type == "chartsheet") return SheetKind::chart;
        if (type == "dialogsheet") return SheetKind::dialog;
        if (type == "xlMacrosheet" || type == "xlIntlMacrosheet") return SheetKind::macro;
        return SheetKind::other;
    }

private:
    [[nodiscard]] static bool Followed(std::string_view type) {
        return type == "officeDocument" || type == "sharedStrings" || type == "styles" || type == "comments" || Kind(type) != SheetKind::other;
    }
    kit::ZipReader zip_;
};

// Offsets into the shared-strings part: text is converted only where a cell uses it.
struct SharedString { WideText text; bool runs = false, phonetic = false; };

std::vector<SharedString> ReadStrings(Bytes part, const Limits& limits) {
    std::vector<SharedString> strings;
    EachRecord(part, brt::BeginSst, brt::EndSst, Error::malformed_strings, [&](const Record& record) {
        if (record.type != brt::SSTItem) return;
        if (strings.size() >= limits.maximumSharedStrings) Fail(Error::string_limit);
        const auto rich = Fields(record.data, Error::malformed_strings).Rich();
        strings.push_back({rich.text, rich.runs, rich.phonetic});
    });
    return strings;
}

// The date class of each cell format (cellXfs), in order.
std::vector<DateClass> ReadStyles(Bytes part, const Limits& limits) {
    std::map<std::uint32_t, DateClass> formats;
    std::vector<std::uint32_t> cells;
    bool inside = false;
    EachRecord(part, brt::BeginStyleSheet, brt::EndStyleSheet, Error::malformed_styles, [&](const Record& record) {
        Fields fields(record.data, Error::malformed_styles);
        if (record.type == brt::Fmt) {
            const std::uint32_t id = fields.U16();
            const auto code = fields.Wide();
            if (formats.size() >= limits.maximumStyles) Fail(Error::style_limit);
            formats[id] = ClassifyFormatCode(ToUtf8(code));
        } else if (record.type == brt::BeginCellXFs) {
            inside = true;
        } else if (record.type == brt::EndCellXFs) {
            inside = false;
        } else if (record.type == brt::XF && inside) {
            if (cells.size() >= limits.maximumStyles) Fail(Error::style_limit);
            fields.Skip(2); // Parent style.
            cells.push_back(fields.U16());
        }
    });
    std::vector<DateClass> classes;
    classes.reserve(cells.size());
    for (const auto id : cells) {
        const auto custom = formats.find(id);
        classes.push_back(custom != formats.end() ? custom->second : BuiltinFormatClass(id));
    }
    return classes;
}

struct Sheet { SheetInfo info; std::string part; };
struct Workbook { std::vector<Sheet> sheets; bool date1904 = false; std::uint64_t names = 0; };

struct Bundle { std::uint32_t state = 0; WideText relationship, name; };
// Excel 2007 pre-release builds (seen: build 4017) put four more bytes before
// the state; only a layout that uses the whole record is accepted.
bool ReadBundle(Bytes data, std::uint32_t prefix, Bundle& bundle) {
    try {
        Fields fields(data, Error::malformed_workbook);
        fields.Skip(prefix);
        bundle.state = fields.U32();
        fields.Skip(4); // Sheet id.
        bundle.relationship = {};
        (void)fields.NullableWide(bundle.relationship);
        bundle.name = fields.Wide();
        return bundle.state <= 2 && fields.Done();
    } catch (const Failure&) { return false; }
}

Workbook ReadWorkbook(Bytes part, const Relationships& related, const Limits& limits) {
    Workbook book;
    EachRecord(part, brt::BeginBook, brt::EndBook, Error::malformed_workbook, [&](const Record& record) {
        Fields fields(record.data, Error::malformed_workbook);
        if (record.type == brt::WbProp) {
            book.date1904 = (fields.U32() & 1u) != 0;
        } else if (record.type == brt::Name) {
            ++book.names;
        } else if (record.type == brt::BundleSh) {
            if (book.sheets.size() >= limits.maximumSheets) Fail(Error::sheet_limit);
            Sheet sheet;
            Bundle bundle;
            if (!ReadBundle(record.data, 0, bundle) && !ReadBundle(record.data, 4, bundle)) Fail(Error::malformed_workbook);
            sheet.info.state = static_cast<tabular::SheetState>(bundle.state);
            sheet.info.name = ToUtf8(bundle.name);
            sheet.info.kind = SheetKind::other; // A sheet without a part is an old module sheet.
            if (bundle.relationship.count) {
                const auto found = related.find(ToUtf8(bundle.relationship));
                if (found == related.end()) Fail(Error::package_invalid);
                sheet.info.kind = Package::Kind(found->second.type);
                sheet.part = found->second.target;
            }
            book.sheets.push_back(std::move(sheet));
        }
    });
    return book;
}

std::size_t Select(const std::vector<Sheet>& sheets, const SheetSelector& selector) {
    using By = SheetSelector::By;
    if (sheets.empty()) Fail(Error::sheet_not_found);
    if (selector.by == By::first_visible) {
        for (const bool hidden : {false, true})
            for (std::size_t i = 0; i < sheets.size(); ++i)
                if (sheets[i].info.kind == SheetKind::worksheet && (hidden || sheets[i].info.state == tabular::SheetState::visible)) return i;
        return 0; // No worksheet at all: reported as sheet_unsupported.
    }
    if (selector.by == By::index) {
        if (selector.index >= sheets.size()) Fail(Error::sheet_not_found);
        return selector.index;
    }
    for (std::size_t i = 0; i < sheets.size(); ++i)
        if (sheets[i].info.name == selector.text) return i;
    if (selector.by == By::any) {
        std::uint32_t index = 0;
        const auto* last = selector.text.data() + selector.text.size();
        const auto parsed = std::from_chars(selector.text.data(), last, index);
        if (parsed.ec == std::errc{} && parsed.ptr == last && index < sheets.size()) return index;
    }
    Fail(Error::sheet_not_found);
}

std::string_view ErrorText(std::uint8_t code) {
    switch (code) {
        case 0x00: return "#NULL!"; case 0x07: return "#DIV/0!"; case 0x0f: return "#VALUE!"; case 0x17: return "#REF!";
        case 0x1d: return "#NAME?"; case 0x24: return "#NUM!"; case 0x2a: return "#N/A"; case 0x2b: return "#GETTING_DATA";
        // Written by newer Excel versions for dynamic arrays and data types.
        case 0x2c: return "#SPILL!"; case 0x2d: return "#CONNECT!"; case 0x2e: return "#BLOCKED!"; case 0x2f: return "#UNKNOWN!";
        case 0x30: return "#FIELD!"; case 0x31: return "#CALC!";
        default: Fail(Error::invalid_error_code);
    }
}

class Worksheet {
public:
    Worksheet(Bytes part, const std::vector<SharedString>& strings, const std::vector<DateClass>& styles, const Limits& limits, SheetReport& report)
        : part_(part), strings_(strings), styles_(styles), limits_(limits), report_(report) {}

    // Two passes over the records: the first checks everything and measures the table, so
    // that nothing is allocated for a sheet that will be refused; the second fills it.
    tabular::Table Read() {
        std::uint64_t height = 0, width = 0, text = 0;
        const auto measure = [&](std::uint32_t row, std::uint32_t column, std::uint64_t bytes) {
            if (row >= limits_.maximumRows) Fail(Error::row_limit);
            if (column >= limits_.maximumColumns) Fail(Error::column_limit);
            if (bytes > limits_.maximumCellBytes) Fail(Error::cell_size_limit);
            if (bytes > limits_.maximumTextBytes - text) Fail(Error::text_limit);
            text += bytes;
            height = std::max<std::uint64_t>(height, std::uint64_t(row) + 1);
            width = std::max<std::uint64_t>(width, std::uint64_t(column) + 1);
        };
        Scan([&](std::uint32_t row, std::uint32_t column, const Raw& raw) {
            if (raw.formula) ++report_.formulas;
            if (raw.kind == CellKind::text) {
                const auto size = MeasureUtf8(raw.text);
                report_.replacedCharacters += size.replaced;
                if (raw.runs) ++report_.richTextCells;
                if (raw.phonetic) ++report_.phoneticCells;
                measure(row, column, size.bytes);
            } else {
                bool kept = false;
                const auto cell = Render(raw, kept);
                if (cell.kind == CellKind::date) ++report_.dates;
                if (kept) ++report_.datesNotRepresentable;
                measure(row, column, cell.value.size() + cell.formatted.size());
            }
        }, true);
        // height and width are bounded by the grid, so these products cannot overflow.
        if (height * width > limits_.maximumCells) Fail(Error::cell_limit);
        if (height * (width * sizeof(TableCell) + sizeof(std::vector<TableCell>)) + text > limits_.maximumModelBytes) Fail(Error::model_limit);
        tabular::Table table;
        table.columns = width;
        table.rows.resize(static_cast<std::size_t>(height));
        for (auto& row : table.rows) row.resize(static_cast<std::size_t>(width));
        Scan([&](std::uint32_t row, std::uint32_t column, const Raw& raw) {
            auto& cell = table.rows[row][column];
            if (cell.kind != CellKind::empty) Fail(Error::duplicate_cell);
            bool kept = false;
            cell = Render(raw, kept);
        }, false);
        report_.rows = height;
        report_.columns = width;
        return table;
    }

private:
    struct Raw {
        CellKind kind = CellKind::empty;
        bool formula = false, runs = false, phonetic = false;
        std::uint8_t code = 0; // Boolean or error.
        DateClass date = DateClass::none;
        double number = 0;
        WideText text;
    };
    void Text(Raw& raw, WideText text) const {
        raw.text = text;
        raw.kind = text.count ? CellKind::text : CellKind::empty;
    }
    void Shared(Raw& raw, std::uint32_t index) const {
        if (index >= strings_.size()) Fail(Error::string_index);
        const auto& shared = strings_[index];
        Text(raw, shared.text);
        raw.runs = shared.runs;
        raw.phonetic = shared.phonetic;
    }
    static void Number(Raw& raw, double value) {
        if (!std::isfinite(value)) Fail(Error::invalid_number);
        raw.kind = CellKind::number;
        raw.number = value;
    }
    static void Boolean(Raw& raw, std::uint8_t value) {
        if (value > 1) Fail(Error::malformed_worksheet);
        raw.kind = CellKind::boolean;
        raw.code = value;
    }
    static void Code(Raw& raw, std::uint8_t value) {
        (void)ErrorText(value);
        raw.kind = CellKind::error;
        raw.code = value;
    }
    // `kept` is set for a date-formatted number that has no calendar date.
    TableCell Render(const Raw& raw, bool& kept) const {
        TableCell cell;
        cell.kind = raw.kind;
        switch (raw.kind) {
            case CellKind::text: cell.value = ToUtf8(raw.text); break;
            case CellKind::boolean: cell.value = raw.code ? "TRUE" : "FALSE"; cell.formatted = raw.code ? "1" : "0"; break;
            case CellKind::error: cell.value = ErrorText(raw.code); break;
            case CellKind::number:
                cell.value = NumberText(raw.number);
                if (raw.date != DateClass::none) {
                    std::string iso;
                    if (SerialToIso(raw.number, raw.date, report_.date1904, iso)) {
                        cell.kind = CellKind::date;
                        cell.formatted = std::exchange(cell.value, std::move(iso));
                    } else {
                        kept = true;
                    }
                }
                break;
            case CellKind::empty: case CellKind::date: break;
        }
        return cell;
    }

    // Calls visit(row, column, raw) for every cell that holds a value. `first` also counts
    // the content outside the cells.
    template <class F> void Scan(F&& visit, bool first) {
        bool data = false, closed = false, row = false;
        std::uint32_t rowIndex = 0, next = 0; // next: the column after the previous cell.
        EachRecord(part_, brt::BeginSheet, brt::EndSheet, Error::malformed_worksheet, [&](const Record& record) {
            Fields fields(record.data, Error::malformed_worksheet);
            const auto type = record.type;
            if (type == brt::BeginSheetData || type == brt::EndSheetData) {
                if (data == (type == brt::BeginSheetData) || (!data && closed)) Fail(Error::malformed_worksheet);
                data = !data;
                closed = true;
                return;
            }
            if (!data) {
                if (first) Outside(record, fields);
                return;
            }
            if (type == brt::RowHdr) {
                rowIndex = fields.U32();
                if (rowIndex >= gridRows) Fail(Error::malformed_worksheet);
                fields.Skip(7); // Format, height, border flags.
                if ((fields.U8() & 0x10u) && first) ++report_.hiddenRows;
                row = true;
                next = 0;
                return;
            }
            const bool compact = type >= brt::ShortBlank && type <= brt::ShortIsst;
            if (type > brt::FmlaError && !compact && type != brt::CellRString) return;
            if (!row) Fail(Error::malformed_worksheet);
            const auto column = compact ? next : fields.U32();
            if (column >= gridColumns) Fail(Error::malformed_worksheet);
            next = column + 1;
            const auto style = fields.U32() & 0xffffffu; // The high byte holds flags.
            Raw raw;
            switch (type) {
                case brt::CellRk: case brt::ShortRk: Number(raw, DecodeRk(fields.U32())); break;
                case brt::CellReal: case brt::ShortReal: Number(raw, fields.F64()); break;
                case brt::CellError: case brt::ShortError: Code(raw, fields.U8()); break;
                case brt::CellBool: case brt::ShortBool: Boolean(raw, fields.U8()); break;
                case brt::CellIsst: case brt::ShortIsst: Shared(raw, fields.U32()); break;
                case brt::CellSt: case brt::ShortSt: Text(raw, fields.Wide()); break;
                case brt::CellRString: {
                    const auto rich = fields.Rich();
                    Text(raw, rich.text);
                    raw.runs = rich.runs;
                    raw.phonetic = rich.phonetic;
                    break;
                }
                case brt::FmlaString: raw.formula = true; Text(raw, fields.Wide()); break;
                case brt::FmlaNum: raw.formula = true; Number(raw, fields.F64()); break;
                case brt::FmlaBool: raw.formula = true; Boolean(raw, fields.U8()); break;
                case brt::FmlaError: raw.formula = true; Code(raw, fields.U8()); break;
                default: break; // CellBlank, ShortBlank.
            }
            if (raw.formula) {
                fields.Formula();
                if (raw.kind == CellKind::empty && first) ++report_.formulas; // An empty string result.
            }
            if (raw.kind == CellKind::empty) return;
            if (raw.kind == CellKind::number && style < styles_.size()) raw.date = styles_[style];
            visit(rowIndex, column, raw);
        });
        if (data || !closed) Fail(Error::malformed_worksheet); // The cell table is mandatory, even when empty.
    }
    void Outside(const Record& record, Fields& fields) {
        if (record.type == brt::MergeCell) {
            CellRange range;
            range.firstRow = fields.U32();
            range.lastRow = fields.U32();
            range.firstColumn = fields.U32();
            range.lastColumn = fields.U32();
            if (range.firstRow > range.lastRow || range.lastRow >= gridRows || range.firstColumn > range.lastColumn || range.lastColumn >= gridColumns)
                Fail(Error::malformed_worksheet);
            if (report_.mergedRanges.size() >= limits_.maximumMergedRanges) Fail(Error::merge_limit);
            report_.mergedRanges.push_back(range);
        } else if (record.type == brt::ColInfo) {
            const auto from = fields.U32(), to = fields.U32();
            fields.Skip(8); // Width, format.
            if (!(fields.U16() & 1u)) return;
            if (from > to || to >= gridColumns) Fail(Error::malformed_worksheet);
            report_.hiddenColumns += to - from + 1;
        } else if (record.type == brt::HLink) {
            ++report_.hyperlinks;
        }
    }

    Bytes part_;
    const std::vector<SharedString>& strings_;
    const std::vector<DateClass>& styles_;
    const Limits& limits_;
    SheetReport& report_;
};

std::uint64_t CountComments(Bytes part) {
    std::uint64_t count = 0;
    Records records(part);
    for (Record record; records.Next(record);) count += record.type == brt::BeginComment;
    return count;
}

Error CompoundFile(Bytes source) {
    // The directory entry name of an encrypted package, in UTF-16LE.
    constexpr std::string_view name("E\0n\0c\0r\0y\0p\0t\0e\0d\0P\0a\0c\0k\0a\0g\0e\0", 32);
    return kit::AsText(source).find(name) != std::string_view::npos ? Error::package_encrypted : Error::ole_compound_file;
}

void Run(Bytes source, const SheetSelector& selector, const Limits& limits, DecodeResult& result) {
    constexpr std::string_view compound = "\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1";
    if (source.size() > limits.maximumSourceBytes) Fail(Error::source_limit);
    if (kit::AsText(source).substr(0, compound.size()) == compound) Fail(CompoundFile(source));
    Package package(source, limits);
    std::string main;
    for (const auto& [id, relationship] : package.Related("")) {
        if (relationship.type != "officeDocument") continue;
        if (!main.empty()) Fail(Error::package_invalid);
        main = relationship.target;
    }
    if (main.empty()) Fail(Error::not_workbook);
    const auto workbookPart = package.Read(main);
    const auto text = kit::AsText(workbookPart);
    if (text.substr(0, 1) == "<" || text.substr(0, 4) == "\xef\xbb\xbf<")
        Fail(text.substr(0, 4096).find("<workbook") != std::string_view::npos || text.substr(0, 4096).find(":workbook") != std::string_view::npos
            ? Error::xml_workbook : Error::not_workbook);
    const auto related = package.Related(main);
    auto book = ReadWorkbook(workbookPart, related, limits);

    auto& report = result.report;
    report.date1904 = book.date1904;
    report.definedNames = book.names;
    for (const auto& sheet : book.sheets) report.sheets.push_back(sheet.info);
    const auto selected = Select(book.sheets, selector);
    report.selectedSheet = static_cast<std::uint32_t>(selected);
    if (book.sheets[selected].info.kind != SheetKind::worksheet) Fail(Error::sheet_unsupported);

    std::string stringsName, stylesName;
    const auto only = [](std::string& name, const std::string& target) {
        if (!name.empty()) Fail(Error::package_invalid); // Two tables: either choice could change the cells.
        name = target;
    };
    for (const auto& [id, relationship] : related) {
        if (relationship.type == "sharedStrings") only(stringsName, relationship.target);
        if (relationship.type == "styles") only(stylesName, relationship.target);
        if (relationship.type == "vbaProject") report.macros = true;
    }
    std::vector<std::byte> stringsPart; // Owns the text that `strings` refers to.
    std::vector<SharedString> strings;
    if (!stringsName.empty()) {
        stringsPart = package.Read(stringsName);
        strings = ReadStrings(stringsPart, limits);
    }
    std::vector<DateClass> styles;
    if (!stylesName.empty()) styles = ReadStyles(package.Read(stylesName), limits);

    const auto& name = book.sheets[selected].part;
    for (const auto& [id, relationship] : package.Related(name)) {
        if (relationship.type == "drawing") ++report.drawings;
        if (relationship.type == "comments" && package.Has(relationship.target)) report.comments += CountComments(package.Read(relationship.target));
    }
    const auto sheetPart = package.Read(name);
    result.table = Worksheet(sheetPart, strings, styles, limits, report).Read();
}
} // namespace

DecodeResult Decode(std::span<const std::byte> source, const SheetSelector& selector, const Limits& limits) noexcept {
    const auto failed = [](Error error, document::Error package = document::Error::none) {
        DecodeResult result;
        result.error = error;
        result.package = package;
        return result;
    };
    try {
        DecodeResult result;
        Run(source, selector, limits, result);
        return result;
    } catch (const Failure& failure) {
        return failed(failure.error);
    } catch (const PackageFailure& failure) {
        return failed(Error::container, failure.error);
    } catch (...) { // Only allocation can throw anything else.
        return failed(Error::allocation_failed);
    }
}

bool LooksLikeXlsb(std::span<const std::byte> source) noexcept {
    const auto byte = [&](std::size_t at) { return std::to_integer<std::uint32_t>(source[at]); };
    const auto u16 = [&](std::size_t at) { return byte(at) | (byte(at + 1) << 8); };
    const auto u32 = [&](std::size_t at) { return u16(at) | (u16(at + 2) << 16); };
    constexpr std::string_view wanted = "xl/workbook.bin";
    if (source.size() < 22 || u32(0) != 0x04034b50) return false;
    const auto lowest = source.size() - 22 > 65535 ? source.size() - 22 - 65535 : 0;
    for (auto end = source.size() - 22 + 1; end-- > lowest;) {
        if (u32(end) != 0x06054b50) continue;
        std::size_t at = u32(end + 16);
        for (auto left = u16(end + 10); left; --left) {
            if (at > end || end - at < 46 || u32(at) != 0x02014b50) return false;
            const std::size_t length = u16(at + 28);
            if (end - at - 46 < length) return false;
            if (length == wanted.size()) {
                bool same = true;
                for (std::size_t i = 0; i < length; ++i) {
                    const auto c = byte(at + 46 + i);
                    same = same && (c >= 'A' && c <= 'Z' ? c + 32 : c) == static_cast<unsigned char>(wanted[i]);
                }
                if (same) return true;
            }
            at += 46 + length + u16(at + 30) + u16(at + 32);
        }
        return false;
    }
    return false;
}

std::string RangeName(const CellRange& range) {
    const auto cell = [](std::uint32_t row, std::uint32_t column) {
        std::string name;
        for (std::uint64_t c = std::uint64_t(column) + 1; c; c = (c - 1) / 26) name.insert(name.begin(), static_cast<char>('A' + (c - 1) % 26));
        return name + std::to_string(std::uint64_t(row) + 1);
    };
    return cell(range.firstRow, range.firstColumn) + ":" + cell(range.lastRow, range.lastColumn);
}

namespace {
struct Description { std::string_view code, message; };
Description Describe(Error error) noexcept {
    switch (error) {
        case Error::none: return {"none", "Workbook converted."};
        case Error::source_limit: return {"source_limit", "The workbook is larger than this conversion admits."};
        case Error::container: return {"package_invalid", "The workbook package is invalid."};
        case Error::package_encrypted: return {"package_encrypted", "The workbook is password-protected; remove the password first."};
        case Error::ole_compound_file: return {"ole_compound_file", "The file is an OLE2 file (for example a legacy .xls workbook), not a binary .xlsb package."};
        case Error::package_invalid: return {"package_invalid", "The workbook's package relationships are missing or invalid."};
        case Error::missing_part: return {"missing_part", "A part that the workbook refers to is missing from the package."};
        case Error::not_workbook: return {"not_workbook", "The package does not hold an Excel workbook."};
        case Error::xml_workbook: return {"xml_workbook", "The workbook is stored as XML (.xlsx or .xlsm), not in the binary .xlsb form."};
        case Error::malformed_record: return {"malformed_record", "A binary record is invalid or truncated."};
        case Error::malformed_workbook: return {"malformed_workbook", "The workbook part is malformed or incomplete."};
        case Error::malformed_strings: return {"malformed_strings", "The shared-strings part is malformed or incomplete."};
        case Error::malformed_styles: return {"malformed_styles", "The styles part is malformed or incomplete."};
        case Error::malformed_worksheet: return {"malformed_worksheet", "The worksheet part is malformed or incomplete."};
        case Error::invalid_number: return {"invalid_number", "A cell holds a number that is not finite."};
        case Error::invalid_error_code: return {"invalid_error_code", "A cell holds an unknown error code."};
        case Error::string_index: return {"string_index", "A cell refers to a shared string that does not exist."};
        case Error::duplicate_cell: return {"duplicate_cell", "The worksheet stores two values for the same cell."};
        case Error::sheet_not_found: return {"sheet_not_found", "The selected sheet does not exist in the workbook."};
        case Error::sheet_unsupported: return {"sheet_unsupported", "The selected sheet is a chart, dialog, macro or module sheet without a table of cells."};
        case Error::sheet_limit: return {"sheet_limit", "The workbook holds more sheets than this conversion admits."};
        case Error::row_limit: return {"row_limit", "The worksheet has more rows than this conversion admits."};
        case Error::column_limit: return {"column_limit", "The worksheet has more columns than this conversion admits."};
        case Error::cell_limit: return {"cell_limit", "The worksheet's used range holds more cells than this conversion admits."};
        case Error::cell_size_limit: return {"cell_size_limit", "A cell is longer than this conversion admits."};
        case Error::text_limit: return {"text_limit", "The worksheet holds more text than this conversion admits."};
        case Error::string_limit: return {"string_limit", "The workbook holds more shared strings than this conversion admits."};
        case Error::style_limit: return {"style_limit", "The workbook holds more cell formats than this conversion admits."};
        case Error::merge_limit: return {"merge_limit", "The worksheet holds more merged ranges than this conversion admits."};
        case Error::model_limit: return {"model_limit", "The worksheet needs more memory than this conversion admits."};
        case Error::allocation_failed: return {"allocation_failed", "The conversion ran out of memory."};
    }
    return {"internal_failure", "The workbook conversion failed."};
}
}
std::string_view ErrorCode(const DecodeResult& result) noexcept {
    return result.error == Error::container ? document::ErrorCode(result.package) : Describe(result.error).code;
}
std::string_view ErrorMessage(const DecodeResult& result) noexcept {
    return result.error == Error::container ? kit::Describe(result.package) : Describe(result.error).message;
}
} // namespace arken::fmt::xlsb
