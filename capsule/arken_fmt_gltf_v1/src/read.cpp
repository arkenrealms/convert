#include "json.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <map>

namespace arken::fmt::gltf {
namespace {
using detail::Fail;
using detail::Json;
using Ref = Json::Ref;
using Type = Json::Type;
using mesh::Mesh;
using mesh::Report;
constexpr std::uint32_t none = 0xffffffffu;

std::uint32_t U32(Bytes b, std::size_t at) noexcept {
    std::uint32_t v = 0;
    for (std::size_t i = 0; i < 4; ++i) v |= std::to_integer<std::uint32_t>(b[at + i]) << (8 * i);
    return v;
}

// --- Transforms: column-major, column vectors, last row 0 0 0 1 left out ---
struct Matrix {
    double m[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}; // three axes, then the translation
};
Matrix operator*(const Matrix& a, const Matrix& b) noexcept {
    Matrix r;
    for (int c = 0; c < 4; ++c)
        for (int k = 0; k < 3; ++k)
            r.m[c * 3 + k] = a.m[k] * b.m[c * 3] + a.m[3 + k] * b.m[c * 3 + 1] + a.m[6 + k] * b.m[c * 3 + 2] + (c == 3 ? a.m[9 + k] : 0.0);
    return r;
}
Matrix Compose(const double (&t)[3], const double (&r)[4], const double (&s)[3], std::uint64_t& badRotations) noexcept {
    double x = r[0], y = r[1], z = r[2], w = r[3];
    const double length = std::sqrt(x * x + y * y + z * z + w * w);
    if (!(length > 0) || !std::isfinite(length)) {
        ++badRotations;
        x = y = z = 0;
        w = 1;
    } else {
        x /= length;
        y /= length;
        z /= length;
        w /= length;
    }
    Matrix out;
    const double axes[9] = {1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w),
                            2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w),
                            2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y)};
    for (int i = 0; i < 9; ++i) out.m[i] = axes[i] * s[i / 3];
    for (int i = 0; i < 3; ++i) out.m[9 + i] = t[i];
    return out;
}

// --- Accessors ---
struct View {
    Bytes bytes;
    std::uint64_t stride = 0; // 0: tightly packed
};
struct Accessor {
    const std::byte* data = nullptr; // null: every element is zero unless it is sparse
    std::size_t stride = 0;
    std::uint32_t count = 0;
    std::uint32_t componentType = 0;
    std::uint8_t components = 0, componentSize = 0;
    bool normalized = false, stored = false; // stored: has a bufferView or sparse values
    const std::byte* sparseIndices = nullptr;
    const std::byte* sparseValues = nullptr;
    std::uint32_t sparseCount = 0;
    std::uint8_t sparseIndexSize = 0;

    static std::uint32_t unsignedAt(const std::byte* p, std::size_t size) noexcept {
        std::uint32_t v = 0;
        for (std::size_t i = 0; i < size; ++i) v |= std::to_integer<std::uint32_t>(p[i]) << (8 * i);
        return v;
    }
    // Start of element i, or null for zeros.
    [[nodiscard]] const std::byte* element(std::uint32_t i) const noexcept {
        std::uint32_t low = 0, high = sparseCount;
        while (low < high) {
            const auto middle = low + (high - low) / 2;
            const auto index = unsignedAt(sparseIndices + std::size_t{middle} * sparseIndexSize, sparseIndexSize);
            if (index == i) return sparseValues + std::size_t{middle} * components * componentSize;
            if (index < i) low = middle + 1;
            else high = middle;
        }
        return data ? data + std::size_t{i} * stride : nullptr;
    }
    [[nodiscard]] std::uint32_t index(std::uint32_t i) const noexcept {
        const auto* p = element(i);
        return p ? unsignedAt(p, componentSize) : 0;
    }
    [[nodiscard]] static float convert(const std::byte* p, std::uint32_t componentType, std::size_t size, bool normalized) noexcept {
        const auto bits = unsignedAt(p, size);
        if (componentType == 5126) return std::bit_cast<float>(bits);
        double value = bits, scale = 4294967295.0;
        if (componentType == 5120) {
            value = static_cast<std::int8_t>(static_cast<std::uint8_t>(bits));
            scale = 127;
        } else if (componentType == 5122) {
            value = static_cast<std::int16_t>(static_cast<std::uint16_t>(bits));
            scale = 32767;
        } else if (componentType == 5121) {
            scale = 255;
        } else if (componentType == 5123) {
            scale = 65535;
        }
        return static_cast<float>(normalized ? std::max(value / scale, -1.0) : value);
    }
    void read(std::uint32_t i, float* out) const noexcept {
        const auto* p = element(i);
        for (std::size_t c = 0; c < components; ++c) out[c] = p ? convert(p + c * componentSize, componentType, componentSize, normalized) : 0.0f;
    }
};
std::uint8_t ComponentSize(std::uint64_t type) noexcept {
    switch (type) {
        case 5120: case 5121: return 1;
        case 5122: case 5123: return 2;
        case 5125: case 5126: return 4;
        default: return 0;
    }
}

