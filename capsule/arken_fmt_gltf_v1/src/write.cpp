#include "json.hpp"
#include "arken_format_contract_v1/number_text.hpp"
#include <algorithm>
#include <bit>
#include <cmath>

namespace arken::fmt::gltf {
namespace {
using mesh::Mesh;
struct Part {
    const char* attribute; // null for indices
    const char* type;
    unsigned componentType;
    std::uint64_t count, bytes, offset;
};
struct Plan {
    std::vector<Part> parts;
    std::uint64_t bufferBytes = 0;
    bool shortIndices = false;
};
template <class Number> void Append(std::string& out, Number value) {
    char buffer[32];
    out.append(buffer, arken::number_text::ToChars(buffer, buffer + sizeof buffer, value).ptr);
}
Plan Lay(const Mesh& m) {
    Plan plan;
    const std::uint64_t vertices = m.vertexCount();
    const auto add = [&](const char* attribute, const char* type, unsigned componentType, std::uint64_t count, std::uint64_t bytes) {
        plan.parts.push_back({attribute, type, componentType, count, bytes, plan.bufferBytes});
        plan.bufferBytes += (bytes + 3) / 4 * 4;
    };
    add("POSITION", "VEC3", 5126, vertices, vertices * 12);
    if (!m.normals.empty()) add("NORMAL", "VEC3", 5126, vertices, vertices * 12);
    if (!m.uvs.empty()) add("TEXCOORD_0", "VEC2", 5126, vertices, vertices * 8);
    if (!m.colors.empty()) add("COLOR_0", "VEC4", 5121, vertices, vertices * 4);
    plan.shortIndices = vertices <= 65535; // 65535 itself is the reserved restart value
    if (!m.triangles.empty())
        add(nullptr, "SCALAR", plan.shortIndices ? 5123 : 5125, m.triangles.size(), std::uint64_t{m.triangles.size()} * (plan.shortIndices ? 2 : 4));
    return plan;
}
void AppendQuoted(std::string& out, std::string_view text) { // cleaned text: no control characters
    out += '"';
    for (const char c : text) {
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    out += '"';
}
// The document up to the place where the buffer's "uri" member would go, and the rest.
std::pair<std::string, std::string> Document(const Mesh& m, const Plan& plan, std::string_view name) {
    std::string out = R"({"asset":{"version":"2.0","generator":"arken convert"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],"meshes":[{)";
    if (!name.empty()) {
        out += "\"name\":";
        AppendQuoted(out, name);
        out += ',';
    }
    out += R"("primitives":[{"attributes":{)";
    std::size_t index = 0;
    for (const auto& part : plan.parts) {
        if (!part.attribute) break;
        if (index) out += ',';
        out += '"';
        out += part.attribute;
        out += "\":";
        Append(out, index++);
    }
    out += '}';
    if (index < plan.parts.size()) {
        out += ",\"indices\":";
        Append(out, index);
    }
    out += ",\"mode\":";
    out += m.triangles.empty() ? '0' : '4';
    out += "}]}],\"accessors\":[";
    index = 0;
    for (const auto& part : plan.parts) {
        if (index) out += ',';
        out += "{\"bufferView\":";
        Append(out, index);
        out += ",\"componentType\":";
        Append(out, part.componentType);
        if (part.componentType == 5121) out += ",\"normalized\":true";
        out += ",\"count\":";
        Append(out, part.count);
        out += ",\"type\":\"";
        out += part.type;
        out += '"';
        if (!index++) {
            float low[3], high[3];
            for (std::size_t k = 0; k < 3; ++k) low[k] = high[k] = m.positions[k];
            for (std::size_t i = 3; i < m.positions.size(); ++i) {
                low[i % 3] = std::min(low[i % 3], m.positions[i]);
                high[i % 3] = std::max(high[i % 3], m.positions[i]);
            }
            for (const auto& [key, values] : {std::pair{"min", low}, std::pair{"max", high}}) {
                out += ",\"";
                out += key;
                out += "\":[";
                for (std::size_t k = 0; k < 3; ++k) {
                    if (k) out += ',';
                    Append(out, values[k] + 0.0f);
                }
                out += ']';
            }
        }
        out += '}';
    }
    out += "],\"bufferViews\":[";
    index = 0;
    for (const auto& part : plan.parts) {
        if (index++) out += ',';
        out += "{\"buffer\":0,\"byteOffset\":";
        Append(out, part.offset);
        out += ",\"byteLength\":";
        Append(out, part.bytes);
        out += ",\"target\":";
        out += part.attribute ? "34962}" : "34963}";
    }
    out += "],\"buffers\":[{\"byteLength\":";
    Append(out, plan.bufferBytes);
    return {std::move(out), "}]}"};
}
class Sink {
public:
    explicit Sink(std::vector<std::byte>& out) : out_(out) {}
    void little(std::uint32_t v, int bytes) {
        for (int i = 0; i < bytes; ++i) out_.push_back(static_cast<std::byte>(v >> (8 * i) & 0xff));
    }
    void text(std::string_view s) {
        const auto* p = reinterpret_cast<const std::byte*>(s.data());
        out_.insert(out_.end(), p, p + s.size());
    }
    void floats(const std::vector<float>& values, bool flipSecond) {
        for (std::size_t i = 0; i < values.size(); ++i) little(std::bit_cast<std::uint32_t>(flipSecond && i % 2 ? 1.0f - values[i] : values[i]), 4);
    }
    void buffer(const Mesh& m, const Plan& plan) {
        floats(m.positions, false);
        floats(m.normals, false);
        floats(m.uvs, true);
        for (const auto c : m.colors) out_.push_back(std::byte{c});
        for (const auto index : m.triangles) little(index, plan.shortIndices ? 2 : 4);
        if (plan.shortIndices && m.triangles.size() % 2) little(0, 2);
    }

private:
    std::vector<std::byte>& out_;
};
void AppendBase64(std::vector<std::byte>& out, Bytes in) {
    constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (std::size_t i = 0; i < in.size(); i += 3) {
        const std::size_t left = std::min<std::size_t>(in.size() - i, 3);
        std::uint32_t v = 0;
        for (std::size_t k = 0; k < 3; ++k) v = v << 8 | (k < left ? std::to_integer<std::uint32_t>(in[i + k]) : 0u);
        for (std::size_t k = 0; k < 4; ++k) out.push_back(static_cast<std::byte>(k <= left ? alphabet[v >> (18 - 6 * k) & 63] : '='));
    }
}
// glTF requires unit normals. Those within the usual tolerance keep their exact value.
void UnitNormals(Mesh& m, mesh::Report& report) {
    std::vector<bool> missing(m.vertexCount());
    std::uint64_t rescaled = 0, computed = 0;
    for (std::size_t v = 0; v < missing.size(); ++v) {
        float* n = &m.normals[v * 3];
        const double x = n[0], y = n[1], z = n[2], length = std::sqrt(x * x + y * y + z * z);
        if (!(length > 0)) {
            missing[v] = true;
            ++computed;
        } else if (std::fabs(length - 1.0) > 1e-3) {
            for (std::size_t k = 0; k < 3; ++k) n[k] = static_cast<float>(n[k] / length);
            ++rescaled;
        }
    }
    const auto arbitrary = computed ? detail::ComputeNormals(m, missing, {0, 0, 1}) : 0;
    detail::AddCount(report, "vertex_normals_rescaled", rescaled);
    detail::AddCount(report, "vertex_normals_computed_for_output", computed - arbitrary);
    detail::AddCount(report, "vertex_normals_arbitrary", arbitrary);
}
WriteResult Write(const Mesh& source, const mesh::Limits& limits, bool container) {
    WriteResult result;
    const auto full = [&] {
        result = {};
        result.failure = mesh::Failure{"output_limit", "The converted mesh is larger than this conversion admits."};
        return std::move(result);
    };
    if (auto failure = mesh::Validate(source)) {
        result.failure = std::move(failure);
        return result;
    }
    const auto plan = Lay(source);
    if (plan.bufferBytes > limits.maximumOutputBytes || plan.bufferBytes > 0xfff00000u) return full();
    // Only normals may need work, so only then is the mesh copied.
    Mesh copy;
    const Mesh* m = &source;
    if (!source.normals.empty()) {
        copy = source;
        UnitNormals(copy, result.report);
        m = &copy;
    }
    bool renamed = false;
    const auto name = detail::CleanName(m->name, renamed);
    if (renamed) result.report.emplace_back("name_characters_replaced", "true");
    auto [head, tail] = Document(*m, plan, name);
    auto& out = result.bytes;
    if (container) {
        head += tail;
        head.append((4 - head.size() % 4) % 4, ' ');
        const std::uint64_t total = 12 + 8 + head.size() + 8 + plan.bufferBytes;
        if (total > limits.maximumOutputBytes) return full();
        out.reserve(static_cast<std::size_t>(total));
        Sink sink(out);
        sink.text("glTF");
        sink.little(2, 4);
        sink.little(static_cast<std::uint32_t>(total), 4);
        sink.little(static_cast<std::uint32_t>(head.size()), 4);
        sink.text("JSON");
        sink.text(head);
        sink.little(static_cast<std::uint32_t>(plan.bufferBytes), 4);
        sink.text(std::string_view("BIN\0", 4));
        sink.buffer(*m, plan);
    } else {
        head += ",\"uri\":\"data:application/octet-stream;base64,";
        tail = "\"" + tail + "\n";
        const std::uint64_t total = head.size() + (plan.bufferBytes + 2) / 3 * 4 + tail.size();
        if (total > limits.maximumOutputBytes) return full();
        out.reserve(static_cast<std::size_t>(total));
        std::vector<std::byte> buffer;
        buffer.reserve(static_cast<std::size_t>(plan.bufferBytes));
        Sink(buffer).buffer(*m, plan);
        Sink sink(out);
        sink.text(head);
        AppendBase64(out, buffer);
        sink.text(tail);
    }
    return result;
}
} // namespace

WriteResult WriteGlb(const Mesh& m, const mesh::Limits& limits) { return Write(m, limits, true); }
WriteResult WriteGltf(const Mesh& m, const mesh::Limits& limits) { return Write(m, limits, false); }
} // namespace arken::fmt::gltf
