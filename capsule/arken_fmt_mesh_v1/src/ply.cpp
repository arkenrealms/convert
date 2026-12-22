#include "common.hpp"
#include <array>

// PLY 1.0: ASCII, binary little endian and binary big endian. The header declares elements and
// their scalar and list properties, so anything unknown can be skipped by its declared size.
namespace arken::fmt::mesh {
namespace {
using namespace detail;
enum class Type : std::uint8_t { i8, u8, i16, u16, i32, u32, f32, f64 };
enum class Encoding : std::uint8_t { ascii, little, big };
constexpr std::size_t maximumHeaderBytes = 1024 * 1024, maximumElements = 256, maximumProperties = 4096;

std::optional<Type> ParseType(std::string_view name) {
    constexpr std::array<std::pair<std::string_view, Type>, 16> names{{
        {"char", Type::i8}, {"int8", Type::i8}, {"uchar", Type::u8}, {"uint8", Type::u8},
        {"short", Type::i16}, {"int16", Type::i16}, {"ushort", Type::u16}, {"uint16", Type::u16},
        {"int", Type::i32}, {"int32", Type::i32}, {"uint", Type::u32}, {"uint32", Type::u32},
        {"float", Type::f32}, {"float32", Type::f32}, {"double", Type::f64}, {"float64", Type::f64}}};
    for (const auto& [text, type] : names)
        if (text == name) return type;
    return std::nullopt;
}
std::size_t Width(Type type) {
    switch (type) {
        case Type::i8: case Type::u8: return 1;
        case Type::i16: case Type::u16: return 2;
        case Type::i32: case Type::u32: case Type::f32: return 4;
        case Type::f64: return 8;
    }
    return 8;
}
bool IsFloating(Type type) { return type == Type::f32 || type == Type::f64; }

struct Property {
    std::string_view name;
    Type type = Type::f32, countType = Type::u8;
    bool list = false;
    int slot = -1; // vertex: 0-2 position, 3-5 normal, 6-7 uv, 8-11 colour; face: 0 indices, 1 wedge uv
};
struct Element {
    std::string_view name;
    std::uint64_t count = 0;
    std::vector<Property> properties;
};
struct Header {
    Encoding encoding = Encoding::ascii;
    std::vector<Element> elements;
    std::uint64_t unknown = 0;
    std::size_t bytes = 0; // offset of the element data
};
std::optional<Failure> Invalid(const char* message) { return Failure{"invalid_header", message}; }

std::optional<Failure> ParseHeader(std::string_view text, Header& header) {
    const auto cut = [&](std::size_t at) {
        return text.size() <= maximumHeaderBytes || at < maximumHeaderBytes
                   ? Failure{"truncated", "The PLY header is not terminated."}
                   : Failure{"invalid_header", "The PLY header is longer than 1 MiB."};
    };
    const auto bounded = text.substr(0, maximumHeaderBytes);
    if (!text.starts_with("ply") || text.size() < 4 || (!IsNewline(text[3]) && !IsBlank(text[3])))
        return Failure{"wrong_magic", "The file does not start with the PLY signature."};
    // The first line decides the line ending, so that binary data starting with LF is not eaten.
    std::size_t at = bounded.find_first_of("\r\n");
    if (at == std::string_view::npos) return cut(bounded.size());
    if (bounded.substr(3, at - 3).find_first_not_of(" \t") != std::string_view::npos)
        return Failure{"wrong_magic", "The file does not start with the PLY signature."};
    const std::string_view ending = bounded[at] == '\n' ? "\n" : bounded.substr(at).starts_with("\r\n") ? "\r\n" : "\r";
    at += ending.size();
    bool format = false;
    std::size_t properties = 0;
    for (;;) {
        const auto end = bounded.find(ending, at);
        if (end == std::string_view::npos) return cut(bounded.size());
        Scanner line(bounded.substr(at, end - at), false, false);
        at = end + ending.size();
        std::string_view word[6];
        std::size_t words = 0;
        while (words < 6 && line.token(word[words])) ++words;
        if (words == 0 || word[0] == "comment" || word[0] == "obj_info") continue;
        if (word[0] == "end_header") break;
        if (word[0] == "format") {
            if (words != 3 || format) return Invalid("The PLY format line is malformed.");
            if (word[1] == "ascii") header.encoding = Encoding::ascii;
            else if (word[1] == "binary_little_endian") header.encoding = Encoding::little;
            else if (word[1] == "binary_big_endian") header.encoding = Encoding::big;
            else return Failure{"unsupported_variant", "The PLY encoding is not ascii, binary_little_endian or binary_big_endian."};
            if (word[2] != "1.0") return Failure{"unsupported_variant", "Only PLY version 1.0 is supported."};
            format = true;
        } else if (word[0] == "element") {
            Element element;
            std::int64_t count = 0;
            if (words != 3 || !ParseInteger(word[2], count) || count < 0) return Invalid("A PLY element line is malformed.");
            for (const auto& other : header.elements)
                if (other.name == word[1]) return Invalid("A PLY element is declared twice.");
            if (header.elements.size() >= maximumElements) return Invalid("The PLY header declares too many elements.");
            element.name = word[1];
            element.count = static_cast<std::uint64_t>(count);
            header.elements.push_back(std::move(element));
        } else if (word[0] == "property") {
            Property property;
            property.list = words == 5 && word[1] == "list";
            if ((words != 3 && !property.list) || header.elements.empty()) return Invalid("A PLY property line is malformed.");
            if (++properties > maximumProperties) return Invalid("The PLY header declares too many properties.");
            const auto type = ParseType(word[property.list ? 3 : 1]), countType = ParseType(property.list ? word[2] : "uchar");
            if (!type || !countType) return Failure{"unsupported_variant", "The PLY header uses an unknown property type."};
            if (IsFloating(*countType)) return Invalid("A PLY list length has a floating-point type.");
            property.type = *type;
            property.countType = *countType;
            property.name = word[property.list ? 4 : 2];
            header.elements.back().properties.push_back(property);
        } else if (!header.elements.empty()) {
            return Invalid("The PLY header has an unknown statement.");
        } else {
            ++header.unknown; // free text before the first element cannot change the data layout (old Blender exporters)
        }
    }
    if (!format) return Invalid("The PLY header has no format line.");
    header.bytes = at;
    return std::nullopt;
}

// Values of the element data in any of the three encodings.
class Body {
public:
    Body(Bytes data, Encoding encoding) : data_(data), scan_(TextOf(data), false, false), encoding_(encoding) {
        scan_.seek(0); // no byte order mark inside a PLY file
    }
    [[nodiscard]] std::uint64_t remaining() const noexcept { return ascii() ? scan_.remaining() : data_.size() - at_; }
    [[nodiscard]] bool ascii() const noexcept { return encoding_ == Encoding::ascii; }
    [[nodiscard]] bool malformed() const noexcept { return malformed_; }
    // Smallest number of bytes that `count` values can take. One separator may be missing at the end.
    [[nodiscard]] bool holds(std::uint64_t count, std::uint64_t width) const noexcept {
        return ascii() ? count <= (remaining() + 1) / 2 : count <= remaining() / width;
    }
    bool floating(Type type, float& out) {
        if (ascii() && IsFloating(type)) {
            std::string_view word;
            if (!scan_.tokenAcrossLines(word)) return false;
            if (!ParseFloat(word, out)) return bad();
            return true;
        }
        if (!ascii() && type == Type::f64) {
            std::uint64_t bits = 0;
            if (!raw(8, bits)) return false;
            out = Narrow(std::bit_cast<double>(bits));
            return true;
        }
        if (type == Type::f32) {
            std::uint64_t bits = 0;
            if (!raw(4, bits)) return false;
            out = std::bit_cast<float>(static_cast<std::uint32_t>(bits));
            return true;
        }
        std::int64_t value = 0;
        if (!integer(type, value)) return false;
        out = static_cast<float>(value);
        return true;
    }
    bool integer(Type type, std::int64_t& out) {
        if (ascii()) {
            std::string_view word;
            if (!scan_.tokenAcrossLines(word)) return false;
            if (ParseInteger(word, out)) return true;
            float value = 0; // some writers print integers as "3.0"
            if (!ParseFloat(word, value) || !(std::fabs(value) < 16777216.0f) || std::trunc(value) != value) return bad();
            out = static_cast<std::int64_t>(value);
            return true;
        }
        std::uint64_t bits = 0;
        const auto width = Width(type);
        if (!raw(width, bits)) return false;
        const bool isSigned = type == Type::i8 || type == Type::i16 || type == Type::i32;
        const std::uint64_t sign = std::uint64_t{1} << (width * 8 - 1);
        out = isSigned ? static_cast<std::int64_t>(bits ^ sign) - static_cast<std::int64_t>(sign) : static_cast<std::int64_t>(bits);
        return true;
    }
    // The caller checked holds(count, width).
    bool skip(std::uint64_t count, std::size_t width) {
        if (!ascii()) {
            if (count > remaining() / width) return false;
            at_ += static_cast<std::size_t>(count) * width;
            return true;
        }
        std::string_view word;
        for (std::uint64_t i = 0; i < count; ++i)
            if (!scan_.tokenAcrossLines(word)) return false;
        return true;
    }
    std::uint64_t trailing() {
        if (!ascii()) return remaining();
        std::uint64_t bytes = 0;
        std::string_view word;
        while (scan_.tokenAcrossLines(word)) bytes += word.size();
        return bytes;
    }

private:
    bool bad() noexcept { malformed_ = true; return false; }
    bool raw(std::size_t width, std::uint64_t& bits) noexcept {
        if (remaining() < width) return false;
        bits = 0;
        for (std::size_t i = 0; i < width; ++i) {
            const auto shift = 8 * (encoding_ == Encoding::little ? i : width - 1 - i);
            bits |= std::to_integer<std::uint64_t>(data_[at_ + i]) << shift;
        }
        at_ += width;
        return true;
    }
    Bytes data_;
    std::size_t at_ = 0;
    Scanner scan_;
    Encoding encoding_;
    bool malformed_ = false;
};

// Gives the scalar properties `names` the slots from `slot` on, when all of them exist.
bool Assign(Element& element, std::initializer_list<std::string_view> names, int slot) {
    std::vector<Property*> found;
    for (const auto name : names)
        for (auto& property : element.properties)
            if (!property.list && property.slot < 0 && property.name == name) { found.push_back(&property); break; }
    if (found.size() != names.size()) return false;
    for (auto* property : found) property->slot = slot++;
    return true;
}
struct Skipped { std::uint64_t vertex = 0, face = 0, elements = 0, rows = 0; };

class Reader {
public:
    Reader(Bytes data, Header& header, const Limits& limits) : header_(header), limits_(limits), body_(data, header.encoding) {}
    ReadResult run();

private:
    ReadResult dataFailure() const {
        if (body_.malformed()) return ReadFailure("invalid_syntax", "The PLY data has a value that is not a number of its declared type.");
        return ReadFailure("truncated", "The PLY file ends before all of its declared elements.");
    }
    static ReadResult tooMany() {
        return ReadFailure("limit_exceeded", "The PLY file has more vertices or triangles than this conversion admits.");
    }
    static ReadResult badIndex() { return ReadFailure("index_range", "A PLY face refers to a vertex that does not exist."); }
    std::optional<ReadResult> vertices(Element&);
    std::optional<ReadResult> faces(Element&);
    std::optional<ReadResult> strips(Element&);
    std::optional<ReadResult> skip(const Element&);
    // The length of a list, already known to fit the remaining data.
    bool length(const Property& p, std::uint64_t& out) {
        std::int64_t value = 0;
        if (!body_.integer(p.countType, value)) return false;
        negativeLength_ = value < 0;
        if (value < 0) return false;
        out = static_cast<std::uint64_t>(value);
        return body_.holds(out, Width(p.type));
    }
    bool ignore(const Property& p) {
        std::uint64_t count = 1;
        if (p.list && !length(p, count)) return false;
        return body_.skip(count, Width(p.type));
    }
    std::optional<ReadResult> failed() const {
        if (negativeLength_) return ReadFailure("invalid_syntax", "The PLY data has a list with a negative length.");
        return dataFailure();
    }
    [[nodiscard]] bool rowsFit(const Element& element) const {
        std::uint64_t width = 0; // at least one value per property
        for (const auto& p : element.properties) width += body_.ascii() ? 2 : Width(p.list ? p.countType : p.type);
        return element.count <= (body_.remaining() + (body_.ascii() ? 1 : 0)) / width;
    }
    std::optional<ReadResult> splitWedges();