std::vector<std::byte> DecodeBase64(std::string_view text) {
    while (text.ends_with('=')) text.remove_suffix(1);
    const auto broken = [] { Fail("invalid_data_uri", "An embedded buffer is not valid base64."); };
    if (text.size() % 4 == 1) broken();
    std::array<std::int8_t, 256> table;
    table.fill(-1);
    constexpr std::string_view alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (std::size_t i = 0; i < alphabet.size(); ++i) table[static_cast<unsigned char>(alphabet[i])] = static_cast<std::int8_t>(i);
    std::vector<std::byte> out;
    out.reserve(text.size() / 4 * 3 + 3);
    std::uint32_t bits = 0;
    int held = 0;
    for (const char c : text) {
        const int value = table[static_cast<unsigned char>(c)];
        if (value < 0) broken();
        bits = (bits << 6 | static_cast<std::uint32_t>(value)) & 0xffffffu;
        held += 6;
        if (held < 8) continue;
        held -= 8;
        out.push_back(static_cast<std::byte>(bits >> held & 0xff));
    }
    return out;
}

// Extensions a file may require although this reader does nothing with them: they concern shading,
// lights, animation and metadata, or are handled here.
bool HarmlessWhenRequired(std::string_view name) noexcept {
    for (const std::string_view prefix : {"KHR_materials_", "KHR_texture_", "KHR_lights_", "EXT_lights_", "KHR_xmp", "EXT_texture_", "KHR_animation_", "VRMC_"})
        if (name.starts_with(prefix)) return true;
    for (const std::string_view exact : {"KHR_mesh_quantization", "KHR_node_visibility", "KHR_node_selectability", "KHR_node_hoverability",
                                         "EXT_mesh_gpu_instancing", "MSFT_texture_dds", "FB_ngon_encoding", "CESIUM_primitive_outline", "VRM"})
        if (name == exact) return true;
    return false;
}
constexpr std::string_view draco = "KHR_draco_mesh_compression";
constexpr std::array<std::string_view, 2> meshopt = {"EXT_meshopt_compression", "KHR_meshopt_compression"};
[[noreturn]] void Compressed(std::string_view extension) {
    Fail("unsupported_extension", "The geometry is compressed with " + std::string(extension) + ", which is not supported. Export the model without compression.");
}

struct Attributes {
    std::uint32_t position = none, normal = none, uv = none, color = none;
    friend auto operator<=>(const Attributes&, const Attributes&) = default;
};
struct Primitive {
    std::uint32_t mode = 4, indices = none;
    bool draco = false;
};
struct Group { // primitives of one mesh that share their vertices
    Attributes attributes;
    std::vector<Primitive> primitives;
};
struct MeshRecord {
    std::vector<Group> groups; // in order of first appearance
    std::uint64_t primitives = 0, withoutPositions = 0, attributesIgnored = 0, morphTargets = 0;
};

class Reader {
public:
    Reader(std::string_view text, bool container, Bytes binary, const Limits& limits)
        : json_(text, container, limits.maximumJsonValues, limits.maximumJsonDepth), limits_(limits), binary_(binary), container_(container) {}

    ReadResult run() {
        checkHeader();
        buffers_ = json_.elements(0, "buffers", Type::object);
        views_ = json_.elements(0, "bufferViews", Type::object);
        accessors_ = json_.elements(0, "accessors", Type::object);
        meshes_ = json_.elements(0, "meshes", Type::object);
        nodes_ = json_.elements(0, "nodes", Type::object);
        decoded_.resize(buffers_.size());
        bufferRecords_.resize(buffers_.size());
        viewRecords_.resize(views_.size());
        accessorRecords_.resize(accessors_.size());
        meshRecords_.resize(meshes_.size());
        rejectExternal();
        chooseScene();
        traverse();
        if (mesh_.triangles.empty() && counts_.points) {
            points_ = true;
            traverse();
        }
        return finish();
    }

private:
    struct Counts {
        std::uint64_t points = 0, lines = 0, primitives = 0, withoutPositions = 0, incomplete = 0, unused = 0, attributes = 0, morphTargets = 0,
            replaced = 0, clamped = 0, badRotations = 0, hidden = 0, visits = 0, corners = 0, nodes = 0, instances = 0, skinned = 0, rawColors = 0;
    };

    void checkHeader() {
        const auto asset = json_.member(0, "asset", Type::object);
        const auto version = asset ? json_.member(asset, "version", Type::string) : 0;
        if (!version) Fail("invalid_document", "The JSON document has no glTF asset version.");
        if (!json_.raw(version).starts_with("2.")) Fail("unsupported_variant", "Only glTF 2.0 is supported.");
        if (const auto minimum = json_.member(asset, "minVersion", Type::string); minimum && json_.raw(minimum) != "2.0")
            Fail("unsupported_variant", "The file requires a glTF version later than 2.0.");
        copyright_ = json_.find(asset, "copyright") != 0;
        for (const auto v : json_.elements(0, "extensionsRequired", Type::string)) {
            const auto name = json_.raw(v);
            if (name == draco || name == meshopt[0] || name == meshopt[1]) Compressed(name);
            if (!HarmlessWhenRequired(name)) Fail("unsupported_extension", "The file requires a glTF extension that is not supported.");
        }
        for (const auto v : json_.elements(0, "extensionsUsed", Type::string)) {
            const auto name = json_.raw(v);
            extensionsIgnored_ += name != "KHR_mesh_quantization" && name != "EXT_mesh_gpu_instancing";
        }
    }
    static bool isData(std::string_view uri) noexcept {
        constexpr std::string_view scheme = "data:";
        for (std::size_t i = 0; i < scheme.size(); ++i)
            if (i >= uri.size() || (uri[i] | (i < 4 ? 0x20 : 0)) != scheme[i]) return false;
        return true;
    }
    void rejectExternal() {
        for (const auto buffer : buffers_)
            if (const auto uri = json_.member(buffer, "uri", Type::string); uri && !isData(json_.raw(uri)))
                Fail("external_resource", "The model keeps its geometry in a separate file. Export it as GLB or with embedded buffers.");
        for (const auto image : json_.elements(0, "images", Type::object))
            if (const auto uri = json_.member(image, "uri", Type::string); uri && !isData(json_.raw(uri)))
                Fail("external_resource", "The model refers to an image in a separate file. Export it as GLB or with embedded images.");
    }

