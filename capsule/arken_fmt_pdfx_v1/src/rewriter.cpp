#include "rewriter.hpp"
#include "arken_file_conversion_v1/number_text.hpp"
#include "arken_fmt_pdf_v1/src/crypto.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>

namespace arken::fmt::pdfx::detail {
namespace {
// The reader replaces containers nested deeper than 64 with null, so depth 63 is refused:
// nothing below an accepted container can have been cut off.
constexpr unsigned kMaximumDepth = 63;
constexpr std::uint64_t kLargestOffset = 9'999'999'999; // ten digits in a cross-reference table
constexpr unsigned kMaximumFieldDepth = 32;
constexpr std::array<std::string_view, 12> kFieldAttributes = {"FT", "Ff", "V", "DV", "DA", "Q", "MaxLen", "Opt", "DS", "RV", "TI", "I"};
constexpr char kHex[] = "0123456789ABCDEF";

bool Contains(std::span<const std::string_view> set, std::string_view key) { return std::find(set.begin(), set.end(), key) != set.end(); }
std::uint32_t NumberOf(const Object& reference) { return reference.is(Type::reference) ? static_cast<std::uint32_t>(reference.integer) : 0; }
Object WithEntries(const Object& source, std::vector<std::pair<std::string, Object>> entries) {
    auto payload = source.payload ? std::make_shared<pdf::detail::Payload>(*source.payload) : std::make_shared<pdf::detail::Payload>();
    payload->entries = std::move(entries);
    Object out = source;
    if (!out.isDict()) out = {}, out.type = Type::dictionary;
    out.payload = std::move(payload);
    return out;
}
std::string Real(double value) {
    if (!std::isfinite(value)) return "0";
    const double size = std::fabs(value);
    // Twelve significant digits, in the plain notation PDF requires.
    int decimals = 12;
    if (size >= 1) decimals = std::max(1, 11 - static_cast<int>(std::floor(std::log10(size))));
    else if (size > 0) decimals = std::min(15, 11 - static_cast<int>(std::floor(std::log10(size))));
    std::array<char, 512> buffer{};
    const auto result = arken::number_text::ToChars(buffer.data(), buffer.data() + buffer.size(), value, std::chars_format::fixed, decimals);
    if (result.ec != std::errc{}) return "0";
    std::string out(buffer.data(), result.ptr);
    while (out.size() > 2 && out.back() == '0' && out[out.size() - 2] != '.') out.pop_back();
    return out == "-0.0" ? "0.0" : out;
}
// What follows a revision is the start of an object header ("12 0 ob"): an update was cut there.
bool StartsObject(std::string_view rest) {
    const auto spaces = [&] { const auto from = rest.size(); while (!rest.empty() && pdf::detail::IsSpace(rest.front())) rest.remove_prefix(1); return from != rest.size(); };
    const auto digits = [&] { const auto from = rest.size(); while (!rest.empty() && rest.front() >= '0' && rest.front() <= '9') rest.remove_prefix(1); return from != rest.size(); };
    spaces();
    if (!digits()) return false;
    spaces();
    if (rest.substr(0, 5) != "%%EOF") return false;
    rest.remove_prefix(5);
    if (!spaces() || !digits()) return false;
    if (rest.empty()) return true;
    if (!spaces()) return false;
    if (rest.empty()) return true;
    if (!digits()) return false;
    if (rest.empty()) return true;
    return spaces() && std::string_view("obj").starts_with(rest);
}
// Every revision of a PDF ends with "startxref". Without one, or with an object after the
// last one, the end of the file is missing. One tolerance: a complete trailer dictionary after
// the last object, which shows that nothing but the closing lines is absent.
bool Truncated(std::string_view source) {
    const auto last = source.rfind("startxref");
    const auto object = source.rfind("obj");
    if (last == std::string_view::npos) {
        const auto trailer = source.rfind("trailer");
        if (trailer == std::string_view::npos || (object != std::string_view::npos && trailer < object)) return true;
        std::size_t opened = 0, closed = 0;
        for (auto at = trailer + 7; at + 1 < source.size(); ++at) {
            const auto pair = source.substr(at, 2);
            if (pair == "<<") { ++opened; ++at; }
            else if (pair == ">>") { ++closed; ++at; }
        }
        return opened == 0 || opened != closed;
    }
    if (object == std::string_view::npos || object < last) return StartsObject(source.substr(last + 9));
    if (source.substr(object - 3, 6) == "endobj") return true;
    std::size_t p = object;
    while (p > last && pdf::detail::IsSpace(source[p - 1])) --p;
    return source[p - 1] >= '0' && source[p - 1] <= '9';
}
} // namespace

// Dictionary lookups are linear: one that many pages or annotations share is charged each time.
void Rewriter::charge(const Object& dictionary) { document_.spend(16 * dictionary.entries().size()); }

// Output primitives. Every byte passes through put(), which holds the output limit.
void Rewriter::put(std::string_view text) {
    if (text.size() > limits_.maximumOutputBytes || out_.size() > limits_.maximumOutputBytes - text.size() || out_.size() > kLargestOffset - text.size())
        Refuse("output_limit", "The rewritten PDF is larger than this conversion admits.");
    out_ += text;
}
void Rewriter::putName(std::string_view name) {
    std::string text = "/";
    for (const char c : name) {
        const auto u = static_cast<unsigned char>(c);
        if (u > 32 && u < 127 && c != '#' && !pdf::detail::IsDelimiter(c)) { text.push_back(c); continue; }
        text.push_back('#');
        text.push_back(kHex[u >> 4]);
        text.push_back(kHex[u & 15]);
    }
    put(text);
}
void Rewriter::putString(std::string_view value) {
    const bool plain = std::all_of(value.begin(), value.end(), [](char c) { return c >= 32 && c < 127; });
    std::string text;
    text.reserve(value.size() * (plain ? 1 : 2) + 2);
    text.push_back(plain ? '(' : '<');
    for (const char c : value) {
        const auto u = static_cast<unsigned char>(c);
        if (!plain) { text.push_back(kHex[u >> 4]); text.push_back(kHex[u & 15]); continue; }
        if (c == '(' || c == ')' || c == '\\') text.push_back('\\');
        text.push_back(c);
    }
    text.push_back(plain ? ')' : '>');
    put(text);
}
void Rewriter::putReference(std::uint32_t number) {
    if (number == 0) put("null");
    else put(std::to_string(number) + " 0 R");
}
void Rewriter::putValue(const Object& value, unsigned depth) {
    document_.spend(0);
    switch (value.type) {
        case Type::boolean: put(value.integer ? "true" : "false"); return;
        case Type::integer: put(std::to_string(value.integer)); return;
        case Type::real: put(Real(value.real)); return;
        case Type::string: putString(value.text()); return;
        case Type::name: putName(value.text()); return;
        case Type::reference: putReference(map(value)); return;
        case Type::array: {
            if (depth >= kMaximumDepth) Refuse("nesting_limit", "The PDF is nested more deeply than this conversion admits.");
            put("[");
            bool first = true;
            for (const auto& item : value.items()) {
                if (!first) put(" ");
                first = false;
                putValue(item, depth + 1);
            }
            put("]");
            return;
        }
        case Type::dictionary:
        case Type::stream: putDictionary(value, depth); return;
        case Type::null:
        case Type::keyword:
        case Type::end: put("null"); return;
    }
}
void Rewriter::putEntry(std::string_view key, const Object& value, unsigned depth) {
    if (value.is(Type::reference)) {
        const auto number = map(value);
        if (number == 0) return; // an entry whose value is null is the same as no entry
        putName(key);
        put(" ");
        putReference(number);
        put("\n");
        return;
    }
    if (value.is(Type::null)) return;
    if (value.isDict() && isSignature(value)) { ++statistics_.signaturesRemoved; return; }
    putName(key);
    put(" ");
    putValue(value, depth);
    put("\n");
}
void Rewriter::putDictionary(const Object& dictionary, unsigned depth, std::span<const std::string_view> omit) {
    if (depth >= kMaximumDepth) Refuse("nesting_limit", "The PDF is nested more deeply than this conversion admits.");
    put("<<\n");
    putEntries(dictionary, depth, omit);
    put(">>");
}
void Rewriter::putEntries(const Object& dictionary, unsigned depth, std::span<const std::string_view> omit) {
    document_.spend(0);
    const auto& entries = dictionary.entries();
    const bool goTo = !whole_ && document_.get(dictionary, "S").isName("GoTo") && !dictionary.raw("D").is(Type::null);
    // The reader keeps repeated keys with the winning one first; files are written in source order.
    std::vector<const std::pair<std::string, Object>*> order;
    order.reserve(entries.size());
    std::unordered_set<std::string_view> seen;
    for (const auto& entry : entries)
        if (seen.insert(entry.first).second) order.push_back(&entry);
    for (auto it = order.rbegin(); it != order.rend(); ++it) {
        const auto& [key, value] = **it;
        document_.spend(0);
        if (Contains(omit, key) || key == "SigFlags") continue;
        if (!whole_ && (key == "StructParent" || key == "StructParents" || (goTo && key == "SD"))) continue;
        if (goTo && key == "D") {
            const auto target = destination(value);
            if (target.page == 0) { ++statistics_.actionsRemoved; continue; }
            put("/D ");
            putDestination(target.items, target.page, depth + 1);
            put("\n");
            continue;
        }
        if (key == "Metadata" && (dictionary.is(Type::stream) || !dictionary.raw("Type").is(Type::null) || !dictionary.raw("Subtype").is(Type::null)) && removesMetadata(value)) continue;
        if (key == "EF" && separateAttachments_) checkAttachments(value);
        putEntry(key, value, depth + 1);
    }
}
// The metadata of a document, page or object is known by its key; its Type may be missing.
bool Rewriter::removesMetadata(const Object& value) {
    if (!operations_.removeMetadata || !document_.resolve(value).is(Type::stream)) return false;
    if (map_.try_emplace(NumberOf(value), 0).second) ++statistics_.metadataStreamsRemoved;
    return true;
}
// Embedded files under a filter of their own cannot be opened; their Type is optional too.
void Rewriter::checkAttachments(const Object& files) {
    const auto dictionary = document_.resolve(files);
    for (const auto& [key, value] : dictionary.entries()) {
        document_.spend(0);
        const auto file = document_.resolve(value);
        if (!file.is(Type::stream)) continue;
        const auto filter = document_.get(file, "Filter");
        document_.spend(filter.items().size());
        const bool own = filter.isName("Crypt") || std::any_of(filter.items().begin(), filter.items().end(), [&](const Object& item) { return document_.resolve(item).isName("Crypt"); });
        if (!own) Refuse("unsupported_encryption", "The attachments of the PDF are encrypted separately.");
    }
}
void Rewriter::putDestination(const std::vector<Object>& items, std::uint32_t page, unsigned depth) {
    put("[");
    putReference(page);
    for (std::size_t i = 1; i < items.size(); ++i) {
        put(" ");
        putValue(items[i], depth + 1);
    }
    put("]");
}

std::uint32_t Rewriter::allocate() {
    if (offsets_.size() > limits_.maximumObjects) Refuse("object_limit", "The rewritten PDF has more objects than this conversion admits.");
    offsets_.push_back(0);
    return static_cast<std::uint32_t>(offsets_.size() - 1);
}
bool Rewriter::isSignature(const Object& value) {
    return value.is(Type::dictionary) && !value.raw("ByteRange").is(Type::null) && !value.raw("Contents").is(Type::null)
        && document_.get(value, "ByteRange").is(Type::array) && document_.get(value, "Contents").is(Type::string);
}
std::uint32_t Rewriter::classify(const Object& reference) {
    const auto number = NumberOf(reference);
    if (const auto page = sourcePages_.find(number); page != sourcePages_.end()) {
        const auto kept = pageNumbers_.find(page->second);
        if (kept != pageNumbers_.end()) return kept->second;
        ++statistics_.pageReferencesRemoved;
        return 0;
    }
    if (number == treeRoot_ && number != 0) return 2;
    if (treeNodes_.contains(number)) {
        if (whole_) return 2; // the page tree is written flat
        ++statistics_.pageReferencesRemoved;
        return 0;
    }
    auto value = document_.resolve(reference);
    if (value.is(Type::null)) {
        ++statistics_.missingObjects;
        return 0;
    }
    if (value.isDict()) {
        const auto& type = value.raw("Type");
        if (type.isName("Catalog")) return 1;
        if (isSignature(value)) { ++statistics_.signaturesRemoved; return 0; }
        if (operations_.removeMetadata && value.is(Type::stream) && (type.isName("Metadata") || (type.is(Type::null) && value.raw("Subtype").isName("XML")))) {
            ++statistics_.metadataStreamsRemoved;
            return 0;
        }
        if (!whole_) {
            if (type.isName("Page") || type.isName("Pages")) { ++statistics_.pageReferencesRemoved; return 0; }
            // A field, or a widget that is not on a kept page.
            if (value.raw("Subtype").isName("Widget") || (!value.raw("T").is(Type::null) && (!value.raw("FT").is(Type::null) || !value.raw("Kids").is(Type::null)))) {
                ++statistics_.formReferencesRemoved;
                return 0;
            }
            if (type.isName("StructElem") || type.isName("StructTreeRoot")) { ++statistics_.structureReferencesRemoved; return 0; }
        }
    }
    const auto created = allocate();
    pending_.push_back({created, reference});
    return created;
}
std::uint32_t Rewriter::map(const Object& reference) {
    const auto number = NumberOf(reference);
    if (pageMap_)
        if (const auto own = pageMap_->find(number); own != pageMap_->end()) return own->second;
    if (const auto known = map_.find(number); known != map_.end()) return known->second;
    const auto result = classify(reference);
    map_[number] = result;
    return result;
}

void Rewriter::begin(std::uint32_t number) {
    offsets_[number] = out_.size();
    put(std::to_string(number) + " 0 obj\n");
}
void Rewriter::end() { put("\nendobj\n"); }
void Rewriter::putObject(const Pending& item) {
    const auto value = document_.resolve(item.object);
    begin(item.number);
    if (value.is(Type::stream)) putStream(value);
    else putValue(value, 0);
    end();
}
void Rewriter::drain() {
    while (next_ < pending_.size()) {
        const auto item = std::move(pending_[next_++]); // putObject may grow the list
        putObject(item);
    }
    pending_.clear();
    next_ = 0;
}
void Rewriter::inspectEncryption() {
    if (!document_.statistics().encrypted) return;
    const auto dictionary = document_.get(document_.trailer(), "Encrypt");
    if (document_.get(dictionary, "V").whole() < 4) return;
    const auto name = [&](std::string_view key) {
        const auto value = document_.get(dictionary, key);
        return value.is(Type::name) ? std::string(value.text()) : std::string("Identity");
    };
    streamFilter_ = name("StmF");
    separateAttachments_ = !dictionary.raw("EFF").is(Type::null) && name("EFF") != streamFilter_;
    const auto metadata = document_.get(dictionary, "EncryptMetadata");
    plainMetadata_ = metadata.is(Type::boolean) && metadata.integer == 0;
}
void Rewriter::putStream(const Object& stream) {
    const auto& payload = *stream.payload;
    if (payload.unterminated) Refuse("truncated", "The PDF ends inside a stream that the selected pages need.");
    // Reading with the filters removed gives the stored bytes, decrypted and otherwise untouched.
    std::vector<std::pair<std::string, Object>> entries, bare;
    for (const auto& entry : stream.entries())
        if (entry.first != "Filter" && entry.first != "F" && entry.first != "DecodeParms" && entry.first != "DP") bare.push_back(entry);
    bool stored = !document_.statistics().encrypted || (plainMetadata_ && stream.raw("Type").isName("Metadata"));
    bool crypt = false;
    auto written = stream;
    if (document_.statistics().encrypted) {
        auto filters = document_.get(stream, "Filter"), parameters = document_.get(stream, "DecodeParms");
        std::vector<Object> filterList, parameterList;
        if (filters.is(Type::array)) filterList = filters.items();
        else if (filters.is(Type::name)) filterList = {filters};
        if (parameters.is(Type::array)) parameterList = parameters.items();
        else if (parameters.isDict()) parameterList = {parameters};
        if (filterList.size() > 64) Refuse("unsupported_filter", "A stream in the PDF has too many filters.");
        parameterList.resize(filterList.size());
        for (std::size_t i = 0; i < filterList.size();) {
            if (!document_.resolve(filterList[i]).isName("Crypt")) { ++i; continue; }
            crypt = true;
            const auto name = document_.get(document_.resolve(parameterList[i]), "Name");
            if (name.is(Type::null) || name.isName("Identity")) stored = true;
            else if (!name.isName(streamFilter_)) Refuse("unsupported_encryption", "A stream in the PDF uses its own encryption filter.");
            filterList.erase(filterList.begin() + static_cast<std::ptrdiff_t>(i));
            parameterList.erase(parameterList.begin() + static_cast<std::ptrdiff_t>(i));
        }
        if (crypt) {
            const auto array = [](std::vector<Object> items) {
                auto content = std::make_shared<pdf::detail::Payload>();
                content->items = std::move(items);
                Object out;
                out.type = Type::array;
                out.payload = std::move(content);
                return out;
            };
            for (const auto& entry : stream.entries())
                if (entry.first != "Filter" && entry.first != "DecodeParms") entries.push_back(entry);
            const bool any = std::any_of(parameterList.begin(), parameterList.end(), [](const Object& o) { return !o.is(Type::null); });
            if (any) entries.emplace_back("DecodeParms", array(parameterList));
            if (!filterList.empty()) entries.emplace_back("Filter", array(filterList));
            written = WithEntries(stream, std::move(entries));
        } else if (separateAttachments_ && stream.raw("Type").isName("EmbeddedFile"))
            Refuse("unsupported_encryption", "The attachments of the PDF are encrypted separately.");
    }
    std::string data;
    std::string_view bytes = source_.substr(payload.streamOffset, payload.streamLength);
    if (stored) document_.spend(bytes.size());
    else {
        if (document_.stream(WithEntries(stream, std::move(bare)), data) != pdf::detail::Document::StreamStatus::ok)
            Refuse("corrupt_stream", "A stream in the PDF cannot be read completely.");
        // Only AES shortens: an initialization vector and padding around whole blocks.
        if (data.size() < bytes.size() && (bytes.size() % 16 != 0 || (data.empty() && bytes.size() > 32))) ++statistics_.damagedEncryptedStreams;
        bytes = data;
    }
    static constexpr std::string_view length[] = {"Length"};
    put("<<\n");
    putEntries(written, 0, length);
    put("/Length " + std::to_string(bytes.size()) + "\n>>\nstream\n");
    put(bytes);
    put("\nendstream");
}

// Name trees and the old Dests dictionary.
template <class F> void Rewriter::eachName(const Object& root, F&& visit) {
    std::vector<Object> stack{root};
    std::unordered_set<std::uint32_t> visited;
    while (!stack.empty()) {
        const auto node = std::move(stack.back());
        stack.pop_back();
        document_.spend(0);
        if (node.is(Type::reference) && !visited.insert(NumberOf(node)).second) continue;
        const auto dictionary = document_.resolve(node);
        const auto kids = document_.get(dictionary, "Kids"), names = document_.get(dictionary, "Names");
        for (std::size_t i = 0; i + 1 < names.items().size(); i += 2) {
            document_.spend(0);
            visit(names.items()[i], names.items()[i + 1]);
        }
        if (kids.is(Type::array)) {
            document_.spend(kids.items().size());
            for (auto it = kids.items().rbegin(); it != kids.items().rend(); ++it) stack.push_back(*it);
        }
    }
}
std::uint64_t Rewriter::countNames(const Object& root) {
    std::uint64_t count = 0;
    eachName(root, [&](const Object&, const Object&) { ++count; });
    return count;
}
void Rewriter::loadNames() {
    if (namesLoaded_) return;
    namesLoaded_ = true;
    const auto admit = [&](std::string key, const Object& value) {
        if (names_.size() >= limits_.maximumObjects) Refuse("object_limit", "The PDF has more named destinations than this conversion admits.");
        names_.try_emplace(std::move(key), value);
    };
    eachName(document_.get(document_.catalog(), "Names").raw("Dests"), [&](const Object& key, const Object& value) {
        admit(std::string(document_.resolve(key).text()), value);
    });
    const auto old = document_.get(document_.catalog(), "Dests");
    for (const auto& entry : old.entries()) {
        document_.spend(0);
        admit(entry.first, entry.second);
    }
}
Rewriter::Destination Rewriter::destination(const Object& source) {
    Destination result;
    auto value = document_.resolve(source);
    for (int step = 0; step < 4 && !value.is(Type::array); ++step) {
        if (value.isDict()) {
            charge(value);
            value = document_.get(value, "D");
        }
        else if (value.is(Type::name) || value.is(Type::string)) {
            loadNames();
            const auto found = names_.find(std::string(value.text()));
            if (found == names_.end()) return result;
            value = document_.resolve(found->second);
        } else return result;
    }
    if (!value.is(Type::array) || value.items().empty()) return result;
    const auto& target = value.items().front();
    std::uint32_t index = 0;
    if (target.is(Type::reference)) {
        const auto page = sourcePages_.find(NumberOf(target));
        if (page == sourcePages_.end()) return result;
        index = page->second;
    } else if (target.is(Type::integer) && target.integer >= 0 && static_cast<std::uint64_t>(target.integer) < sources_.size())
        index = static_cast<std::uint32_t>(target.integer);
    else return result;
    result.resolved = true;
    if (const auto kept = pageNumbers_.find(index); kept != pageNumbers_.end()) result.page = kept->second;
    result.items = value.items();
    return result;
}
std::uint64_t Rewriter::countOutline(const Object& outlines) {
    std::uint64_t count = 0;
    std::vector<Object> stack{document_.resolve(outlines).raw("First")};
    std::unordered_set<std::uint32_t> visited;
    while (!stack.empty()) {
        auto item = std::move(stack.back());
        stack.pop_back();
        while (item.is(Type::reference) && visited.insert(NumberOf(item)).second) {
            document_.spend(0);
            const auto dictionary = document_.resolve(item);
            if (!dictionary.isDict()) break;
            ++count;
            if (const auto& first = dictionary.raw("First"); first.is(Type::reference)) stack.push_back(first);
            item = dictionary.raw("Next");
        }
    }
    return count;
}
std::uint64_t Rewriter::countFields(const Object& form) {
    std::uint64_t count = 0;
    std::vector<Object> stack{document_.get(document_.resolve(form), "Fields")};
    std::unordered_set<std::uint32_t> visited;
    while (!stack.empty()) {
        const auto item = std::move(stack.back());
        stack.pop_back();
        document_.spend(0);
        if (item.is(Type::reference) && !visited.insert(NumberOf(item)).second) continue;
        const auto value = document_.resolve(item);
        if (value.isDict() && !value.raw("T").is(Type::null)) ++count;
        const auto children = value.is(Type::array) ? value : document_.get(value, "Kids");
        document_.spend(children.items().size());
        stack.insert(stack.end(), children.items().rbegin(), children.items().rend());
    }
    return count;
}

void Rewriter::readPages() {
    const auto pageLimit = [] { Refuse("page_limit", "The PDF has more pages than this conversion admits."); };
    const std::uint64_t maximumNodes = std::uint64_t(limits_.maximumPages) * 2 + 1024;
    struct Node { Object reference; SourcePage inherited; std::uint32_t depth; };
    std::vector<Node> stack{{document_.catalog().raw("Pages"), {}, 0}};
    treeRoot_ = NumberOf(stack.front().reference);
    std::uint64_t nodes = 0;
    while (!stack.empty()) {
        auto [reference, page, depth] = std::move(stack.back());
        stack.pop_back();
        if (++nodes > maximumNodes) pageLimit();
        const auto dictionary = document_.resolve(reference);
        if (!dictionary.isDict()) {
            if (document_.statistics().repaired) Refuse("damaged_structure", "The PDF is truncated or damaged: a page it refers to is missing.");
            ++statistics_.missingPages;
            continue;
        }
        charge(dictionary);
        if (const auto& own = dictionary.raw("Resources"); !own.is(Type::null)) page.resources = own;
        if (const auto& own = dictionary.raw("MediaBox"); !own.is(Type::null)) page.mediaBox = own;
        if (const auto& own = dictionary.raw("CropBox"); !own.is(Type::null)) page.cropBox = own;
        if (const auto& own = dictionary.raw("Rotate"); !own.is(Type::null)) page.rotate = own;
        const auto kids = document_.get(dictionary, "Kids");
        const auto type = document_.get(dictionary, "Type");
        if (kids.is(Type::array) && !type.isName("Page")) {
            if (reference.is(Type::reference) && !treeNodes_.insert(NumberOf(reference)).second) { ++statistics_.missingPages; continue; } // a cycle or a repeated branch
            if (depth >= 128) Refuse("nesting_limit", "The page tree is nested more deeply than this conversion admits.");
            if (kids.items().size() + stack.size() > maximumNodes) pageLimit();
            page.inheritedResources = true;
            for (auto it = kids.items().rbegin(); it != kids.items().rend(); ++it) stack.push_back({*it, page, depth + 1});
            continue;
        }
        if (type.isName("Pages")) {
            // An empty branch, unless it names children or counts pages that are not there.
            if (!dictionary.raw("Kids").is(Type::null) || document_.get(dictionary, "Count").whole(0) > 0) {
                if (document_.statistics().repaired) Refuse("damaged_structure", "The PDF is truncated or damaged: a part of its page tree is missing.");
                ++statistics_.missingPages;
            }
            continue;
        }
        if (sources_.size() >= limits_.maximumPages) pageLimit();
        page.inheritedResources = page.inheritedResources && dictionary.raw("Resources").is(Type::null);
        page.dictionary = dictionary;
        page.number = NumberOf(reference);
        if (page.number) sourcePages_.try_emplace(page.number, static_cast<std::uint32_t>(sources_.size()));
        sources_.push_back(std::move(page));
    }
    if (sources_.empty()) Refuse("damaged_structure", "The PDF has no pages.");
    statistics_.sourcePages = static_cast<std::uint32_t>(sources_.size());
}
void Rewriter::selectPages() {
    const auto count = static_cast<std::uint32_t>(sources_.size());
    std::vector<std::uint32_t> selected;
    const auto add = [&](std::uint32_t page) {
        if (selected.size() >= limits_.maximumPages) Refuse("page_limit", "The selection holds more pages than this conversion admits.");
        selected.push_back(page - 1);
    };
    if (operations_.pages.empty())
        for (std::uint32_t page = 1; page <= count; ++page) add(page);
    for (const auto& range : operations_.pages) {
        const auto last = range.last ? range.last : count;
        if (range.first > count || last > count)
            Refuse("page_range", "A selected page does not exist: the PDF has " + std::to_string(count) + (count == 1 ? " page." : " pages."));
        if (range.first <= last)
            for (std::uint32_t page = range.first; page <= last; ++page) add(page);
        else
            for (std::uint32_t page = range.first; page >= last; --page) add(page);
    }
    whole_ = selected.size() == count;
    for (std::size_t i = 0; whole_ && i < selected.size(); ++i) whole_ = selected[i] == i;
    statistics_.wholeDocument = whole_;
    statistics_.writtenPages = static_cast<std::uint32_t>(selected.size());
    pages_.reserve(selected.size());
    for (const auto index : selected) {
        Page page;
        page.source = &sources_[index];
        page.number = allocate();
        pageNumbers_.try_emplace(index, page.number);
        // The same page object listed twice in the tree is one target for references.
        if (page.source->number)
            if (const auto known = sourcePages_.find(page.source->number); known != sourcePages_.end()) pageNumbers_.try_emplace(known->second, page.number);
        pages_.push_back(std::move(page));
    }
}
void Rewriter::collectAnnotations(Page& page) {
    charge(page.source->dictionary);
    const auto list = document_.get(page.source->dictionary, "Annots");
    for (const auto& item : list.items()) {
        document_.spend(0);
        const auto number = NumberOf(item);
        if (number && page.map.contains(number)) continue; // listed twice on one page
        Annotation annotation;
        annotation.dictionary = document_.resolve(item);
        if (!annotation.dictionary.isDict()) { ++statistics_.missingObjects; continue; }
        charge(annotation.dictionary);
        if (!whole_ && document_.get(annotation.dictionary, "Subtype").isName("Link")) {
            const auto& direct = annotation.dictionary.raw("Dest");
            const auto action = document_.get(annotation.dictionary, "A");
            const bool goTo = document_.get(action, "S").isName("GoTo");
            if (!direct.is(Type::null) || goTo) {
                auto target = destination(!direct.is(Type::null) ? direct : action.raw("D"));
                if (target.page == 0) {
                    ++(target.resolved ? statistics_.linksRemoved : statistics_.unresolvedLinksRemoved);
                    if (number) { page.map[number] = 0; map_.try_emplace(number, 0); }
                    continue;
                }
                if (!direct.is(Type::null)) { annotation.target = target.page; annotation.destination = std::move(target.items); }
            }
        }
        annotation.number = allocate();
        if (number) {
            page.map[number] = annotation.number;
            map_.try_emplace(number, annotation.number);
        }
        page.annotations.push_back(std::move(annotation));
    }
}
std::optional<std::vector<Object>> Rewriter::box(const Object& value) {
    const auto array = document_.resolve(value);
    if (array.items().size() < 4) return std::nullopt;
    std::vector<Object> out;
    for (std::size_t i = 0; i < 4; ++i) {
        out.push_back(document_.resolve(array.items()[i]));
        if (!out.back().isNumber()) return std::nullopt;
    }
    return out;
}
void Rewriter::putPage(Page& page) {
    const auto& source = *page.source;
    const auto& dictionary = source.dictionary;
    const bool repaired = document_.statistics().repaired;
    pageMap_ = &page.map;
    begin(page.number);
    put("<<\n/Type /Page\n/Parent 2 0 R\n");
    const auto putBox = [&](std::string_view key, const std::vector<Object>& values) {
        putName(key);
        put(" [");
        for (std::size_t i = 0; i < 4; ++i) {
            if (i) put(" ");
            putValue(values[i], 1);
        }
        put("]\n");
    };
    if (const auto media = box(source.mediaBox)) putBox("MediaBox", *media);
    else {
        put("/MediaBox [0 0 612 792]\n");
        ++statistics_.replacedPageValues;
    }
    if (const auto crop = box(source.cropBox)) putBox("CropBox", *crop);
    else if (!source.cropBox.is(Type::null)) ++statistics_.replacedPageValues;
    const auto turn = document_.resolve(source.rotate);
    auto degrees = turn.whole(0) % 360;
    if (degrees % 90 != 0 || (!turn.isNumber() && !turn.is(Type::null))) { degrees = 0; ++statistics_.replacedPageValues; }
    degrees = (degrees + 360 + operations_.rotate) % 360;
    if (degrees) put("/Rotate " + std::to_string(degrees) + "\n");

    if (const auto resources = document_.resolve(source.resources); resources.isDict()) {
        if (!source.resources.is(Type::reference) && source.inheritedResources) {
            // A dictionary written directly in the page tree becomes one shared object.
            auto& number = shared_[source.resources.payload.get()];
            if (number == 0) {
                number = allocate();
                pending_.push_back({number, source.resources});
            }
            put("/Resources ");
            putReference(number);
            put("\n");
        } else putEntry("Resources", source.resources, 1);
    } else {
        if (repaired && !source.resources.is(Type::null)) Refuse("damaged_structure", "The PDF is truncated or damaged: the resources of a page are missing.");
        if (!source.resources.is(Type::null)) ++statistics_.replacedPageValues;
        put("/Resources <<\n>>\n");
    }

    const auto& contents = dictionary.raw("Contents");
    const auto missingContent = [&] {
        if (repaired) Refuse("damaged_structure", "The PDF is truncated or damaged: the content of a page is missing.");
        ++statistics_.missingObjects;
    };
    if (const auto value = document_.resolve(contents); value.is(Type::stream)) putEntry("Contents", contents, 1);
    else if (value.is(Type::array)) {
        put("/Contents [");
        bool first = true;
        for (const auto& item : value.items()) {
            document_.spend(0);
            if (!document_.resolve(item).is(Type::stream)) { missingContent(); continue; }
            if (!first) put(" ");
            first = false;
            putReference(map(item));
        }
        put("]\n");
    } else if (!contents.is(Type::null)) missingContent();

    if (!page.annotations.empty()) {
        put("/Annots [");
        for (std::size_t i = 0; i < page.annotations.size(); ++i) {
            if (i) put(" ");
            putReference(page.annotations[i].number);
        }
        put("]\n");
    }
    static constexpr std::array<std::string_view, 9> written = {"Type", "Parent", "MediaBox", "CropBox", "Rotate", "Resources", "Contents", "Annots", "B"};
    if (!dictionary.raw("B").is(Type::null)) {
        if (whole_) putEntry("B", dictionary.raw("B"), 1);
        else ++statistics_.articleBeadListsDropped;
    }
    putEntries(dictionary, 0, written);
    put(">>");
    end();
    for (const auto& annotation : page.annotations) putAnnotation(page, annotation);
    pageMap_ = nullptr;
}
void Rewriter::putAnnotation(const Page& page, const Annotation& annotation) {
    static constexpr std::array<std::string_view, 1> onPage = {"P"};
    static constexpr std::array<std::string_view, 2> link = {"P", "Dest"};
    static constexpr std::array<std::string_view, 3> widget = {"P", "Parent", "Kids"};
    const auto& dictionary = annotation.dictionary;
    const bool detach = !whole_ && document_.get(dictionary, "Subtype").isName("Widget");
    begin(annotation.number);
    put("<<\n/P ");
    putReference(page.number);
    put("\n");
    if (annotation.target) {
        put("/Dest ");
        putDestination(annotation.destination, annotation.target, 1);
        put("\n");
    }
    if (detach) {
        // The form is gone: the widget takes over the attributes of its field.
        std::vector<std::string_view> missing;
        for (const auto key : kFieldAttributes)
            if (dictionary.raw(key).is(Type::null)) missing.push_back(key);
        auto field = document_.get(dictionary, "Parent");
        for (unsigned level = 0; level < kMaximumFieldDepth && field.isDict(); ++level) {
            charge(field);
            for (auto it = missing.begin(); it != missing.end();) {
                const auto& value = field.raw(*it);
                if (value.is(Type::null)) { ++it; continue; }
                putEntry(*it, value, 1);
                it = missing.erase(it);
            }
            field = document_.get(field, "Parent");
        }
        putEntries(dictionary, 0, widget);
    } else putEntries(dictionary, 0, annotation.target ? std::span<const std::string_view>(link) : std::span<const std::string_view>(onPage));
    put(">>");
    end();
}
void Rewriter::putCatalog() {
    const auto catalog = document_.catalog(); // a copy: rebuilding the cross-reference replaces it
    static constexpr std::array<std::string_view, 5> never = {"Type", "Pages", "Version", "Perms", "DSS"};
    // Entries that stay true for any selection of pages.
    static constexpr std::array<std::string_view, 8> always = {"OCProperties", "OutputIntents", "Lang", "ViewerPreferences", "PageLayout", "Metadata", "Extensions", "URI"};
    statistics_.signaturePermissionsRemoved = !catalog.raw("Perms").is(Type::null) || !catalog.raw("DSS").is(Type::null);
    begin(1);
    put("<<\n/Type /Catalog\n/Pages 2 0 R\n");
    if (whole_) putEntries(catalog, 0, never);
    else {
        std::unordered_set<std::string_view> seen;
        for (const auto& [key, value] : catalog.entries()) {
            if (!seen.insert(key).second || Contains(never, key) || document_.resolve(value).is(Type::null)) continue;
            if (Contains(always, key)) {
                if (key == "ViewerPreferences") {
                    // Print ranges name page numbers of the source.
                    static constexpr std::array<std::string_view, 1> ranges = {"PrintPageRange"};
                    const auto preferences = document_.resolve(value);
                    if (!preferences.isDict()) continue;
                    if (!preferences.raw("PrintPageRange").is(Type::null)) ++statistics_.catalogEntriesDropped;
                    put("/ViewerPreferences ");
                    putDictionary(preferences, 1, ranges);
                    put("\n");
                } else if (key != "Metadata" || !removesMetadata(value)) putEntry(key, value, 1);
            } else if (key == "PageMode") {
                const auto mode = document_.resolve(value);
                if (mode.isName("UseNone") || mode.isName("UseThumbs") || mode.isName("FullScreen") || mode.isName("UseOC")) putEntry(key, value, 1);
            } else if (key == "Outlines") statistics_.outlineItemsDropped = countOutline(value);
            else if (key == "Dests") statistics_.namedDestinationsDropped += document_.resolve(value).entries().size();
            else if (key == "AcroForm") statistics_.formFieldsDropped = countFields(value);
            else if (key == "StructTreeRoot") statistics_.structureTreeDropped = true;
            else if (key == "MarkInfo") continue; // describes the structure tree
            else if (key == "PageLabels") statistics_.pageLabelsDropped = true;
            else if (key == "OpenAction") statistics_.openActionDropped = true;
            else if (key == "Names") {
                const auto names = document_.resolve(value);
                for (const auto& [kind, tree] : names.entries()) {
                    const auto count = countNames(tree);
                    if (kind == "Dests") statistics_.namedDestinationsDropped += count;
                    else if (kind == "EmbeddedFiles") statistics_.attachmentsDropped += count;
                    else if (kind == "JavaScript") statistics_.documentScriptsDropped += count;
                    else statistics_.catalogEntriesDropped += count;
                }
            } else ++statistics_.catalogEntriesDropped;
        }
    }
    put(">>");
    end();
}

std::string Rewriter::run() {
    if (Truncated(source_)) Refuse("truncated", "The PDF is truncated: it ends before its last cross-reference.");
    // Without a trailer nothing says whether the file is encrypted.
    if (document_.trailer().raw("Root").is(Type::null)) Refuse("truncated", "The PDF is truncated or damaged: it has no trailer.");
    inspectEncryption();
    statistics_.encryptionRemoved = document_.statistics().encrypted;
    statistics_.crossReferenceRebuilt = document_.statistics().repaired;
    statistics_.version = document_.statistics().version;
    (void)allocate(); // 1: catalog
    (void)allocate(); // 2: page tree
    readPages();
    selectPages();
    put("%PDF-1.7\n%\xE2\xE3\xCF\xD3\n");
    for (auto& page : pages_) collectAnnotations(page);
    for (auto& page : pages_) {
        putPage(page);
        drain();
    }
    putCatalog();
    drain();
    begin(2);
    put("<<\n/Type /Pages\n/Count " + std::to_string(pages_.size()) + "\n/Kids [");
    for (std::size_t i = 0; i < pages_.size(); ++i) {
        if (i) put(" ");
        putReference(pages_[i].number);
    }
    put("]\n>>");
    end();
    std::uint32_t info = 0;
    if (const auto value = document_.get(document_.trailer(), "Info"); value.is(Type::dictionary) && !value.entries().empty()) {
        if (operations_.removeMetadata) statistics_.infoRemoved = true;
        else {
            info = allocate();
            begin(info);
            putDictionary(value, 0);
            end();
            drain();
        }
    } else if (value.is(Type::null) && !document_.trailer().raw("Info").is(Type::null)) ++statistics_.missingObjects;
    // The identifier depends on the written bytes only.
    std::string id;
    for (const char c : pdf::detail::Md5(out_)) {
        id.push_back(kHex[static_cast<unsigned char>(c) >> 4]);
        id.push_back(kHex[static_cast<unsigned char>(c) & 15]);
    }
    const auto start = out_.size();
    put("xref\n0 " + std::to_string(offsets_.size()) + "\n0000000000 65535 f \n");
    for (std::size_t i = 1; i < offsets_.size(); ++i) {
        const auto digits = std::to_string(offsets_[i]);
        put(std::string(10 - digits.size(), '0') + digits + " 00000 n \n");
    }
    put("trailer\n<<\n/Size " + std::to_string(offsets_.size()) + "\n/Root 1 0 R\n");
    if (info) put("/Info " + std::to_string(info) + " 0 R\n");
    put("/ID [<" + id + "> <" + id + ">]\n>>\nstartxref\n" + std::to_string(start) + "\n%%EOF\n");
    statistics_.objects = offsets_.size() - 1;
    return std::move(out_);
}
} // namespace arken::fmt::pdfx::detail
