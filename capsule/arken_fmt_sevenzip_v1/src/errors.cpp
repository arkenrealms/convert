#include "internal.hpp"
#include <algorithm>
#include <iterator>

namespace arken::fmt::sevenzip {
namespace {
struct Text { Error error; std::string_view code, message; };
constexpr Text texts[] = {
    {Error::none, "none", "No error."},
    {Error::source_limit, "source_limit", "The archive is larger than this conversion admits."},
    {Error::not_sevenzip, "not_sevenzip", "The file does not start with the 7z signature."},
    {Error::truncated, "truncated", "The 7z archive ends before its header: it is cut short or is one volume of a split archive."},
    {Error::unsupported_version, "unsupported_version", "The archive declares a 7z major version other than 0."},
    {Error::invalid_checksum, "invalid_checksum", "A checksum in the 7z archive does not match its content."},
    {Error::invalid_header, "invalid_header", "The 7z header is malformed."},
    {Error::unsupported_header, "unsupported_header", "The 7z header uses a structure that is not supported (additional streams, external data or multi-output coders)."},
    {Error::header_limit, "header_limit", "The 7z header is larger than this conversion admits."},
    {Error::entry_limit, "entry_limit", "The archive holds more entries than this conversion admits."},
    {Error::model_limit, "model_limit", "The expanded archive is larger than this conversion admits."},
    {Error::method_memory_limit, "method_memory_limit", "A compression method needs more memory than this conversion admits"},
    {Error::encrypted, "encrypted", "The archive or its header is encrypted (AES); encrypted 7z archives are not supported."},
    {Error::unsupported_method, "unsupported_method", "The archive uses a compression method that is not supported"},
    {Error::unsupported_coder_graph, "unsupported_coder_graph", "The archive combines its compression methods in a way that is not supported."},
    {Error::corrupt_data, "corrupt_data", "The compressed data is corrupt."},
    {Error::missing_name, "missing_name", "The archive holds an entry without a name."},
    {Error::anti_item, "anti_item", "The archive holds anti-items (deletion marks of an update archive), which cannot be represented."},
    {Error::unsafe_path, "unsafe_path", "An entry path is absolute, empty, leaves the archive, or holds a backslash, control character or drive prefix."},
    {Error::dot_segment_path, "dot_segment_path", "An entry path holds a '.' segment."},
    {Error::invalid_path_encoding, "invalid_path_encoding", "An entry path is not valid Unicode."},
    {Error::path_limit, "path_limit", "An entry path is longer or deeper than admitted."},
    {Error::duplicate_path, "duplicate_path", "Two entries have the same path."},
    {Error::path_conflict, "path_conflict", "An entry lies beneath a file or symbolic link."},
    {Error::invalid_link_target, "invalid_link_target", "A symbolic link target is empty, too long or not valid UTF-8."},
    {Error::invalid_entry, "invalid_entry", "An entry has content that its kind cannot carry."},
    {Error::time_range, "time_range", "A modification time is outside the range that 7z can store."},
    {Error::invalid_level, "invalid_options", "Option 'level' must be an integer from 0 to 9."},
    {Error::output_limit, "output_limit", "The 7z archive is larger than this conversion admits."},
    {Error::allocation_failed, "allocation_failed", "The conversion ran out of memory."},
    {Error::internal_error, "internal_error", "The conversion failed unexpectedly."},
};
const Text& Find(Error error) noexcept {
    for (const auto& text : texts)
        if (text.error == error) return text;
    return texts[std::size(texts) - 1];
}
using detail::MethodClass;
constexpr detail::MethodInfo methods[] = {
    {0x00, "Copy", MethodClass::copy}, {0x03, "Delta", MethodClass::filter},
    {0x04, "BCJ", MethodClass::filter}, {0x05, "PPC", MethodClass::filter}, {0x06, "IA64", MethodClass::filter},
    {0x07, "ARM", MethodClass::filter}, {0x08, "ARMT", MethodClass::filter}, {0x09, "SPARC", MethodClass::filter},
    {0x0a, "ARM64", MethodClass::filter}, {0x0b, "RISCV", MethodClass::filter},
    {0x21, "LZMA2", MethodClass::lzma2},
    {0x020302, "Swap2", MethodClass::filter}, {0x020304, "Swap4", MethodClass::filter},
    {0x030101, "LZMA", MethodClass::lzma},
    {0x03030103, "BCJ", MethodClass::filter}, {0x0303011b, "BCJ2", MethodClass::bcj2},
    {0x03030205, "PPC", MethodClass::filter}, {0x03030401, "IA64", MethodClass::filter},
    {0x03030501, "ARM", MethodClass::filter}, {0x03030701, "ARMT", MethodClass::filter},
    {0x03030805, "SPARC", MethodClass::filter}, {0x030401, "PPMD", MethodClass::ppmd},
    {0x040108, "Deflate", MethodClass::unknown}, {0x040109, "Deflate64", MethodClass::unknown},
    {0x040202, "BZip2", MethodClass::unknown}, {0x04f71101, "Zstandard", MethodClass::unknown},
    {0x04f71102, "Brotli", MethodClass::unknown}, {0x04f71104, "LZ4", MethodClass::unknown},
    {0x04f71105, "LZ5", MethodClass::unknown}, {0x04f71106, "Lizard", MethodClass::unknown},
    {0x06f10701, "AES-256", MethodClass::encrypted},
};
}

namespace detail {
const MethodInfo* FindMethod(std::uint64_t id) noexcept {
    for (const auto& method : methods)
        if (method.id == id) return &method;
    return nullptr;
}
MethodClass Classify(std::uint64_t id) noexcept {
    if ((id >> 16) == 0x06f1) return MethodClass::encrypted; // the whole 7z crypto family
    const auto* method = FindMethod(id);
    return method ? method->kind : MethodClass::unknown;
}
}

std::string_view ErrorCode(Error error) noexcept { return Find(error).code; }
std::string_view ErrorMessage(Error error) noexcept { return Find(error).message; }
std::string_view MethodName(std::uint64_t id) noexcept {
    const auto* method = detail::FindMethod(id);
    return method ? method->name : std::string_view{};
}
arken::file_conversion::v1::registry::Failure MakeFailure(Error error, std::uint64_t entry, std::uint64_t method) {
    std::string message(ErrorMessage(error));
    if (error == Error::unsupported_method || error == Error::method_memory_limit) {
        const auto name = MethodName(method);
        if (!name.empty()) {
            message += ": " + std::string(name) + ".";
        } else {
            std::string hex;
            for (auto rest = method; rest || hex.empty(); rest >>= 4) hex.push_back("0123456789abcdef"[rest & 15]);
            std::reverse(hex.begin(), hex.end());
            message += ": method id 0x" + hex + ".";
        }
    }
    if (entry) message += " (entry " + std::to_string(entry) + ")";
    return {std::string(ErrorCode(error)), std::move(message)};
}
} // namespace arken::fmt::sevenzip