    // --- Buffers, views and accessors: resolved once, on first use, every range checked ---
    std::optional<Bytes> buffer(std::uint64_t index) {
        if (index >= buffers_.size()) Fail("index_range", "A buffer view refers to a buffer that does not exist.");
        const auto i = static_cast<std::size_t>(index);
        if (bufferRecords_[i]) return bufferRecords_[i];
        const auto length = json_.integer(buffers_[i], "byteLength", 0);
        const auto uri = json_.member(buffers_[i], "uri", Type::string);
        Bytes bytes = binary_;
        if (uri) {
            const auto text = json_.string(uri);
            const auto comma = text.find(',');
            if (comma == std::string::npos) Fail("invalid_data_uri", "An embedded buffer is not a valid data URI.");
            if (!std::string_view(text).substr(0, comma).ends_with(";base64"))
                Fail("unsupported_variant", "An embedded buffer uses a data URI without base64.");
            decoded_[i] = DecodeBase64(std::string_view(text).substr(comma + 1));
            bytes = decoded_[i];
        } else if (!container_ || i != 0 || !binary_.data()) {
            return std::nullopt;
        }
        if (bytes.size() < length) Fail("truncated", "A buffer is shorter than the glTF document declares.");
        bufferRecords_[i] = bytes.first(static_cast<std::size_t>(length));
        return bufferRecords_[i];
    }
    View view(std::uint64_t index) {
        if (index >= views_.size()) Fail("index_range", "An accessor refers to a buffer view that does not exist.");
        auto& known = viewRecords_[static_cast<std::size_t>(index)];
        if (known) return *known;
        const auto record = views_[static_cast<std::size_t>(index)];
        const auto source = buffer(json_.integer(record, "buffer", ~0ull));
        if (!source) {
            if (const auto extensions = json_.member(record, "extensions", Type::object))
                for (const auto name : meshopt)
                    if (json_.find(extensions, name)) Compressed(name);
            Fail("missing_buffer", "The geometry refers to a buffer that has no data in this file.");
        }
        const auto offset = json_.integer(record, "byteOffset", 0), length = json_.integer(record, "byteLength", 0);
        if (offset > source->size() || length > source->size() - offset) Fail("invalid_accessor", "A buffer view reaches outside its buffer.");
        View out{source->subspan(static_cast<std::size_t>(offset), static_cast<std::size_t>(length)), json_.integer(record, "byteStride", 0)};
        if (out.stride > 252) Fail("invalid_accessor", "A buffer view has an invalid stride.");
        known = out;
        return out;
    }
    // `count` elements of `size` bytes from `offset`, `stride` apart; the first byte.
    static const std::byte* range(const View& view, std::uint64_t offset, std::uint64_t count, std::uint64_t size, std::uint64_t stride) {
        // count < 2^32 and stride <= 252, so nothing here overflows.
        if (stride < size) Fail("invalid_accessor", "A buffer view has a stride smaller than its elements.");
        if (offset > view.bytes.size() || (count - 1) * stride + size > view.bytes.size() - offset)
            Fail("invalid_accessor", "An accessor reaches outside its buffer view.");
        return view.bytes.data() + offset;
    }
    const Accessor& accessor(std::uint64_t index, std::initializer_list<std::uint8_t> components, bool compressed) {
        if (index >= accessors_.size()) Fail("index_range", "A primitive refers to an accessor that does not exist.");
        auto& slot = accessorRecords_[static_cast<std::size_t>(index)];
        if (!slot) slot = load(accessors_[static_cast<std::size_t>(index)]);
        if (std::find(components.begin(), components.end(), slot->components) == components.end())
            Fail("invalid_accessor", "An accessor has the wrong element type for its use.");
        if (compressed && !slot->stored) Compressed(draco);
        return *slot;
    }
    Accessor load(Ref record) {
        Accessor out;
        const auto type = json_.integer(record, "componentType", 0);
        out.componentSize = ComponentSize(type);
        if (!out.componentSize) Fail("unsupported_variant", "An accessor has a component type that glTF 2.0 does not define.");
        out.componentType = static_cast<std::uint32_t>(type);
        const auto shape = json_.member(record, "type", Type::string);
        const auto name = shape ? json_.raw(shape) : std::string_view();
        out.components = name == "SCALAR" ? 1 : name == "VEC2" ? 2 : name == "VEC3" ? 3 : name == "VEC4" ? 4 : 0;
        if (!out.components) Fail("invalid_accessor", "An accessor has the wrong element type for its use.");
        const auto count = json_.integer(record, "count", 0);
        if (!count) Fail("invalid_accessor", "An accessor has no elements.");
        if (count >= none) Fail("limit_exceeded", "An accessor has more elements than this conversion admits.");
        out.count = static_cast<std::uint32_t>(count);
        const auto normalized = json_.member(record, "normalized", Type::boolean);
        out.normalized = json_.isTrue(normalized);
        const std::size_t size = std::size_t{out.components} * out.componentSize;
        if (const auto v = json_.find(record, "bufferView")) {
            const auto source = view(json_.integer(v));
            out.stride = source.stride ? static_cast<std::size_t>(source.stride) : size;
            out.data = range(source, json_.integer(record, "byteOffset", 0), count, size, out.stride);
            out.stored = true;
        }
        if (const auto sparse = json_.member(record, "sparse", Type::object)) loadSparse(out, sparse, size);
        return out;
    }
    void loadSparse(Accessor& out, Ref sparse, std::size_t size) {
        const auto count = json_.integer(sparse, "count", 0);
        const auto indices = json_.member(sparse, "indices", Type::object), values = json_.member(sparse, "values", Type::object);
        if (!count || count > out.count || !indices || !values) Fail("invalid_accessor", "A sparse accessor is inconsistent.");
        // Several accessors may share one long index list, so the total is bounded as well.
        sparseTotal_ += count;
        if (sparseTotal_ > limits_.mesh.maximumVertices * 4) Fail("limit_exceeded", "The sparse accessors hold more values than this conversion admits.");
        const auto type = json_.integer(indices, "componentType", 0);
        if (type != 5121 && type != 5123 && type != 5125) Fail("invalid_accessor", "A sparse accessor has indices of the wrong type.");
        out.sparseIndexSize = ComponentSize(type);
        out.sparseCount = static_cast<std::uint32_t>(count);
        out.sparseIndices = range(view(json_.integer(indices, "bufferView", ~0ull)), json_.integer(indices, "byteOffset", 0), count, out.sparseIndexSize, out.sparseIndexSize);
        out.sparseValues = range(view(json_.integer(values, "bufferView", ~0ull)), json_.integer(values, "byteOffset", 0), count, size, size);
        std::uint64_t next = 0;
        for (std::size_t i = 0; i < count; ++i) {
            const auto index = Accessor::unsignedAt(out.sparseIndices + i * out.sparseIndexSize, out.sparseIndexSize);
            if (index < next || index >= out.count) Fail("invalid_accessor", "A sparse accessor has indices out of order or out of range.");
            next = std::uint64_t{index} + 1;
        }
        out.stored = true;
    }

