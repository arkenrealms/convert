#include "document.hpp"
#include "arken_format_contract_v1/number_text.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <map>
#include <set>

namespace arken::fmt::xml {
namespace {
using namespace detail;
using models::Member;
using models::Value;
using models::ValueKind;

// Finds a member by name: linear for small objects, indexed once they grow.
class MemberIndex {
public:
    // Position of `name`, or the size of `object` when absent.
    std::size_t find(const std::vector<Member>& object, std::string_view name) {
        if (object.size() <= 16) {
            for (std::size_t i = 0; i < object.size(); ++i)
                if (object[i].name == name) return i;
            return object.size();
        }
        for (; indexed_ < object.size(); ++indexed_) map_.emplace(object[indexed_].name, indexed_);
        const auto found = map_.find(name);
        return found == map_.end() ? object.size() : found->second;
    }

private:
    std::map<std::string, std::size_t, std::less<>> map_;
    std::size_t indexed_ = 0;
};
void CheckKeys(const std::string& prefix, const std::string& textKey) {
    const auto valid = [](std::string_view text, std::size_t maximum) {
        if (text.size() > maximum) return false;
        std::size_t at = 0;
        char32_t c = 0;
        while (at < text.size())
            if (!NextScalar(text, at, c) || c < 0x20) return false;
        return true;
    };
    if (!valid(prefix, 64) || !valid(textKey, 64) || textKey.empty() || textKey == mixedKey) throw Fail{Error::invalid_options};
}

// ---- document -> value ----
class Mapper {
public:
    Mapper(const Document& document, const ReadOptions& options, const Limits& limits, Statistics& statistics, std::uint64_t used)
        : d_(document), options_(options), limits_(limits), statistics_(statistics), used_(used),
          always_(options.alwaysArray.begin(), options.alwaysArray.end()) {}

