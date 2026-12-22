#pragma once
#include "font.hpp"
#include "layout.hpp"

namespace arken::fmt::pdf::detail {
struct Matrix {
    double a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;
    // Applies *this first, then `next`.
    [[nodiscard]] Matrix then(const Matrix& next) const noexcept {
        return {a * next.a + b * next.c, a * next.b + b * next.d, c * next.a + d * next.c, c * next.b + d * next.d,
                e * next.a + f * next.c + next.e, e * next.b + f * next.d + next.f};
    }
};
struct PageBox { double x0 = 0, y0 = 0, x1 = 612, y1 = 792; int rotate = 0; };

// Runs page content for its text operators only.
class Interpreter {
public:
    explicit Interpreter(Document& document);
    [[nodiscard]] PageText page(const Object& page, const Object& resources, const PageBox& box);

private:
    struct State {
        Matrix ctm;
        std::shared_ptr<const Font> font;
        double size = 0, charSpace = 0, wordSpace = 0, scale = 1, leading = 0, rise = 0;
        int mode = 0;
    };
    struct Marked { bool hidden = false, actual = false; };
    void run(std::string_view content, const Object& resources, unsigned depth);
    void show(std::string_view bytes);
    void advance(double x, double y);
    void form(const Object& form, const Object& resources, unsigned depth);
    void annotations(const Object& page, const Matrix& base, const PageBox& box);
    void selectFont(const Object& resources, std::string_view name);
    void useFont(const Object& reference);
    void beginMarked(const std::vector<Object>& operands, bool properties, const Object& resources);
    void endMarked();
    void add(Glyph glyph, std::string_view text);
    [[nodiscard]] bool layerHidden(const Object& reference);
    [[nodiscard]] Object lookup(const Object& resources, std::string_view category, std::string_view name, bool resolved = true);
    [[nodiscard]] std::shared_ptr<const std::string> content(const Object& stream);
    void work(std::uint64_t amount);
    [[nodiscard]] bool fieldHasText(Object field);

    Document& document_;
    std::unordered_map<std::uint32_t, std::shared_ptr<const Font>> fonts_;
    std::size_t fontWeight_ = 0;
    std::unordered_map<std::uint32_t, std::shared_ptr<const std::string>> forms_;
    std::size_t formBytes_ = 0;
    std::unordered_map<std::uint32_t, bool> layers_; // optional content groups with an explicit state
    bool layersOnByDefault_ = true;
    std::uint64_t work_ = 0;
    double width_ = 612, height_ = 792;
    PageText text_;
    std::uint64_t pageGlyphs_ = 0;
    State state_;
    Matrix textMatrix_, lineMatrix_;
    std::vector<Marked> marked_;
    unsigned hidden_ = 0;
    unsigned actualDepth_ = 0; // open marked-content sequences inside (and including) an ActualText one
    std::string actualText_;
    Glyph actualGlyph_;
    bool actualSeen_ = false;
};
} // namespace arken::fmt::pdf::detail
