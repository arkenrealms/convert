#include "arken/digest/v1/digest.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <limits>

#if defined(__ARM_FEATURE_SHA2) && defined(__AARCH64EL__)
#include <arm_neon.h>
#endif

namespace arken::digest::v1
{
namespace
{
constexpr std::array<std::uint32_t, 64u> round_constants{{
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u,
    0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u,
    0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
    0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
    0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au,
    0x5b9cca4fu, 0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
}};

#if !defined(__ARM_FEATURE_SHA2) || !defined(__AARCH64EL__)
[[nodiscard]] constexpr std::uint32_t load_be32(std::byte const* bytes) noexcept
{
    return (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[0])) << 24u)
        | (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[1])) << 16u)
        | (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[2])) << 8u)
        | static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[3]));
}
#endif
}

Sha256Hasher::Sha256Hasher() noexcept
    : state_{0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
             0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u}
{
}

void Sha256Hasher::compress(std::byte const* block) noexcept
{
#if defined(__ARM_FEATURE_SHA2) && defined(__AARCH64EL__)
    // Use SHA2 only where the compilation target guarantees it. Leave
    // buffering, checkpoint state and finalization common to all targets.
    const auto high = vld1q_u32(state_.data());
    const auto low = vld1q_u32(state_.data() + 4);
    auto abcd = high;
    auto efgh = low;
    uint32x4_t words[4];
    for(unsigned i = 0; i < 4; ++i) {
        const auto bytes = vld1q_u8(reinterpret_cast<const std::uint8_t*>(block + 16*i));
        words[i] = vreinterpretq_u32_u8(vrev32q_u8(bytes));
    }
    for(unsigned i = 0; i < 16; ++i) {
        auto& w = words[i & 3];
        const auto term = vaddq_u32(w, vld1q_u32(round_constants.data() + i*4));
        if(i < 12) {
            const auto next = vsha256su0q_u32(w, words[(i+1) & 3]);
            w = vsha256su1q_u32(next, words[(i+2) & 3], words[(i+3) & 3]);
        }
        const auto previous = abcd;
        abcd = vsha256hq_u32(abcd, efgh, term);
        efgh = vsha256h2q_u32(efgh, previous, term);
    }
    vst1q_u32(state_.data(), vaddq_u32(high, abcd));
    vst1q_u32(state_.data() + 4, vaddq_u32(low, efgh));
#else
    std::array<std::uint32_t, 16u> words{};
    for(std::size_t index = 0u; index < words.size(); ++index)
        words[index] = load_be32(block + index * 4u);

    auto a = state_[0u];
    auto b = state_[1u];
    auto c = state_[2u];
    auto d = state_[3u];
    auto e = state_[4u];
    auto f = state_[5u];
    auto g = state_[6u];
    auto h = state_[7u];
    for(std::size_t index = 0u; index < round_constants.size(); ++index)
    {
        auto const slot = index & 15u;
        if(index >= words.size())
        {
            auto const first_word = words[(index + 1u) & 15u];
            auto const second_word = words[(index + 14u) & 15u];
            auto const first = std::rotr(first_word, 7) ^ std::rotr(first_word, 18)
                ^ (first_word >> 3u);
            auto const second = std::rotr(second_word, 17) ^ std::rotr(second_word, 19)
                ^ (second_word >> 10u);
            words[slot] += first + words[(index + 9u) & 15u] + second;
        }
        auto const sum_one = std::rotr(e, 6) ^ std::rotr(e, 11) ^ std::rotr(e, 25);
        auto const choose = (e & f) ^ (~e & g);
        auto const temporary_one = h + sum_one + choose + round_constants[index] + words[slot];
        auto const sum_zero = std::rotr(a, 2) ^ std::rotr(a, 13) ^ std::rotr(a, 22);
        auto const majority = (a & b) ^ (a & c) ^ (b & c);
        auto const temporary_two = sum_zero + majority;
        h = g;
        g = f;
        f = e;
        e = d + temporary_one;
        d = c;
        c = b;
        b = a;
        a = temporary_one + temporary_two;
    }
    state_[0u] += a;
    state_[1u] += b;
    state_[2u] += c;
    state_[3u] += d;
    state_[4u] += e;
    state_[5u] += f;
    state_[6u] += g;
    state_[7u] += h;
#endif
}

bool Sha256Hasher::update(std::span<std::byte const> bytes) noexcept
{
    constexpr auto maximum_message_bytes = std::numeric_limits<std::uint64_t>::max() / 8u;
    if(!valid_ || bytes.size() > maximum_message_bytes - total_bytes_)
    {
        valid_ = false;
        return false;
    }
    total_bytes_ += static_cast<std::uint64_t>(bytes.size());
    std::size_t offset = 0u;
    if(buffered_bytes_ != 0u)
    {
        auto const count = std::min(buffer_.size() - buffered_bytes_, bytes.size());
        std::memcpy(buffer_.data() + buffered_bytes_, bytes.data(), count);
        buffered_bytes_ += count;
        offset += count;
        if(buffered_bytes_ == buffer_.size())
        {
            compress(buffer_.data());
            buffered_bytes_ = 0u;
        }
    }
    while(bytes.size() - offset >= buffer_.size())
    {
        compress(bytes.data() + offset);
        offset += buffer_.size();
    }
    if(offset < bytes.size())
    {
        buffered_bytes_ = bytes.size() - offset;
        std::memcpy(buffer_.data(), bytes.data() + offset, buffered_bytes_);
    }
    return true;
}

