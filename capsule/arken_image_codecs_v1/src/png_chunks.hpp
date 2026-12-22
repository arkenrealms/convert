#pragma once
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string_view>
#include <vector>
namespace arken::image::v1::png_chunks {
inline void u32(std::vector<std::byte> &b, std::uint32_t n) {
  for (int k = 24; k >= 0; k -= 8)
    b.push_back(std::byte((n >> k) & 255));
}
inline std::uint32_t number(std::span<const std::byte> b, std::size_t at) {
  std::uint32_t n = 0;
  for (unsigned k = 0; k < 4; ++k)
    n = (n << 8) | std::to_integer<unsigned>(b[at + k]);
  return n;
}
inline std::uint32_t checksum(std::span<const std::byte> data) {
  std::uint32_t crc=0xffffffff;
  for(auto value:data){
    crc^=std::to_integer<unsigned>(value);
    for(unsigned bit=0;bit<8;++bit)crc=(crc>>1)^(0xedb88320u&(0u-(crc&1u)));
  }
  return ~crc;
}
inline void chunk(std::vector<std::byte> &out, std::string_view type,
           std::span<const std::byte> data,std::size_t maximum=16u*1024*1024) {
  if (out.size() + data.size() + 12 > maximum)
    throw std::runtime_error("PNG output budget exceeded");
  u32(out, data.size());
  auto begin = out.size();
  for (char c : type)
    out.push_back(std::byte(c));
  out.insert(out.end(), data.begin(), data.end());
  u32(out,checksum(std::span(out).subspan(begin)));
}
}
