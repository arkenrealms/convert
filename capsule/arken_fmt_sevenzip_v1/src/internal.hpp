#pragma once
#include "arken_fmt_sevenzip_v1/sevenzip.hpp"
#include <7z.h>
#include <optional>

// Private pieces shared by the reader and writer.
namespace arken::fmt::sevenzip::detail {
using Bytes = std::span<const std::uint8_t>;
inline constexpr std::uint8_t signature[6] = {'7', 'z', 0xbc, 0xaf, 0x27, 0x1c};
inline constexpr std::size_t startHeaderBytes = 32;

// Property ids (DOC/7zFormat.txt).
enum Id : std::uint64_t {
    idEnd = 0, idHeader = 1, idArchiveProperties = 2, idAdditionalStreams = 3, idMainStreams = 4, idFiles = 5,
    idPackInfo = 6, idUnpackInfo = 7, idSubStreams = 8, idSize = 9, idCrc = 10, idFolder = 11, idCodersUnpackSize = 12,
    idNumUnpackStream = 13, idEmptyStream = 14, idEmptyFile = 15, idAnti = 16, idNames = 17, idCreationTime = 18,
    idAccessTime = 19, idModificationTime = 20, idAttributes = 21, idComment = 22, idEncodedHeader = 23,
    idStartPosition = 24, idDummy = 25
};
enum class MethodClass : std::uint8_t { unknown, encrypted, copy, lzma, lzma2, ppmd, bcj2, filter };
struct MethodInfo { std::uint64_t id; std::string_view name; MethodClass kind; };
[[nodiscard]] const MethodInfo* FindMethod(std::uint64_t id) noexcept;
[[nodiscard]] MethodClass Classify(std::uint64_t id) noexcept;

// CRC-32 through the SDK, whose tables are built once behind a function-local static.
[[nodiscard]] std::uint32_t Crc(const void* data, std::size_t size) noexcept;

// ISzAlloc with a byte budget. It owns every block, so nothing can leak whatever path the
// SDK takes on a malformed header, and an allocation above the budget is refused before it happens.
class Arena {
public:
    explicit Arena(std::uint64_t budget) noexcept;
    ~Arena();
    Arena(const Arena&) = delete;
    Arena& operator=(const Arena&) = delete;
    [[nodiscard]] ISzAllocPtr get() const noexcept { return &gate_.vt; }
    [[nodiscard]] bool refused() const noexcept { return refused_; }

private:
    struct alignas(std::max_align_t) Block { Block* previous; Block* next; std::size_t size; };
    struct Gate { ISzAlloc vt; Arena* self; };
    static void* Allocate(ISzAllocPtr, std::size_t) noexcept;
    static void Free(ISzAllocPtr, void*) noexcept;
    Gate gate_;
    Block* blocks_ = nullptr;
    std::uint64_t budget_, used_ = 0;
    bool refused_ = false;
};

struct Coder { std::uint64_t method; const std::uint8_t* props; std::uint32_t propsSize; std::uint32_t inputs; };
struct Bond { std::uint32_t input, coder; };
struct Folder {
    std::uint32_t firstCoder = 0, coders = 0, firstBond = 0, bonds = 0, firstPack = 0, packs = 0;
    std::uint32_t mainCoder = 0;
};
// One StreamsInfo record. Vectors are flat; Folder holds ranges into them.
struct Streams {
    std::uint64_t packOffset = 0;
    std::vector<std::uint64_t> packSizes;
    std::vector<Folder> folders;
    std::vector<Coder> coders;
    std::vector<Bond> bonds;
    std::vector<std::uint32_t> packInputs;   // folder input index fed by each packed stream
    std::vector<std::uint64_t> unpackSizes;  // one per coder
    std::vector<std::uint8_t> folderCrcDefined;
    std::vector<std::uint32_t> folderCrcs;
};
struct HeaderFacts {
    Streams streams;
    std::uint64_t files = 0;
    std::uint64_t accessTimes = 0;
    std::uint64_t propertiesDropped = 0;
};
// The SDK parses headers but cannot say why it refuses one and silently skips anti-items,
// access times and comments. These walks run first: bounded, and they name the reason.
[[nodiscard]] Error WalkEncodedHeader(Bytes, const Limits&, Streams&); // after the 0x17 id
[[nodiscard]] Error WalkHeader(Bytes, const Limits&, HeaderFacts&);    // after the 0x01 id

struct GraphResult { Error error = Error::none; std::uint64_t method = 0; std::vector<std::uint8_t> bytes; };
// Work that sizes alone do not bound, summed over the folders of an archive.
struct Work {
    std::uint64_t tables = 0; // LZMA probability tables: up to 6 MiB set up per coder, whatever it expands to
    std::uint64_t nested = 0; // coder output that another LZMA, LZMA2 or PPMd coder reads as compressed data
};
// Checks that every coder is one we can run and that sizes, memory and work are admissible.
[[nodiscard]] GraphResult CheckFolder(const Streams&, const Folder&, const Limits&, Work&);
// Runs any acyclic graph of the supported coders. `packed` covers the folder's packed streams, in order.
[[nodiscard]] GraphResult RunFolder(const Streams&, const Folder&, std::span<const Bytes> packed, const Limits&);
} // namespace arken::fmt::sevenzip::detail
