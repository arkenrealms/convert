#pragma once
#include "common.hpp"
#include "arken_format_contract_v1/number_text.hpp"

// Objects, placements and their expansion into one mesh; shared by the two readers.
namespace arken::fmt::threemf::detail {
// Affine map of row vectors, as 3MF stores it: x' = x*m[0] + y*m[3] + z*m[6] + m[9], and so on.
struct Transform {
    double m[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
};
// `first` is applied to a point before `second`.
[[nodiscard]] Transform Then(const Transform& first, const Transform& second) noexcept;

struct Placement {
    std::size_t object = 0; // index into Scene::objects
    Transform transform;
};
struct Object {
    std::string name;
    std::vector<double> positions;
    std::vector<std::uint32_t> triangles;
    std::vector<Placement> parts;
    bool referenced = false; // some placement names it
    bool placing = false;    // being expanded: finds cycles
    bool placed = false;     // set by Merge
};
struct Scene {
    static constexpr unsigned maximumDepth = 64;
    std::vector<Object> objects;
    std::vector<Placement> roots;
    double millimetres = 1; // per unit of the file
    std::string title;
    std::uint64_t instances = 0, mirrored = 0; // set by Merge
};

// Counts what the file stores against the limits as it is read.
class Budget {
public:
    explicit Budget(const Limits& limits) noexcept : limits_(limits) {}
    void item() {
        if (++items_ > limits_.maximumItems) throw Fail("limit_exceeded", "The model has more objects and instances than this conversion admits.");
    }
    void vertex() {
        if (++vertices_ > limits_.mesh.maximumVertices) TooLarge();
    }
    void triangle() {
        if (++triangles_ > limits_.mesh.maximumTriangles) TooLarge();
    }
    [[noreturn]] static void TooLarge() { throw Fail("limit_exceeded", "The model has more vertices or triangles than this conversion admits."); }
private:
    Limits limits_;
    std::uint64_t items_ = 0, vertices_ = 0, triangles_ = 0;
};

// Places every root, in order, into one validated mesh in millimetres. The scene must hold a triangle.
[[nodiscard]] Mesh Merge(Scene&, const Limits&);

inline void AddCount(mesh::Report& report, const char* name, std::uint64_t value) {
    if (value) report.emplace_back(name, std::to_string(value));
}
// A name as mesh.hpp wants it: no control characters, trimmed, at most 200 bytes, valid UTF-8 or empty.
[[nodiscard]] std::string CleanName(std::string_view);

// The common head of both writers' work: validates, and lists what the format does not carry.
void CheckWritable(const Mesh&, mesh::Report&);
// The usable triangles, i.e. those with three different corners. Calls use(a, b, c); returns how many were skipped.
template <class Use> std::uint64_t EachTriangle(const Mesh& mesh, Use&& use) {
    std::uint64_t skipped = 0;
    for (std::size_t i = 0; i + 2 < mesh.triangles.size(); i += 3) {
        const auto a = mesh.triangles[i], b = mesh.triangles[i + 1], c = mesh.triangles[i + 2];
        if (a == b || b == c || a == c) ++skipped;
        else use(a, b, c);
    }
    return skipped;
}
// Text output with a size limit that is checked before the text grows.
class Text {
public:
    explicit Text(std::uint64_t limit) noexcept : limit_(limit) {}
    Text& operator<<(std::string_view s) {
        if (s.size() > limit_ - out_.size()) throw Fail("output_limit", "The converted model is larger than this conversion admits.");
        out_ += s;
        return *this;
    }
    Text& operator<<(float value) { return number(value); }
    Text& operator<<(std::uint32_t value) { return number(value); }
    [[nodiscard]] const std::string& text() const noexcept { return out_; }
private:
    template <class T> Text& number(T value) {
        char buffer[32];
        const auto end = arken::number_text::ToChars(buffer, buffer + sizeof buffer, value).ptr;
        return *this << std::string_view(buffer, static_cast<std::size_t>(end - buffer));
    }
    std::string out_;
    std::uint64_t limit_;
};
} // namespace arken::fmt::threemf::detail