    Value run() {
        for (const auto& event : d_.events) {
            switch (event.kind) {
                case EventKind::start: {
                    Frame frame;
                    frame.start = &event;
                    frame.keep = event.flags & keepText;
                    frame.mixed = frame.keep && (event.flags & hasElements);
                    checkElementName(d_.view(event.name));
                    open_.push_back(std::move(frame));
                    break;
                }
                case EventKind::text:
                case EventKind::cdata: text(event); break;
                case EventKind::end: {
                    auto built = build(open_.back());
                    const auto name = open_.back().start->name;
                    open_.pop_back();
                    if (open_.empty()) {
                        if (built.height + 1 > models::maximumValueDepth) throw Fail{Error::depth_limit};
                        auto result = Value::Object();
                        charge(2 * sizeof(Member) + name.size);
                        result.object.push_back({std::string(d_.view(name)), std::move(built.value)});
                        return result; // only comments and instructions can follow the document element
                    }
                    charge(2 * sizeof(Item));
                    built.name = name;
                    open_.back().items.push_back(std::move(built));
                    break;
                }
                default: break;
            }
        }
        throw Fail{Error::invalid_model};
    }

private:
    struct Item {
        Slice name; // empty for text
        Value value;
        std::uint32_t height = 1;
    };
    struct Frame {
        const Event* start = nullptr;
        bool keep = false, mixed = false;
        std::string text;
        std::vector<Item> items;
    };
    void charge(std::uint64_t bytes) {
        used_ += bytes;
        if (used_ > limits_.maximumModelBytes) throw Fail{Error::model_limit};
    }
    void text(const Event& event) {
        auto& top = open_.back();
        if (!top.keep) {
            ++statistics_.whitespaceDropped;
            return;
        }
        const auto view = d_.view(event.content);
        charge(2 * view.size());
        if (!top.mixed) {
            top.text += view;
            return;
        }
        if (top.items.empty() || top.items.back().name.size) {
            charge(2 * sizeof(Item));
            top.items.push_back({{}, Value::Text({}), 1});
        }
        top.items.back().value.text += view;
    }
    void checkElementName(std::string_view name) const {
        if (name == options_.textKey || name == mixedKey || (!options_.attributePrefix.empty() && name.starts_with(options_.attributePrefix)))
            throw Fail{Error::name_collision};
    }
    [[nodiscard]] bool interleaved(const std::vector<Item>& items) const {
        std::set<std::string_view> seen;
        std::string_view previous;
        for (const auto& item : items) {
            const auto name = d_.view(item.name);
            if (name == previous) continue;
            if (!seen.insert(name).second) return true;
            previous = name;
        }
        return false;
    }
    Item build(Frame& frame) {
        const auto& event = *frame.start;
        if (!event.attributeCount && frame.items.empty()) {
            Item item;
            item.value = Value::Text(std::move(frame.text));
            return item;
        }
        Item result;
        result.value = Value::Object();
        auto& object = result.value.object;
        std::uint32_t height = 0;
        MemberIndex index;
        for (std::size_t i = 0; i < event.attributeCount; ++i) {
            const auto& attribute = d_.attributes[event.firstAttribute + i];
            charge(2 * sizeof(Member) + options_.attributePrefix.size() + attribute.name.size + attribute.value.size);
            auto name = options_.attributePrefix + std::string(d_.view(attribute.name));
            if (name == options_.textKey || name == mixedKey) throw Fail{Error::name_collision};
            object.push_back({std::move(name), Value::Text(std::string(d_.view(attribute.value)))});
            height = 1;
        }
        const bool shuffled = !frame.mixed && frame.items.size() > 2 && interleaved(frame.items);
        if (frame.mixed || (shuffled && options_.preserveOrder)) {
            ++statistics_.mixedElements;
            auto array = Value::Array();
            charge(2 * sizeof(Member) + frame.items.size() * sizeof(Value));
            array.array.reserve(frame.items.size());
            std::uint32_t inner = 0;
            for (auto& item : frame.items) {
                if (!item.name.size) {
                    inner = std::max(inner, 1u);
                    array.array.push_back(std::move(item.value));
                    continue;
                }
                inner = std::max(inner, item.height + 1);
                charge(sizeof(Member) + item.name.size);
                auto wrapped = Value::Object();
                wrapped.object.push_back({std::string(d_.view(item.name)), std::move(item.value)});
                array.array.push_back(std::move(wrapped));
            }
            object.push_back({std::string(mixedKey), std::move(array)});
            height = std::max(height, inner + 1);
        } else {
            if (shuffled) ++statistics_.reorderedElements;
            if (!frame.text.empty()) {
                charge(2 * sizeof(Member));
                object.push_back({options_.textKey, Value::Text(std::move(frame.text))});
                height = std::max(height, 1u);
            }
            const auto attributes = object.size();
            std::vector<std::uint32_t> heights; // of each child member's first item
            charge(frame.items.size() * sizeof(std::uint32_t));
            for (auto& item : frame.items) {
                const auto name = d_.view(item.name);
                const auto at = index.find(object, name);
                if (at < attributes) throw Fail{Error::name_collision}; // possible with an empty prefix only
                if (at == object.size()) {
                    charge(2 * sizeof(Member) + name.size());
                    const bool always = always_.contains(name);
                    height = std::max(height, item.height + (always ? 1 : 0));
                    heights.push_back(item.height);
                    if (always) {
                        auto array = Value::Array();
                        array.array.push_back(std::move(item.value));
                        item.value = std::move(array);
                    }
                    object.push_back({std::string(name), std::move(item.value)});
                    continue;
                }
                charge(2 * sizeof(Value));
                height = std::max(height, item.height + 1);
                auto& existing = object[at].value; // an element never maps to an array by itself
                if (existing.kind != ValueKind::array) {
                    auto array = Value::Array();
                    array.array.push_back(std::move(existing));
                    existing = std::move(array);
                    height = std::max(height, heights[at - attributes] + 1);
                }
                existing.array.push_back(std::move(item.value));
            }
        }
        result.height = height + 1;
        if (result.height > models::maximumValueDepth) throw Fail{Error::depth_limit};
        return result;
    }