std::optional<Sha256Checkpoint> Sha256Hasher::checkpoint() const noexcept
{
    if(!valid_) return std::nullopt;
    Sha256Checkpoint output;
    output.state = state_;
    output.total_bytes = total_bytes_;
    output.buffered_bytes = static_cast<std::uint32_t>(buffered_bytes_);
    for(std::size_t i = 0; i < buffered_bytes_; ++i)
        output.buffer[i] = std::to_integer<std::uint8_t>(buffer_[i]);
    return output;
}

std::optional<Sha256Hasher> Sha256Hasher::restore(Sha256Checkpoint const& input) noexcept
{
    if(input.version != 1 || input.buffered_bytes >= input.buffer.size()
        || input.total_bytes > std::numeric_limits<std::uint64_t>::max() / 8u
        || input.total_bytes % input.buffer.size() != input.buffered_bytes)
        return std::nullopt;
    for(std::size_t i = input.buffered_bytes; i < input.buffer.size(); ++i)
        if(input.buffer[i] != 0) return std::nullopt;
    Sha256Hasher output;
    if(input.total_bytes < input.buffer.size() && input.state != output.state_) return std::nullopt;
    output.state_ = input.state;
    output.total_bytes_ = input.total_bytes;
    output.buffered_bytes_ = input.buffered_bytes;
    for(std::size_t i = 0; i < input.buffered_bytes; ++i)
        output.buffer_[i] = std::byte(input.buffer[i]);
    return output;
}

std::optional<Sha256Digest> Sha256Hasher::finalize() const noexcept
{
    if(!valid_)
        return std::nullopt;
    auto copy = *this;
    auto size = copy.buffered_bytes_;
    copy.buffer_[size++] = std::byte{0x80u};
    if(size > 56u)
    {
        std::fill(copy.buffer_.begin() + static_cast<std::ptrdiff_t>(size), copy.buffer_.end(), std::byte{0u});
        copy.compress(copy.buffer_.data());
        size = 0u;
    }
    std::fill(copy.buffer_.begin() + static_cast<std::ptrdiff_t>(size),
              copy.buffer_.begin() + 56, std::byte{0u});
    auto const bit_length = copy.total_bytes_ * 8u;
    for(std::size_t index = 0u; index < 8u; ++index)
        copy.buffer_[56u + index] = static_cast<std::byte>((bit_length >> ((7u - index) * 8u)) & 0xffu);
    copy.compress(copy.buffer_.data());

    Sha256Digest digest{};
    for(std::size_t index = 0u; index < copy.state_.size(); ++index)
    {
        auto const value = copy.state_[index];
        digest.bytes[index * 4u] = static_cast<std::uint8_t>((value >> 24u) & 0xffu);
        digest.bytes[index * 4u + 1u] = static_cast<std::uint8_t>((value >> 16u) & 0xffu);
        digest.bytes[index * 4u + 2u] = static_cast<std::uint8_t>((value >> 8u) & 0xffu);
        digest.bytes[index * 4u + 3u] = static_cast<std::uint8_t>(value & 0xffu);
    }
    return digest;
}

std::optional<Sha256Digest> sha256(std::span<std::byte const> bytes) noexcept
{
    Sha256Hasher hasher;
    if(!hasher.update(bytes))
        return std::nullopt;
    return hasher.finalize();
}

std::optional<Sha256ContentAddress> sha256_address(std::span<std::byte const> bytes) noexcept
{
    auto digest = sha256(bytes);
    if(!digest)
        return std::nullopt;
    return Sha256ContentAddress{*digest, static_cast<std::uint64_t>(bytes.size())};
}

bool constant_time_equal(Sha256Digest left, Sha256Digest right) noexcept
{
    volatile std::uint32_t difference = 0u;
    for(std::size_t index = 0u; index < left.bytes.size(); ++index)
        difference = difference |
            static_cast<std::uint32_t>(left.bytes[index] ^ right.bytes[index]);
    return difference == 0u;
}

std::optional<Sha256Digest> parse_sha256(std::string_view text) noexcept
{
    if(text.size()!=sha256_canonical_text_size || !text.starts_with("sha256:"))return std::nullopt;
    const auto digit=[](char c)->int{return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:-1;};
    Sha256Digest value;
    for(std::size_t i=0;i<value.bytes.size();++i){
        const auto high=digit(text[7+i*2]),low=digit(text[8+i*2]);
        if(high<0||low<0)return std::nullopt;
        value.bytes[i]=static_cast<std::uint8_t>((high<<4)|low);
    }
    return value;
}

bool format_sha256(Sha256Digest const& digest, std::span<char> output) noexcept
{
    if(output.size() < sha256_canonical_text_size)
        return false;
    static constexpr char prefix[] = "sha256:";
    static constexpr char hex[] = "0123456789abcdef";
    std::copy_n(prefix, sizeof(prefix) - 1u, output.begin());
    std::size_t offset = sizeof(prefix) - 1u;
    for(auto const byte : digest.bytes)
    {
        output[offset++] = hex[byte >> 4u];
        output[offset++] = hex[byte & 0x0fu];
    }
    return true;
}
}
