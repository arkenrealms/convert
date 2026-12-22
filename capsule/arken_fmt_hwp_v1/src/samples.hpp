#pragma once
#include "arken_fmt_hwp_v1/hwp.hpp"
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

// Minimal writers behind the registry samples; the tests build their inputs with them too.
// Not a conversion feature: there is no HWP or HWPX encoder.
namespace arken::fmt::hwp::samples {
using Buffer = std::vector<std::byte>;
void Put(Buffer&, std::uint64_t value, unsigned bytes); // little-endian
void PutUtf16(Buffer&, std::u16string_view);
void PutRecord(Buffer&, std::uint32_t tag, std::uint32_t level, const Buffer& data);
Buffer Deflate(const Buffer&, bool trailer); // fixed Huffman codes; optional CRC-32 and size as Hangul writes them

struct Hwp {
    std::uint32_t version = 0x05000304, flags = 1;
    Buffer documentInfo;           // record streams, deflated on output when flags bit 0 is set
    std::vector<Buffer> sections;
    std::u16string preview;
    bool prepared = false;         // the streams are already in their stored form
};
Buffer BuildHwp(const Hwp&);
// Two character shapes (plain, bold), four paragraph shapes (body, outline 2, numbered, bullet)
// and the styles "Normal" and "Outline 1".
Buffer DocumentInfo(std::uint32_t sections);
void PutParagraph(Buffer&, std::uint32_t level, std::u16string_view text, std::uint32_t shape = 0, std::uint32_t style = 0,
                  std::initializer_list<std::pair<std::uint32_t, std::uint32_t>> characterShapes = {{0, 0}});
std::u16string Control(char16_t code, std::string_view id); // eight units
Buffer ControlId(std::string_view id);

struct Member {
    std::string name, content;
    bool deflate = true;
};
Buffer BuildZip(const std::vector<Member>&);
std::vector<Member> HwpxMembers(std::string_view sectionBody);

Buffer HwpSample();
Buffer HwpxSample();
} // namespace arken::fmt::hwp::samples