    const Document& d_;
    const ReadOptions& options_;
    const Limits& limits_;
    Statistics& statistics_;
    std::uint64_t used_;
    std::set<std::string, std::less<>> always_;
    std::vector<Frame> open_;
};

// ---- value -> document ----
class Builder {
public:
    Builder(const WriteOptions& options, const Limits& limits, Statistics& statistics)
        : options_(options), limits_(limits), statistics_(statistics) {
        limits_.maximumDepth = std::min(limits.maximumDepth, models::maximumValueDepth);
        limits_.maximumModelBytes = std::min<std::uint64_t>(limits.maximumModelBytes, 0xFFFFFFFFu);
    }

    Document run(const Value& value) {
        if (!options_.root.empty()) {
            element(elementName(options_.root), value, 1);
            return std::move(document_);
        }
        if (value.kind != ValueKind::object || value.object.size() != 1 || value.object.front().value.kind == ValueKind::array
            || special(value.object.front().name))
            throw Fail{Error::missing_root};
        element(elementName(value.object.front().name), value.object.front().value, 1);
        return std::move(document_);
    }

private:
    [[nodiscard]] bool isAttribute(std::string_view name) const {
        return !options_.attributePrefix.empty() && name != options_.textKey && name != mixedKey && name.starts_with(options_.attributePrefix);
    }
    [[nodiscard]] bool special(std::string_view name) const {
        return name == options_.textKey || name == mixedKey || isAttribute(name);
    }
    void charge(std::uint64_t bytes, bool item = true) {
        if (item && ++items_ > limits_.maximumItems) throw Fail{Error::item_limit};
        room(bytes);
    }
    void room(std::uint64_t bytes) {
        if (bytes > limits_.maximumModelBytes || used_ > limits_.maximumModelBytes - bytes) throw Fail{Error::model_limit};
        used_ += bytes;
    }
    [[nodiscard]] static bool isEscape(std::string_view rest) { // "_xHHHH_" or "_xHHHHHHHH_"
        for (const std::size_t digits : {std::size_t(4), std::size_t(8)})
            if (rest.size() >= digits + 3 && rest[1] == 'x' && rest[digits + 2] == '_'
                && std::ranges::all_of(rest.substr(2, digits), [](char c) {
                       return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
                   }))
                return true;
        return false;
    }
    std::string elementName(std::string_view name) {
        std::string encoded;
        if (options_.encodeNames && name.size() <= limits_.maximumNameBytes) {
            for (std::size_t at = 0; at < name.size();) {
                const auto start = at;
                char32_t c = 0;
                if (!NextScalar(name, at, c)) throw Fail{Error::invalid_model};
                const bool fine = start == 0 ? IsNameStart(c) : IsNameChar(c);
                if (fine && !(c == '_' && isEscape(name.substr(start)))) {
                    encoded += name.substr(start, at - start);
                    continue;
                }
                static constexpr std::string_view digits = "0123456789ABCDEF";
                encoded += "_x";
                for (int shift = c > 0xFFFF ? 28 : 12; shift >= 0; shift -= 4) encoded.push_back(digits[(c >> shift) & 0xF]);
                encoded.push_back('_');
            }
            if (encoded != name) ++statistics_.encodedNames;
            name = encoded;
        }
        if (name.size() > limits_.maximumNameBytes) throw Fail{Error::name_limit};
        if (!IsName(name)) throw Fail{Error::unrepresentable_name};
        return std::string(name);
    }
    Slice store(std::string_view text) {
        room(2 * text.size());
        const Slice slice{static_cast<std::uint32_t>(document_.pool.size()), static_cast<std::uint32_t>(text.size())};
        document_.pool.append(text);
        return slice;
    }
    Event& push(EventKind kind) {
        charge(eventCost, kind != EventKind::end);
        document_.events.push_back({});
        document_.events.back().kind = kind;
        return document_.events.back();
    }
    // Stores the lexical form of a scalar.
    Slice scalar(const Value& value) {
        std::array<char, 64> buffer{};
        const auto number = [&](auto v) {
            const auto end = arken::number_text::ToChars(buffer.data(), buffer.data() + buffer.size(), v).ptr;
            return std::string_view(buffer.data(), static_cast<std::size_t>(end - buffer.data()));
        };
        switch (value.kind) {
            case ValueKind::null: ++statistics_.nulls; return {};
            case ValueKind::boolean: ++statistics_.typedScalars; return store(value.boolean ? "true" : "false");
            case ValueKind::integer: ++statistics_.typedScalars; return store(number(value.integer));
            case ValueKind::unsignedInteger: ++statistics_.typedScalars; return store(number(value.unsignedInteger));
            case ValueKind::real: // XML Schema xs:double forms
                ++statistics_.typedScalars;
                if (std::isnan(value.real)) return store("NaN");
                if (std::isinf(value.real)) return store(value.real > 0 ? "INF" : "-INF");
                return store(number(value.real));
            case ValueKind::timestamp: ++statistics_.typedScalars; [[fallthrough]];
            case ValueKind::text: {
                room(2 * value.text.size());
                std::size_t at = 0;
                char32_t c = 0;
                while (at < value.text.size()) {
                    if (!NextScalar(value.text, at, c)) throw Fail{Error::invalid_model};
                    if (!IsChar(c)) throw Fail{Error::unrepresentable_character};
                }
                return store(value.text);
            }
            case ValueKind::bytes: return base64(value.bytes);
            case ValueKind::array:
            case ValueKind::object: break;
        }
        throw Fail{Error::unsupported_value};
    }
    Slice base64(const std::vector<std::byte>& bytes) {
        ++statistics_.base64Values;
        static constexpr std::string_view alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        room(std::uint64_t(bytes.size()) * 3);
        const auto start = document_.pool.size();
        for (std::size_t i = 0; i < bytes.size(); i += 3) {
            const auto at = [&](std::size_t k) { return k < bytes.size() ? std::to_integer<unsigned>(bytes[k]) : 0u; };
            const unsigned group = (at(i) << 16) | (at(i + 1) << 8) | at(i + 2);
            document_.pool.push_back(alphabet[group >> 18]);
            document_.pool.push_back(alphabet[(group >> 12) & 63]);
            document_.pool.push_back(i + 1 < bytes.size() ? alphabet[(group >> 6) & 63] : '=');
            document_.pool.push_back(i + 2 < bytes.size() ? alphabet[group & 63] : '=');
        }
        return {static_cast<std::uint32_t>(start), static_cast<std::uint32_t>(document_.pool.size() - start)};
    }
    void text(const Value& value, std::uint8_t flags = 0) {
        const auto content = scalar(value);
        if (!content.size) return;
        auto& event = push(EventKind::text);
        event.content = content;
        event.flags = flags;
    }
    void attributes(const Value& value, std::size_t start) {
        const auto first = document_.attributes.size();
        std::set<std::string> seen;
        for (const auto& member : value.object) {
            if (!isAttribute(member.name)) continue;
            if (member.value.kind == ValueKind::array || member.value.kind == ValueKind::object) throw Fail{Error::unsupported_value};
            const auto name = elementName(std::string_view(member.name).substr(options_.attributePrefix.size()));
            if (!seen.insert(name).second) throw Fail{Error::invalid_model};
            if (seen.size() > std::min<std::uint32_t>(limits_.maximumAttributes, 0xFFFF)) throw Fail{Error::attribute_limit};
            charge(attributeCost);
            Attribute item;
            item.name = store(name);
            item.value = scalar(member.value);
            document_.attributes.push_back(item);
        }
        document_.events[start].firstAttribute = static_cast<std::uint32_t>(first);
        document_.events[start].attributeCount = static_cast<std::uint16_t>(document_.attributes.size() - first);
    }
    // Recursion is bounded: every call opens one element, checked against maximumDepth.
    void element(const std::string& name, const Value& value, std::uint32_t depth) {
        if (depth > limits_.maximumDepth) throw Fail{Error::depth_limit};
        const auto start = document_.events.size();
        const auto tag = store(name);
        push(EventKind::start).name = tag;
        ++statistics_.elements;
        if (value.kind == ValueKind::array) {
            ++statistics_.unnamedArrays;
            if (value.array.empty()) ++statistics_.emptyArrays;
            const auto item = elementName(options_.itemName);
            for (const auto& entry : value.array) element(item, entry, depth + 1);
        } else if (value.kind == ValueKind::object) {
            if (value.object.empty()) ++statistics_.emptyObjects;
            attributes(value, start);
            members(value, depth);
        } else {
            text(value);
        }
        push(EventKind::end).name = tag;
    }
    void members(const Value& value, std::uint32_t depth) {
        const Value* mixedContent = nullptr;
        std::size_t texts = 0, children = 0;
        for (const auto& member : value.object) {
            if (member.name == mixedKey) {
                if (mixedContent) throw Fail{Error::invalid_model};
                mixedContent = &member.value;
            } else if (member.name == options_.textKey) {
                if (texts++) throw Fail{Error::invalid_model};
            } else if (!isAttribute(member.name)) {
                ++children;
            }
        }
        if (mixedContent) {
            if (texts || children || mixedContent->kind != ValueKind::array) throw Fail{Error::unsupported_value};
            mixed(mixedContent->array, depth);
            return;
        }
        for (const auto& member : value.object) {
            if (isAttribute(member.name)) continue;
            if (member.name == options_.textKey) {
                if (member.value.kind == ValueKind::array || member.value.kind == ValueKind::object) throw Fail{Error::unsupported_value};
                text(member.value, children && isBlank(member.value) ? explicitText : 0);
                continue;
            }
            const auto name = elementName(member.name);
            if (member.value.kind != ValueKind::array) {
                element(name, member.value, depth + 1);
                continue;
            }
            if (member.value.array.empty()) ++statistics_.emptyArrays;
            if (member.value.array.size() == 1) ++statistics_.singleItemArrays;
            for (const auto& entry : member.value.array) element(name, entry, depth + 1);
        }
    }
    // Writes nothing but whitespace, or nothing at all.
    [[nodiscard]] static bool isBlank(const Value& value) {
        return value.kind == ValueKind::null || (value.kind == ValueKind::bytes && value.bytes.empty())
            || (value.kind == ValueKind::text && IsWhitespace(value.text));
    }
    void mixed(const std::vector<Value>& items, std::uint32_t depth) {
        // When all the text is blank, a reader would take it for formatting: mark it as deliberate.
        const bool blank = std::ranges::all_of(items, [](const Value& v) { return v.kind == ValueKind::object || isBlank(v); });
        if (std::ranges::any_of(items, [](const Value& v) { return v.kind == ValueKind::object; })) ++statistics_.mixedElements;
        for (const auto& item : items) {
            if (item.kind != ValueKind::object) {
                text(item, blank ? explicitText : 0);
                continue;
            }
            if (item.object.size() != 1 || special(item.object.front().name) || item.object.front().value.kind == ValueKind::array)
                throw Fail{Error::unsupported_value};
            element(elementName(item.object.front().name), item.object.front().value, depth + 1);
        }
    }

