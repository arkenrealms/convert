#include "xml.hpp"
#include "arken_file_conversion_v1/number_text.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <numeric>

namespace arken::fmt::dae {
namespace {
using xml::none;
using xml::Reject;
using Text = std::string_view;
constexpr double pi = 3.14159265358979323846;

// --- Numbers ---

class Tokens {
public:
    explicit Tokens(Text text) noexcept : text_(text) {}
    bool next(Text& token) noexcept {
        while (at_ < text_.size() && xml::IsSpace(text_[at_])) ++at_;
        const auto begin = at_;
        while (at_ < text_.size() && !xml::IsSpace(text_[at_])) ++at_;
        token = text_.substr(begin, at_ - begin);
        return at_ > begin;
    }

private:
    Text text_;
    std::size_t at_ = 0;
};
// `commas` counts decimal commas, which some localized exporters write.
double Number(Text token, std::uint64_t* commas = nullptr) {
    if (token.size() > 1 && token[0] == '+' && token[1] != '-') token.remove_prefix(1);
    double value = 0;
    const auto* end = token.data() + token.size();
    const auto parsed = arken::number_text::FromChars(token.data(), end, value);
    if (parsed.ec == std::errc::result_out_of_range && parsed.ptr == end) {
        // A negative exponent (or none and a leading zero) is a vanishing value, otherwise infinite.
        const auto exponent = token.find_first_of("eE");
        const bool small = exponent != Text::npos ? token.substr(exponent + 1).starts_with('-')
                                                  : token.find_first_of("123456789") > token.find('.');
        return small ? 0.0 : std::numeric_limits<double>::infinity();
    }
    if (parsed.ec == std::errc{} && parsed.ptr == end) return value;
    // Older Microsoft C runtimes print 1.#INF, -1.#IND, 1.#QNAN.
    if (token.starts_with("1.#") || token.starts_with("-1.#")) return std::numeric_limits<double>::quiet_NaN();
    if (const auto comma = token.find(','); commas && comma != Text::npos && token.size() < 64 && token.find('.') == Text::npos) {
        std::string point(token);
        point[comma] = '.';
        value = Number(point);
        ++*commas;
        return value;
    }
    Reject("invalid_syntax", "A number in the document is malformed.");
}
template <std::size_t N> std::array<double, N> Numbers(Text text, std::uint64_t& commas) {
    std::array<double, N> values{};
    Tokens tokens(text);
    Text token;
    for (auto& value : values) {
        if (!tokens.next(token)) Reject("invalid_syntax", "A transform has too few numbers.");
        value = Number(token, &commas);
        if (!std::isfinite(value)) Reject("non_finite_coordinate", "A transform contains a value that is not a finite number.");
    }
    if (tokens.next(token)) Reject("invalid_syntax", "A transform has too many numbers.");
    return values;
}
std::int64_t Integer(Text token) {
    if (token.size() > 1 && token[0] == '+' && token[1] != '-') token.remove_prefix(1);
    std::int64_t value = 0;
    const auto* end = token.data() + token.size();
    const auto parsed = std::from_chars(token.data(), end, value);
    if (parsed.ptr != end || parsed.ec == std::errc::invalid_argument) Reject("invalid_syntax", "An integer in the document is malformed.");
    if (parsed.ec != std::errc{}) Reject("index_range", "An integer in the document is out of range.");
    return value;
}
float Narrow(double value) noexcept {
    if (std::isnan(value)) return std::numeric_limits<float>::quiet_NaN();
    if (std::fabs(value) > static_cast<double>(std::numeric_limits<float>::max())) return std::numeric_limits<float>::infinity();
    return static_cast<float>(value) + 0.0f; // no negative zero
}

// --- Affine transforms, column vectors, row-major 3 x 4 ---

using Vector = std::array<double, 3>;
struct Affine {
    std::array<double, 12> m{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    friend bool operator==(const Affine&, const Affine&) = default;
};
Affine operator*(const Affine& a, const Affine& b) noexcept {
    Affine r;
    for (std::size_t i = 0; i < 3; ++i)
        for (std::size_t j = 0; j < 4; ++j) {
            double sum = j == 3 ? a.m[i * 4 + 3] : 0.0;
            for (std::size_t k = 0; k < 3; ++k) sum += a.m[i * 4 + k] * b.m[k * 4 + j];
            r.m[i * 4 + j] = sum;
        }
    return r;
}
Vector Cross(const Vector& a, const Vector& b) noexcept {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
// Unit vector, or zero when there is no direction.
Vector Unit(Vector v) noexcept {
    const double largest = std::max({std::fabs(v[0]), std::fabs(v[1]), std::fabs(v[2])});
    if (!(largest > 0) || !std::isfinite(largest)) return {};
    for (auto& c : v) c /= largest;
    const double length = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    for (auto& c : v) c /= length;
    return v;
}
Affine Rotation(const Vector& axis, double degrees) noexcept {
    const auto [x, y, z] = Unit(axis);
    if (x == 0 && y == 0 && z == 0) return {};
    double turn = std::fmod(degrees, 360.0);
    if (turn < 0) turn += 360.0;
    double c = std::cos(turn * pi / 180), s = std::sin(turn * pi / 180);
    // Quarter turns are exact, so that axis-aligned models stay axis-aligned.
    if (turn == 0 || turn == 360) { c = 1; s = 0; }
    if (turn == 90) { c = 0; s = 1; }
    if (turn == 180) { c = -1; s = 0; }
    if (turn == 270) { c = 0; s = -1; }
    const double t = 1 - c;
    return {{t * x * x + c, t * x * y - s * z, t * x * z + s * y, 0, t * x * y + s * z, t * y * y + c, t * y * z - s * x, 0,
             t * x * z - s * y, t * y * z + s * x, t * z * z + c, 0}};
}

// --- Coordinate systems (asset elements) ---

enum class Axis : std::uint8_t { x, y, z };
struct System {
    Axis up = Axis::y;
    double meter = 1;
    friend bool operator==(const System&, const System&) = default;
};
// Rotations to Y up: X_UP is right -Y, up X; Z_UP is right X, up Z, in -Y.
Affine ToYUp(Axis up) noexcept {
    if (up == Axis::x) return {{0, -1, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0}};
    if (up == Axis::z) return {{1, 0, 0, 0, 0, 0, 1, 0, 0, -1, 0, 0}};
    return {};
}
Affine FromYUp(Axis up) noexcept {
    if (up == Axis::x) return {{0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0}};
    if (up == Axis::z) return {{1, 0, 0, 0, 0, 0, -1, 0, 0, 1, 0, 0}};
    return {};
}
Affine Between(const System& from, const System& to) noexcept {
    if (from == to) return {};
    Affine r = from.up == to.up ? Affine{} : FromYUp(to.up) * ToYUp(from.up);
    if (from.meter != to.meter)
        for (auto& value : r.m) value *= from.meter / to.meter;
    return r;
}

// --- Geometry ---

enum Role : std::size_t { position, normal, texcoord, color, roles };
constexpr std::array<std::size_t, roles> width{3, 3, 2, 4};
using Corner = std::array<std::uint32_t, roles>; // one pool index per role, or none

struct Geometry {
    std::vector<double> positions;                 // pools: every element of every source in use
    std::array<std::vector<float>, 3> attributes;  // normals, texture coordinates, colours (0..255)
    std::vector<Corner> vertices;
    std::vector<std::uint32_t> triangles;
};

struct Counters {
    std::uint64_t polygons = 0, smallPolygons = 0, degenerateStrip = 0, lines = 0, unusedInputs = 0, extraSets = 0, colorsClamped = 0,
                  replaced = 0, countMismatch = 0, unreferenced = 0, unsupportedGeometry = 0, emptyGeometry = 0, external = 0, skins = 0,
                  morphs = 0, skews = 0, projective = 0, rewound = 0, nestedAssets = 0, badAssets = 0, duplicates = 0, controllers = 0,
                  flatPositions = 0, commas = 0, blindLookats = 0, repairedVertices = 0, repairedArrays = 0;
};

class Reader {
public:
    Reader(std::span<const std::byte> source, const Options& options, const Limits& limits)
        : options_(options), limits_(limits), doc_(source, limits.maximumElements, limits.maximumDepth) {}

    mesh::ReadResult run() {
        if (doc_.name(0) != "COLLADA") Reject("wrong_magic", "The root element of the document is not COLLADA.");
        version_ = doc_.attribute(0, "version").value_or("");
        if (!version_.empty() && !xml::Trim(version_).starts_with("1.4") && !xml::Trim(version_).starts_with("1.5"))
            Reject("unsupported_variant", "Only COLLADA 1.4 and 1.5 documents are read.");
        index();
        collect();
        emit();
        return finish();
    }

private:
    struct Instance {
        std::uint32_t geometry;
        std::uint32_t rank; // order of first use of the geometry
        Affine matrix;
    };
    struct Frame {
        std::uint32_t node, child, system;
        Affine matrix;
    };
    struct Controller {
        std::uint32_t geometry = none;
        Affine matrix;
    };
    using Ids = std::map<std::string, std::uint32_t, std::less<>>;

    // --- Document tables ---

    void index() {
        const auto count = doc_.size();
        systemOf_.assign(count, 0);
        systems_.push_back({});
        std::vector<bool> foreign(count, false);
        for (std::uint32_t e = 0; e < count; ++e) {
            const auto parent = doc_.at(e).parent;
            const auto name = doc_.name(e);
            if (parent != none) {
                systemOf_[e] = systemOf_[parent];
                foreign[e] = foreign[parent] || name == "extra";
            }
            if (foreign[e]) continue;
            // Before the children, wherever the asset stands among them.
            if (const auto own = doc_.child(e, "asset"); own != none) asset(own, e);
            if (parent == 0 && name.starts_with("library_")) library(e, name);
            Ids* ids = nullptr;
            if (name == "geometry") ids = &geometries_;
            else if (name == "controller") ids = &controllers_;
            else if (name == "node") ids = &nodes_;
            else if (name == "visual_scene") ids = &scenes_;
            else if (name == "source") ids = &sources_;
            else if (name == "float_array") ids = &arrays_;
            if (name == "geometry") geometryOrder_.push_back(e);
            if (name == "visual_scene") {
                ++sceneCount_;
                if (firstScene_ == none) firstScene_ = e;
            }
            if (!ids) continue;
            if (auto id = doc_.attribute(e, "id"))
                if (!ids->emplace(std::string(xml::Trim(*id)), e).second && ids != &sources_ && ids != &arrays_) ++counts_.duplicates;
        }
    }
    void library(std::uint32_t e, Text name) {
        static constexpr std::array<Text, 16> ignored{"materials", "effects", "images", "animations", "animation_clips", "cameras", "lights",
            "force_fields", "physics_models", "physics_materials", "physics_scenes", "kinematics_models", "joints",
            "kinematics_scenes", "articulated_systems", "formulas"};
        const auto found = std::find(ignored.begin(), ignored.end(), name.substr(8));
        if (found == ignored.end()) return;
        for (auto child = doc_.at(e).firstChild; child != none; child = doc_.at(child).next)
            if (doc_.name(child) != "asset" && doc_.name(child) != "extra") ++ignored_[*found];
    }
    void asset(std::uint32_t e, std::uint32_t parent) {
        System system = systems_[systemOf_[parent]];
        std::string storage;
        if (doc_.child(e, "up_axis") == none && doc_.child(e, "unit") == none) return;
        if (const auto up = doc_.child(e, "up_axis"); up != none) {
            const auto text = xml::Trim(doc_.text(up, storage));
            if (text == "X_UP") system.up = Axis::x;
            else if (text == "Y_UP") system.up = Axis::y;
            else if (text == "Z_UP") system.up = Axis::z;
            else ++counts_.badAssets;
        }
        if (const auto unit = doc_.child(e, "unit"); unit != none) {
            if (const auto meter = doc_.attribute(unit, "meter")) {
                double value = 0;
                const auto text = xml::Trim(*meter);
                const auto parsed = arken::number_text::FromChars(text.data(), text.data() + text.size(), value);
                if (parsed.ec == std::errc{} && value >= 1e-30 && value <= 1e30) system.meter = value;
                else ++counts_.badAssets;
            }
            if (parent == 0) unitName_ = doc_.attribute(unit, "name").value_or("");
        }
        if (parent != 0 && system != systems_[systemOf_[parent]]) ++counts_.nestedAssets;
        systemOf_[parent] = static_cast<std::uint32_t>(systems_.size());
        systems_.push_back(system);
    }

    // The element a URL names. none for other documents; a missing local target is an error.
    std::uint32_t resolve(const Ids& ids, const std::optional<std::string>& url) {
        if (!url) Reject("broken_reference", "An element does not say what it refers to.");
        const auto text = xml::Trim(*url);
        const auto id = text.starts_with('#') ? text.substr(1) : text;
        if (const auto found = ids.find(id); found != ids.end()) return found->second;
        if (id.find('%') != Text::npos) {
            std::string decoded;
            for (std::size_t i = 0; i < id.size(); ++i) {
                unsigned value = 0;
                if (id[i] == '%' && i + 2 < id.size() && std::from_chars(&id[i + 1], &id[i + 1] + 2, value, 16).ptr == &id[i + 1] + 2) {
                    decoded += static_cast<char>(value);
                    i += 2;
                } else {
                    decoded += id[i];
                }
            }
            if (const auto found = ids.find(decoded); found != ids.end()) return found->second;
        }
        if (!text.starts_with('#') && text.find('#') != Text::npos) return none;
        if (!text.starts_with('#') && text.find('.') != Text::npos) return none;
        Reject("broken_reference", "The document refers to an element that it does not contain.");
    }

    // --- Scene ---

    const Affine& local(std::uint32_t node) {
        const auto [entry, added] = locals_.try_emplace(node);
        if (!added) return entry->second;
        Affine result;
        std::string storage;
        for (auto e = doc_.at(node).firstChild; e != none; e = doc_.at(e).next) {
            const auto name = doc_.name(e);
            if (name == "matrix") {
                result = result * matrix(doc_.text(e, storage));
            } else if (name == "translate") {
                const auto v = Numbers<3>(doc_.text(e, storage), counts_.commas);
                result = result * Affine{{1, 0, 0, v[0], 0, 1, 0, v[1], 0, 0, 1, v[2]}};
            } else if (name == "scale") {
                const auto v = Numbers<3>(doc_.text(e, storage), counts_.commas);
                result = result * Affine{{v[0], 0, 0, 0, 0, v[1], 0, 0, 0, 0, v[2], 0}};
            } else if (name == "rotate") {
                const auto v = Numbers<4>(doc_.text(e, storage), counts_.commas);
                result = result * Rotation({v[0], v[1], v[2]}, v[3]);
            } else if (name == "lookat") {
                const auto v = Numbers<9>(doc_.text(e, storage), counts_.commas);
                const Vector back = Unit({v[0] - v[3], v[1] - v[4], v[2] - v[5]});
                const Vector right = Unit(Cross({v[6], v[7], v[8]}, back));
                const Vector up = Cross(back, right);
                if (right == Vector{}) { // up along the view, or no view: only the position is defined
                    ++counts_.blindLookats;
                    result = result * Affine{{1, 0, 0, v[0], 0, 1, 0, v[1], 0, 0, 1, v[2]}};
                    continue;
                }
                result = result * Affine{{right[0], up[0], back[0], v[0], right[1], up[1], back[1], v[1], right[2], up[2], back[2], v[2]}};
            } else if (name == "skew") {
                // Points move along the first axis in proportion to their extent along the second (as in the
                // reference image of the conformance test suite).
                const auto v = Numbers<7>(doc_.text(e, storage), counts_.commas);
                const Vector shift = Unit({v[1], v[2], v[3]}), along = Unit({v[4], v[5], v[6]});
                const double amount = std::tan(v[0] * pi / 180);
                Affine skew;
                for (std::size_t i = 0; i < 3; ++i)
                    for (std::size_t j = 0; j < 3; ++j) skew.m[i * 4 + j] += amount * shift[i] * along[j];
                result = result * skew;
                ++counts_.skews;
            }
        }
        return entry->second = result;
    }
    Affine matrix(Text text) {
        const auto v = Numbers<16>(text, counts_.commas);
        if (std::fabs(v[12]) > 1e-6 || std::fabs(v[13]) > 1e-6 || std::fabs(v[14]) > 1e-6 || std::fabs(v[15] - 1) > 1e-6) ++counts_.projective;
        Affine result;
        std::copy_n(v.begin(), 12, result.m.begin());
        return result;
    }
    void step() {
        if (++steps_ > limits_.maximumSceneSteps) Reject("limit_exceeded", "The scene has more nodes than this conversion admits.");
    }
    // An asset below the root covers its parent element and everything instanced there that has no asset
    // of its own (this is what the reference scenes of the conformance test suite show). Elements that
    // only have the document's asset therefore take the system of the place where they are used.
    std::uint32_t adopt(std::uint32_t e, std::uint32_t system) const { return systemOf_[e] == systemOf_[0] ? system : systemOf_[e]; }
    void place(std::uint32_t geometry, const Affine& parent, std::uint32_t system) {
        const auto rank = ranks_.try_emplace(geometry, static_cast<std::uint32_t>(ranks_.size())).first->second;
        const auto own = adopt(geometry, system);
        instances_.push_back({geometry, rank, own == system ? parent : parent * Between(systems_[own], systems_[system])});
    }
    void enter(std::vector<Frame>& stack, std::uint32_t node, std::uint32_t system, const Affine& parent) {
        if (stack.size() >= limits_.maximumSceneDepth) Reject("limit_exceeded", "The scene nodes are nested too deeply.");
        const auto own = adopt(node, system);
        const auto& matrix = local(node);
        stack.push_back({node, doc_.at(node).firstChild, own,
                         own == system ? parent * matrix : parent * Between(systems_[own], systems_[system]) * matrix});
    }
    // Resolved once per element, so that work does not grow with the number of visits.
    std::uint32_t target(const Ids& ids, std::uint32_t e) {
        if (const auto known = targets_.find(e); known != targets_.end()) return known->second;
        const auto found = resolve(ids, doc_.attribute(e, "url"));
        targets_.emplace(e, found);
        return found;
    }
    // Follows skin and morph sources to a geometry. At most 16 levels of recursion.
    const Controller& controller(std::uint32_t e, int depth = 0) {
        if (const auto known = resolved_.find(e); known != resolved_.end()) return known->second;
        if (depth == 16) Reject("cyclic_reference", "The controllers of the document are chained too deeply or in a circle.");
        Controller result;
        std::string storage;
        auto body = doc_.child(e, "skin");
        if (body != none) {
            ++counts_.skins;
            if (const auto bind = doc_.child(body, "bind_shape_matrix"); bind != none) result.matrix = matrix(doc_.text(bind, storage));
        } else if (body = doc_.child(e, "morph"); body != none) {
            ++counts_.morphs;
        } else {
            Reject("unsupported_variant", "A controller is neither a skin nor a morph.");
        }
        const auto url = doc_.attribute(body, "source");
        const Text id = url ? xml::Trim(*url) : Text{};
        if (const auto next = controllers_.find(id.starts_with('#') ? id.substr(1) : id); next != controllers_.end()) {
            const auto& inner = controller(next->second, depth + 1);
            result = {inner.geometry, result.matrix * inner.matrix};
        } else {
            result.geometry = resolve(geometries_, url);
        }
        return resolved_.emplace(e, result).first->second;
    }
    void collect() {
        // The coordinate system of the result: the document's, turned to Y up unless told otherwise.
        System result = systems_[systemOf_[0]];
        if (options_.convertUpAxis) result.up = Axis::y;
        const auto root = systemOf_[0];
        const auto turn = Between(systems_[root], result);

        auto scene = firstScene_;
        const auto selector = doc_.child(0, "scene");
        const auto chosen = selector == none ? none : doc_.child(selector, "instance_visual_scene");
        if (chosen != none) {
            scene = resolve(scenes_, doc_.attribute(chosen, "url"));
            if (scene == none) Reject("unsupported_variant", "The scene of the document is in another file.");
        }
        if (scene != none) {
            sceneName_ = label(scene);
            std::vector<Frame> stack;
            enter(stack, scene, root, turn);
            while (!stack.empty()) {
                auto& top = stack.back();
                const auto e = top.child;
                if (e == none) {
                    stack.pop_back();
                    continue;
                }
                top.child = doc_.at(e).next;
                step();
                const auto name = doc_.name(e);
                const auto system = top.system;
                const auto matrix = top.matrix;
                if (name == "node") {
                    enter(stack, e, system, matrix);
                } else if (name == "instance_node") {
                    const auto node = target(nodes_, e);
                    if (node == none) {
                        ++counts_.external;
                        continue;
                    }
                    for (const auto& frame : stack)
                        if (frame.node == node) Reject("cyclic_reference", "A scene node contains itself.");
                    enter(stack, node, system, matrix);
                } else if (name == "instance_geometry") {
                    const auto geometry = target(geometries_, e);
                    if (geometry == none) ++counts_.external;
                    else place(geometry, matrix, system);
                } else if (name == "instance_controller") {
                    const auto source = target(controllers_, e);
                    if (source == none) {
                        ++counts_.external;
                        continue;
                    }
                    const auto& found = controller(source);
                    ++counts_.controllers;
                    if (found.geometry == none) ++counts_.external;
                    else place(found.geometry, matrix * found.matrix, system);
                }
            }
        }
        // Nothing placed: a bare geometry library is still a model.
        fromLibrary_ = instances_.empty();
        if (fromLibrary_)
            for (const auto e : geometryOrder_) place(e, turn, root);
        std::stable_sort(instances_.begin(), instances_.end(), [](const Instance& a, const Instance& b) { return a.rank < b.rank; });
    }

    // --- Geometry ---

    void spend(std::uint64_t floats) {
        floats_ += floats;
        if (floats_ > limits_.maximumFloats) Reject("limit_exceeded", "The document has more geometry numbers than this conversion admits.");
    }
    const std::vector<double>& array(std::uint32_t e) {
        const auto [entry, added] = loaded_.try_emplace(e);
        auto& values = entry->second;
        if (!added) return values;
        std::string storage;
        Tokens tokens(doc_.text(e, storage));
        for (Text token; tokens.next(token);) {
            spend(1);
            values.push_back(Number(token, &counts_.commas));
        }
        mismatch(e, values.size());
        return values;
    }
    void mismatch(std::uint32_t e, std::uint64_t actual) {
        const auto declared = doc_.attribute(e, "count");
        if (declared && xml::Trim(*declared) != std::to_string(actual)) ++counts_.countMismatch;
    }
    std::uint64_t unsignedAttribute(std::uint32_t e, Text name, std::uint64_t fallback) {
        const auto text = doc_.attribute(e, name);
        if (!text) return fallback;
        const auto value = Integer(xml::Trim(*text));
        if (value < 0 || value > 0x7fffffff) Reject("index_range", "A count, stride or offset in the document is out of range.");
        return static_cast<std::uint64_t>(value);
    }
    struct Slot {
        std::uint32_t offset = none, base = 0, count = 0;
    };
    // Copies the elements of a source into the pool of its role; once per geometry.
    Slot pool(Geometry& geometry, std::uint32_t source, Role role) {
        const auto [entry, added] = pooled_.try_emplace({source, role});
        if (!added) return entry->second;
        const auto common = doc_.child(source, "technique_common");
        const auto accessor = common == none ? none : doc_.child(common, "accessor");
        if (accessor == none) Reject("unsupported_variant", "A mesh source has no common accessor.");
        auto data = doc_.child(source, "float_array");
        const auto url = doc_.attribute(accessor, "source");
        const Text id = url ? xml::Trim(*url) : Text{};
        const auto own = data == none ? std::nullopt : doc_.attribute(data, "id");
        if (data == none || !own || Text(*own) != (id.starts_with('#') ? id.substr(1) : id)) {
            // The array may live in another source; a wrong name for the one inside this source is harmless.
            const auto elsewhere = arrays_.find(id.starts_with('#') ? id.substr(1) : id);
            if (elsewhere != arrays_.end()) data = elsewhere->second;
            else if (data == none) data = resolve(arrays_, url);
            else ++counts_.repairedArrays;
        }
        if (data == none) Reject("unsupported_variant", "Mesh data of the document is in another file.");
        const auto& values = array(data);

        // The components: named parameters by name when the expected names are there, otherwise in order.
        std::array<std::uint64_t, 4> at{};
        std::array<bool, 4> have{};
        std::uint64_t parameters = 0;
        std::vector<std::pair<std::string, std::uint64_t>> named;
        for (auto e = doc_.child(accessor, "param"); e != none; e = doc_.sibling(e, "param"), ++parameters) {
            auto name = doc_.attribute(e, "name").value_or("");
            if (!name.empty() && named.size() < 16) named.emplace_back(std::move(name), parameters);
        }
        const auto stride = unsignedAttribute(accessor, "stride", std::max<std::uint64_t>(parameters, 1));
        const auto offset = unsignedAttribute(accessor, "offset", 0);
        if (stride == 0 || parameters > stride) Reject("invalid_syntax", "The stride of a mesh source is smaller than its parameters.");
        static constexpr std::array<std::array<Text, 2>, roles> names{{{"XYZ", "XYZ"}, {"XYZ", "XYZ"}, {"ST", "UV"}, {"RGBA", "RGBA"}}};
        std::size_t matched = 0;
        for (const auto spelling : names[role]) {
            if (matched) break;
            for (std::size_t c = 0; c < width[role]; ++c)
                for (const auto& [name, index] : named)
                    if (!have[c] && name.size() == 1 && (name[0] == spelling[c] || name[0] == spelling[c] - 'A' + 'a')) {
                        have[c] = true;
                        at[c] = index;
                        ++matched;
                    }
        }
        if (!matched || !have[0]) {
            // Unnamed parameters mean "skip this value", but a source with no names at all is read in order.
            const auto usable = named.empty() ? stride : static_cast<std::uint64_t>(named.size());
            for (std::size_t c = 0; c < width[role]; ++c) {
                have[c] = c < usable;
                at[c] = named.empty() ? c : have[c] ? named[c].second : 0;
            }
        }
        if (role == position && !have[1]) Reject("unsupported_variant", "The vertex positions have fewer than two components.");
        std::uint64_t reach = 0;
        for (std::size_t c = 0; c < width[role]; ++c)
            if (have[c]) reach = std::max(reach, at[c]);
        const auto declared = unsignedAttribute(accessor, "count", 0x7fffffff);
        const std::uint64_t available = values.size() > offset + reach ? (values.size() - offset - reach - 1) / stride + 1 : 0;
        const auto count = std::min(declared, available);
        if (declared != 0x7fffffff && count != declared) ++counts_.countMismatch;
        spend(count * width[role]);
        if (role == position && !have[2]) counts_.flatPositions += count;

        Slot slot;
        slot.count = static_cast<std::uint32_t>(count);
        slot.base = static_cast<std::uint32_t>((role == position ? geometry.positions.size() : geometry.attributes[role - 1].size()) / width[role]);
        for (std::uint64_t i = 0; i < count; ++i)
            for (std::size_t c = 0; c < width[role]; ++c) {
                const double fallback = role == color && c == 3 ? 1 : 0;
                double value = have[c] ? values[static_cast<std::size_t>(offset + i * stride + at[c])] : fallback;
                if (role == position) {
                    geometry.positions.push_back(value);
                    continue;
                }
                if (!std::isfinite(Narrow(value))) {
                    ++counts_.replaced;
                    value = fallback;
                }
                if (role == color) {
                    if (value < 0 || value > 1) ++counts_.colorsClamped;
                    value = std::round(std::clamp(value, 0.0, 1.0) * 255);
                }
                geometry.attributes[role - 1].push_back(Narrow(value));
            }
        return entry->second = slot;
    }

    struct Inputs {
        std::array<Slot, roles> slots;
        std::uint32_t stride = 1;
    };
    static std::optional<Role> roleOf(Text semantic) {
        if (semantic == "POSITION") return position;
        if (semantic == "NORMAL") return normal;
        if (semantic == "TEXCOORD" || semantic == "UV") return texcoord;
        if (semantic == "COLOR") return color;
        return std::nullopt;
    }
    std::uint32_t sourceOf(std::uint32_t input, const Ids& siblings) {
        const auto url = doc_.attribute(input, "source");
        const Text id = url ? xml::Trim(*url) : Text{};
        if (const auto found = siblings.find(id.starts_with('#') ? id.substr(1) : id); found != siblings.end()) return found->second;
        const auto source = resolve(sources_, url);
        if (source == none) Reject("unsupported_variant", "Mesh data of the document is in another file.");
        return source;
    }
    // Which source feeds each role: set 0, otherwise the lowest set; the primitive before the vertices.
    Inputs inputs(Geometry& geometry, std::uint32_t primitive, const Ids& siblings) {
        struct Choice {
            std::uint32_t input = none, offset = 0;
            std::uint64_t set = 0;
        };
        std::array<Choice, roles> choices;
        Inputs result;
        std::uint32_t vertices = none, vertexOffset = 0, seen = 0;
        const auto offer = [&](Role role, Choice candidate) {
            if (choices[role].input != none) {
                ++counts_.extraSets;
                if (choices[role].set <= candidate.set) return;
            }
            choices[role] = candidate;
        };
        for (auto e = doc_.child(primitive, "input"); e != none; e = doc_.sibling(e, "input")) {
            if (++seen > 256) Reject("limit_exceeded", "A mesh primitive has more inputs than this conversion admits.");
            const auto offset = static_cast<std::uint32_t>(unsignedAttribute(e, "offset", 0));
            if (offset > 255) Reject("limit_exceeded", "A mesh primitive has more inputs than this conversion admits.");
            result.stride = std::max(result.stride, offset + 1);
            const auto semantic = doc_.attribute(e, "semantic").value_or("");
            if (semantic == "VERTEX") {
                const auto url = doc_.attribute(e, "source").value_or("");
                const Text id = xml::Trim(url);
                if (const auto found = vertices_.find(id.starts_with('#') ? id.substr(1) : id); found != vertices_.end()) {
                    vertices = found->second;
                } else if (vertices_.size() == 1) { // a mesh has exactly one, so a wrong name for it is harmless
                    vertices = vertices_.begin()->second;
                    ++counts_.repairedVertices;
                }
                if (vertices == none) Reject("broken_reference", "A mesh primitive refers to vertices that its mesh does not contain.");
                vertexOffset = offset;
            } else if (const auto role = roleOf(semantic)) {
                offer(*role, {e, offset, unsignedAttribute(e, "set", 0)});
            } else {
                ++counts_.unusedInputs;
            }
        }
        if (vertices != none) {
            std::array<bool, roles> direct{};
            for (std::size_t r = 0; r < roles; ++r) direct[r] = choices[r].input != none;
            seen = 0;
            for (auto e = doc_.child(vertices, "input"); e != none; e = doc_.sibling(e, "input")) {
                if (++seen > 32) Reject("limit_exceeded", "The mesh vertices have more inputs than this conversion admits.");
                const auto role = roleOf(doc_.attribute(e, "semantic").value_or(""));
                if (!role) ++counts_.unusedInputs;
                else if (direct[*role]) ++counts_.extraSets;
                else offer(*role, {e, vertexOffset, unsignedAttribute(e, "set", 0)});
            }
        }
        if (choices[position].input == none) Reject("unsupported_variant", "A mesh primitive has no vertex positions.");
        for (std::size_t r = 0; r < roles; ++r) {
            if (choices[r].input == none) continue;
            result.slots[r] = pool(geometry, sourceOf(choices[r].input, siblings), static_cast<Role>(r));
            result.slots[r].offset = choices[r].offset;
        }
        return result;
    }

    // Reads one tuple of indices; false at the end of the list.
    static bool tuple(Tokens& tokens, const Inputs& inputs, Corner& corner) {
        std::array<std::int64_t, 256> row;
        Text token;
        for (std::uint32_t i = 0; i < inputs.stride; ++i) {
            if (!tokens.next(token)) {
                if (i == 0) return false;
                Reject("size_mismatch", "An index list ends inside a vertex.");
            }
            row[i] = Integer(token);
        }
        for (std::size_t r = 0; r < roles; ++r) {
            const auto& slot = inputs.slots[r];
            corner[r] = none;
            if (slot.offset == none) continue;
            const auto value = row[slot.offset];
            if (value < 0 || value >= slot.count) Reject("index_range", "A mesh index refers to a value that does not exist.");
            corner[r] = slot.base + static_cast<std::uint32_t>(value);
        }
        return true;
    }
    void triangle(std::vector<std::uint32_t>& triangles, std::size_t a, std::size_t b, std::size_t c) const {
        if (triangles.size() / 3 >= limits_.maximumTriangles) Reject("limit_exceeded", "The document has more triangles than this conversion admits.");
        for (const auto i : {a, b, c}) triangles.push_back(static_cast<std::uint32_t>(i));
    }
    void push(std::vector<Corner>& corners, const Corner& corner) const {
        if (corners.size() / 3 >= limits_.maximumTriangles) Reject("limit_exceeded", "The document has more triangle corners than this conversion admits.");
        corners.push_back(corner);
    }
    // A polygon whose corners start at `first`: a fan around its first corner.
    void polygon(std::vector<Corner>& corners, std::vector<std::uint32_t>& triangles, std::size_t first) {
        const auto count = corners.size() - first;
        if (count < 3) {
            ++counts_.smallPolygons;
            corners.resize(first);
            return;
        }
        if (count > 3) ++counts_.polygons;
        for (std::size_t i = 1; i + 1 < count; ++i) triangle(triangles, first, first + i, first + i + 1);
    }

    void primitive(Geometry& geometry, std::uint32_t e, Text kind, const Ids& siblings,
                   std::vector<Corner>& corners, std::vector<std::uint32_t>& triangles) {
        const auto firstList = doc_.child(e, "p");
        if (kind == "polygons" && doc_.child(e, "ph") != none) Reject("unsupported_variant", "Polygons with holes are not read.");
        if (firstList == none) {
            if (kind == "polylist" && doc_.child(e, "vcount") != none) {
                std::string empty;
                if (!xml::Trim(doc_.text(doc_.child(e, "vcount"), empty)).empty()) Reject("size_mismatch", "A polygon list has no indices.");
            }
            mismatch(e, 0);
            return;
        }
        const auto in = inputs(geometry, e, siblings);
        std::string storage;
        Corner corner;
        std::uint64_t found = 0;
        if (kind == "polylist") {
            std::string countStorage;
            const auto vcount = doc_.child(e, "vcount");
            if (doc_.sibling(firstList, "p") != none) Reject("invalid_syntax", "A polygon list has more than one index list.");
            Tokens sizes(vcount == none ? Text{} : doc_.text(vcount, countStorage)), indices(doc_.text(firstList, storage));
            for (Text token; sizes.next(token); ++found) {
                const auto size = Integer(token);
                if (size < 0) Reject("invalid_syntax", "A polygon has a negative number of corners.");
                const auto first = corners.size();
                for (std::int64_t i = 0; i < size; ++i) {
                    if (!tuple(indices, in, corner)) Reject("size_mismatch", "A polygon list has fewer indices than its vertex counts need.");
                    push(corners, corner);
                }
                polygon(corners, triangles, first);
            }
            if (tuple(indices, in, corner)) Reject("size_mismatch", "A polygon list has more indices than its vertex counts need.");
        } else {
            for (auto p = firstList; p != none; p = doc_.sibling(p, "p")) {
                Tokens indices(doc_.text(p, storage));
                const auto first = corners.size();
                while (tuple(indices, in, corner)) push(corners, corner);
                const auto count = corners.size() - first;
                if (kind == "triangles") {
                    if (count % 3) Reject("size_mismatch", "A triangle list does not have three corners per triangle.");
                    for (std::size_t i = 0; i < count; i += 3) triangle(triangles, first + i, first + i + 1, first + i + 2);
                    found += count / 3;
                    continue;
                }
                ++found;
                if (kind == "polygons") {
                    polygon(corners, triangles, first);
                    continue;
                }
                if (count < 3) {
                    ++counts_.smallPolygons;
                    corners.resize(first);
                    continue;
                }
                for (std::size_t i = 0; i + 2 < count; ++i) {
                    const bool fan = kind == "trifans";
                    std::size_t a = fan ? first : first + i, b = first + i + 1;
                    const std::size_t c = b + 1;
                    if (!fan && i % 2) std::swap(a, b);
                    // Strips repeat vertices to jump; those triangles have no area.
                    if (corners[a][position] == corners[b][position] || corners[b][position] == corners[c][position]
                        || corners[a][position] == corners[c][position]) {
                        ++counts_.degenerateStrip;
                        continue;
                    }
                    triangle(triangles, a, b, c);
                }
            }
        }
        mismatch(e, found);
    }

    Geometry load(std::uint32_t e) {
        Geometry geometry;
        pooled_.clear();
        vertices_.clear();
        auto body = doc_.child(e, "mesh");
        if (body == none) body = doc_.child(e, "convex_mesh");
        if (body == none || doc_.attribute(body, "convex_hull_of")) {
            ++counts_.unsupportedGeometry;
            return geometry;
        }
        Ids siblings;
        for (auto s = doc_.child(body, "source"); s != none; s = doc_.sibling(s, "source"))
            if (auto id = doc_.attribute(s, "id")) siblings.emplace(std::string(xml::Trim(*id)), s);
        for (auto v = doc_.child(body, "vertices"); v != none; v = doc_.sibling(v, "vertices"))
            vertices_.emplace(std::string(xml::Trim(doc_.attribute(v, "id").value_or(""))), v);
        std::vector<Corner> corners;
        for (auto p = doc_.at(body).firstChild; p != none; p = doc_.at(p).next) {
            const auto name = doc_.name(p);
            if (name == "triangles" || name == "polylist" || name == "polygons" || name == "tristrips" || name == "trifans")
                primitive(geometry, p, name, siblings, corners, geometry.triangles);
            else if (name == "lines" || name == "linestrips") ++counts_.lines;
        }
        if (geometry.triangles.empty()) {
            ++counts_.emptyGeometry;
            return geometry;
        }
        unify(geometry, corners);
        return geometry;
    }
    // Distinct corners become vertices, in order of first appearance.
    void unify(Geometry& geometry, const std::vector<Corner>& corners) {
        std::vector<bool> used(corners.size(), false);
        for (const auto i : geometry.triangles) used[i] = true;
        std::vector<std::uint32_t> order;
        order.reserve(corners.size());
        for (std::uint32_t i = 0; i < corners.size(); ++i)
            if (used[i]) order.push_back(i);
        std::sort(order.begin(), order.end(), [&](std::uint32_t a, std::uint32_t b) {
            return corners[a] != corners[b] ? corners[a] < corners[b] : a < b;
        });
        std::vector<std::uint32_t> remap(corners.size(), none);
        std::uint64_t positions = 0;
        for (std::size_t i = 0, first = 0; i < order.size(); ++i) {
            if (i == 0 || corners[order[i]][position] != corners[order[i - 1]][position]) ++positions;
            if (corners[order[i]] != corners[order[first]]) first = i;
            remap[order[i]] = order[first]; // the earliest equal corner
        }
        counts_.unreferenced += geometry.positions.size() / 3 - positions;
        for (std::uint32_t i = 0; i < corners.size(); ++i) {
            if (remap[i] == none) continue;
            if (remap[i] == i) {
                remap[i] = static_cast<std::uint32_t>(geometry.vertices.size());
                geometry.vertices.push_back(corners[i]);
            } else {
                remap[i] = remap[remap[i]];
            }
        }
        for (auto& i : geometry.triangles) i = remap[i];
    }

    // --- Result ---

    void emit() {
        Geometry geometry;
        std::uint32_t current = none;
        for (const auto& instance : instances_) {
            if (instance.geometry != current) {
                geometry = {};
                geometry = load(instance.geometry);
                current = instance.geometry;
            }
            if (!geometry.triangles.empty()) append(geometry, instance.matrix);
        }
    }
    void append(const Geometry& geometry, const Affine& matrix) {
        auto& out = result_.mesh;
        const auto before = out.vertexCount(), after = before + geometry.vertices.size();
        if (after > limits_.maximumVertices || out.triangleCount() + geometry.triangles.size() / 3 > limits_.maximumTriangles)
            Reject("limit_exceeded", "The scene has more vertices or triangles than this conversion admits.");
        ++placed_;
        const auto& m = matrix.m;
        const bool identity = matrix == Affine{};
        // Normals transform by the cofactors (the inverse transpose without the division).
        const Vector r0{m[0], m[1], m[2]}, r1{m[4], m[5], m[6]}, r2{m[8], m[9], m[10]};
        const Vector c0 = Cross(r1, r2), c1 = Cross(r2, r0), c2 = Cross(r0, r1);
        const double determinant = r0[0] * c0[0] + r0[1] * c0[1] + r0[2] * c0[2];
        const double sign = determinant < 0 ? -1 : 1;

        for (const auto& corner : geometry.vertices) {
            const auto* p = &geometry.positions[std::size_t{corner[position]} * 3];
            for (std::size_t i = 0; i < 3; ++i) {
                const float value = Narrow(identity ? p[i] : m[i * 4] * p[0] + m[i * 4 + 1] * p[1] + m[i * 4 + 2] * p[2] + m[i * 4 + 3]);
                if (!std::isfinite(value)) Reject("non_finite_coordinate", "A vertex position is not a finite single-precision number.");
                out.positions.push_back(value);
            }
        }
        const std::array<std::vector<float>*, 2> targets{&out.normals, &out.uvs};
        for (const Role role : {normal, texcoord}) {
            auto& target = *targets[role - 1];
            const auto components = width[role];
            // Every vertex of a primitive with the role has it, so looking at all of them is exact.
            const bool present = std::any_of(geometry.vertices.begin(), geometry.vertices.end(), [&](const Corner& c) { return c[role] != none; });
            if (target.empty() && !present) continue;
            target.resize(before * components, absent);
            for (const auto& corner : geometry.vertices) {
                if (corner[role] == none) {
                    for (std::size_t i = 0; i < components; ++i) target.push_back(absent);
                    continue;
                }
                const auto* v = &geometry.attributes[role - 1][std::size_t{corner[role]} * components];
                if (role == texcoord || identity) {
                    for (std::size_t i = 0; i < components; ++i) target.push_back(v[i]);
                    continue;
                }
                // c0, c1 and c2 are the rows of the cofactor matrix.
                const Vector n{sign * (c0[0] * v[0] + c0[1] * v[1] + c0[2] * v[2]), sign * (c1[0] * v[0] + c1[1] * v[1] + c1[2] * v[2]),
                     sign * (c2[0] * v[0] + c2[1] * v[1] + c2[2] * v[2])};
                for (const auto component : Unit(n)) target.push_back(Narrow(component));
            }
        }
        const bool colored = std::any_of(geometry.vertices.begin(), geometry.vertices.end(), [](const Corner& c) { return c[color] != none; });
        if (colored || !out.colors.empty()) {
            if (out.colors.empty()) uncolored_ += before;
            out.colors.resize(before * 4, 255);
            for (const auto& corner : geometry.vertices) {
                if (corner[color] == none) ++uncolored_;
                for (std::size_t i = 0; i < 4; ++i)
                    out.colors.push_back(corner[color] == none ? std::uint8_t{255}
                                                               : static_cast<std::uint8_t>(geometry.attributes[color - 1][std::size_t{corner[color]} * 4 + i]));
            }
        }
        // A mirrored instance keeps counter-clockwise front faces.
        if (determinant < 0) counts_.rewound += geometry.triangles.size() / 3;
        for (std::size_t i = 0; i < geometry.triangles.size(); i += 3)
            for (const std::size_t k : {std::size_t{0}, std::size_t{determinant < 0 ? 2u : 1u}, std::size_t{determinant < 0 ? 1u : 2u}})
                out.triangles.push_back(static_cast<std::uint32_t>(before) + geometry.triangles[i + k]);
    }
    // Vertices without a normal get the area-weighted one of their triangles.
    std::uint64_t completeNormals() {
        auto& out = result_.mesh;
        std::uint64_t computed = 0;
        for (std::size_t v = 0; v < out.normals.size(); v += 3)
            if (std::isnan(out.normals[v])) ++computed;
        if (!computed) return 0;
        std::vector<double> sums(out.normals.size(), 0.0);
        for (std::size_t t = 0; t < out.triangles.size(); t += 3) {
            std::array<Vector, 3> p;
            for (std::size_t c = 0; c < 3; ++c)
                for (std::size_t k = 0; k < 3; ++k) p[c][k] = out.positions[std::size_t{out.triangles[t + c]} * 3 + k];
            const auto n = Cross({p[1][0] - p[0][0], p[1][1] - p[0][1], p[1][2] - p[0][2]}, {p[2][0] - p[0][0], p[2][1] - p[0][1], p[2][2] - p[0][2]});
            for (std::size_t c = 0; c < 3; ++c)
                for (std::size_t k = 0; k < 3; ++k) sums[std::size_t{out.triangles[t + c]} * 3 + k] += n[k];
        }
        for (std::size_t v = 0; v < out.normals.size(); v += 3) {
            if (!std::isnan(out.normals[v])) continue;
            const auto n = Unit({sums[v], sums[v + 1], sums[v + 2]});
            for (std::size_t k = 0; k < 3; ++k) out.normals[v + k] = Narrow(n[k]);
        }
        return computed;
    }
    // name, or id: printable, valid UTF-8, at most 200 bytes.
    std::string label(std::uint32_t e) {
        auto text = doc_.attribute(e, "name").value_or("");
        if (xml::Trim(text).empty()) text = doc_.attribute(e, "id").value_or("");
        return Clean(text);
    }
    static std::string Clean(Text text) {
        std::string clean;
        for (std::size_t i = 0; i < text.size();) {
            const auto c = static_cast<unsigned char>(text[i]);
            std::size_t length = c < 0x80 ? 1 : c >= 0xc2 && c < 0xe0 ? 2 : c >= 0xe0 && c < 0xf0 ? 3 : c >= 0xf0 && c < 0xf5 ? 4 : 0;
            for (std::size_t k = 1; k < length; ++k)
                if (i + k >= text.size() || (static_cast<unsigned char>(text[i + k]) & 0xc0) != 0x80) length = 0;
            if (clean.size() + std::max<std::size_t>(length, 1) > 200) break;
            if (length == 0) clean += '?';
            else if (length == 1) clean += c <= 0x20 || c == 0x7f ? ' ' : text[i];
            else clean += text.substr(i, length);
            i += std::max<std::size_t>(length, 1);
        }
        return std::string(xml::Trim(clean));
    }

    mesh::ReadResult finish() {
        auto& out = result_.mesh;
        if (out.triangles.empty()) {
            if (counts_.unsupportedGeometry)
                Reject("unsupported_variant", "The document has only splines, boundary representations or convex hulls, which are not read.");
            if (counts_.external) Reject("unsupported_variant", "The geometry of the document is in other files.");
            Reject("no_triangles", "The document has no triangles or polygons.");
        }
        const auto computedNormals = completeNormals();
        std::uint64_t missingUvs = 0;
        for (std::size_t i = 0; i < out.uvs.size(); i += 2)
            if (std::isnan(out.uvs[i])) {
                out.uvs[i] = out.uvs[i + 1] = 0;
                ++missingUvs;
            }
        out.name = ranks_.size() == 1 ? label(instances_.front().geometry) : sceneName_;
        if (auto failure = mesh::Validate(out)) throw xml::Rejected{std::move(*failure)};

        auto& report = result_.report;
        const auto add = [&](const char* name, std::string value) { report.emplace_back(name, std::move(value)); };
        const auto count = [&](const char* name, std::uint64_t value) {
            if (value) add(name, std::to_string(value));
        };
        const auto& system = systems_[systemOf_[0]];
        add("vertices", std::to_string(out.vertexCount()));
        add("triangles", std::to_string(out.triangleCount()));
        add("collada_version", version_.empty() ? "unknown" : Clean(version_));
        add("geometries", std::to_string(ranks_.size()));
        add("geometry_instances", std::to_string(placed_));
        add("up_axis", system.up == Axis::x ? "X_UP" : system.up == Axis::y ? "Y_UP" : "Z_UP");
        if (system.up != Axis::y) add("up_axis_converted", options_.convertUpAxis ? "true" : "false");
        char number[32];
        add("unit_meter", std::string(number, arken::number_text::ToChars(number, number + sizeof number, system.meter).ptr));
        if (const auto name = Clean(unitName_); !name.empty()) add("unit_name", name);
        if (fromLibrary_) add("scene_used", "false");
        count("visual_scenes_ignored", sceneCount_ > 1 ? sceneCount_ - 1 : 0);
        count("geometries_not_instanced", geometryOrder_.size() - ranks_.size());
        count("controllers_in_bind_pose", counts_.controllers);
        count("skins_reduced", counts_.skins);
        count("morphs_reduced", counts_.morphs);
        count("polygons_fan_triangulated", counts_.polygons);
        count("polygons_below_three_corners_dropped", counts_.smallPolygons);
        count("degenerate_strip_triangles_dropped", counts_.degenerateStrip);
        count("line_primitives_dropped", counts_.lines);
        count("geometries_unsupported", counts_.unsupportedGeometry);
        count("geometries_without_triangles", counts_.emptyGeometry);
        count("unreferenced_positions_dropped", counts_.unreferenced);
        count("inputs_ignored", counts_.unusedInputs);
        count("extra_attribute_sets_dropped", counts_.extraSets);
        count("normals_computed", computedNormals);
        count("texture_coordinates_missing", missingUvs);
        count("colors_missing", uncolored_);
        count("colors_clamped", counts_.colorsClamped);
        count("non_finite_attributes_replaced", counts_.replaced);
        count("flat_positions", counts_.flatPositions);
        count("triangles_rewound", counts_.rewound);
        count("nested_assets_applied", counts_.nestedAssets);
        count("asset_values_ignored", counts_.badAssets);
        count("lookats_without_direction", counts_.blindLookats);
        count("decimal_commas_read", counts_.commas);
        count("vertices_references_repaired", counts_.repairedVertices);
        count("array_references_repaired", counts_.repairedArrays);
        count("skew_transforms", counts_.skews);
        count("matrix_bottom_rows_ignored", counts_.projective);
        count("count_mismatches", counts_.countMismatch);
        count("duplicate_ids", counts_.duplicates);
        count("external_references_ignored", counts_.external);
        for (const auto& [name, value] : ignored_) count((std::string(name) + "_ignored").c_str(), value);
        return std::move(result_);
    }

    static constexpr float absent = std::numeric_limits<float>::quiet_NaN();
    const Options& options_;
    const Limits& limits_;
    xml::Document doc_;
    std::string version_, unitName_, sceneName_;
    std::vector<std::uint32_t> systemOf_; // element -> systems_
    std::vector<System> systems_;
    Ids geometries_, controllers_, nodes_, scenes_, sources_, arrays_;
    std::vector<std::uint32_t> geometryOrder_;
    std::uint32_t firstScene_ = none, sceneCount_ = 0;
    std::map<Text, std::uint64_t> ignored_;
    std::map<std::uint32_t, Affine> locals_;
    std::map<std::uint32_t, Controller> resolved_;
    std::map<std::uint32_t, std::uint32_t> ranks_;
    std::vector<Instance> instances_;
    std::map<std::uint32_t, std::uint32_t> targets_;        // scene element -> what its url names
    std::map<std::uint32_t, std::vector<double>> loaded_;   // arrays, read once
    Ids vertices_;                                          // of the current geometry
    std::map<std::pair<std::uint32_t, Role>, Slot> pooled_; // of the current geometry
    std::uint64_t steps_ = 0, floats_ = 0, placed_ = 0, uncolored_ = 0;
    bool fromLibrary_ = false;
    Counters counts_;
    mesh::ReadResult result_;
};
} // namespace

Limits BoundedBy(const arken::file_conversion::v1::registry::Limits& limits) noexcept {
    const auto common = mesh::BoundedBy(limits);
    Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumElements = std::min(bounded.maximumElements, limits.maximumModelBytes / 128);
    bounded.maximumFloats = std::min(bounded.maximumFloats, limits.maximumModelBytes / 16);
    bounded.maximumVertices = common.maximumVertices;
    bounded.maximumTriangles = std::min({bounded.maximumTriangles, common.maximumTriangles, limits.maximumModelBytes / 128});
    bounded.maximumSceneSteps = std::min(bounded.maximumSceneSteps, limits.maximumItems);
    return bounded;
}

mesh::ReadResult Read(std::span<const std::byte> source, const Options& options, const Limits& limits) {
    try {
        if (source.size() > limits.maximumSourceBytes) Reject("source_limit", "The source file is larger than this conversion admits.");
        if (source.size() >= 4 && source[0] == std::byte{'P'} && source[1] == std::byte{'K'} && source[2] == std::byte{3} && source[3] == std::byte{4})
            Reject("unsupported_variant", "This is a ZIP archive (.zae or .kmz); extract the .dae document from it first.");
        return Reader(source, options, limits).run();
    } catch (xml::Rejected& rejected) {
        mesh::ReadResult result;
        result.failure = std::move(rejected.failure);
        return result;
    }
}

// The root element is COLLADA (behind an XML declaration and comments).
bool Sniff(std::span<const std::byte> source) {
    std::string narrow;
    for (const auto b : source.first(std::min<std::size_t>(source.size(), 8192)))
        if (b != std::byte{0}) narrow += static_cast<char>(b); // UTF-16 reads as ASCII this way
    const auto at = narrow.find("COLLADA");
    if (at == std::string::npos || at == 0) return false;
    const Text before = Text(narrow).substr(0, at);
    const auto open = before.rfind('<');
    const auto start = before.find('<');
    if (start == Text::npos || start > 4 || open == Text::npos) return false;
    const auto prefix = before.substr(open + 1);
    return prefix.empty() || (prefix.back() == ':' && prefix.find_first_of(" \t\r\n>/") == Text::npos);
}
} // namespace arken::fmt::dae
