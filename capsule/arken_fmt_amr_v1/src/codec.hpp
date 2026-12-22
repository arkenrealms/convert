#pragma once
#include <cstdint>
#include <memory>
#include <span>

// Private seam to opencore-amr. The two codecs have clashing header vocabularies, so each
// lives in its own translation unit. Constructors throw std::bad_alloc.
namespace arken::fmt::amr::detail {
class NarrowbandDecoder {
public:
    NarrowbandDecoder();
    ~NarrowbandDecoder();
    NarrowbandDecoder(const NarrowbandDecoder&) = delete;
    NarrowbandDecoder& operator=(const NarrowbandDecoder&) = delete;
    // type: 0..7 speech, 8 SID, 15 NO_DATA. payload: exactly the octets of that type.
    void decode(std::uint32_t type, bool good, std::span<const std::uint8_t> payload, std::span<std::int16_t, 160> out);
private:
    struct State;
    std::unique_ptr<State> state_;
};
class NarrowbandEncoder {
public:
    NarrowbandEncoder();
    ~NarrowbandEncoder();
    NarrowbandEncoder(const NarrowbandEncoder&) = delete;
    NarrowbandEncoder& operator=(const NarrowbandEncoder&) = delete;
    // Writes the frame header and payload; returns their size, or 0 when the codec failed.
    std::size_t encode(std::uint32_t mode, std::span<const std::int16_t, 160> speech, std::span<std::uint8_t, 32> out);
private:
    struct State;
    std::unique_ptr<State> state_;
};
class WidebandDecoder {
public:
    WidebandDecoder();
    ~WidebandDecoder();
    WidebandDecoder(const WidebandDecoder&) = delete;
    WidebandDecoder& operator=(const WidebandDecoder&) = delete;
    // type: 0..8 speech, 9 SID, 14 SPEECH_LOST, 15 NO_DATA. payload: exactly the octets of that type.
    void decode(std::uint32_t type, bool good, std::span<const std::uint8_t> payload, std::span<std::int16_t, 320> out);
private:
    struct State;
    std::unique_ptr<State> state_;
};
}
