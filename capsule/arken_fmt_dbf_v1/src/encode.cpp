#include "arken_fmt_dbf_v1/dbf.hpp"
#include "code_pages.hpp"
#include <algorithm>
#include <new>
#include <set>
#include <utility>

namespace arken::fmt::dbf {
namespace {
using arken::document::v1::tabular::CellKind;
using arken::document::v1::tabular::TableCell;
constexpr std::size_t maximumColumns = 255, maximumText = 254, maximumNumber = 20, maximumDecimals = 18, nameBytes = 10;

struct EncodeError { Error error; };

// Text -> bytes of the output code page.
class Encoder {
public:
    explicit Encoder(const detail::CodePage* page) {
        if (!page) return;
        single_ = true;
        for (std::size_t i = 0; i < page->upper.size(); ++i)
            if (page->upper[i]) reverse_.emplace_back(page->upper[i], static_cast<char>(static_cast<unsigned char>(0x80 + i)));
        std::sort(reverse_.begin(), reverse_.end());
    }
    // Appends one scalar; false when the page has no byte for it.
    [[nodiscard]] bool append(std::string& out, std::uint32_t scalar) const {
        if (scalar < 0x80 || !single_) { detail::AppendUtf8(out, scalar); return true; }
        const auto it = std::lower_bound(reverse_.begin(), reverse_.end(), scalar,
            [](const auto& entry, std::uint32_t value) { return entry.first < value; });
        if (it == reverse_.end() || it->first != scalar) return false;
        out.push_back(it->second);
        return true;
    }

private:
    bool single_ = false;
    std::vector<std::pair<std::uint32_t, char>> reverse_;
};
detail::Utf8Step Next(const std::string& text, std::size_t at) {
    const auto step = detail::ReadUtf8(text, at);
    if (!step.length) throw EncodeError{Error::invalid_text};
    return step;
}
bool Representable(const Encoder& encoder, const std::string& text) {
    std::string scratch;
    for (std::size_t at = 0; at < text.size();) {
        const auto step = Next(text, at);
        scratch.clear();
        if (!encoder.append(scratch, step.scalar)) return false;
        at += step.length;
    }
    return true;
}
struct Fitted {
    std::string bytes;
    bool cut = false;
    std::uint64_t nuls = 0;
};
Fitted Fit(const Encoder& encoder, const std::string& text, std::size_t maximum) {
    Fitted out;
    for (std::size_t at = 0; at < text.size();) {
        const auto step = Next(text, at);
        const auto before = out.bytes.size();
        if (step.scalar == 0) ++out.nuls;
        if (!encoder.append(out.bytes, step.scalar ? step.scalar : ' ')) throw EncodeError{Error::unrepresentable_text};
        if (out.bytes.size() > maximum) { out.bytes.resize(before); out.cut = true; return out; }
        at += step.length;
    }
    return out;
}

// A decimal number in plain notation; false when it is not one or needs more than `maximumNumber` digits.
struct Decimal {
    bool negative = false;
    std::string whole, fraction;
};
bool ParseDecimal(std::string_view text, Decimal& out) {
    std::size_t at = 0;
    if (text.size() > 64) return false;
    if (at < text.size() && text[at] == '-') { out.negative = true; ++at; }
    const auto digits = [&] {
        const auto from = at;
        while (at < text.size() && text[at] >= '0' && text[at] <= '9') ++at;
        return std::string(text.substr(from, at - from));
    };
    out.whole = digits();
    if (out.whole.empty()) return false;
    if (at < text.size() && text[at] == '.') {
        ++at;
        out.fraction = digits();
        if (out.fraction.empty()) return false;
    }
    if (at < text.size() && (text[at] == 'e' || text[at] == 'E')) {
        ++at;
        bool down = false;
        if (at < text.size() && (text[at] == '+' || text[at] == '-')) down = text[at++] == '-';
        const auto exponentText = digits();
        if (exponentText.empty()) return false;
        std::size_t exponent = 0;
        for (const char c : exponentText) {
            exponent = exponent * 10 + static_cast<std::size_t>(c - '0');
            if (exponent > 400) return false;
        }
        for (; exponent > 0; --exponent) {
            auto& from = down ? out.whole : out.fraction;
            char digit = '0';
            if (!from.empty()) {
                digit = down ? from.back() : from.front();
                from.erase(down ? from.size() - 1 : 0, 1);
            }
            if (down) out.fraction.insert(out.fraction.begin(), digit);
            else out.whole.push_back(digit);
        }
        while (!out.fraction.empty() && out.fraction.back() == '0') out.fraction.pop_back();
    }
    if (at != text.size()) return false;
    out.whole.erase(0, std::min(out.whole.find_first_not_of('0'), out.whole.size()));
    if (out.whole.empty()) out.whole = "0";
    return out.whole.size() + out.fraction.size() <= maximumNumber;
}
bool ParseIsoDate(std::string_view text, std::string& compact) {
    if (text.size() != 10 || text[4] != '-' || text[7] != '-') return false;
    compact.clear();
    for (const char c : text) {
        if (c == '-') continue;
        if (c < '0' || c > '9') return false;
        compact.push_back(c);
    }
    if (compact.size() != 8) return false;
    const auto number = [&](std::size_t from, std::size_t count) {
        std::uint32_t value = 0;
        for (std::size_t i = 0; i < count; ++i) value = value * 10 + static_cast<std::uint32_t>(compact[from + i] - '0');
        return value;
    };
    return detail::ValidDate(number(0, 4), number(4, 2), number(6, 2));
}
int Boolean(std::string_view text) { // 1, 0 or -1
    std::string lowered(text.substr(0, 6));
    for (auto& c : lowered)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return lowered == "true" ? 1 : lowered == "false" ? 0 : -1;
}

struct Column {
    char type = 'C';
    std::size_t length = 1, decimals = 0;
    std::string name;
};
bool HasValue(const TableCell& cell) { return cell.kind != CellKind::empty && !cell.value.empty(); }

class Writer {
public:
    Writer(const Table& table, const EncodeOptions& options, const Limits& limits, EncodeResult& result)
        : table_(table), options_(options), limits_(limits), result_(result) {}

