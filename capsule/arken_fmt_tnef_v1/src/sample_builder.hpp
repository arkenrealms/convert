#pragma once
#include "arken_fmt_tnef_v1/tnef.hpp"

// Writes small TNEF streams for the registered samples and for the tests.
namespace arken::fmt::tnef::build {
using Buffer = std::vector<std::byte>;
inline void Put(Buffer& out, std::uint64_t value, int size) {
    for (int i = 0; i < size; ++i) out.push_back(std::byte((value >> (8 * i)) & 0xff));
}
inline void Put(Buffer& out, std::string_view text) {
    for (const char c : text) out.push_back(std::byte(static_cast<unsigned char>(c)));
}
inline Buffer Raw(std::string_view text) {
    Buffer out;
    Put(out, text);
    return out;
}
inline Buffer Text(std::string_view text) { // with the terminator of a string attribute or property
    auto out = Raw(text);
    out.push_back(std::byte{0});
    return out;
}
inline Buffer Wide(std::u16string_view text) {
    Buffer out;
    for (const char16_t c : text) Put(out, c, 2);
    Put(out, 0, 2);
    return out;
}
class Properties {
public:
    Properties& fixed(std::uint16_t type, std::uint16_t id, std::uint64_t value, int size) {
        head(type, id);
        Put(body_, value, size);
        if (size == 2) Put(body_, 0, 2);
        return *this;
    }
    Properties& variable(std::uint16_t type, std::uint16_t id, const Buffer& value) { return values(type, id, {value}); }
    Properties& values(std::uint16_t type, std::uint16_t id, const std::vector<Buffer>& values) {
        head(type, id);
        counted(values);
        return *this;
    }
    Properties& named(std::uint16_t type, std::uint16_t id, std::u16string_view name, const Buffer& value) {
        head(type, id);
        Put(body_, 0x0102030405060708ull, 8);
        Put(body_, 0x1112131415161718ull, 8);
        Put(body_, 1, 4);
        sized(Wide(name));
        counted({value});
        return *this;
    }
    Properties& numbered(std::uint16_t type, std::uint16_t id, std::uint32_t number, std::uint32_t value) {
        head(type, id);
        Put(body_, 0, 8);
        Put(body_, 0, 8);
        Put(body_, 0, 4);
        Put(body_, number, 4);
        Put(body_, value, 4);
        return *this;
    }
    Properties& multiple(std::uint16_t type, std::uint16_t id, const std::vector<std::uint64_t>& values, int size) {
        head(static_cast<std::uint16_t>(type | 0x1000), id);
        Put(body_, values.size(), 4);
        for (const auto value : values) {
            Put(body_, value, size);
            if (size == 2) Put(body_, 0, 2);
        }
        return *this;
    }
    [[nodiscard]] Buffer bytes(std::uint32_t undeclared = 0) const {
        Buffer out;
        Put(out, count_ + undeclared, 4);
        out.insert(out.end(), body_.begin(), body_.end());
        return out;
    }

private:
    void head(std::uint16_t type, std::uint16_t id) {
        Put(body_, type, 2);
        Put(body_, id, 2);
        ++count_;
    }
    void sized(const Buffer& value) {
        Put(body_, value.size(), 4);
        body_.insert(body_.end(), value.begin(), value.end());
        while (body_.size() % 4) body_.push_back(std::byte{0});
    }
    void counted(const std::vector<Buffer>& values) {
        Put(body_, values.size(), 4);
        for (const auto& value : values) sized(value);
    }
    Buffer body_;
    std::uint32_t count_ = 0;
};
class Stream {
public:
    explicit Stream(std::uint32_t codePage = 1252, bool head = true) {
        Put(bytes_, 0x223e9f78, 4);
        Put(bytes_, 0x0001, 2);
        if (!head) return;
        Buffer version, page;
        Put(version, 0x00010000, 4);
        Put(page, codePage, 8);
        attribute(1, 0x00089006, version);
        attribute(1, 0x00069007, page);
    }
    Stream& attribute(std::uint8_t level, std::uint32_t id, const Buffer& data) {
        Put(bytes_, level, 1);
        Put(bytes_, id, 4);
        Put(bytes_, data.size(), 4);
        std::uint32_t sum = 0;
        for (const auto byte : data) sum += std::to_integer<std::uint32_t>(byte);
        bytes_.insert(bytes_.end(), data.begin(), data.end());
        Put(bytes_, sum & 0xffff, 2);
        return *this;
    }
    Stream& subject(std::string_view text) { return attribute(1, 0x00018004, Text(text)); }
    Stream& properties(const Properties& list) { return attribute(1, 0x00069003, list.bytes()); }
    Stream& attachment() { return attribute(2, 0x00069002, Buffer(14)); }
    Stream& title(std::string_view text) { return attribute(2, 0x00018010, Text(text)); }
    Stream& data(std::string_view text) { return attribute(2, 0x0006800f, Raw(text)); }
    Stream& attachmentProperties(const Properties& list) { return attribute(2, 0x00069005, list.bytes()); }
    [[nodiscard]] const Buffer& bytes() const { return bytes_; }

private:
    Buffer bytes_;
};
} // namespace arken::fmt::tnef::build
