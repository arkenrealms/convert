#pragma once
#include "arken_fmt_jxl_v1/jxl.hpp"
#include <jxl/memory_manager.h>

namespace arken::fmt::jxl::detail {
using Bytes = std::span<const std::byte>;

// libjxl takes its image planes and section buffers from here, so a hostile header is refused
// by the budget before memory is touched.
class Budget {
public:
    Budget(std::uint64_t live, std::uint64_t total) noexcept : maximumLive_(live), maximumTotal_(total) {}
    Budget(const Budget&) = delete;
    Budget& operator=(const Budget&) = delete;
    void setTotal(std::uint64_t total) noexcept { maximumTotal_ = total; }
    [[nodiscard]] JxlMemoryManager manager() noexcept { return {this, &Budget::Allocate, &Budget::Free}; }
    [[nodiscard]] Error exceeded() const noexcept { return exceeded_; }

private:
    static void* Allocate(void* opaque, std::size_t size) noexcept;
    static void Free(void* opaque, void* address) noexcept;
    std::uint64_t maximumLive_, maximumTotal_, live_ = 0, total_ = 0;
    Error exceeded_ = Error::none;
};

struct Container {
    Error error = Error::none;
    bool boxed = false;                  // false: a bare codestream
    Bytes codestream;                    // of the source, or of `joined`
    std::vector<std::byte> joined;       // jxlp parts, concatenated
    std::uint32_t metadataBoxes = 0;
    bool jpegReconstruction = false;
};
[[nodiscard]] Container ReadContainer(Bytes source); // may throw bad_alloc
} // namespace arken::fmt::jxl::detail