    // --- Meshes ---
    static std::uint32_t slot(std::uint64_t index) { return static_cast<std::uint32_t>(std::min<std::uint64_t>(index, none - 1)); }
    const MeshRecord& meshRecord(std::size_t index) {
        auto& known = meshRecords_[index];
        if (known) return *known;
        MeshRecord out;
        std::map<Attributes, std::size_t> groups;
        for (const auto record : json_.elements(meshes_[index], "primitives", Type::object)) {
            ++out.primitives;
            Primitive primitive;
            const auto mode = json_.integer(record, "mode", 4);
            if (mode > 6) Fail("invalid_document", "A primitive has a drawing mode that glTF does not define.");
            primitive.mode = static_cast<std::uint32_t>(mode);
            if (const auto indices = json_.find(record, "indices")) primitive.indices = slot(json_.integer(indices));
            if (const auto extensions = json_.member(record, "extensions", Type::object)) primitive.draco = json_.find(extensions, draco) != 0;
            if (const auto targets = json_.member(record, "targets", Type::array)) out.morphTargets += json_.count(targets);
            Attributes attributes;
            if (const auto members = json_.member(record, "attributes", Type::object))
                for (Ref v = json_.first(members); v; v = json_.next(v)) {
                    const auto name = json_.key(v);
                    auto* target = name == "POSITION" ? &attributes.position : name == "NORMAL" ? &attributes.normal
                        : name == "TEXCOORD_0" ? &attributes.uv : name == "COLOR_0" ? &attributes.color : nullptr;
                    if (target) *target = slot(json_.integer(v));
                    else ++out.attributesIgnored;
                }
            if (attributes.position == none) {
                ++out.withoutPositions;
                continue;
            }
            const auto [at, added] = groups.try_emplace(attributes, out.groups.size());
            if (added) out.groups.push_back({attributes, {}});
            out.groups[at->second].primitives.push_back(primitive);
        }
        known = std::move(out);
        return *known;
    }
    void emit(std::size_t meshIndex, const Matrix& world) {
        if (meshIndex >= meshes_.size()) Fail("index_range", "A node refers to a mesh that does not exist.");
        const auto& record = meshRecord(meshIndex);
        counts_.visits += record.primitives + 1;
        if (counts_.visits > limits_.maximumPrimitiveVisits) Fail("limit_exceeded", "The scene draws more primitives than this conversion admits.");
        ++counts_.instances;
        counts_.withoutPositions += record.withoutPositions;
        counts_.attributes += record.attributesIgnored;
        counts_.morphTargets += record.morphTargets;
        if (firstMesh_ == none) firstMesh_ = static_cast<std::uint32_t>(meshIndex);
        else if (firstMesh_ != meshIndex) severalMeshes_ = true;
        for (const auto& group : record.groups) emit(group, world);
    }
    void corner(std::uint32_t index, std::uint32_t vertices) {
        if (index >= vertices) Fail("index_range", "A primitive refers to a vertex that does not exist.");
        corners_.push_back(index);
    }
    // Appends without reserve(): exact growth would make many tiny primitives quadratic.
    void collect(const Primitive& primitive, const Accessor& positions) {
        if (primitive.mode < 4) (primitive.mode == 0 ? counts_.points : counts_.lines) += 1;
        if (points_ ? primitive.mode != 0 : primitive.mode < 4) return;
        const Accessor* indices = nullptr;
        if (primitive.indices != none) {
            indices = &accessor(primitive.indices, {1}, primitive.draco);
            if (indices->componentType != 5121 && indices->componentType != 5123 && indices->componentType != 5125)
                Fail("invalid_accessor", "A primitive has indices that are not unsigned integers.");
        }
        const std::uint64_t count = indices ? indices->count : positions.count;
        const bool list = primitive.mode == 4;
        const std::uint64_t triangles = points_ ? 0 : list ? count / 3 : count < 3 ? 0 : count - 2;
        const std::uint64_t corners = points_ ? count : triangles * 3;
        counts_.corners += corners;
        if (triangles > limits_.mesh.maximumTriangles || counts_.corners > limits_.mesh.maximumTriangles * 3)
            Fail("limit_exceeded", "The scene has more triangles than this conversion admits.");
        ++counts_.primitives;
        if (!points_) counts_.incomplete += list ? (count % 3 != 0) : count < 3;
        const auto at = [&](std::uint64_t i) {
            const auto n = static_cast<std::uint32_t>(i);
            return indices ? indices->index(n) : n;
        };
        if (points_ || list) {
            for (std::uint64_t i = 0; i < corners; ++i) corner(at(i), positions.count);
            return;
        }
        for (std::uint64_t i = 0; i < triangles; ++i) {
            const bool strip = primitive.mode == 5;
            corner(at(strip ? i : i + 1), positions.count);
            corner(at(strip ? i + 1 + i % 2 : i + 2), positions.count);
            corner(at(strip ? i + 2 - i % 2 : 0), positions.count);
        }
    }
    void emit(const Group& group, const Matrix& world) {
        corners_.clear();
        const auto& a = group.attributes;
        const bool compressed = std::any_of(group.primitives.begin(), group.primitives.end(), [](const Primitive& p) { return p.draco; });
        const auto& positions = accessor(a.position, {3}, compressed);
        for (const auto& primitive : group.primitives) collect(primitive, positions);
        if (corners_.empty()) return;
        const auto attribute = [&](std::uint32_t index, std::initializer_list<std::uint8_t> components) -> const Accessor* {
            if (index == none) return nullptr;
            const auto& found = accessor(index, components, compressed);
            if (found.count != positions.count) Fail("invalid_accessor", "The attributes of a primitive have different lengths.");
            return &found;
        };
        const auto* normals = attribute(a.normal, {3});
        const auto* uvs = attribute(a.uv, {2});
        const auto* colors = attribute(a.color, {3, 4});

        // Vertices in use, in accessor order. A table when the accessor is not much longer than the
        // corner list, otherwise a sort: many primitives may each use a little of one long accessor.
        used_.clear();
        const auto base = static_cast<std::uint32_t>(mesh_.vertexCount());
        const auto admit = [&] {
            if (used_.size() > limits_.mesh.maximumVertices - base) Fail("limit_exceeded", "The scene has more vertices than this conversion admits.");
        };
        if (positions.count / 4 <= corners_.size()) {
            remap_.assign(positions.count, none);
            for (const auto c : corners_) remap_[c] = 0;
            for (std::uint32_t i = 0; i < positions.count; ++i)
                if (remap_[i] == 0) {
                    remap_[i] = static_cast<std::uint32_t>(used_.size());
                    used_.push_back(i);
                }
            admit();
            for (auto& c : corners_) c = remap_[c];
        } else {
            used_ = corners_;
            std::sort(used_.begin(), used_.end());
            used_.erase(std::unique(used_.begin(), used_.end()), used_.end());
            admit();
            for (auto& c : corners_) c = static_cast<std::uint32_t>(std::lower_bound(used_.begin(), used_.end(), c) - used_.begin());
        }
        counts_.unused += positions.count - used_.size();

        const auto& m = world.m;
        const double cofactor[9] = {m[4] * m[8] - m[5] * m[7], m[5] * m[6] - m[3] * m[8], m[3] * m[7] - m[4] * m[6],
                                    m[7] * m[2] - m[8] * m[1], m[8] * m[0] - m[6] * m[2], m[6] * m[1] - m[7] * m[0],
                                    m[1] * m[5] - m[2] * m[4], m[2] * m[3] - m[0] * m[5], m[0] * m[4] - m[1] * m[3]};
        const double determinant = m[0] * cofactor[0] + m[1] * cofactor[1] + m[2] * cofactor[2];
        const bool mirrored = determinant < 0;
        const Matrix identity;
        const bool unturned = std::equal(m, m + 9, identity.m), unmoved = unturned && std::equal(m + 9, m + 12, identity.m + 9);

        const std::size_t before = base;
        if (normals) mesh_.normals.resize(before * 3);
        if (uvs) mesh_.uvs.resize(before * 2);
        if (colors) mesh_.colors.resize(before * 4, 255);
        if (!normals) withoutNormals_.push_back({base, static_cast<std::uint32_t>(base + used_.size())});
        withoutUvs_ += uvs ? 0 : used_.size();
        withoutColors_ += colors ? 0 : used_.size();
        if (colors && colors->componentType != 5126 && !colors->normalized) ++counts_.rawColors;
        for (const auto v : used_) {
            float p[4];
            positions.read(v, p);
            for (std::size_t k = 0; k < 3; ++k) {
                const double moved = unmoved ? p[k] : m[k] * p[0] + m[3 + k] * p[1] + m[6 + k] * p[2] + m[9 + k];
                if (!(std::fabs(moved) <= static_cast<double>(std::numeric_limits<float>::max())))
                    Fail("non_finite_coordinate", "A vertex coordinate is not a finite number.");
                mesh_.positions.push_back(static_cast<float>(moved));
            }
            if (normals) {
                normals->read(v, p);
                pushNormal(p, unturned, mirrored, cofactor);
            }
            if (uvs) {
                uvs->read(v, p);
                // The model's origin is the lower left corner, glTF's the upper left.
                for (std::size_t k = 0; k < 2; ++k) mesh_.uvs.push_back(k ? finite(1.0f - finite(p[k])) : finite(p[k]));
            }
            if (colors) pushColor(*colors, v);
        }
        for (std::size_t i = 0; !points_ && i < corners_.size(); i += 3) {
            mesh_.triangles.push_back(base + corners_[i]);
            mesh_.triangles.push_back(base + corners_[i + (mirrored ? 2 : 1)]);
            mesh_.triangles.push_back(base + corners_[i + (mirrored ? 1 : 2)]);
        }
    }
    float finite(float value) noexcept {
        if (std::isfinite(value)) return value;
        ++counts_.replaced;
        return 0.0f;
    }
    void pushNormal(float (&n)[4], bool unturned, bool mirrored, const double (&cofactor)[9]) {
        for (std::size_t k = 0; k < 3; ++k) n[k] = finite(n[k]);
        if (unturned) {
            mesh_.normals.insert(mesh_.normals.end(), n, n + 3);
            return;
        }
        // Inverse transpose up to scale; the cofactor matrix also exists for flattened nodes.
        double r[3], largest = 0;
        for (std::size_t k = 0; k < 3; ++k) {
            r[k] = cofactor[k] * n[0] + cofactor[3 + k] * n[1] + cofactor[6 + k] * n[2];
            largest = std::max(largest, std::fabs(r[k]));
        }
        const bool usable = largest > 0 && std::isfinite(largest);
        for (auto& x : r) x = usable ? x / largest : 0.0;
        const double length = usable ? std::sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]) : 1.0;
        for (const double x : r) mesh_.normals.push_back(static_cast<float>((mirrored ? -x : x) / length) + 0.0f);
    }
    void pushColor(const Accessor& colors, std::uint32_t v) {
        const auto* p = colors.element(v);
        for (std::size_t c = 0; c < 4; ++c) {
            float value = c == 3 ? 1.0f : 0.0f;
            // Integer colours are 0..1 fractions even when the file forgot to say "normalized".
            if (c < colors.components && p) value = Accessor::convert(p + c * colors.componentSize, colors.componentType, colors.componentSize, true);
            else if (c < colors.components) value = 0.0f;
            if (!(value >= 0.0f && value <= 1.0f)) {
                ++counts_.clamped;
                value = value > 1.0f || std::isnan(value) ? 1.0f : 0.0f;
            }
            mesh_.colors.push_back(static_cast<std::uint8_t>(std::lround(value * 255.0f)));
        }
    }

    // --- Scene graph ---
    void chooseScene() {
        const auto scenes = json_.elements(0, "scenes", Type::object);
        const auto chosen = json_.integer(0, "scene", 0);
        if (scenes.empty() ? json_.find(0, "scene") != 0 : chosen >= scenes.size())
            Fail("index_range", "The default scene does not exist.");
        if (!scenes.empty()) {
            scenesIgnored_ = scenes.size() - 1;
            scene_ = scenes[static_cast<std::size_t>(chosen)];
            if (const auto list = json_.member(scene_, "nodes", Type::array))
                for (Ref v = json_.first(list); v; v = json_.next(v)) roots_.push_back(json_.integer(v));
            return;
        }
        std::vector<bool> child(nodes_.size());
        for (const auto node : nodes_)
            if (const auto list = json_.member(node, "children", Type::array))
                for (Ref v = json_.first(list); v; v = json_.next(v))
                    if (const auto i = json_.integer(v); i < child.size()) child[static_cast<std::size_t>(i)] = true;
        for (std::size_t i = 0; i < child.size(); ++i)
            if (!child[i]) roots_.push_back(i);
        if (roots_.empty() && !nodes_.empty()) Fail("invalid_hierarchy", "The node hierarchy has a cycle.");
    }
    template <std::size_t N> bool numbers(Ref node, std::string_view name, double (&out)[N]) {
        const auto array = json_.member(node, name, Type::array);
        if (!array) return false;
        if (json_.count(array) != N) Fail("invalid_document", "A node transform has the wrong number of values.");
        std::size_t i = 0;
        for (Ref v = json_.first(array); v; v = json_.next(v)) out[i++] = json_.number(v);
        return true;
    }
    Matrix local(Ref node) {
        double full[16];
        if (numbers(node, "matrix", full)) {
            constexpr double last[4] = {0, 0, 0, 1};
            Matrix out;
            for (std::size_t c = 0; c < 4; ++c) {
                if (std::fabs(full[c * 4 + 3] - last[c]) > 1e-5) Fail("unsupported_variant", "A node has a projective matrix.");
                for (std::size_t k = 0; k < 3; ++k) out.m[c * 3 + k] = full[c * 4 + k];
            }
            return out;
        }
        double t[3] = {0, 0, 0}, r[4] = {0, 0, 0, 1}, s[3] = {1, 1, 1};
        numbers(node, "translation", t);
        numbers(node, "rotation", r);
        numbers(node, "scale", s);
        return Compose(t, r, s, counts_.badRotations);
    }
    // EXT_mesh_gpu_instancing: one more transform per instance.
    bool emitInstances(Ref node, std::size_t meshIndex, const Matrix& world) {
        const auto extensions = json_.member(node, "extensions", Type::object);
        const auto extension = extensions ? json_.member(extensions, "EXT_mesh_gpu_instancing", Type::object) : 0;
        const auto attributes = extension ? json_.member(extension, "attributes", Type::object) : 0;
        if (!attributes) return false;
        for (Ref v = json_.first(attributes); v; v = json_.next(v)) {
            const auto name = json_.key(v);
            counts_.attributes += name != "TRANSLATION" && name != "ROTATION" && name != "SCALE";
        }
        const auto optional = [&](std::string_view name, std::uint8_t components) -> const Accessor* {
            const auto v = json_.find(attributes, name);
            return v ? &accessor(json_.integer(v), {components}, false) : nullptr;
        };
        const Accessor* sources[3] = {optional("TRANSLATION", 3), optional("ROTATION", 4), optional("SCALE", 3)};
        std::uint32_t count = 0;
        for (const auto* source : sources) {
            if (!source) continue;
            if (count && source->count != count) Fail("invalid_accessor", "The instance attributes of a node have different lengths.");
            count = source->count;
        }
        if (!count) return false;
        for (std::uint32_t i = 0; i < count; ++i) {
            float values[3][4] = {{0, 0, 0, 0}, {0, 0, 0, 1}, {1, 1, 1, 0}};
            for (std::size_t k = 0; k < 3; ++k)
                if (sources[k]) sources[k]->read(i, values[k]);
            const auto& [t, r, s] = values;
            emit(meshIndex, world * Compose({t[0], t[1], t[2]}, {r[0], r[1], r[2], r[3]}, {s[0], s[1], s[2]}, counts_.badRotations));
        }
        return true;
    }
    void traverse() {
        const auto clear = [&] {
            counts_ = {};
            mesh_ = {};
            withoutNormals_.clear();
            withoutUvs_ = withoutColors_ = 0;
        };
        clear();
        if (nodes_.empty()) { // a mesh library without a scene graph
            for (std::size_t i = 0; i < meshes_.size(); ++i) emit(i, {});
            return;
        }
        struct Frame {
            Matrix world;
            Ref nextChild; // element of the "children" array
        };
        std::vector<bool> seen(nodes_.size());
        std::vector<Frame> stack;
        const auto enter = [&](std::uint64_t index) {
            if (index >= nodes_.size()) Fail("index_range", "The scene refers to a node that does not exist.");
            const auto i = static_cast<std::size_t>(index);
            if (seen[i]) Fail("invalid_hierarchy", "The node hierarchy has a cycle or a node with two parents.");
            if (stack.size() >= limits_.maximumNodeDepth) Fail("limit_exceeded", "The node hierarchy is deeper than this conversion admits.");
            seen[i] = true;
            ++counts_.nodes;
            const auto node = nodes_[i];
            Frame frame;
            frame.world = stack.empty() ? local(node) : stack.back().world * local(node);
            if (const auto extensions = json_.member(node, "extensions", Type::object))
                if (const auto visibility = json_.member(extensions, "KHR_node_visibility", Type::object))
                    if (const auto visible = json_.member(visibility, "visible", Type::boolean)) counts_.hidden += !json_.isTrue(visible);
            const auto children = json_.member(node, "children", Type::array);
            frame.nextChild = children ? json_.first(children) : 0;
            if (const auto v = json_.find(node, "mesh")) {
                const auto meshIndex = static_cast<std::size_t>(std::min<std::uint64_t>(json_.integer(v), none));
                counts_.skinned += json_.find(node, "skin") != 0;
                if (!emitInstances(node, meshIndex, frame.world)) emit(meshIndex, frame.world);
            }
            stack.push_back(frame);
        };
        for (const auto root : roots_) {
            enter(root);
            while (!stack.empty()) {
                const auto child = stack.back().nextChild;
                if (!child) {
                    stack.pop_back();
                    continue;
                }
                stack.back().nextChild = json_.next(child);
                enter(json_.integer(child));
            }
        }
    }

    std::uint64_t arraySize(std::string_view name) const {
        const auto v = json_.member(0, name, Type::array);
        return v ? json_.count(v) : 0;
    }
    ReadResult finish() {
        const std::size_t vertices = mesh_.vertexCount();
        if (!vertices) Fail("empty_mesh", counts_.lines ? "The scene has only lines, which a triangle mesh cannot hold." : "The scene has no triangles or points.");
        std::uint64_t computed = 0;
        if (!mesh_.normals.empty()) {
            mesh_.normals.resize(vertices * 3);
            if (!withoutNormals_.empty()) {
                std::vector<bool> wanted(vertices);
                for (const auto& [begin, end] : withoutNormals_) {
                    computed += end - begin;
                    for (auto v = begin; v < end; ++v) wanted[v] = true;
                }
                detail::ComputeNormals(mesh_, wanted, {0, 0, 0});
            }
        }
        if (!mesh_.uvs.empty()) mesh_.uvs.resize(vertices * 2);
        if (!mesh_.colors.empty()) mesh_.colors.resize(vertices * 4, 255);
        bool changed = false;
        const auto nameOf = [&](Ref owner) {
            const auto v = json_.find(owner, "name");
            return v && json_.type(v) == Type::string ? detail::CleanName(json_.string(v), changed) : std::string();
        };
        mesh_.name = severalMeshes_ ? scene_ ? nameOf(scene_) : std::string() : nameOf(meshes_[firstMesh_]);

        ReadResult result;
        auto& report = result.report;
        report = {{"vertices", std::to_string(vertices)}, {"triangles", std::to_string(mesh_.triangleCount())},
                  {"mesh_instances", std::to_string(counts_.instances)}, {"primitives", std::to_string(counts_.primitives)}};
        const auto& c = counts_;
        detail::AddCount(report, points_ ? "point_primitives" : "point_primitives_skipped", c.points);
        detail::AddCount(report, "line_primitives_skipped", c.lines);
        detail::AddCount(report, "primitives_without_positions_skipped", c.withoutPositions);
        detail::AddCount(report, "primitives_with_incomplete_triangle", c.incomplete);
        detail::AddCount(report, "unused_vertices_dropped", c.unused);
        if (!mesh_.uvs.empty()) detail::AddCount(report, "vertices_without_texture_coordinate", withoutUvs_);
        if (!mesh_.colors.empty()) detail::AddCount(report, "vertices_without_color", withoutColors_);
        detail::AddCount(report, "vertex_normals_computed", computed);
        detail::AddCount(report, "attribute_values_replaced", c.replaced);
        detail::AddCount(report, "color_values_clamped", c.clamped);
        detail::AddCount(report, "integer_colors_without_normalized_flag", c.rawColors);
        detail::AddCount(report, "zero_rotations_ignored", c.badRotations);
        detail::AddCount(report, "attributes_ignored", c.attributes);
        detail::AddCount(report, "morph_targets_ignored", c.morphTargets);
        detail::AddCount(report, "skinned_meshes_in_bind_shape", c.skinned);
        detail::AddCount(report, "hidden_nodes_included", c.hidden);
        detail::AddCount(report, "scenes_ignored", scenesIgnored_);
        detail::AddCount(report, "nodes_outside_scene", nodes_.size() - c.nodes);
        for (const auto* name : {"skins", "animations", "cameras", "materials", "textures", "images"})
            detail::AddCount(report, std::string(name) + "_ignored", arraySize(name));
        detail::AddCount(report, "extensions_ignored", extensionsIgnored_);
        if (copyright_) report.emplace_back("copyright_notice_dropped", "true");
        result.mesh = std::move(mesh_);
        if (auto failure = mesh::Validate(result.mesh)) Fail(std::move(failure->code), std::move(failure->message));
        return result;
    }

    Json json_;
    const Limits& limits_;
    Bytes binary_;
    bool container_;
    std::vector<Ref> buffers_, views_, accessors_, meshes_, nodes_;
    std::vector<std::vector<std::byte>> decoded_; // data URIs
    std::vector<std::optional<Bytes>> bufferRecords_;
    std::vector<std::optional<View>> viewRecords_;
    std::vector<std::optional<Accessor>> accessorRecords_;
    std::vector<std::optional<MeshRecord>> meshRecords_;
    std::vector<std::uint64_t> roots_;
    Ref scene_ = 0;
    bool points_ = false, severalMeshes_ = false, copyright_ = false;
    std::uint32_t firstMesh_ = none;
    std::uint64_t sparseTotal_ = 0, scenesIgnored_ = 0, extensionsIgnored_ = 0, withoutUvs_ = 0, withoutColors_ = 0;
    Counts counts_;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> withoutNormals_; // vertex ranges
    std::vector<std::uint32_t> corners_, used_, remap_;
    Mesh mesh_;
};

