#pragma once
#include "arken_fmt_threemf_v1/threemf.hpp"

namespace arken::fmt::threemf::detail {
// Thrown inside the capsule only; Guard turns it into the returned failure.
struct Fail {
    mesh::Failure failure;
    Fail(std::string code, std::string message) : failure{std::move(code), std::move(message)} {}
};
template <class Result, class Work> [[nodiscard]] Result Guard(Work&& work) {
    try {
        return work();
    } catch (Fail& fail) {
        Result result;
        result.failure = std::move(fail.failure);
        return result;
    }
}
[[nodiscard]] inline std::string_view TextOf(Bytes b) noexcept { return {reinterpret_cast<const char*>(b.data()), b.size()}; }
[[nodiscard]] inline char Lower(char c) noexcept { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
[[nodiscard]] inline std::string Lowered(std::string_view text) {
    std::string out(text);
    for (auto& c : out) c = Lower(c);
    return out;
}
} // namespace arken::fmt::threemf::detail