    const WriteOptions& options_;
    Limits limits_;
    Statistics& statistics_;
    Document document_;
    std::uint64_t items_ = 0, used_ = 0;
};

template <class Result, class Work> Result Guard(Work work) noexcept {
    Result result;
    const auto fail = [&](Failure failure) {
        result = Result{};
        result.failure = failure;
    };
    try {
        work(result);
    } catch (const Fail& failure) {
        fail({failure.error, failure.line});
    } catch (...) { // std::bad_alloc or std::length_error: the only other sources
        fail({Error::model_limit, 0});
    }
    return result;
}
} // namespace

ReadResult Decode(Bytes source, const ReadOptions& options, const Limits& limits) noexcept {
    return Guard<ReadResult>([&](ReadResult& result) {
        CheckKeys(options.attributePrefix, options.textKey);
        for (const auto& name : options.alwaysArray)
            if (!IsName(name)) throw Fail{Error::invalid_options};
        std::uint64_t used = 0;
        const auto document = Parse(source, limits, options.preserveWhitespace, result.statistics, used);
        result.value = Mapper(document, options, limits, result.statistics, used).run();
    });
}
WriteResult Encode(const Value& value, const WriteOptions& options, const Limits& limits) noexcept {
    return Guard<WriteResult>([&](WriteResult& result) {
        CheckKeys(options.attributePrefix, options.textKey);
        if (options.indent > 8 || !IsName(options.itemName) || (!options.root.empty() && !IsName(options.root))) throw Fail{Error::invalid_options};
        auto document = Builder(options, limits, result.statistics).run(value);
        Classify(document, false);
        CountUndeclaredPrefixes(document, result.statistics);
        result.bytes = Serialize(document, {options.indent, options.declaration, false}, limits, result.statistics);
        result.statistics.attributes = document.attributes.size();
    });
}
WriteResult Reformat(Bytes source, const ReformatOptions& options, const Limits& limits) noexcept {
    return Guard<WriteResult>([&](WriteResult& result) {
        if (options.indent > 8) throw Fail{Error::invalid_options};
        std::uint64_t used = 0;
        const auto document = Parse(source, limits, false, result.statistics, used);
        result.bytes = Serialize(document, {options.indent, options.declaration, options.dropComments}, limits, result.statistics);
    });
}

bool Sniff(Bytes source) noexcept {
    try {
        std::string_view raw(reinterpret_cast<const char*>(source.data()), std::min<std::size_t>(source.size(), 8192));
        using namespace std::string_view_literals;
        std::string text;
        if (raw.starts_with("\xEF\xBB\xBF"sv)) raw.remove_prefix(3);
        const bool little = raw.starts_with("\xFF\xFE"sv) || raw.starts_with("<\0"sv), big = raw.starts_with("\xFE\xFF"sv) || raw.starts_with("\0<"sv);
        if (little || big) { // ASCII view: enough to find the names below
            if (static_cast<unsigned char>(raw[0]) >= 0xFE) raw.remove_prefix(2);
            for (std::size_t i = 0; i + 1 < raw.size(); i += 2) {
                const char low = raw[little ? i : i + 1], high = raw[little ? i + 1 : i];
                text.push_back(high == 0 && static_cast<unsigned char>(low) < 0x80 ? low : '?');
            }
            raw = text;
        }
        if (!raw.starts_with("<?xml") || raw.size() < 6 || !IsSpace(raw[5])) return false;
        std::size_t at = 0;
        std::string_view root;
        while (root.empty()) {
            at = raw.find('<', at);
            if (at == std::string_view::npos) return true; // a long prologue: XML as far as can be seen
            const auto rest = raw.substr(at);
            std::string_view until;
            if (rest.starts_with("<?")) until = "?>";
            else if (rest.starts_with("<!--")) until = "-->";
            else if (rest.starts_with("<!")) until = ">";
            if (until.empty()) {
                const auto end = std::min(rest.find_first_of(" \t\r\n/>", 1), rest.size());
                root = rest.substr(1, end - 1);
                if (root.empty()) return false;
                break;
            }
            const auto end = rest.find(until);
            if (end == std::string_view::npos) return true;
            at += end + until.size();
        }
        if (const auto colon = root.find(':'); colon != std::string_view::npos) root.remove_prefix(colon + 1);
        // Roots of XML-based formats with their own identity; naming them "xml" would be ambiguous.
        static constexpr std::array<std::string_view, 25> dedicated{"svg", "html", "rss", "feed", "RDF", "plist", "opml", "gpx",
            "kml", "TrainingCenterDatabase", "FictionBook", "tt", "score-partwise", "score-timewise", "package", "ncx",
            "document", "document-content", "office", "Workbook", "wordDocument", "COLLADA", "playlist", "xliff", "math"};
        return std::ranges::find(dedicated, root) == dedicated.end();
    } catch (...) {
        return false;
    }
}

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::source_limit: return "source_limit";
        case Error::truncated: return "truncated";
        case Error::not_xml: return "not_xml";
        case Error::malformed: return "malformed_xml";
        case Error::mismatched_tag: return "mismatched_tag";
        case Error::duplicate_attribute: return "duplicate_attribute";
        case Error::invalid_name: return "invalid_name";
        case Error::invalid_character: return "invalid_character";
        case Error::invalid_encoding: return "invalid_encoding";
        case Error::unsupported_encoding: return "unsupported_encoding";
        case Error::encoding_mismatch: return "encoding_mismatch";
        case Error::unsupported_version: return "unsupported_version";
        case Error::dtd_internal_subset: return "dtd_internal_subset";
        case Error::undefined_entity: return "undefined_entity";
        case Error::depth_limit: return "depth_limit";
        case Error::attribute_limit: return "attribute_limit";
        case Error::name_limit: return "name_limit";
        case Error::item_limit: return "item_limit";
        case Error::model_limit: return "model_limit";
        case Error::output_limit: return "output_limit";
        case Error::name_collision: return "name_collision";
        case Error::invalid_options: return "invalid_options";
        case Error::missing_root: return "missing_root";
        case Error::unrepresentable_name: return "unrepresentable_name";
        case Error::unrepresentable_character: return "unrepresentable_character";
        case Error::unsupported_value: return "unsupported_value";
        case Error::invalid_model: return "invalid_model";
    }
    return "unknown";
}
std::string ErrorMessage(const Failure& failure) {
    const auto text = [&]() -> std::string_view {
        switch (failure.error) {
            case Error::none: return "XML converted";
            case Error::source_limit: return "The XML file is larger than this conversion admits";
            case Error::truncated: return "The XML file ends before its document element is complete";
            case Error::not_xml: return "The file does not start like XML";
            case Error::malformed: return "The XML is not well formed";
            case Error::mismatched_tag: return "An XML end tag does not match the element it closes";
            case Error::duplicate_attribute: return "An XML element repeats an attribute";
            case Error::invalid_name: return "An XML name is missing or starts with a character names cannot start with";
            case Error::invalid_character: return "The XML contains a character that XML 1.0 forbids";
            case Error::invalid_encoding: return "The XML bytes are not valid in the file's encoding";
            case Error::unsupported_encoding: return "Only UTF-8, UTF-16, US-ASCII, ISO-8859-1 and windows-1252 XML is supported";
            case Error::encoding_mismatch: return "The XML declaration names an encoding that contradicts the file's bytes";
            case Error::unsupported_version: return "Only XML 1.x documents are supported";
            case Error::dtd_internal_subset: return "The XML declares its own document type (an internal DTD subset), which is never processed";
            case Error::undefined_entity: return "The XML uses an entity other than amp, lt, gt, quot and apos; external DTDs are never loaded";
            case Error::depth_limit: return "The data is nested more deeply than this conversion admits";
            case Error::attribute_limit: return "An XML element has more attributes than this conversion admits";
            case Error::name_limit: return "An XML name is longer than this conversion admits";
            case Error::item_limit: return "The XML has more elements, attributes and text runs than this conversion admits";
            case Error::model_limit: return "The XML needs more memory than this conversion admits";
            case Error::output_limit: return "The XML output is larger than this conversion admits";
            case Error::name_collision:
                return "An XML name collides with attribute_prefix, text_key or #mixed; choose another attribute_prefix or text_key";
            case Error::invalid_options: return "An XML option has an invalid value";
            case Error::missing_root:
                return "XML needs one top-level element: the data is not an object with a single member, so set option root";
            case Error::unrepresentable_name: return "A member name is not an XML name; set option names=encode to write it as _xHHHH_";
            case Error::unrepresentable_character: return "The text contains a control character that XML 1.0 cannot represent";
            case Error::unsupported_value:
                return "An attribute or text member holds a nested value, or #mixed is not an array of text and single-element objects";
            case Error::invalid_model: return "The data tree is inconsistent (invalid UTF-8 or a repeated member)";
        }
        return "XML conversion failed";
    }();
    std::string message(text);
    if (failure.line) message += " (line " + std::to_string(failure.line) + ")";
    return message + ".";
}
} // namespace arken::fmt::xml