template <class Work> ReadResult Guard(Bytes source, const Limits& limits, Work work) {
    try {
        if (source.size() > limits.mesh.maximumSourceBytes) Fail("source_limit", "The source file is larger than this conversion admits.");
        return work();
    } catch (mesh::Failure& failure) {
        ReadResult result;
        result.failure = std::move(failure);
        return result;
    }
}
std::string_view TextOf(Bytes b) noexcept { return {reinterpret_cast<const char*>(b.data()), b.size()}; }
} // namespace

ReadResult ReadGlb(Bytes source, const Limits& limits) {
    return Guard(source, limits, [&] {
        if (!TextOf(source).starts_with("glTF")) {
            if (std::string_view("glTF").starts_with(TextOf(source))) Fail("truncated", "The GLB file ends early.");
            Fail("wrong_magic", "The file is not a GLB container.");
        }
        if (source.size() < 12) Fail("truncated", "The GLB file ends early.");
        if (U32(source, 4) != 2) Fail("unsupported_variant", "Only version 2 of the GLB container is supported.");
        const std::uint64_t length = U32(source, 8);
        if (length > source.size()) Fail("truncated", "The GLB file is shorter than its header declares.");
        if (length < 20) Fail("invalid_container", "The GLB file has no JSON chunk.");
        const auto body = source.first(static_cast<std::size_t>(length));
        std::optional<Bytes> json, binary;
        std::uint64_t skipped = 0;
        for (std::size_t at = 12; at < body.size();) {
            if (body.size() - at < 8) Fail("invalid_container", "The GLB file has an incomplete chunk header.");
            const std::uint64_t size = U32(body, at);
            const auto type = U32(body, at + 4);
            at += 8;
            if (size > body.size() - at) Fail("invalid_container", "A GLB chunk reaches outside the file.");
            const auto chunk = body.subspan(at, static_cast<std::size_t>(size));
            at += chunk.size();
            if (!json) {
                if (type != 0x4e4f534au) Fail("invalid_container", "The first GLB chunk is not JSON.");
                json = chunk;
            } else if (type == 0x004e4942u && !binary) {
                binary = chunk;
            } else {
                ++skipped;
            }
        }
        auto result = Reader(TextOf(*json), true, binary.value_or(Bytes()), limits).run();
        detail::AddCount(result.report, "unknown_chunks_skipped", skipped);
        detail::AddCount(result.report, "trailing_bytes_ignored", source.size() - length);
        return result;
    });
}
ReadResult ReadGltf(Bytes source, const Limits& limits) {
    return Guard(source, limits, [&] {
        if (TextOf(source).starts_with("glTF")) Fail("wrong_magic", "The file is a GLB container, not glTF JSON.");
        return Reader(TextOf(source), false, {}, limits).run();
    });
}
} // namespace arken::fmt::gltf
