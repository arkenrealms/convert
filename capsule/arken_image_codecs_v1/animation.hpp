#pragma once
#include "api.hpp"

namespace arken::image::v1 {
struct AnimationOptions {
  std::uint64_t maximumSourceBytes = 16u * 1024u * 1024u;
  std::uint64_t maximumDecodedBytes = 128u * 1024u * 1024u;
  std::uint32_t maximumDimension = 2048, maximumFrames = 240;
  std::uint32_t maximumDurationMs = 10000;
};
struct AnimationResult {
  DecodeIssue issue;
  Image poster;
  std::uint32_t frameCount{}, posterFrame{}, durationMs{};
  bool framesDiffer{};
  std::vector<std::uint32_t> frameDelaysMs;
  explicit operator bool() const noexcept {
    return issue.code == DecodeError::none;
  }
};
// Full bounded GIF decoding, including disposal composition. Rejects
// interactive and zero-delay frames instead of inventing timing. Retains only a
// midpoint poster; callers may publish the original admitted encoded bytes for
// playback.
[[nodiscard]] AnimationResult
DecodeGifAnimation(std::span<const std::byte>,
                   const AnimationOptions & = {}) noexcept;
} // namespace arken::image::v1