    Header& header_;
    const Limits& limits_;
    Body body_;
    ReadResult result_;
    Skipped skipped_;
    std::uint64_t replaced_ = 0, polygons_ = 0, smallFaces_ = 0, stitches_ = 0, unmapped_ = 0;
    std::vector<std::uint32_t> triangles_;
    std::vector<Corner> corners_; // one per triangle corner, only when wedge coordinates are read
    std::vector<float> wedges_;
    bool negativeLength_ = false, wedge_ = false, colorBytes_ = false;
};

std::optional<ReadResult> Reader::vertices(Element& element) {
    auto& mesh = result_.mesh;
    if (!Assign(element, {"x", "y", "z"}, 0)) return ReadFailure("unsupported_variant", "The PLY vertex element has no x, y and z properties.");
    const bool normals = Assign(element, {"nx", "ny", "nz"}, 3) || Assign(element, {"normal_x", "normal_y", "normal_z"}, 3);
    const bool uvs = Assign(element, {"s", "t"}, 6) || Assign(element, {"u", "v"}, 6) || Assign(element, {"texture_u", "texture_v"}, 6)
                  || Assign(element, {"texture_s", "texture_t"}, 6);
    const bool colors = Assign(element, {"red", "green", "blue"}, 8) || Assign(element, {"r", "g", "b"}, 8)
                     || Assign(element, {"diffuse_red", "diffuse_green", "diffuse_blue"}, 8);
    if (colors && !Assign(element, {"alpha"}, 11) && !Assign(element, {"a"}, 11)) (void)Assign(element, {"diffuse_alpha"}, 11);
    bool automatic[4]{}, wide = false;
    float unit[4] = {1, 1, 1, 1};
    for (const auto& p : element.properties) {
        skipped_.vertex += p.slot < 0;
        wide = wide || (p.slot >= 0 && p.slot < 3 && p.type == Type::f64);
        if (p.slot < 8) continue;
        automatic[p.slot - 8] = IsFloating(p.type);
        if (!IsFloating(p.type)) unit[p.slot - 8] = p.type == Type::u16 ? 65535.0f : 255.0f;
    }
    if (wide) result_.report.emplace_back("double_precision_reduced_to_single", "true");
    const auto count = static_cast<std::size_t>(element.count);
    mesh.positions.reserve(count * 3);
    std::vector<float> raw;
    if (colors) raw.reserve(count * 4);
    for (std::size_t i = 0; i < count; ++i) {
        float row[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, absentColor};
        for (const auto& p : element.properties)
            if (p.slot < 0 ? !ignore(p) : !body_.floating(p.type, row[p.slot])) return failed();
        for (int k = 0; k < 3; ++k)
            if (!std::isfinite(row[k])) return ReadFailure("non_finite_coordinate", "The PLY file has a vertex coordinate that is not a finite number.");
        mesh.positions.insert(mesh.positions.end(), row, row + 3);
        if (normals)
            for (int k = 3; k < 6; ++k) mesh.normals.push_back(Attribute(row[k], replaced_));
        if (uvs)
            for (int k = 6; k < 8; ++k) mesh.uvs.push_back(Attribute(row[k], replaced_));
        if (!colors) continue;
        for (std::size_t k = 0; k < 4; ++k) {
            const float value = row[8 + k];
            const bool missing = k == 3 && value == absentColor;
            raw.push_back(missing ? absentColor : std::isfinite(value) ? value / unit[k] : std::numeric_limits<float>::quiet_NaN());
        }
    }
    if (colors) colorBytes_ = FinishColors(raw, automatic, mesh.colors, replaced_);
    return std::nullopt;
}

std::optional<ReadResult> Reader::faces(Element& element) {
    bool indices = false;
    for (auto& p : element.properties) {
        const bool list = p.list && !IsFloating(p.type) && (p.name == "vertex_indices" || p.name == "vertex_index");
        const bool wedge = p.list && IsFloating(p.type) && p.name == "texcoord" && result_.mesh.uvs.empty();
        if (list && !indices) { p.slot = 0; indices = true; }
        else if (wedge && !wedge_) { p.slot = 1; wedge_ = true; }
        else ++skipped_.face;
    }
    if (!indices && element.count) return ReadFailure("unsupported_variant", "The PLY face element has no integer vertex_indices list.");
    // Triangles read from strips before this element have no wedge coordinates.
    if (wedge_)
        for (const auto index : triangles_) corners_.push_back({index, absent, absent});
    std::vector<std::uint32_t> polygon;
    std::vector<float> coordinates;
    for (std::uint64_t i = 0; i < element.count; ++i) {
        polygon.clear();
        coordinates.clear();
        for (const auto& p : element.properties) {
            if (p.slot < 0) {
                if (!ignore(p)) return failed();
                continue;
            }
            std::uint64_t count = 0;
            if (!length(p, count)) return failed();
            if (count > limits_.maximumTriangles + 2 && p.slot == 0) return tooMany();
            for (std::uint64_t k = 0; k < count; ++k) {
                if (p.slot == 1) {
                    float value = 0;
                    if (!body_.floating(p.type, value)) return failed();
                    coordinates.push_back(value);
                    continue;
                }
                std::int64_t index = 0;
                if (!body_.integer(p.type, index)) return failed();
                if (index < 0 || index >= std::int64_t{absent}) return badIndex();
                polygon.push_back(static_cast<std::uint32_t>(index));
            }
        }
        const std::size_t size = polygon.size();
        smallFaces_ += size < 3;
        polygons_ += size > 3;
        if (size < 3) continue;
        if (size - 2 > limits_.maximumTriangles - triangles_.size() / 3) return tooMany();
        const bool mapped = wedge_ && coordinates.size() == size * 2;
        unmapped_ += !mapped && !coordinates.empty();
        const std::size_t base = wedges_.size() / 2;
        if (mapped)
            for (const float value : coordinates) wedges_.push_back(Attribute(value, replaced_));
        for (std::size_t k = 2; k < size; ++k)
            for (const std::size_t corner : {std::size_t{0}, k - 1, k}) {
                triangles_.push_back(polygon[corner]);
                if (wedge_) corners_.push_back({polygon[corner], mapped ? static_cast<std::uint32_t>(base + corner) : absent, absent});
            }
    }
    return std::nullopt;
}

// Triangle strips (Stanford scans): -1 restarts a strip; repeated indices only stitch strips together.
std::optional<ReadResult> Reader::strips(Element& element) {
    bool found = false;
    for (auto& p : element.properties) {
        const bool list = p.list && !IsFloating(p.type) && (p.name == "vertex_indices" || p.name == "vertex_index");
        if (list && !found) { p.slot = 0; found = true; }
        else ++skipped_.face;
    }
    if (!found && element.count) return ReadFailure("unsupported_variant", "The PLY tristrips element has no integer vertex_indices list.");
    for (std::uint64_t i = 0; i < element.count; ++i)
        for (const auto& p : element.properties) {
            if (p.slot < 0) {
                if (!ignore(p)) return failed();
                continue;
            }
            std::uint64_t count = 0, run = 0;
            if (!length(p, count)) return failed();
            std::uint32_t a = 0, b = 0;
            for (std::uint64_t k = 0; k < count; ++k) {
                std::int64_t index = 0;
                if (!body_.integer(p.type, index)) return failed();
                if (index == -1) { run = 0; continue; }
                if (index < 0 || index >= std::int64_t{absent}) return badIndex();
                const auto c = static_cast<std::uint32_t>(index);
                if (++run >= 3) {
                    if (a == b || b == c || a == c) ++stitches_;
                    else if (triangles_.size() / 3 >= limits_.maximumTriangles) return tooMany();
                    else if (run % 2) triangles_.insert(triangles_.end(), {a, b, c});
                    else triangles_.insert(triangles_.end(), {b, a, c});
                }
                a = b;
                b = c;
            }
        }
    return std::nullopt;
}

std::optional<ReadResult> Reader::skip(const Element& element) {
    ++skipped_.elements;
    skipped_.rows += element.count;
    for (std::uint64_t i = 0; i < element.count; ++i)
        for (const auto& p : element.properties)
            if (!ignore(p)) return failed();
    return std::nullopt;
}

// Per-corner texture coordinates (MeshLab "texcoord"): vertices are split where they differ.
std::optional<ReadResult> Reader::splitWedges() {
    auto& mesh = result_.mesh;
    // Triangles from another element have no wedge coordinates.
    for (std::size_t i = corners_.size(); i < triangles_.size(); ++i) corners_.push_back({triangles_[i], absent, absent});
    // Equal coordinates share one number, so that only real seams split vertices.
    std::vector<std::uint32_t> order(wedges_.size() / 2), canonical(order.size());
    for (std::size_t i = 0; i < order.size(); ++i) order[i] = static_cast<std::uint32_t>(i);
    const auto key = [&](std::uint32_t i) { return std::pair{wedges_[std::size_t{i} * 2], wedges_[std::size_t{i} * 2 + 1]}; };
    std::sort(order.begin(), order.end(), [&](std::uint32_t a, std::uint32_t b) {
        const auto x = key(a), y = key(b);
        return x < y || (!(y < x) && a < b);
    });
    for (std::size_t i = 0, first = 0; i < order.size(); ++i) {
        if (key(order[first]) != key(order[i])) first = i;
        canonical[order[i]] = order[first];
    }
    std::vector<bool> used(mesh.vertexCount());
    for (auto& corner : corners_) {
        if (corner.t != absent) corner.t = canonical[corner.t];
        used[corner.v] = true;
    }
    // Vertices outside every face stay in the mesh.
    std::size_t faceCorners = corners_.size();
    for (std::size_t i = 0; i < used.size(); ++i)
        if (!used[i]) corners_.push_back({static_cast<std::uint32_t>(i), absent, absent});
    std::vector<std::uint32_t> indices;
    const auto distinct = Unify(corners_, indices);
    if (distinct.size() > limits_.maximumVertices) return tooMany();
    Mesh split;
    std::uint64_t without = 0;
    for (const auto& corner : distinct) {
        const std::size_t v = corner.v;
        for (std::size_t k = 0; k < 3; ++k) split.positions.push_back(mesh.positions[v * 3 + k]);
        for (std::size_t k = 0; k < 3 && !mesh.normals.empty(); ++k) split.normals.push_back(mesh.normals[v * 3 + k]);
        for (std::size_t k = 0; k < 4 && !mesh.colors.empty(); ++k) split.colors.push_back(mesh.colors[v * 4 + k]);
        for (std::size_t k = 0; k < 2; ++k) split.uvs.push_back(corner.t == absent ? 0.0f : wedges_[std::size_t{corner.t} * 2 + k]);
        without += corner.t == absent;
    }
    AddCount(result_.report, "vertices_split_at_texture_seams", distinct.size() - mesh.vertexCount());
    AddCount(result_.report, "vertices_without_texture_coordinate", without); // 0, 0
    indices.resize(faceCorners);
    triangles_ = std::move(indices);
    mesh = std::move(split);
    return std::nullopt;
}

ReadResult Reader::run() {
    bool found = false;
    std::uint64_t vertexCount = 0;
    for (const auto& element : header_.elements) {
        if (element.count && element.properties.empty()) return ReadFailure("invalid_header", "A PLY element has rows but no properties.");
        if (element.name != "vertex") continue;
        found = true;
        vertexCount = element.count;
    }
    if (!found) return ReadFailure("unsupported_variant", "The PLY file has no vertex element.");
    if (vertexCount == 0) return ReadFailure("empty_mesh", "The PLY file has no vertices.");
    if (vertexCount > limits_.maximumVertices) return tooMany();
    for (auto& element : header_.elements) {
        if (element.count && !rowsFit(element)) return dataFailure();
        auto failure = element.name == "vertex" ? vertices(element) : element.name == "face" ? faces(element)
                     : element.name == "tristrips" ? strips(element) : skip(element);
        if (failure) return std::move(*failure);
    }
    for (const auto index : triangles_)
        if (index >= vertexCount) return badIndex();
    auto& report = result_.report;
    if (wedge_ && !wedges_.empty() && result_.mesh.uvs.empty()) {
        if (auto failure = splitWedges()) return std::move(*failure);
    } else if (!wedges_.empty()) {
        // A face element placed before a vertex element that has its own coordinates.
        AddCount(report, "wedge_texture_coordinates_dropped", wedges_.size() / 2);
    }
    result_.mesh.triangles = std::move(triangles_);
    report.insert(report.begin(), {"source_encoding", header_.encoding == Encoding::ascii ? "ascii"
                                   : header_.encoding == Encoding::little ? "binary_little_endian" : "binary_big_endian"});
    if (colorBytes_) report.emplace_back("color_scale", "255");
    AddCount(report, "unknown_header_lines_ignored", header_.unknown);
    AddCount(report, "polygons_triangulated", polygons_);
    AddCount(report, "faces_below_three_corners_dropped", smallFaces_);
    AddCount(report, "faces_with_unusable_texture_coordinates", unmapped_); // not two per corner
    AddCount(report, "strip_stitches_skipped", stitches_);
    AddCount(report, "vertex_properties_skipped", skipped_.vertex);
    AddCount(report, "face_properties_skipped", skipped_.face);
    AddCount(report, "elements_skipped", skipped_.elements);
    AddCount(report, "element_rows_skipped", skipped_.rows);
    AddCount(report, "attribute_values_replaced", replaced_);
    AddCount(report, "trailing_bytes_ignored", body_.trailing());
    return Finish(std::move(result_), limits_);
}
} // namespace

ReadResult ReadPly(Bytes source, const Limits& limits) {
    if (source.size() > limits.maximumSourceBytes) return ReadFailure("source_limit", "The PLY file is larger than this conversion admits.");
    Header header;
    if (auto failure = ParseHeader(TextOf(source), header)) return ReadFailure(std::move(failure->code), std::move(failure->message));
    return Reader(source.subspan(header.bytes), header, limits).run();
}

WriteResult WritePly(const Mesh& mesh, bool ascii, const Limits& limits) {
    if (auto failure = Validate(mesh)) {
        WriteResult failed;
        failed.failure = std::move(failure);
        return failed;
    }
    const std::size_t vertices = mesh.vertexCount(), triangles = mesh.triangleCount();
    const bool normals = !mesh.normals.empty(), uvs = !mesh.uvs.empty(), colors = !mesh.colors.empty();
    std::string header = "ply\nformat ";
    header += ascii ? "ascii" : "binary_little_endian";
    header += " 1.0\nelement vertex " + std::to_string(vertices) + "\nproperty float x\nproperty float y\nproperty float z\n";
    if (normals) header += "property float nx\nproperty float ny\nproperty float nz\n";
    if (uvs) header += "property float s\nproperty float t\n";
    if (colors) header += "property uchar red\nproperty uchar green\nproperty uchar blue\nproperty uchar alpha\n";
    header += "element face " + std::to_string(triangles) + "\nproperty list uchar int vertex_indices\nend_header\n";
    Writer out(limits.maximumOutputBytes);
    const std::uint64_t row = 12u + (normals ? 12u : 0u) + (uvs ? 8u : 0u) + (colors ? 4u : 0u);
    // ASCII rows are at least "0 0 0" and "3 0 0 0".
    const std::uint64_t smallest = ascii ? std::uint64_t{vertices} * 6 + std::uint64_t{triangles} * 8
                                         : std::uint64_t{vertices} * row + std::uint64_t{triangles} * 13;
    if (vertices > 0x7fffffffu) out.fail(); // indices are written as int
    if (!out.reserve(header.size() + smallest)) return out.take({});
    out.text(header);
    const auto floats = [&](const std::vector<float>& values, std::size_t i, std::size_t width) {
        for (std::size_t k = 0; k < width && !values.empty(); ++k) {
            const float value = values[i * width + k];
            if (!ascii) { out.f32(value); continue; }
            if (k || &values != &mesh.positions) out.text(" ");
            out.number(value);
        }
    };
    for (std::size_t i = 0; i < vertices && !out.full(); ++i) {
        floats(mesh.positions, i, 3);
        floats(mesh.normals, i, 3);
        floats(mesh.uvs, i, 2);
        for (std::size_t k = 0; k < 4 && colors; ++k) {
            if (!ascii) { out.u8(mesh.colors[i * 4 + k]); continue; }
            out.text(" ");
            out.number(std::uint64_t{mesh.colors[i * 4 + k]});
        }
        if (ascii) out.text("\n");
    }
    for (std::size_t i = 0; i < mesh.triangles.size() && !out.full(); ++i) {
        if (i % 3 == 0) {
            if (ascii) out.text("3");
            else out.u8(3);
        }
        if (!ascii) { out.u32(mesh.triangles[i]); continue; }
        out.text(" ");
        out.number(std::uint64_t{mesh.triangles[i]});
        if (i % 3 == 2) out.text("\n");
    }
    auto report = DropReport(mesh, {true, true, true, true, false}, true);
    report.emplace_back("output_encoding", ascii ? "ascii" : "binary_little_endian");
    return out.take(std::move(report));
}
} // namespace arken::fmt::mesh
