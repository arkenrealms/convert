#include "arken_fmt_pdf_v1/object.hpp"
#include "filters.hpp"
#include <algorithm>
#include <cmath>

namespace arken::fmt::pdf::detail {
namespace {
constexpr unsigned kMaximumDepth = 64;
constexpr std::size_t kMaximumNodes = 2'000'000; // values in one top-level object
constexpr std::size_t kCachedNodes = 2'000'000;
const Object kNull{};
const std::vector<Object> kNoItems{};
const std::vector<std::pair<std::string, Object>> kNoEntries{};

int HexValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
bool IsDigit(char c) { return c >= '0' && c <= '9'; }
Object WithText(Type type, std::string text) {
    Object o;
    o.type = type;
    auto payload = std::make_shared<Payload>();
    payload->text = std::move(text);
    o.payload = std::move(payload);
    return o;
}
}
bool IsSpace(char c) noexcept { return c == ' ' || c == '\n' || c == '\r' || c == '\t' || c == '\f' || c == '\0'; }
bool IsDelimiter(char c) noexcept {
    return c == '(' || c == ')' || c == '<' || c == '>' || c == '[' || c == ']' || c == '{' || c == '}' || c == '/' || c == '%';
}
std::int64_t Object::whole(std::int64_t fallback) const noexcept {
    if (type == Type::integer) return integer;
    if (type == Type::real && std::fabs(real) < 9e15) return static_cast<std::int64_t>(real);
    return fallback;
}
std::string_view Object::text() const noexcept { return payload ? std::string_view(payload->text) : std::string_view(); }
const std::vector<Object>& Object::items() const noexcept { return payload ? payload->items : kNoItems; }
const std::vector<std::pair<std::string, Object>>& Object::entries() const noexcept { return payload ? payload->entries : kNoEntries; }
const Object& Object::raw(std::string_view key) const noexcept {
    for (const auto& entry : entries())
        if (entry.first == key) return entry.second;
    return kNull;
}

void Lexer::skipSpace() {
    while (at_ < data_.size()) {
        const char c = data_[at_];
        if (IsSpace(c)) ++at_;
        else if (c == '%') {
            while (at_ < data_.size() && data_[at_] != '\n' && data_[at_] != '\r') ++at_;
        } else break;
    }
}
Object Lexer::number() {
    bool negative = false, digits = false, isReal = false;
    for (; at_ < data_.size() && (data_[at_] == '+' || data_[at_] == '-'); ++at_) negative = negative || data_[at_] == '-';
    double value = 0, scale = 1;
    std::int64_t whole = 0;
    bool wide = false;
    for (; at_ < data_.size(); ++at_) {
        const char c = data_[at_];
        if (IsDigit(c)) {
            digits = true;
            if (isReal) {
                if (scale > 1e-15) { scale /= 10; value += (c - '0') * scale; }
            } else {
                value = std::min(value * 10 + (c - '0'), 1e30);
                if (whole < 100'000'000'000'000'000) whole = whole * 10 + (c - '0');
                else wide = true;
            }
        } else if (c == '.' && !isReal) isReal = true;
        else if (c == '-' && digits) { // "12-34" appears in damaged writers; the tail is ignored
            while (at_ < data_.size() && (data_[at_] == '-' || data_[at_] == '.' || IsDigit(data_[at_]))) ++at_;
            break;
        } else break;
    }
    Object o;
    if (isReal || wide) { o.type = Type::real; o.real = negative ? -value : value; }
    else { o.type = Type::integer; o.integer = negative ? -whole : whole; }
    return o;
}
Object Lexer::literal() {
    ++at_;
    std::string out;
    int depth = 1;
    while (at_ < data_.size()) {
        const char c = data_[at_++];
        if (c == '(') ++depth;
        else if (c == ')') {
            if (--depth == 0) break;
        } else if (c == '\\') {
            if (at_ >= data_.size()) break;
            const char e = data_[at_++];
            switch (e) {
                case 'n': out.push_back('\n'); continue;
                case 'r': out.push_back('\r'); continue;
                case 't': out.push_back('\t'); continue;
                case 'b': out.push_back('\b'); continue;
                case 'f': out.push_back('\f'); continue;
                case '\r':
                    if (at_ < data_.size() && data_[at_] == '\n') ++at_;
                    continue;
                case '\n': continue;
                default: break;
            }
            if (e >= '0' && e <= '7') {
                int v = e - '0';
                for (int i = 0; i < 2 && at_ < data_.size() && data_[at_] >= '0' && data_[at_] <= '7'; ++i) v = v * 8 + (data_[at_++] - '0');
                out.push_back(static_cast<char>(v & 0xff));
            } else out.push_back(e);
            continue;
        } else if (c == '\r') {
            if (at_ < data_.size() && data_[at_] == '\n') ++at_;
            out.push_back('\n');
            continue;
        }
        out.push_back(c);
    }
    return WithText(Type::string, std::move(out));
}
Object Lexer::hex() {
    ++at_;
    std::string out;
    int high = -1;
    while (at_ < data_.size()) {
        const char c = data_[at_++];
        if (c == '>') break;
        const int v = HexValue(c);
        if (v < 0) continue;
        if (high < 0) high = v;
        else { out.push_back(static_cast<char>(high * 16 + v)); high = -1; }
    }
    if (high >= 0) out.push_back(static_cast<char>(high * 16));
    return WithText(Type::string, std::move(out));
}
Object Lexer::name() {
    ++at_;
    std::string out;
    while (at_ < data_.size() && !IsSpace(data_[at_]) && !IsDelimiter(data_[at_])) {
        char c = data_[at_++];
        if (c == '#' && at_ + 1 < data_.size() && HexValue(data_[at_]) >= 0 && HexValue(data_[at_ + 1]) >= 0) {
            c = static_cast<char>(HexValue(data_[at_]) * 16 + HexValue(data_[at_ + 1]));
            at_ += 2;
        }
        out.push_back(c);
    }
    return WithText(Type::name, std::move(out));
}
Object Lexer::next(bool references, unsigned depth) {
    if (depth == 0) nodes_ = 0;
    if (++nodes_ > kMaximumNodes) Fail(Error::object_limit);
    skipSpace();
    if (at_ >= data_.size()) { Object o; o.type = Type::end; return o; }
    const char c = data_[at_];
    if (IsDigit(c) || c == '+' || c == '-' || c == '.') {
        auto value = number();
        if (!references || value.type != Type::integer || value.integer < 0 || value.integer > 0xffffffffll) return value;
        // "N G R"
        const std::size_t save = at_;
        std::size_t p = at_;
        while (p < data_.size() && IsSpace(data_[p])) ++p;
        const std::size_t first = p;
        std::uint32_t generation = 0;
        while (p < data_.size() && IsDigit(data_[p]) && p - first < 6) generation = generation * 10 + static_cast<std::uint32_t>(data_[p++] - '0');
        if (p == first || first == save) return value;
        const std::size_t gap = p;
        while (p < data_.size() && IsSpace(data_[p])) ++p;
        if (p == gap || p >= data_.size() || data_[p] != 'R') return value;
        if (p + 1 < data_.size() && !IsSpace(data_[p + 1]) && !IsDelimiter(data_[p + 1])) return value;
        at_ = p + 1;
        value.type = Type::reference;
        value.generation = generation;
        return value;
    }
    if (c == '(') return literal();
    if (c == '/') return name();
    if (c == '<' && !(at_ + 1 < data_.size() && data_[at_ + 1] == '<')) return hex();
    if (c == '[' || c == '<') {
        const bool array = c == '[';
        at_ += array ? 1 : 2;
        if (depth >= kMaximumDepth) return {};
        auto payload = std::make_shared<Payload>();
        for (;;) {
            skipSpace();
            const std::size_t before = at_;
            auto item = next(references, depth + 1);
            if (item.type == Type::end) break;
            if (item.type == Type::keyword) {
                const auto word = item.text();
                if (word == (array ? "]" : ">>")) break;
                if (word == "endobj" || word == "endstream" || word == "stream" || word.substr(0, 3) == "obj" || (word == ">>" && depth > 0)) { at_ = before; break; }
                continue;
            }
            if (array) { payload->items.push_back(std::move(item)); continue; }
            if (item.type != Type::name) continue;
            skipSpace();
            const std::size_t valueAt = at_;
            auto value = next(references, depth + 1);
            if (value.type == Type::end) break;
            if (value.type == Type::keyword) { at_ = valueAt; if (value.isKeyword(">>") || value.isKeyword("endobj") || value.isKeyword("stream")) continue; at_ = valueAt + std::max<std::size_t>(1, value.text().size()); continue; }
            payload->entries.emplace_back(std::string(item.text()), std::move(value));
        }
        Object o;
        o.type = array ? Type::array : Type::dictionary;
        // Later duplicates win; dictionaries are searched front to back.
        if (!array) std::reverse(payload->entries.begin(), payload->entries.end());
        o.payload = std::move(payload);
        return o;
    }
    if (c == '>' && at_ + 1 < data_.size() && data_[at_ + 1] == '>') { at_ += 2; return WithText(Type::keyword, ">>"); }
    if (IsDelimiter(c)) { ++at_; return WithText(Type::keyword, std::string(1, c)); }
    const std::size_t start = at_;
    while (at_ < data_.size() && !IsSpace(data_[at_]) && !IsDelimiter(data_[at_])) ++at_;
    const auto word = data_.substr(start, at_ - start);
    if (word == "null") return {};
    if (word == "true" || word == "false") {
        Object o;
        o.type = Type::boolean;
        o.integer = word == "true";
        return o;
    }
    return WithText(Type::keyword, std::string(word.substr(0, 128)));
}

Document::Document(std::string_view source, const Limits& limits, Statistics& statistics)
    : source_(source), limits_(limits), statistics_(statistics) {}
void Document::spend(std::uint64_t bytes) {
    parsed_ += bytes + 16;
    if (parsed_ > limits_.maximumParsedBytes) Fail(Error::work_limit);
}
void Document::clearCaches() {
    cache_.clear();
    cachedNodes_ = 0;
    objectStreams_.clear();
    objectStreamBytes_ = 0;
}
void Document::addEntry(std::uint64_t number, Entry entry) {
    if (number > 0xffffffffull) return;
    entry.section = section_;
    const auto [it, inserted] = entries_.try_emplace(static_cast<std::uint32_t>(number), entry);
    // A hybrid file marks objects as free in the table and defines them in its XRefStm.
    if (!inserted && it->second.kind == 0 && it->second.section == section_) it->second = entry;
    if (entries_.size() > limits_.maximumObjects) Fail(Error::object_limit);
}
void Document::locateStream(std::size_t begin, std::int64_t declared, Payload& payload, std::size_t& end) {
    payload.streamOffset = begin;
    if (declared >= 0 && static_cast<std::uint64_t>(declared) <= source_.size() - begin) {
        std::size_t p = begin + static_cast<std::size_t>(declared);
        const std::size_t limit = std::min(source_.size(), p + 8);
        while (p < limit && IsSpace(source_[p])) ++p;
        if (source_.substr(p, 9) == "endstream") {
            payload.streamLength = static_cast<std::size_t>(declared);
            end = p + 9;
            return;
        }
    }
    // A failed search holds for every later start too; repeating it for each object would be quadratic.
    const auto find = [&](std::string_view word, std::size_t& absentFrom) {
        if (begin >= absentFrom) return std::string_view::npos;
        const auto found = source_.find(word, begin);
        if (found == std::string_view::npos) absentFrom = begin;
        return found;
    };
    std::size_t stop = find("endstream", noEndstreamFrom_);
    if (stop == std::string_view::npos) stop = find("endobj", noEndobjFrom_);
    if (stop == std::string_view::npos) {
        payload.unterminated = true;
        stop = source_.size();
    }
    spend(stop - begin);
    end = std::min(source_.size(), stop + 9);
    if (!payload.unterminated && stop > begin && source_[stop - 1] == '\n') --stop;
    if (!payload.unterminated && stop > begin && source_[stop - 1] == '\r') --stop;
    payload.streamLength = stop - begin;
}
bool Document::parseAt(std::size_t offset, bool followLength, std::uint32_t& number, std::uint32_t& generation, Object& object, std::size_t& end) {
    if (offset >= source_.size()) return false;
    Lexer lexer(source_, offset);
    const auto n = lexer.next(false), g = lexer.next(false);
    if (!n.is(Type::integer) || !g.is(Type::integer) || n.integer < 0 || n.integer > 0xffffffffll || g.integer < 0 || g.integer > 0xffffffffll) return false;
    const auto word = lexer.next(false);
    if (!word.is(Type::keyword) || word.text().substr(0, 3) != "obj") return false;
    if (word.text().size() > 3) lexer.seek(lexer.position() - (word.text().size() - 3)); // "obj123"
    number = static_cast<std::uint32_t>(n.integer);
    generation = static_cast<std::uint32_t>(g.integer);
    object = lexer.next(true);
    end = lexer.position();
    cachedNodes_ += lexer.nodes();
    spend(end - offset + lexer.nodes() * 8);
    if (object.is(Type::keyword) || object.is(Type::end)) object = {};
    if (!object.is(Type::dictionary)) return true;
    lexer.skipSpace();
    std::size_t p = lexer.position();
    if (source_.substr(p, 6) != "stream") return true;
    p += 6;
    while (p < source_.size() && source_[p] == ' ') ++p;
    if (p < source_.size() && source_[p] == '\r') ++p;
    if (p < source_.size() && source_[p] == '\n') ++p;
    Object length = object.raw("Length");
    if (followLength) length = resolve(length);
    auto payload = std::make_shared<Payload>(*object.payload);
    payload->number = number;
    payload->generation = generation;
    locateStream(p, length.is(Type::integer) ? length.integer : -1, *payload, end);
    object.type = Type::stream;
    object.payload = std::move(payload);
    return true;
}
bool Document::readTable(Lexer& lexer, Object& trailer) {
    for (;;) {
        const auto first = lexer.next(false);
        if (first.isKeyword("trailer")) {
            trailer = lexer.next(true);
            return trailer.is(Type::dictionary);
        }
        const auto count = lexer.next(false);
        if (!first.is(Type::integer) || !count.is(Type::integer) || first.integer < 0 || count.integer < 0) return false;
        for (std::int64_t i = 0; i < count.integer; ++i) {
            const auto before = lexer.position();
            const auto offset = lexer.next(false);
            if (offset.isKeyword("trailer")) { lexer.seek(before); break; } // fewer entries than declared
            const auto generation = lexer.next(false), kind = lexer.next(false);
            if (!offset.is(Type::integer) || !generation.is(Type::integer) || !kind.is(Type::keyword)) return false;
            Entry entry;
            entry.offset = static_cast<std::uint64_t>(std::max<std::int64_t>(0, offset.integer));
            entry.generation = static_cast<std::uint32_t>(generation.integer);
            if (kind.text() == "n") entry.kind = 1;
            else if (kind.text() != "f") return false;
            if (entry.kind == 1 && entry.offset == 0) entry.kind = 0;
            addEntry(static_cast<std::uint64_t>(first.integer) + static_cast<std::uint64_t>(i), entry);
        }
    }
}
bool Document::readCrossReferenceStream(const Object& object) {
    std::string data;
    if (stream(object, data) != StreamStatus::ok) return false;
    const auto widths = get(object, "W");
    if (widths.items().size() < 3) return false;
    std::size_t w[3];
    for (std::size_t i = 0; i < 3; ++i) {
        const auto v = resolve(widths.items()[i]).whole(-1);
        if (v < 0 || v > 8) return false;
        w[i] = static_cast<std::size_t>(v);
    }
    const std::size_t size = w[0] + w[1] + w[2];
    if (size == 0) return false;
    std::vector<std::int64_t> index;
    const auto ranges = get(object, "Index");
    for (const auto& item : ranges.items()) index.push_back(resolve(item).whole(-1));
    if (index.empty()) index = {0, get(object, "Size").whole(0)};
    std::size_t at = 0;
    for (std::size_t s = 0; s + 1 < index.size(); s += 2) {
        if (index[s] < 0 || index[s + 1] < 0) return false;
        for (std::int64_t i = 0; i < index[s + 1] && data.size() - at >= size; ++i) {
            std::uint64_t field[3] = {1, 0, 0};
            for (std::size_t f = 0; f < 3; ++f) {
                if (w[f]) field[f] = 0;
                for (std::size_t b = 0; b < w[f]; ++b) field[f] = field[f] << 8 | static_cast<unsigned char>(data[at++]);
            }
            if (field[0] > 2) continue; // reserved entry types read as null
            Entry entry;
            entry.kind = static_cast<std::uint8_t>(field[0]);
            entry.offset = field[1];
            entry.generation = static_cast<std::uint32_t>(field[2]);
            addEntry(static_cast<std::uint64_t>(index[s]) + static_cast<std::uint64_t>(i), entry);
        }
    }
    return true;
}
bool Document::readSection(std::uint64_t offset, std::uint64_t& previous, bool& hasPrevious, std::uint64_t& hybrid, bool& hasHybrid) {
    if (offset >= source_.size()) return false;
    Lexer lexer(source_, static_cast<std::size_t>(offset));
    Object trailer;
    lexer.skipSpace();
    const auto start = lexer.position();
    if (lexer.next(false).isKeyword("xref")) {
        if (!readTable(lexer, trailer)) return false;
        spend(lexer.position() - start);
        const auto stm = trailer.raw("XRefStm");
        if (stm.is(Type::integer) && stm.integer > 0) { hybrid = static_cast<std::uint64_t>(stm.integer); hasHybrid = true; }
    } else {
        std::uint32_t number = 0, generation = 0;
        std::size_t end = 0;
        if (!parseAt(start, false, number, generation, trailer, end) || !trailer.is(Type::stream)) return false;
        if (!trailer.raw("Type").isName("XRef") || !readCrossReferenceStream(trailer)) return false;
    }
    if (trailer_.is(Type::null)) trailer_ = trailer;
    const auto prev = trailer.raw("Prev");
    if (prev.isNumber() && prev.whole() > 0) { previous = static_cast<std::uint64_t>(prev.whole()); hasPrevious = true; }
    return true;
}
bool Document::readChain() {
    const auto at = source_.rfind("startxref");
    if (at == std::string_view::npos) return false;
    const auto value = Lexer(source_, at + 9).next(false);
    if (!value.is(Type::integer) || value.integer <= 0) return false;
    std::unordered_set<std::uint64_t> visited;
    auto offset = static_cast<std::uint64_t>(value.integer);
    for (;;) {
        if (!visited.insert(offset).second) return true; // a cycle repeats entries already known
        if (visited.size() > 4096) return false;
        ++section_;
        std::uint64_t previous = 0, hybrid = 0;
        bool hasPrevious = false, hasHybrid = false;
        if (!readSection(offset, previous, hasPrevious, hybrid, hasHybrid)
            && (headerOffset_ == 0 || !readSection(offset + headerOffset_, previous, hasPrevious, hybrid, hasHybrid)))
            return false;
        if (hasHybrid && visited.insert(hybrid).second) {
            std::uint64_t ignored = 0;
            bool ignoredFlag = false;
            if (!readSection(hybrid, ignored, ignoredFlag, ignored, ignoredFlag)) return false;
        }
        if (!hasPrevious) return true;
        offset = previous;
    }
}
void Document::repair() {
    repaired_ = true;
    statistics_.repaired = true;
    entries_.clear();
    clearCaches();
    ++section_;
    Object merged, catalogReference;
    std::vector<std::pair<std::uint32_t, std::size_t>> containers; // object streams in file order
    const auto merge = [&](const Object& candidate) {
        if (!candidate.isDict() || candidate.raw("Root").is(Type::null)) return;
        auto payload = std::make_shared<Payload>();
        // All that is read from a trailer after a rebuild; Info by the page operations (arken_fmt_pdfx_v1).
        for (const char* key : {"Root", "Encrypt", "ID", "Info"}) {
            const auto& own = candidate.raw(key);
            const auto& value = own.is(Type::null) ? merged.raw(key) : own;
            if (!value.is(Type::null)) payload->entries.emplace_back(key, value);
        }
        merged.type = Type::dictionary;
        merged.payload = std::move(payload);
    };
    std::unordered_map<std::uint32_t, std::size_t> positions;
    std::size_t lastObject = 0;
    std::size_t at = 0, object = source_.find("obj"), trailer = source_.find("trailer");
    while (object != std::string_view::npos || trailer != std::string_view::npos) {
        if (trailer < object) { // npos is the largest value
            Lexer lexer(source_, trailer + 7);
            merge(lexer.next(true));
            at = std::max(lexer.position(), trailer + 7);
            spend(at - trailer);
        } else {
            // Walk back over "N G " before "obj".
            std::size_t p = object;
            const auto spaces = [&] { const auto from = p; while (p > 0 && from - p < 16 && IsSpace(source_[p - 1])) --p; return from != p; };
            const auto digits = [&] { const auto from = p; while (p > 0 && from - p < 10 && IsDigit(source_[p - 1])) --p; return from != p; };
            at = object + 3;
            spaces();
            if (digits() && spaces() && digits()) {
                const std::size_t start = p;
                std::uint32_t number = 0, generation = 0;
                Object value;
                std::size_t end = 0;
                if (parseAt(start, false, number, generation, value, end)) {
                    Entry entry;
                    entry.kind = 1;
                    entry.offset = start;
                    entry.generation = generation;
                    entries_[number] = entry;
                    if (entries_.size() > limits_.maximumObjects) Fail(Error::object_limit);
                    positions[number] = start;
                    lastObject = start;
                    if (value.is(Type::stream)) {
                        at = std::max(at, end);
                        const auto& type = value.raw("Type");
                        if (type.isName("ObjStm")) containers.emplace_back(number, start);
                        else if (type.isName("XRef")) merge(value);
                    } else if (value.is(Type::dictionary) && value.raw("Type").isName("Catalog")) {
                        catalogReference.type = Type::reference;
                        catalogReference.integer = number;
                        catalogReference.generation = generation;
                    }
                }
            }
        }
        if (object != std::string_view::npos && object < at) object = source_.find("obj", at);
        if (trailer != std::string_view::npos && trailer < at) trailer = source_.find("trailer", at);
    }
    trailer_ = merged;
    // Without a closing startxref after the last object the end of the file is missing.
    const auto closing = source_.rfind("startxref");
    const bool cut = closing == std::string_view::npos || closing < lastObject;
    if (!decryptor_) setupEncryption();
    for (const auto& [number, start] : containers) {
        const auto found = positions.find(number);
        if (found == positions.end() || found->second != start) continue; // replaced later
        const auto container = objectStream(number);
        if (!container) continue;
        for (const auto& item : container->index) {
            const auto known = positions.find(item.first);
            if (known != positions.end() && known->second > start) continue;
            Entry entry;
            entry.kind = 2;
            entry.offset = number;
            entries_[item.first] = entry;
            positions[item.first] = start;
        }
        if (entries_.size() > limits_.maximumObjects) Fail(Error::object_limit);
    }
    clearCaches();
    catalog_ = resolve(trailer_.raw("Root"));
    if (catalog_.isDict() && get(catalog_, "Pages").isDict()) { truncated_ = cut; return; }
    if (catalogReference.is(Type::reference)) {
        catalog_ = resolve(catalogReference);
        if (catalog_.isDict() && get(catalog_, "Pages").isDict()) { truncated_ = cut; return; }
    }
    std::vector<std::uint32_t> compressed;
    for (const auto& [number, entry] : entries_)
        if (entry.kind == 2) compressed.push_back(number);
    std::sort(compressed.begin(), compressed.end());
    for (const auto number : compressed) {
        const auto value = load(number, 0);
        if (!value.isDict() || !value.raw("Type").isName("Catalog") || !get(value, "Pages").isDict()) continue;
        catalog_ = value;
        truncated_ = cut;
        return;
    }
    catalog_ = {};
}
bool Document::findCatalog() {
    catalog_ = resolve(trailer_.raw("Root"));
    return catalog_.isDict() && get(catalog_, "Pages").isDict();
}
void Document::open() {
    const auto head = source_.substr(0, 1024);
    const auto magic = head.find("%PDF-");
    if (magic == std::string_view::npos) Fail(Error::wrong_magic);
    headerOffset_ = magic;
    for (std::size_t p = magic + 5; p < source_.size() && p < magic + 9 && (IsDigit(source_[p]) || source_[p] == '.'); ++p)
        statistics_.version.push_back(source_[p]);
    const bool chained = readChain();
    if (chained) {
        setupEncryption();
        if (!repaired_ && !findCatalog()) repair(); // also when a rebuild inside the lookup could not finish
    } else {
        trailer_ = {};
        repair();
    }
    if (!catalog_.isDict() || !get(catalog_, "Pages").isDict()) Fail(Error::damaged_structure);
    const auto version = get(catalog_, "Version");
    if (version.is(Type::name) && version.text().size() == 3 && version.text() > statistics_.version) statistics_.version = version.text();
}
void Document::setupEncryption() {
    const auto reference = trailer_.raw("Encrypt");
    const auto dictionary = resolve(reference);
    if (decryptor_ || !dictionary.isDict()) {
        if (!reference.is(Type::null) && !decryptor_) Fail(Error::damaged_structure);
        return;
    }
    statistics_.encrypted = true;
    if (!get(dictionary, "Filter").isName("Standard")) Fail(Error::unsupported_encryption);
    SecurityParameters p;
    p.version = static_cast<int>(std::clamp<std::int64_t>(get(dictionary, "V").whole(0), 0, 100));
    p.revision = static_cast<int>(std::clamp<std::int64_t>(get(dictionary, "R").whole(0), 0, 100));
    if (p.version < 1 || p.version > 5 || p.version == 3 || p.revision < 2 || p.revision > 6 || (p.version == 5) != (p.revision >= 5))
        Fail(Error::unsupported_encryption);
    const auto length = get(dictionary, "Length").whole(40);
    p.keyBytes = p.version == 1 ? 5 : static_cast<std::size_t>(std::clamp<std::int64_t>(length < 40 ? length : length / 8, 5, 16));
    if (p.version >= 4) {
        p.keyBytes = 16;
        const auto filters = get(dictionary, "CF");
        const auto method = [&](std::string_view key) {
            const auto name = get(dictionary, key);
            if (!name.is(Type::name) || name.isName("Identity")) return Cipher::identity;
            const auto filter = get(filters, name.text());
            const auto cfm = get(filter, "CFM");
            if (cfm.isName("V2") && p.version == 4) {
                const auto bits = get(filter, "Length").whole(128);
                p.keyBytes = static_cast<std::size_t>(std::clamp<std::int64_t>(bits < 40 ? bits : bits / 8, 5, 16));
                return Cipher::rc4;
            }
            if ((cfm.isName("AESV2") && p.version == 4) || (cfm.isName("AESV3") && p.version == 5)) return Cipher::aes;
            Fail(Error::unsupported_encryption);
        };
        p.streams = method("StmF");
        p.strings = method("StrF");
    }
    if (p.version >= 4 && p.streams == Cipher::identity && p.strings == Cipher::identity) return; // only attachments are sealed
    p.owner = get(dictionary, "O").text();
    p.user = get(dictionary, "U").text();
    p.userKey = get(dictionary, "UE").text();
    p.permissions = static_cast<std::int32_t>(static_cast<std::uint32_t>(get(dictionary, "P").whole(0)));
    const auto metadata = get(dictionary, "EncryptMetadata");
    p.encryptMetadata = !(metadata.is(Type::boolean) && metadata.integer == 0);
    const auto id = get(trailer_, "ID");
    if (!id.items().empty()) p.permissionsId = resolve(id.items().front()).text();
    Decryptor decryptor;
    if (!decryptor.open(p)) Fail(Error::encrypted);
    decryptor_ = std::move(decryptor);
    if (reference.is(Type::reference)) encryptNumber_ = static_cast<std::uint32_t>(reference.integer);
    clearCaches(); // objects read before the key was known
}
Object Document::decrypted(const Object& object, std::uint32_t number, std::uint32_t generation, unsigned depth) {
    if (depth > kMaximumDepth || !object.payload) return object;
    if (object.is(Type::string)) return WithText(Type::string, decryptor_->decrypt(object.text(), number, generation, true));
    if (!object.is(Type::array) && !object.isDict()) return object;
    auto payload = std::make_shared<Payload>(*object.payload);
    for (auto& item : payload->items) item = decrypted(item, number, generation, depth + 1);
    for (auto& entry : payload->entries) entry.second = decrypted(entry.second, number, generation, depth + 1);
    Object out = object;
    out.payload = std::move(payload);
    return out;
}
std::shared_ptr<const Document::ObjectStream> Document::objectStream(std::uint32_t number) {
    if (const auto it = objectStreams_.find(number); it != objectStreams_.end()) return it->second;
    const auto entry = entries_.find(number);
    if (entry == entries_.end() || entry->second.kind != 1) return nullptr;
    const auto container = load(number, 0);
    if (!container.is(Type::stream)) return nullptr;
    auto result = std::make_shared<ObjectStream>();
    if (stream(container, result->data) != StreamStatus::ok) return nullptr;
    const auto count = get(container, "N").whole(0), first = get(container, "First").whole(0);
    if (count < 0 || first < 0 || static_cast<std::uint64_t>(first) > result->data.size()) return nullptr;
    Lexer lexer(std::string_view(result->data).substr(0, static_cast<std::size_t>(first)));
    for (std::int64_t i = 0; i < count; ++i) {
        const auto n = lexer.next(false), offset = lexer.next(false);
        if (!n.is(Type::integer) || !offset.is(Type::integer) || n.integer < 0 || n.integer > 0xffffffffll || offset.integer < 0) break;
        const auto position = static_cast<std::uint64_t>(first) + static_cast<std::uint64_t>(offset.integer);
        if (position < result->data.size()) result->index.emplace_back(static_cast<std::uint32_t>(n.integer), static_cast<std::size_t>(position));
    }
    std::stable_sort(result->index.begin(), result->index.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    objectStreamBytes_ += result->data.size() + result->index.size() * 16;
    if (objectStreamBytes_ > 64u * 1024 * 1024) {
        objectStreams_.clear();
        objectStreamBytes_ = result->data.size();
    }
    objectStreams_[number] = result;
    return result;
}
Object Document::load(std::uint32_t number, std::uint32_t) {
    if (const auto it = cache_.find(number); it != cache_.end()) return it->second;
    if (loading_.size() >= 32 || !loading_.insert(number).second) return {};
    struct Guard { std::unordered_set<std::uint32_t>& set; std::uint32_t number; ~Guard() { set.erase(number); } } guard{loading_, number};
    Object object;
    for (int attempt = 0; attempt < 2; ++attempt) {
        const auto it = entries_.find(number);
        if (it == entries_.end() || it->second.kind == 0) {
            // In a file cut short, a part that is referred to but absent may have held text.
            if (truncated_) Fail(Error::damaged_structure);
            return {};
        }
        const auto entry = it->second;
        bool found = false;
        if (entry.kind == 1) {
            std::uint32_t n = 0, g = 0;
            std::size_t end = 0;
            const auto offset = static_cast<std::size_t>(std::min<std::uint64_t>(entry.offset, source_.size()));
            found = (parseAt(offset, true, n, g, object, end) && n == number)
                 || (headerOffset_ && !repaired_ && parseAt(offset + headerOffset_, true, n, g, object, end) && n == number);
            if (found && decryptor_ && number != encryptNumber_) object = decrypted(object, number, g, 0);
        } else if (entry.offset <= 0xffffffffull) {
            const auto container = objectStream(static_cast<std::uint32_t>(entry.offset));
            if (container) {
                const auto& index = container->index;
                auto position = std::upper_bound(index.begin(), index.end(), number, [](std::uint32_t n, const auto& item) { return n < item.first; });
                if (position != index.begin() && (--position)->first == number) {
                    Lexer lexer(container->data, position->second);
                    object = lexer.next(true);
                    cachedNodes_ += lexer.nodes();
                    spend(lexer.position() - position->second + lexer.nodes() * 8);
                    if (object.is(Type::keyword) || object.is(Type::end)) object = {};
                    found = true;
                }
            }
        }
        if (found) break;
        object = {};
        if (repaired_) return {};
        repair(); // the cross-reference is wrong: rebuild it once and look again
    }
    if (cachedNodes_ > kCachedNodes || cache_.size() > 500'000) {
        cache_.clear();
        cachedNodes_ = 0;
    }
    cache_[number] = object;
    return object;
}
Object Document::resolve(const Object& object) {
    if (!object.is(Type::reference)) return object;
    Object current = object;
    for (int i = 0; i < 16 && current.is(Type::reference); ++i) {
        const auto number = static_cast<std::uint32_t>(current.integer);
        current = load(number, current.generation);
    }
    return current.is(Type::reference) ? Object{} : current;
}
Document::StreamStatus Document::stream(const Object& object, std::string& output) {
    output.clear();
    if (!object.is(Type::stream)) return StreamStatus::missing;
    const auto& payload = *object.payload;
    output = source_.substr(payload.streamOffset, payload.streamLength);
    spend(output.size());
    std::vector<Object> filters, parameters;
    const auto collect = [&](std::string_view key, std::string_view shortKey, std::vector<Object>& into) {
        auto value = get(object, key);
        if (value.is(Type::null)) value = get(object, shortKey);
        if (value.is(Type::array)) {
            for (const auto& item : value.items()) {
                into.push_back(resolve(item));
                if (into.size() > 16) break;
            }
        } else if (!value.is(Type::null)) into.push_back(value);
    };
    collect("Filter", "F", filters);
    collect("DecodeParms", "DP", parameters);
    if (filters.size() > 16) return StreamStatus::unsupported;
    if (decryptor_ && payload.number != 0 && !object.raw("Type").isName("XRef")) {
        bool identity = false;
        for (std::size_t i = 0; i < filters.size(); ++i)
            if (filters[i].isName("Crypt")) {
                const auto name = i < parameters.size() ? get(parameters[i], "Name") : Object{};
                identity = name.is(Type::null) || name.isName("Identity");
            }
        if (!identity) output = decryptor_->decrypt(output, payload.number, payload.generation, false);
    }
    for (std::size_t i = 0; i < filters.size(); ++i) {
        if (!filters[i].is(Type::name)) return StreamStatus::unsupported;
        const auto room = std::min(limits_.maximumStreamBytes, limits_.maximumExpandedBytes - expanded_);
        const auto status = ApplyFilter(filters[i].text(), i < parameters.size() ? parameters[i] : Object{}, *this, output, static_cast<std::size_t>(room));
        if (status == FilterStatus::overflow) Fail(Error::expansion_limit);
        if (status == FilterStatus::unsupported) return StreamStatus::unsupported;
        if (status == FilterStatus::corrupt) return StreamStatus::corrupt;
        if (status == FilterStatus::unfinished) {
            if (payload.unterminated) return StreamStatus::corrupt;
            ++statistics_.unfinishedStreams;
        }
        expanded_ += output.size();
        if (expanded_ > limits_.maximumExpandedBytes) Fail(Error::expansion_limit);
    }
    return payload.unterminated ? StreamStatus::corrupt : StreamStatus::ok;
}
} // namespace arken::fmt::pdf::detail
