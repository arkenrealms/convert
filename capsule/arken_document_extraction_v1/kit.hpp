#pragma once
#include "api.hpp"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Document kit: the bounded ZIP, deflate and XML machinery of this capsule as a
// public API, plus a deterministic ZIP writer, for format capsules that read or
// write ZIP/XML packages (OOXML, OpenDocument, EPUB, ...).
//
//   #include "arken_document_extraction_v1/kit.hpp"
//   namespace kit=arken::document::v1::kit;
//
// Memory-only and deterministic. Failures are arken::document::v1::Error values:
// ErrorCode(error) is the stable identifier, kit::Describe(error) a
// format-neutral sentence (ErrorMessage() is worded for DOCX sources).
// Functions marked noexcept report allocation failure as Error::allocation_failed;
// the others may throw std::bad_alloc, which the format registry converts.
namespace arken::document::v1 {
namespace detail {struct XmlDocument;class ZipArchive;}

namespace kit {
inline constexpr std::string_view revision="arken-document-kit-v1-r1";
using Bytes=std::span<const std::byte>;

[[nodiscard]] std::string_view Describe(Error) noexcept;
[[nodiscard]] inline Bytes AsBytes(std::string_view text) noexcept {
    return std::as_bytes(std::span<const char>(text.data(),text.size()));
}
[[nodiscard]] inline std::string_view AsText(Bytes bytes) noexcept {
    return {reinterpret_cast<const char*>(bytes.data()),bytes.size()};
}
struct BytesResult {
    Error error=Error::none;
    std::vector<std::byte> bytes;
    explicit operator bool() const noexcept {return error==Error::none;}
};

// ---- CRC-32 and raw deflate (RFC 1951: no zlib or gzip framing) ----

// CRC-32 as used by ZIP, gzip and PNG. Pass the previous result to continue a
// running checksum: Crc32(b,Crc32(a)) equals the checksum of a followed by b.
[[nodiscard]] std::uint32_t Crc32(Bytes bytes,std::uint32_t previous=0) noexcept;

struct InflateResult {
    Error error=Error::none;
    std::vector<std::byte> bytes;
    std::size_t consumed=0; // Input bytes the stream occupied, including the partly used last one.
    explicit operator bool() const noexcept {return error==Error::none;}
};
// Expands one complete raw deflate stream of unknown size into at most
// maximumOutputBytes. Memory grows with the actual output, never straight to the
// bound. output_limit: the stream expands beyond the bound (bounds above
// maximumInflateBytes act as maximumInflateBytes). zip_corrupt_data: invalid or
// truncated stream, or bytes after its end unless admitTrailingBytes is set.
inline constexpr std::uint64_t maximumInflateBytes=0x7ffeffffull;
[[nodiscard]] InflateResult Inflate(Bytes input,std::uint64_t maximumOutputBytes,bool admitTrailingBytes=false) noexcept;
// Compresses into one raw deflate stream, deterministically. source_limit: more
// than maximumDeflateSourceBytes of input. output_limit: the stream would not fit.
inline constexpr std::uint64_t maximumDeflateSourceBytes=512ull*1024*1024;
[[nodiscard]] BytesResult Deflate(Bytes input,std::uint64_t maximumOutputBytes) noexcept;

// ---- ZIP reading ----

struct ZipMember {
    std::string name;                // Validated UTF-8, '/' separated, never absolute or traversing.
    std::uint16_t method=0;          // 0 stored, 8 deflate.
    std::uint32_t crc32=0;
    std::uint64_t compressedBytes=0,expandedBytes=0; // As declared by both headers.
    std::uint64_t headerOffset=0;    // Of the local header; 0 for the physically first member.
    bool directory=false;
    std::size_t index=0;             // Position in ZipReader::Members().
};
// ZipLimits for a conversion budget: whole-source and total expanded bytes and a
// member count, each per-member bound being as large as the total admits.
[[nodiscard]] ZipLimits ZipLimitsFor(std::uint64_t maximumSourceBytes,std::uint64_t maximumExpandedBytes,
    std::uint64_t maximumEntries=65535) noexcept;

// Opens an archive after validating the complete directory, every local header
// and that members do not overlap. Rejects ZIP64, spanning, encryption, methods
// other than stored/deflate, unsafe names and case-insensitive duplicates.
// BORROWS the archive bytes: they must outlive the reader.
class ZipReader {
public:
    ZipReader() noexcept;
    ~ZipReader();
    ZipReader(ZipReader&&) noexcept;
    ZipReader& operator=(ZipReader&&) noexcept;
    // Replaces any previously opened archive; after a failure nothing is open.
    [[nodiscard]] Error Open(Bytes archive,const ZipLimits& limits={}) noexcept;
    // In central directory order. References stay valid until Open or destruction.
    [[nodiscard]] const std::vector<ZipMember>& Members() const noexcept {return members_;}
    // Files only (never directories); nullptr when absent. ODF and EPUB names are
    // case-sensitive, OPC (OOXML) part names are not.
    [[nodiscard]] const ZipMember* Find(std::string_view name) const noexcept;
    [[nodiscard]] const ZipMember* FindIgnoringCase(std::string_view name) const noexcept;
    // Expands one member of this reader and verifies its size and CRC-32. Every
    // read charges the declared size to ZipLimits::maximumTotalExpandedBytes,
    // so read a member once and keep it. A directory reads as empty.
    [[nodiscard]] BytesResult Read(const ZipMember& member) noexcept;
    [[nodiscard]] TextResult ReadText(const ZipMember& member) noexcept; // Same bytes, not validated as text.
private:
    std::unique_ptr<detail::ZipArchive> archive_;
    std::vector<ZipMember> members_;
    std::vector<std::uint32_t> byName_; // File indices sorted by ASCII-lowercased name.
};

// ---- ZIP writing ----

enum class ZipStorage : std::uint8_t {
    automatic, // Deflate, or stored when deflate is not smaller.
    stored,    // Always stored, uncompressed.
};
struct ZipWriteOptions {
    std::uint32_t maximumEntries=65535;  // Values above 65535 act as 65535 (no ZIP64).
    std::uint32_t maximumNameBytes=1024; // Values above 65535 act as 65535.
    std::uint64_t maximumOutputBytes=64ull*1024*1024; // Whole archive; always below 4 GiB.
    // Admit names that differ only in ASCII case. Such an archive is valid, but
    // ZipReader (and OPC consumers, and case-insensitive file systems) reject it.
    bool admitCaseVariants=false;
};
// Deterministic ZIP writer: members in call order, fixed 1980-01-01 00:00:00
// timestamps, no extra fields, comments or data descriptors, and the UTF-8 name
// flag exactly when a name is not ASCII. The same calls give the same bytes.
//
// The first failure is sticky: later calls do nothing and return it, and Finish
// reports it, so a caller may check only Finish.
//   invalid_options     zero limits, AddMimetype not first, or use after Finish
//   zip_unsafe_name     the names ZipReader rejects
//   zip_duplicate_name  zip_entry_limit
//   zip_size_limit      a member of 4 GiB or more
//   output_limit        the archive would exceed maximumOutputBytes or 4 GiB
class ZipWriter {
public:
    explicit ZipWriter(const ZipWriteOptions& options={}) noexcept;
    ~ZipWriter();
    ZipWriter(ZipWriter&&) noexcept;
    ZipWriter& operator=(ZipWriter&&) noexcept;
    Error Add(std::string_view name,Bytes data,ZipStorage storage=ZipStorage::automatic) noexcept;
    Error Add(std::string_view name,std::string_view text,ZipStorage storage=ZipStorage::automatic) noexcept {
        return Add(name,AsBytes(text),storage);
    }
    // An explicit directory entry; the trailing '/' is added when missing.
    Error AddDirectory(std::string_view name) noexcept;
    // The EPUB OCF / OpenDocument signature member: "mimetype", stored, without
    // extra fields, so the media type sits at byte 38. Must be the first member.
    Error AddMimetype(std::string_view mediaType) noexcept;
    [[nodiscard]] Error Status() const noexcept {return error_;}
    // Writes the directory and returns the archive. The writer is spent afterwards.
    [[nodiscard]] BytesResult Finish() noexcept;
private:
    struct State;
    ZipWriteOptions options_;
    std::unique_ptr<State> state_;
    Error error_=Error::none;
};

// ---- XML reading ----

// Matches any namespace where a namespace argument is expected.
inline constexpr std::string_view anyNamespace="*";
class XmlElement;
struct XmlAttribute {std::string_view ns,name,value;};

// A lightweight handle into an XmlTree, valid while the tree lives. A
// default-constructed or not-found element is false, and every accessor on it
// returns empty values, so lookups chain: tree.Root().Child("body").Child("p").
// Namespace declarations are resolved and are not listed as attributes.
struct XmlNode;
class XmlElement {
public:
    XmlElement() noexcept=default;
    explicit operator bool() const noexcept {return document_!=nullptr;}
    friend bool operator==(const XmlElement&,const XmlElement&) noexcept=default;
    [[nodiscard]] std::string_view Name() const noexcept;      // Local name.
    [[nodiscard]] std::string_view Namespace() const noexcept; // URI; empty for none.
    [[nodiscard]] bool Is(std::string_view name,std::string_view ns=anyNamespace) const noexcept;
    [[nodiscard]] std::size_t AttributeCount() const noexcept;
    [[nodiscard]] XmlAttribute AttributeAt(std::size_t index) const noexcept;
    // Unprefixed attributes are in no namespace: pass "" to require that.
    [[nodiscard]] std::optional<std::string_view> Attribute(std::string_view name,std::string_view ns=anyNamespace) const noexcept;
    [[nodiscard]] XmlElement Parent() const noexcept;
    // Child nodes (elements and text) in document order; index below NodeCount().
    [[nodiscard]] std::size_t NodeCount() const noexcept;
    [[nodiscard]] XmlNode NodeAt(std::size_t index) const noexcept;
    [[nodiscard]] XmlElement Child(std::string_view name,std::string_view ns=anyNamespace) const noexcept; // First match.
    [[nodiscard]] std::vector<XmlElement> Children() const;
    [[nodiscard]] std::vector<XmlElement> Children(std::string_view name,std::string_view ns=anyNamespace) const;
    [[nodiscard]] std::string Text() const;     // Direct text children, concatenated.
    [[nodiscard]] std::string DeepText() const; // All descendant text in document order.
private:
    friend class XmlTree;
    XmlElement(const detail::XmlDocument* document,std::uint32_t index) noexcept:document_(document),index_(index) {}
    const detail::XmlDocument* document_=nullptr;
    std::uint32_t index_=0;
};
struct XmlNode {
    XmlElement element;    // False for a text node.
    std::string_view text; // Decoded character data; CDATA sections are text nodes of their own.
};
// UTF-8 XML 1.0 with namespaces. A DOCTYPE, undefined entities, other encodings
// and anything beyond XmlLimits are typed failures; nothing is ever fetched.
// Comments and processing instructions are skipped. The tree owns its text.
class XmlTree {
public:
    XmlTree() noexcept;
    ~XmlTree();
    XmlTree(XmlTree&&) noexcept; // Existing handles stay valid.
    XmlTree& operator=(XmlTree&&) noexcept;
    [[nodiscard]] Error Parse(std::string_view xml,const XmlLimits& limits={}) noexcept;
    [[nodiscard]] Error Parse(Bytes xml,const XmlLimits& limits={}) noexcept {return Parse(AsText(xml),limits);}
    [[nodiscard]] XmlElement Root() const noexcept; // False when nothing is parsed.
private:
    std::unique_ptr<detail::XmlDocument> document_;
};

// ---- XML writing ----

// Strict escaping. Text escapes & < > and CR; attribute values (for either quote
// style) also " ' TAB and LF, so a conforming parser returns the exact input.
// xml_encoding: invalid UTF-8. xml_malformed: a character XML 1.0 cannot carry
// (most C0 controls, U+FFFE, U+FFFF).
[[nodiscard]] TextResult EscapeXmlText(std::string_view text) noexcept;
[[nodiscard]] TextResult EscapeXmlAttribute(std::string_view value) noexcept;
// Same escaping appended to `out`, replacing each byte of invalid UTF-8 and each
// character XML cannot carry by U+FFFD. Returns the number of replacements,
// which the caller must report.
std::uint64_t AppendXmlText(std::string& out,std::string_view text);
std::uint64_t AppendXmlAttribute(std::string& out,std::string_view value);
}
}