    void run() {
        const auto width = static_cast<std::size_t>(table_.columns);
        if (width == 0 || table_.rows.size() < (options_.header ? 1u : 0u)) throw EncodeError{Error::invalid_table};
        if (width > maximumColumns) throw EncodeError{Error::column_limit};
        for (const auto& row : table_.rows)
            if (row.size() != width) throw EncodeError{Error::invalid_table};
        first_ = options_.header ? 1 : 0;
        const std::uint64_t records = table_.rows.size() - first_;
        if (records > 0xffffffffull) throw EncodeError{Error::output_limit};
        columns_.resize(width);
        for (std::size_t c = 0; c < width; ++c) infer(c);
        const Encoder encoder = choosePage();
        for (std::size_t c = 0; c < width; ++c) measure(encoder, c);
        names(encoder);

        std::uint64_t recordBytes = 1;
        for (const auto& column : columns_) recordBytes += column.length;
        const std::uint64_t headerBytes = 32 + 32 * width + 1; // both fit 16 bits: at most 255 columns of 254 bytes
        const std::uint64_t total = headerBytes + records * recordBytes + 1;
        if (total > limits_.maximumOutputBytes) throw EncodeError{Error::output_limit};
        auto& out = result_.bytes;
        out.reserve(static_cast<std::size_t>(total));
        put(3, 1);
        put(options_.year - 1900, 1); put(options_.month, 1); put(options_.day, 1);
        put(static_cast<std::uint32_t>(records), 4);
        put(static_cast<std::uint32_t>(headerBytes), 2);
        put(static_cast<std::uint32_t>(recordBytes), 2);
        pad(17, 0); put(driver_, 1); pad(2, 0);
        std::uint32_t offset = 1;
        for (const auto& column : columns_) {
            field(column.name, 11, '\0', false);
            put(static_cast<std::uint8_t>(column.type), 1);
            put(offset, 4);
            put(static_cast<std::uint32_t>(column.length), 1); put(static_cast<std::uint32_t>(column.decimals), 1);
            pad(14, 0);
            offset += static_cast<std::uint32_t>(column.length);
        }
        put(0x0d, 1);
        for (std::size_t r = first_; r < table_.rows.size(); ++r) {
            put(' ', 1);
            for (std::size_t c = 0; c < width; ++c) value(encoder, columns_[c], table_.rows[r][c]);
        }
        put(0x1a, 1);
        auto& report = result_.report;
        report.records = records; report.columns = width;
        for (const auto& column : columns_)
            ++(column.type == 'C' ? report.characterFields : column.type == 'N' ? report.numericFields
                : column.type == 'L' ? report.logicalFields : report.dateFields);
    }

private:
    void put(std::uint32_t value, int count) {
        for (int i = 0; i < count; ++i) result_.bytes.push_back(static_cast<std::byte>((value >> (8 * i)) & 0xffu));
    }
    void pad(std::size_t count, std::uint8_t byte) { result_.bytes.insert(result_.bytes.end(), count, std::byte{byte}); }
    void field(const std::string& bytes, std::size_t width, char fill, bool right) {
        const auto gap = width - bytes.size(); // callers measured the column first
        if (right) pad(gap, static_cast<std::uint8_t>(fill));
        for (const char c : bytes) result_.bytes.push_back(static_cast<std::byte>(c));
        if (!right) pad(gap, static_cast<std::uint8_t>(fill));
    }
    void infer(std::size_t c) {
        auto& column = columns_[c];
        bool any = false, dates = true, booleans = true, kindNumbers = true, numbers = true, uniform = true;
        std::size_t whole = 0, fraction = 0;
        CellKind kind = CellKind::empty;
        std::string compact;
        for (std::size_t r = first_; r < table_.rows.size(); ++r) {
            const auto& cell = table_.rows[r][c];
            if (!HasValue(cell)) continue;
            if (any && cell.kind != kind) uniform = false;
            any = true;
            kind = cell.kind;
            if (dates && ((cell.kind != CellKind::date && cell.kind != CellKind::text) || !ParseIsoDate(cell.value, compact))) dates = false;
            if (booleans && (cell.kind != CellKind::boolean || Boolean(cell.value) < 0)) booleans = false;
            if (cell.kind != CellKind::number) kindNumbers = numbers = false;
            Decimal number;
            if (numbers && !ParseDecimal(cell.value, number)) numbers = false;
            if (!numbers) continue;
            whole = std::max(whole, number.whole.size() + (number.negative ? 1 : 0));
            fraction = std::max(fraction, number.fraction.size());
        }
        if (!any) return; // C(1)
        const auto digits = whole + (fraction ? fraction + 1 : 0);
        if (dates) { column.type = 'D'; column.length = 8; }
        else if (booleans) column.type = 'L';
        else if (numbers && digits <= maximumNumber && fraction <= maximumDecimals) {
            column.type = 'N'; column.length = digits; column.decimals = fraction;
        } else if (kindNumbers) ++result_.report.numericColumnsAsText;
        else if (!uniform) ++result_.report.mixedColumnsAsText;
    }
    Encoder choosePage() {
        std::string name = options_.codePage;
        const detail::CodePage* page = nullptr;
        if (name == "auto") {
            page = detail::FindCodePage("cp1252");
            const Encoder latin(page);
            bool fits = true;
            for (std::size_t r = 0; r < table_.rows.size() && fits; ++r)
                for (std::size_t c = 0; c < columns_.size() && fits; ++c)
                    if (r < first_ || columns_[c].type == 'C') fits = Representable(latin, table_.rows[r][c].value);
            if (!fits) page = nullptr;
        } else if (name != "utf-8") {
            page = detail::FindCodePage(name);
            if (!page || !page->driver) throw EncodeError{Error::invalid_options};
        }
        driver_ = page ? page->driver : 0xf0;
        result_.report.codePage = page ? std::string(page->name) : "utf-8";
        return Encoder(page);
    }
    void measure(const Encoder& encoder, std::size_t c) {
        auto& column = columns_[c];
        if (column.type != 'C') return;
        auto& report = result_.report;
        for (std::size_t r = first_; r < table_.rows.size(); ++r) {
            const auto& cell = table_.rows[r][c];
            if (!HasValue(cell)) continue;
            const auto fitted = Fit(encoder, cell.value, maximumText);
            column.length = std::max(column.length, fitted.bytes.size());
            report.replacedNulCharacters += fitted.nuls;
            if (fitted.cut) ++report.truncatedValues;
            else if (fitted.bytes.back() == ' ') ++report.trailingBlanks;
        }
    }
    void names(const Encoder& encoder) {
        std::set<std::string> used;
        const auto folded = [](std::string name) {
            for (auto& c : name)
                if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
            return name;
        };
        for (std::size_t c = 0; c < columns_.size(); ++c) {
            const std::string wanted = options_.header ? table_.rows[0][c].value : std::string();
            std::string clean = wanted;
            for (auto& ch : clean) {
                const auto u = static_cast<unsigned char>(ch);
                const bool word = (u >= '0' && u <= '9') || (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z') || u == '_' || u >= 0x80;
                if (!word) ch = '_';
            }
            if (clean.empty()) clean = "FIELD" + std::to_string(c + 1);
            std::string name = Fit(encoder, clean, nameBytes).bytes;
            // At most 255 names, so a free suffix exists below 256.
            for (std::size_t i = 2; used.contains(folded(name)); ++i) {
                const auto suffix = '_' + std::to_string(i);
                name = Fit(encoder, clean, nameBytes - suffix.size()).bytes + suffix;
            }
            used.insert(folded(name));
            if (options_.header) {
                const auto same = Fit(encoder, wanted, nameBytes);
                if (same.cut || same.bytes != name) ++result_.report.renamedFields;
            }
            columns_[c].name = std::move(name);
        }
    }
    void value(const Encoder& encoder, const Column& column, const TableCell& cell) {
        const bool any = HasValue(cell);
        std::string bytes;
        switch (column.type) {
            case 'D':
                if (any) (void)ParseIsoDate(cell.value, bytes);
                field(bytes, column.length, ' ', false);
                return;
            case 'L': put(!any ? '?' : Boolean(cell.value) == 1 ? 'T' : 'F', 1); return;
            case 'N':
                if (any) {
                    Decimal number;
                    (void)ParseDecimal(cell.value, number);
                    bytes = (number.negative ? "-" : "") + number.whole;
                    if (column.decimals) {
                        number.fraction.resize(column.decimals, '0');
                        bytes += '.' + number.fraction;
                    }
                }
                field(bytes, column.length, ' ', true);
                return;
            default:
                if (any) bytes = Fit(encoder, cell.value, column.length).bytes;
                field(bytes, column.length, ' ', false);
        }
    }

    const Table& table_;
    const EncodeOptions& options_;
    const Limits& limits_;
    EncodeResult& result_;
    std::vector<Column> columns_;
    std::size_t first_ = 0;
    std::uint8_t driver_ = 0;
};
}

EncodeResult Encode(const Table& table, const EncodeOptions& options, const Limits& limits) noexcept {
    const auto fail = [](Error error) {
        EncodeResult result;
        result.error = error;
        return result;
    };
    try {
        if (options.year < 1900 || options.year > 2155 || !detail::ValidDate(options.year, options.month, options.day)) return fail(Error::invalid_options);
        EncodeResult result;
        Writer(table, options, limits, result).run();
        return result;
    } catch (const EncodeError& error) {
        return fail(error.error);
    } catch (...) {
        return fail(Error::allocation_failed);
    }
}
} // namespace arken::fmt::dbf
