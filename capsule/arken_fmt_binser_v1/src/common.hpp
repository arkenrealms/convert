#pragma once
#include "arken_fmt_binser_v1/binser.hpp"
#include <algorithm>

namespace arken::fmt::binser::detail {
using models::Member;
using models::Value;
using models::ValueKind;

// Internal control flow only: every public function catches it and returns the failure.
struct Reject {
    registry::Failure failure;
};
[[noreturn]] void Fail(const char* code, const char* message);

// Report counters in first-use order.
class Counters {
public:
    void add(std::string_view name, std::uint64_t amount = 1);
    [[nodiscard]] registry::Report report() const;

private:
    std::vector<std::pair<std::string_view, std::uint64_t>> counts_; // names are string literals
};

// Bounded cursor. Every read checks the remaining length first.
class Source {
public:
    explicit Source(Bytes bytes) : bytes_(bytes) {}
    [[nodiscard]] std::size_t position() const noexcept { return at_; }
    [[nodiscard]] std::size_t remaining() const noexcept { return bytes_.size() - at_; }
    [[nodiscard]] bool atEnd() const noexcept { return at_ == bytes_.size(); }
    [[nodiscard]] std::uint8_t peek() const;
    std::uint8_t u8();
    Bytes take(std::uint64_t count);
    std::uint64_t big(unsigned width);
    std::uint64_t little(unsigned width);

private:
    Bytes bytes_;
    std::size_t at_ = 0;
};

// Shared reader state: the budgets are charged before the matching allocation.
class Builder {
public:
    Builder(const ReadOptions& options, const Limits& limits) : options(options), limits(limits) {}
    void items(std::uint64_t count, std::uint64_t each);
    void memory(std::uint64_t bytes);
    void level(std::uint32_t depth); // depth of the container about to be created, 1 = top level
    [[nodiscard]] std::string text(Bytes bytes, const char* what = "text");
    [[nodiscard]] Value textValue(Bytes bytes) { return Value::Text(text(bytes)); }
    [[nodiscard]] Value bytesValue(Bytes bytes);
    // A carrier object: one level at `depth`, members appended by the caller through put().
    [[nodiscard]] Value carrier(std::uint32_t depth) { level(depth); return Value::Object(); }
    void put(Value& object, std::string_view name, Value value);
    [[nodiscard]] std::string keyText(const Value& key); // counts or rejects per options
    void finishObject(std::vector<Member>& members);     // duplicate names
    // Wraps several top-level values, applying the sequence option.
    template <class ReadOne> [[nodiscard]] Value top(Source& source, ReadOne&& one, const char* trailing) {
        Value first = one();
        if (options.sequence == Sequence::reject && !source.atEnd()) Fail("trailing_data", trailing);
        if (options.sequence != Sequence::array && source.atEnd()) return first;
        if (deepest_ >= limits.maximumDepth) Fail("depth_limit", "The values are nested more deeply than this conversion admits.");
        auto list = Value::Array();
        items(1, sizeof(Value));
        list.array.push_back(std::move(first));
        while (!source.atEnd()) {
            if (deepest_ >= limits.maximumDepth) Fail("depth_limit", "The values are nested more deeply than this conversion admits.");
            memory(sizeof(Value));
            list.array.push_back(one());
        }
        if (deepest_ >= limits.maximumDepth) Fail("depth_limit", "The values are nested more deeply than this conversion admits.");
        counters.add("sequence_values", list.array.size());
        return list;
    }
    const ReadOptions& options;
    const Limits& limits;
    Counters counters;

private:
    std::uint64_t items_ = 0, memory_ = 0;
    std::uint32_t deepest_ = 0;
};

class Sink {
public:
    explicit Sink(std::uint64_t limit) : limit_(limit) {}
    void u8(std::uint8_t value) { room(1); bytes.push_back(std::byte{value}); }
    void big(std::uint64_t value, unsigned width);
    void little(std::uint64_t value, unsigned width);
    void raw(Bytes value) { room(value.size()); bytes.insert(bytes.end(), value.begin(), value.end()); }
    void raw(std::string_view value) { raw(std::as_bytes(std::span(value))); }
    std::vector<std::byte> bytes;

private:
    void room(std::uint64_t more) const {
        if (more > limit_ || bytes.size() > limit_ - more) Fail("output_limit", "The output is larger than this conversion admits.");
    }
    std::uint64_t limit_;
};

[[nodiscard]] bool ValidUtf8(Bytes) noexcept;
[[nodiscard]] std::string Base64Url(Bytes);
[[nodiscard]] bool Base64Decode(std::string_view, std::vector<std::byte>&);

// Seconds since 1970-01-01T00:00:00Z plus 0..999999999 nanoseconds.
struct Instant {
    std::int64_t seconds = 0;
    std::uint32_t nanoseconds = 0;
};
inline constexpr std::int64_t firstSecond = -62167219200, lastSecond = 253402300799; // years 0000..9999
[[nodiscard]] inline bool Representable(std::int64_t seconds) { return seconds >= firstSecond && seconds <= lastSecond; }
[[nodiscard]] std::string FormatInstant(Instant);             // seconds must be Representable
[[nodiscard]] std::string FormatDate(std::int64_t days);      // days since 1970-01-01, year 0..9999
enum class TimeShape : std::uint8_t { invalid, instant, local, date, time };
struct ParsedTime {
    TimeShape shape = TimeShape::invalid;
    Instant instant;      // shape instant only
    bool rounded = false; // more than nanosecond precision, or a leap second
    bool offset = false;  // a non-zero UTC offset was applied
};
[[nodiscard]] ParsedTime ParseTime(std::string_view);
[[nodiscard]] bool InstantFromReal(double, Instant&, bool& rounded); // false when not finite or not Representable

// Model checks shared by the writers: depth, value count, UTF-8, unique names.
void CheckModel(const Value&, const Limits&);
[[nodiscard]] const Value* Get(const Value& object, std::string_view name);
// The value of the only member when `value` is an object holding exactly `name`.
[[nodiscard]] const Value* Only(const Value& value, std::string_view name);
// An instant for formats that store one; nullptr-like false means "write it as text" (counted).
// `unit`: nanoseconds the format can tell apart; anything finer is counted as rounded, once per value.
[[nodiscard]] bool InstantOf(const Value&, Counters&, Instant&, std::uint32_t unit = 1);

template <class Run> [[nodiscard]] ReadResult Reading(Bytes source, const Limits& limits, Run&& run) {
    ReadResult result;
    try {
        if (source.size() > limits.maximumSourceBytes) Fail("source_limit", "The source file is larger than this conversion admits.");
        if (source.empty()) Fail("truncated", "The file ends before its data does.");
        run(result);
    } catch (const Reject& reject) {
        result = {};
        result.failure = reject.failure;
    } catch (const std::bad_alloc&) {
        result = {};
        result.failure = registry::Failure{"allocation_failed", "The conversion ran out of memory."};
    }
    return result;
}
template <class Run> [[nodiscard]] WriteResult Writing(const Value& value, const Limits& limits, Run&& run) {
    WriteResult result;
    try {
        CheckModel(value, limits);
        Sink sink(limits.maximumOutputBytes);
        Counters counters;
        run(sink, counters);
        result.bytes = std::move(sink.bytes);
        result.report = counters.report();
    } catch (const Reject& reject) {
        result = {};
        result.failure = reject.failure;
    } catch (const std::bad_alloc&) {
        result = {};
        result.failure = registry::Failure{"allocation_failed", "The conversion ran out of memory."};
    }
    return result;
}
} // namespace arken::fmt::binser::detail
