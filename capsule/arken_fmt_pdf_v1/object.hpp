#pragma once
#include "arken_fmt_pdf_v1/pdf.hpp"
#include "arken_fmt_pdf_v1/crypto.hpp"
#include <memory>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace arken::fmt::pdf::detail {
struct PdfError { Error error; };
[[noreturn]] inline void Fail(Error error) { throw PdfError{error}; }

enum class Type : std::uint8_t { null, boolean, integer, real, string, name, array, dictionary, stream, reference, keyword, end };
struct Payload;
// A small value; compound contents are shared and immutable after parsing.
struct Object {
    Type type = Type::null;
    std::uint32_t generation = 0;
    union { std::int64_t integer = 0; double real; };
    std::shared_ptr<const Payload> payload;

    [[nodiscard]] bool is(Type t) const noexcept { return type == t; }
    [[nodiscard]] bool isNumber() const noexcept { return type == Type::integer || type == Type::real; }
    [[nodiscard]] bool isDict() const noexcept { return type == Type::dictionary || type == Type::stream; }
    [[nodiscard]] double number(double fallback = 0) const noexcept {
        return type == Type::integer ? static_cast<double>(integer) : type == Type::real ? real : fallback;
    }
    [[nodiscard]] std::int64_t whole(std::int64_t fallback = 0) const noexcept;
    [[nodiscard]] std::string_view text() const noexcept;          // string, name or keyword bytes
    [[nodiscard]] bool isName(std::string_view n) const noexcept { return type == Type::name && text() == n; }
    [[nodiscard]] bool isKeyword(std::string_view n) const noexcept { return type == Type::keyword && text() == n; }
    [[nodiscard]] const std::vector<Object>& items() const noexcept; // array elements
    [[nodiscard]] const Object& raw(std::string_view key) const noexcept; // dictionary entry, unresolved; null when absent
    [[nodiscard]] const std::vector<std::pair<std::string, Object>>& entries() const noexcept;
};
struct Payload {
    std::string text;
    std::vector<Object> items;
    std::vector<std::pair<std::string, Object>> entries;
    std::size_t streamOffset = 0, streamLength = 0; // raw stream bytes in the source
    std::uint32_t number = 0, generation = 0;       // owning object, for decryption
    bool unterminated = false;                      // the source ends before the stream does
};

// Tokenizer and object parser over a byte range. Nesting is bounded; malformed input
// degrades to null objects and keyword tokens; only an absurd object size throws (object_limit).
class Lexer {
public:
    Lexer(std::string_view data, std::size_t position = 0) : data_(data), at_(position) {}
    // allowReferences: "N G R" becomes a reference (object syntax); content streams have none.
    [[nodiscard]] Object next(bool allowReferences, unsigned depth = 0);
    void skipSpace();
    [[nodiscard]] std::size_t position() const noexcept { return at_; }
    void seek(std::size_t position) noexcept { at_ = position < data_.size() ? position : data_.size(); }
    [[nodiscard]] std::string_view data() const noexcept { return data_; }
    [[nodiscard]] std::size_t nodes() const noexcept { return nodes_; }

private:
    [[nodiscard]] Object number();
    [[nodiscard]] Object literal();
    [[nodiscard]] Object hex();
    [[nodiscard]] Object name();
    std::string_view data_;
    std::size_t at_ = 0;
    std::size_t nodes_ = 0;
};
[[nodiscard]] bool IsSpace(char c) noexcept;
[[nodiscard]] bool IsDelimiter(char c) noexcept;

class Document {
public:
    Document(std::string_view source, const Limits& limits, Statistics& statistics);
    void open(); // cross-reference, repair when needed, encryption, catalog

    [[nodiscard]] const Object& trailer() const noexcept { return trailer_; }
    [[nodiscard]] const Object& catalog() const noexcept { return catalog_; }
    // Follows references (bounded chain). A missing object is null.
    [[nodiscard]] Object resolve(const Object& object);
    [[nodiscard]] Object get(const Object& dictionary, std::string_view key) { return resolve(dictionary.raw(key)); }
    // Decodes every filter; image filters and unknown ones report unsupported.
    // The budget failures (expansion, work) throw.
    enum class StreamStatus : std::uint8_t { ok, corrupt, unsupported, missing };
    [[nodiscard]] StreamStatus stream(const Object& stream, std::string& output);
    void spend(std::uint64_t parsedBytes);
    [[nodiscard]] const Limits& limits() const noexcept { return limits_; }
    [[nodiscard]] Statistics& statistics() noexcept { return statistics_; }

private:
    struct Entry { std::uint64_t offset = 0; std::uint32_t generation = 0; std::uint8_t kind = 0; std::uint32_t section = 0; }; // 0 free, 1 offset, 2 in object stream (offset = container, generation = index)
    struct ObjectStream { std::string data; std::vector<std::pair<std::uint32_t, std::size_t>> index; };
    [[nodiscard]] bool readChain();
    [[nodiscard]] bool readSection(std::uint64_t offset, std::uint64_t& previous, bool& hasPrevious, std::uint64_t& hybrid, bool& hasHybrid);
    [[nodiscard]] bool readTable(Lexer& lexer, Object& trailer);
    [[nodiscard]] bool readCrossReferenceStream(const Object& stream);
    void addEntry(std::uint64_t number, Entry entry);
    void locateStream(std::size_t begin, std::int64_t declared, Payload& payload, std::size_t& end);
    void clearCaches();
    void repair();
    [[nodiscard]] bool findCatalog();
    void setupEncryption();
    [[nodiscard]] Object load(std::uint32_t number, std::uint32_t generation);
    // Reads "N G obj ..." at offset. followLength: resolve an indirect stream length.
    [[nodiscard]] bool parseAt(std::size_t offset, bool followLength, std::uint32_t& number, std::uint32_t& generation, Object& object, std::size_t& end);
    [[nodiscard]] std::shared_ptr<const ObjectStream> objectStream(std::uint32_t number);
    [[nodiscard]] Object decrypted(const Object& object, std::uint32_t number, std::uint32_t generation, unsigned depth);

    std::string_view source_;
    const Limits& limits_;
    Statistics& statistics_;
    std::size_t headerOffset_ = 0;
    std::unordered_map<std::uint32_t, Entry> entries_;
    std::unordered_map<std::uint32_t, Object> cache_;
    std::size_t cachedNodes_ = 0;
    std::unordered_map<std::uint32_t, std::shared_ptr<const ObjectStream>> objectStreams_;
    std::size_t objectStreamBytes_ = 0;
    std::unordered_set<std::uint32_t> loading_;
    Object trailer_, catalog_;
    std::optional<Decryptor> decryptor_;
    std::uint32_t encryptNumber_ = 0;
    std::uint64_t parsed_ = 0, expanded_ = 0;
    std::uint32_t section_ = 0;
    bool repaired_ = false, truncated_ = false; // truncated: rebuilt, and the end of the file is missing
    std::size_t noEndstreamFrom_ = std::string_view::npos, noEndobjFrom_ = std::string_view::npos;
};
} // namespace arken::fmt::pdf::detail
