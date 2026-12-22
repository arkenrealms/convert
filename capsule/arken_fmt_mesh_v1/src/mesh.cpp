#include "common.hpp"
#include "arken_format_contract_v1/number_text.hpp"
#include <numeric>

namespace arken::fmt::mesh {
Limits BoundedBy(const arken::file_conversion::v1::registry::Limits& limits) noexcept {
    Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    // Indices are 32-bit and 0xffffffff is reserved.
    bounded.maximumVertices = std::min<std::uint64_t>(limits.maximumModelBytes / 2 / 36, 0xfffffffeu);
    bounded.maximumTriangles = std::min<std::uint64_t>(limits.maximumModelBytes / 2 / 36, 0xfffffffeu);
    return bounded;
}

std::optional<Failure> Validate(const Mesh& mesh) {
    const auto fail = [](std::string message) { return Failure{"invalid_mesh", std::move(message)}; };
    if (mesh.positions.empty()) return Failure{"empty_mesh", "The mesh has no vertices."};
    if (mesh.positions.size() % 3 || mesh.triangles.size() % 3) return fail("The mesh arrays are incomplete.");
    const std::uint64_t vertices = mesh.vertexCount();
    if (vertices >= detail::absent) return fail("The mesh has too many vertices for 32-bit indices.");
    if (!mesh.normals.empty() && mesh.normals.size() != vertices * 3) return fail("The mesh does not have one normal per vertex.");
    if (!mesh.uvs.empty() && mesh.uvs.size() != vertices * 2) return fail("The mesh does not have one texture coordinate per vertex.");
    if (!mesh.colors.empty() && mesh.colors.size() != vertices * 4) return fail("The mesh does not have one colour per vertex.");
    for (const auto* values : {&mesh.positions, &mesh.normals, &mesh.uvs})
        for (const float value : *values)
            if (!std::isfinite(value)) return fail("The mesh has a value that is not a finite number.");
    for (const auto index : mesh.triangles)
        if (index >= vertices) return fail("A triangle refers to a vertex that does not exist.");
    if (detail::CleanName(mesh.name) != mesh.name) return fail("The mesh name is too long or has control characters.");
    return std::nullopt;
}

std::vector<float> FaceNormals(const Mesh& mesh) {
    std::vector<float> normals;
    normals.reserve(mesh.triangles.size());
    for (std::size_t i = 0; i + 2 < mesh.triangles.size(); i += 3) {
        // Doubles: products of float differences neither overflow nor vanish.
        double p[3][3];
        for (std::size_t c = 0; c < 3; ++c)
            for (std::size_t k = 0; k < 3; ++k) p[c][k] = mesh.positions[std::size_t{mesh.triangles[i + c]} * 3 + k];
        double a[3], b[3];
        for (std::size_t k = 0; k < 3; ++k) {
            a[k] = p[1][k] - p[0][k];
            b[k] = p[2][k] - p[0][k];
        }
        const double n[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
        const double length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        for (const double value : n)
            normals.push_back(length > 0 && std::isfinite(length) ? static_cast<float>(value / length) + 0.0f : 0.0f);
    }
    return normals;
}

Weld WeldPositions(std::span<const float> positions) {
    Weld weld;
    const std::size_t count = positions.size() / 3;
    std::vector<std::uint32_t> order(count);
    std::iota(order.begin(), order.end(), 0u);
    const auto compare = [&](std::uint32_t a, std::uint32_t b) {
        for (std::size_t k = 0; k < 3; ++k) {
            const float x = positions[std::size_t{a} * 3 + k], y = positions[std::size_t{b} * 3 + k];
            if (x < y) return -1;
            if (y < x) return 1;
        }
        return 0;
    };
    std::sort(order.begin(), order.end(), [&](std::uint32_t a, std::uint32_t b) {
        const int c = compare(a, b);
        return c != 0 ? c < 0 : a < b;
    });
    // First the earliest equal vertex, then its number in order of appearance.
    weld.remap.resize(count);
    for (std::size_t i = 0, first = 0; i < count; ++i) {
        if (compare(order[first], order[i]) != 0) first = i;
        weld.remap[order[i]] = order[first];
    }
    std::uint32_t next = 0;
    for (std::size_t i = 0; i < count; ++i) {
        if (weld.remap[i] == i) {
            weld.remap[i] = next++;
            for (std::size_t k = 0; k < 3; ++k) weld.positions.push_back(positions[i * 3 + k]);
        } else {
            weld.remap[i] = weld.remap[weld.remap[i]]; // an earlier vertex, already renumbered
        }
    }
    return weld;
}

namespace detail {
bool EqualsIgnoreCase(std::string_view a, std::string_view b) noexcept {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return Lower(x) == Lower(y); });
}
float Narrow(double value) noexcept {
    if (std::isnan(value)) return std::numeric_limits<float>::quiet_NaN();
    if (std::fabs(value) > static_cast<double>(std::numeric_limits<float>::max()))
        return value > 0 ? std::numeric_limits<float>::infinity() : -std::numeric_limits<float>::infinity();
    return static_cast<float>(value);
}
bool ParseFloat(std::string_view token, float& out) noexcept {
    if (token.size() > 1 && token[0] == '+' && token[1] != '-' && token[1] != '+') token.remove_prefix(1);
    const auto* end = token.data() + token.size();
    const auto parsed = arken::number_text::FromChars(token.data(), end, out);
    if (parsed.ptr != end || parsed.ec == std::errc::invalid_argument) return false;
    if (parsed.ec == std::errc::result_out_of_range) {
        double wide = 0;
        if (arken::number_text::FromChars(token.data(), end, wide).ec == std::errc{}) {
            out = Narrow(wide);
        } else {
            // Beyond double as well: a negative exponent is a vanishing value, otherwise infinite.
            // (A value this small or large without an exponent needs 300 digits.)
            const auto exponent = token.find_first_of("eE");
            const bool small = exponent != std::string_view::npos ? token.substr(exponent + 1).starts_with('-')
                                                                  : token.find_first_of("123456789") > token.find('.');
            out = small ? 0.0f : std::numeric_limits<float>::infinity();
            if (token[0] == '-') out = -out;
        }
    }
    return true;
}
bool ParseInteger(std::string_view token, std::int64_t& out) noexcept {
    if (token.size() > 1 && token[0] == '+' && token[1] != '-') token.remove_prefix(1);
    const auto* end = token.data() + token.size();
    const auto parsed = std::from_chars(token.data(), end, out);
    return parsed.ec == std::errc{} && parsed.ptr == end;
}
bool FinishColors(const std::vector<float>& raw, const bool (&automatic)[4], std::vector<std::uint8_t>& out,
                  std::uint64_t& replaced) {
    bool bytes = false;
    for (std::size_t i = 0; i < raw.size(); ++i)
        if (automatic[i % 4] && std::isfinite(raw[i]) && raw[i] >= 2.0f) bytes = true;
    out.resize(raw.size());
    for (std::size_t i = 0; i < raw.size(); ++i) {
        float value = raw[i];
        out[i] = 255;
        if (value == absentColor) continue;
        if (std::isnan(value)) { ++replaced; continue; }
        if (!(bytes && automatic[i % 4])) value *= 255.0f;
        if (value < 0.0f || value > 255.0f) {
            ++replaced;
            value = value < 0.0f ? 0.0f : 255.0f;
        }
        out[i] = static_cast<std::uint8_t>(std::lround(value));
    }
    return bytes;
}
std::vector<Corner> Unify(const std::vector<Corner>& corners, std::vector<std::uint32_t>& indices) {
    auto distinct = corners;
    std::sort(distinct.begin(), distinct.end());
    distinct.erase(std::unique(distinct.begin(), distinct.end()), distinct.end());
    indices.resize(corners.size());
    for (std::size_t i = 0; i < corners.size(); ++i)
        indices[i] = static_cast<std::uint32_t>(std::lower_bound(distinct.begin(), distinct.end(), corners[i]) - distinct.begin());
    return distinct;
}
std::string CleanName(std::string_view name) {
    const auto unwanted = [](char c) { return static_cast<unsigned char>(c) <= 0x20 || c == 0x7f; };
    while (!name.empty() && unwanted(name.front())) name.remove_prefix(1);
    if (name.size() > 200) {
        std::size_t cut = 200;
        while (cut > 0 && (static_cast<unsigned char>(name[cut]) & 0xc0) == 0x80) --cut;
        name = name.substr(0, cut);
    }
    while (!name.empty() && unwanted(name.back())) name.remove_suffix(1);
    std::string clean(name);
    for (auto& c : clean)
        if (unwanted(c)) c = ' ';
    return clean;
}
ReadResult Finish(ReadResult&& result, const Limits& limits) {
    if (result.failure) return ReadFailure(std::move(result.failure->code), std::move(result.failure->message));
    if (result.mesh.vertexCount() > limits.maximumVertices || result.mesh.triangleCount() > limits.maximumTriangles)
        return ReadFailure("limit_exceeded", "The mesh has more vertices or triangles than this conversion admits.");
    if (auto failure = Validate(result.mesh)) return ReadFailure(std::move(failure->code), std::move(failure->message));
    Report report{{"vertices", std::to_string(result.mesh.vertexCount())}, {"triangles", std::to_string(result.mesh.triangleCount())}};
    report.insert(report.end(), std::make_move_iterator(result.report.begin()), std::make_move_iterator(result.report.end()));
    result.report = std::move(report);
    return std::move(result);
}
WriteResult Writer::take(Report report) {
    WriteResult result;
    if (full_) {
        result.failure = Failure{"output_limit", "The converted mesh is larger than this conversion admits."};
        return result;
    }
    result.bytes = std::move(bytes_);
    result.report = std::move(report);
    return result;
}
Report DropReport(const Mesh& mesh, Kept kept, bool markLossy) {
    Report report;
    bool lossy = false;
    const auto drop = [&](const char* name) {
        report.emplace_back(name, "true");
        lossy = true;
    };
    if (!kept.normals && !mesh.normals.empty()) drop("vertex_normals_dropped");
    if (!kept.uvs && !mesh.uvs.empty()) drop("texture_coordinates_dropped");
    if (!kept.colors && !mesh.colors.empty()) drop("vertex_colors_dropped");
    if (kept.colors && !kept.alpha) {
        std::uint64_t translucent = 0;
        for (std::size_t i = 3; i < mesh.colors.size(); i += 4) translucent += mesh.colors[i] != 255;
        AddCount(report, "vertex_alpha_dropped", translucent);
        lossy = lossy || translucent;
    }
    if (!kept.name && !mesh.name.empty()) report.emplace_back("name_dropped", "true");
    if (lossy && markLossy) report.emplace_back("lossy_output", "true");
    return report;
}
} // namespace detail
} // namespace arken::fmt::mesh
