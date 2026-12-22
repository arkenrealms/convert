#pragma once
#include "detail.hpp"
#include <cstdio>
#include <utility>

// Builds small message files for the registry samples and the tests.
namespace arken::fmt::msg::detail {
class Builder {
public:
    using Data = std::vector<std::byte>;
    static Data Raw(std::string_view text) {
        const auto view = AsBytes(text);
        return Data(view.begin(), view.end());
    }
    static Data Wide(std::u16string_view text) {
        Data out;
        for (const char16_t c : text) {
            out.push_back(static_cast<std::byte>(c & 0xff));
            out.push_back(static_cast<std::byte>(c >> 8));
        }
        return out;
    }

    Builder() {
        nodes_.emplace_back();
        nodes_[0].storage = true;
        nodes_[0].classId = {0x0b, 0x0d, 0x02, 0, 0, 0, 0, 0, 0xc0, 0, 0, 0, 0, 0, 0, 0x46};
        lists_.push_back({0, Data(32)});
    }
    std::uint32_t storage(std::string name, std::uint32_t parent = 0, std::size_t headerBytes = 8) {
        const auto id = add(std::move(name), parent);
        nodes_[id].storage = true;
        if (headerBytes) lists_.push_back({id, Data(headerBytes)});
        return id;
    }
    std::uint32_t stream(std::string name, Data data, std::uint32_t parent = 0) {
        const auto id = add(std::move(name), parent);
        nodes_[id].data = std::move(data);
        return id;
    }
    // tag: property id << 16 | type. The value goes to its stream and the property list gets its size.
    Builder& property(std::uint32_t tag, Data data, std::uint32_t parent = 0) {
        fixed(tag, data.size(), parent);
        stream(name(tag), std::move(data), parent);
        return *this;
    }
    Builder& unicode(std::uint32_t id, std::u16string_view text, std::uint32_t parent = 0) { return property(id << 16 | 0x1f, Wide(text), parent); }
    Builder& ansi(std::uint32_t id, std::string_view text, std::uint32_t parent = 0) { return property(id << 16 | 0x1e, Raw(text), parent); }
    Builder& fixed(std::uint32_t tag, std::uint64_t value, std::uint32_t parent = 0) {
        for (auto& [owner, data] : lists_) {
            if (owner != parent) continue;
            const std::uint64_t head = std::uint64_t(6) << 32 | tag;
            for (unsigned i = 0; i < 8; ++i) data.push_back(static_cast<std::byte>(head >> (8 * i) & 0xff));
            for (unsigned i = 0; i < 8; ++i) data.push_back(static_cast<std::byte>(value >> (8 * i) & 0xff));
        }
        return *this;
    }
    std::uint32_t recipient(unsigned index, std::uint64_t kind, std::u16string_view display, std::u16string_view smtp) {
        const auto id = storage("__recip_version1.0_#0000000" + std::to_string(index));
        fixed(0x0c150003, kind, id);
        unicode(0x3001, display, id);
        if (!smtp.empty()) unicode(0x39fe, smtp, id);
        return id;
    }
    std::uint32_t attachment(unsigned index, std::uint64_t method, std::u16string_view longName, std::uint32_t parent = 0) {
        char label[40];
        std::snprintf(label, sizeof label, "__attach_version1.0_#%08X", index);
        const auto id = storage(label, parent);
        fixed(0x37050003, method, id);
        if (!longName.empty()) unicode(0x3707, longName, id);
        return id;
    }
    std::uint32_t embedded(std::uint32_t attachmentStorage) { return storage("__substg1.0_3701000D", attachmentStorage, 24); }
    [[nodiscard]] std::vector<std::byte> build() const {
        auto nodes = nodes_;
        for (const auto& [owner, data] : lists_) {
            Node list;
            list.name = "__properties_version1.0";
            list.data = data;
            nodes[owner].children.push_back(static_cast<std::uint32_t>(nodes.size()));
            nodes.push_back(std::move(list));
        }
        Budget budget{1ull << 32, 1'000'000};
        return WriteCompound(nodes, nullptr, budget);
    }

private:
    static std::string name(std::uint32_t tag) {
        char label[40];
        std::snprintf(label, sizeof label, "__substg1.0_%08X", tag);
        return label;
    }
    std::uint32_t add(std::string label, std::uint32_t parent) {
        const auto id = static_cast<std::uint32_t>(nodes_.size());
        nodes_.emplace_back();
        nodes_[id].name = std::move(label);
        nodes_[parent].children.push_back(id);
        return id;
    }
    std::vector<Node> nodes_;
    std::vector<std::pair<std::uint32_t, Data>> lists_;
};
} // namespace arken::fmt::msg::detail
