#include "arken_image_codecs_v1/animated_png.hpp"
#include "png_chunks.hpp"
namespace arken::image::v1 {
using namespace png_chunks;
PngEncodeResult EncodeAnimatedPng(std::span<const Image> frames,
                                  std::uint16_t fps) noexcept {
  try {
    if (frames.empty() || frames.size() > 240 || !fps || fps > 120)
      return {{}, "Invalid APNG frame count or rate"};
    const auto w = frames[0].width, h = frames[0].height;
    const auto extent = std::uint64_t(w) * h * 4;
    if (!w || !h || w > 2048 || h > 2048 ||
        extent * frames.size() > 128u * 1024u * 1024u)
      return {{}, "APNG decoded extent exceeds bound"};
    std::vector<std::byte> out;
    std::uint32_t sequence = 0;
    for (std::size_t frame = 0; frame < frames.size(); ++frame) {
      const auto &f = frames[frame];
      if (f.width != w || f.height != h || f.rgba8.size() != extent)
        return {{}, "APNG frame extent mismatch"};
      const auto png = EncodePng(w, h, f.rgba8);
      if (!png)
        return png;
      if (!frame) {
        out.insert(out.end(), png.bytes.begin(), png.bytes.begin() + 8);
        chunk(out, "IHDR", std::span(png.bytes).subspan(16, 13));
        std::vector<std::byte> actl;
        u32(actl, frames.size());
        u32(actl, 0);
        chunk(out, "acTL", actl);
      }
      std::vector<std::byte> control;
      u32(control, sequence++);
      u32(control, w);
      u32(control, h);
      u32(control, 0);
      u32(control, 0);
      control.insert(control.end(),
                     {std::byte{0}, std::byte{1}, std::byte(fps >> 8),
                      std::byte(fps & 255), std::byte{0}, std::byte{0}});
      chunk(out, "fcTL", control);
      for (std::size_t at = 8; at + 12 <= png.bytes.size();) {
        const auto count = number(png.bytes, at);
        if (count > png.bytes.size() - at - 12)
          return {{}, "Encoder produced invalid PNG"};
        if (number(png.bytes, at + 4) == 0x49444154) {
          const auto data = std::span(png.bytes).subspan(at + 8, count);
          if (!frame)
            chunk(out, "IDAT", data);
          else {
            std::vector<std::byte> fd;
            u32(fd, sequence++);
            fd.insert(fd.end(), data.begin(), data.end());
            chunk(out, "fdAT", fd);
          }
        }
        at += count + 12;
      }
    }
    chunk(out, "IEND", {});
    return {std::move(out), {}};
  } catch (...) {
    return {{}, "APNG encoding failed or exceeded bound"};
  }
}
} // namespace arken::image::v1
