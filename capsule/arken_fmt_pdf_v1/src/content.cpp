#include "content.hpp"
#include <algorithm>
#include <cmath>

namespace arken::fmt::pdf::detail {
namespace {
double Number(const std::vector<Object>& operands, std::size_t fromEnd) {
    if (fromEnd >= operands.size()) return 0;
    const double v = operands[operands.size() - 1 - fromEnd].number();
    return std::isfinite(v) ? std::clamp(v, -1e9, 1e9) : 0;
}
Matrix SixNumbers(const std::vector<Object>& o) {
    return {Number(o, 5), Number(o, 4), Number(o, 3), Number(o, 2), Number(o, 1), Number(o, 0)};
}
// PDF text string (UTF-16BE or UTF-8 with a mark, otherwise PDFDocEncoding read as Latin-1).
std::string TextString(std::string_view s) {
    std::string out;
    if (s.substr(0, 2) == "\xfe\xff") {
        for (std::size_t i = 2; i + 1 < s.size(); i += 2) {
            const auto unit = [&](std::size_t k) { return static_cast<char32_t>(static_cast<unsigned char>(s[k]) << 8 | static_cast<unsigned char>(s[k + 1])); };
            char32_t u = unit(i);
            if (u >= 0xd800 && u < 0xdc00 && i + 3 < s.size() && unit(i + 2) >= 0xdc00 && unit(i + 2) < 0xe000) {
                u = 0x10000 + ((u - 0xd800) << 10) + (unit(i + 2) - 0xdc00);
                i += 2;
            }
            AppendUtf8(out, u);
        }
        return out;
    }
    if (s.substr(0, 3) == "\xef\xbb\xbf") s.remove_prefix(3); // re-encoded below only when not UTF-8
    else {
        for (const char c : s) AppendUtf8(out, static_cast<unsigned char>(c));
        return out;
    }
    // Validate UTF-8 so the model never holds malformed text.
    for (std::size_t i = 0; i < s.size();) {
        const auto lead = static_cast<unsigned char>(s[i]);
        const unsigned n = lead < 0x80 ? 1 : lead >= 0xc2 && lead < 0xe0 ? 2 : lead >= 0xe0 && lead < 0xf0 ? 3 : lead >= 0xf0 && lead < 0xf5 ? 4 : 0;
        char32_t u = n <= 1 ? lead : lead & (0xffu >> (n + 1));
        bool good = n != 0 && i + n <= s.size();
        for (unsigned k = 1; good && k < n; ++k) {
            const auto c = static_cast<unsigned char>(s[i + k]);
            good = (c & 0xc0) == 0x80;
            u = u << 6 | (c & 63u);
        }
        if (good && ((n == 3 && u < 0x800) || (n == 4 && u < 0x10000))) good = false;
        AppendUtf8(out, good ? u : 0xfffd);
        i += good ? n : 1;
    }
    return out;
}
}

Interpreter::Interpreter(Document& document) : document_(document) {
    const auto properties = document.get(document.catalog(), "OCProperties");
    const auto config = document.get(properties, "D");
    layersOnByDefault_ = !document.get(config, "BaseState").isName("OFF");
    for (const bool on : {true, false}) {
        const auto list = document.get(config, on ? "ON" : "OFF");
        for (const auto& item : list.items())
            if (item.is(Type::reference)) layers_[static_cast<std::uint32_t>(item.integer)] = on;
    }
}
void Interpreter::work(std::uint64_t amount) {
    work_ += amount;
    if (work_ > document_.limits().maximumOperators) Fail(Error::work_limit);
}
Object Interpreter::lookup(const Object& resources, std::string_view category, std::string_view name, bool resolved) {
    const auto dictionary = document_.get(resources, category);
    work(1 + (dictionary.entries().size() + resources.entries().size()) / 16);
    return resolved ? document_.get(dictionary, name) : dictionary.raw(name);
}
bool Interpreter::layerHidden(const Object& raw) {
    const auto off = [&](const Object& group) {
        if (!group.is(Type::reference)) return false;
        const auto it = layers_.find(static_cast<std::uint32_t>(group.integer));
        return it == layers_.end() ? !layersOnByDefault_ : !it->second;
    };
    const auto value = document_.resolve(raw);
    if (!value.isDict()) return false;
    if (!value.raw("Type").isName("OCMD")) return off(raw);
    const auto groups = document_.get(value, "OCGs");
    const auto list = groups.is(Type::array) ? groups.items() : groups.isDict() ? std::vector<Object>{value.raw("OCGs")} : std::vector<Object>{};
    work(list.size() / 4);
    const auto policy = document_.get(value, "P");
    if (list.empty()) return false;
    if (policy.isName("AllOn")) return std::any_of(list.begin(), list.end(), off);
    if (policy.isName("AnyOff")) return std::none_of(list.begin(), list.end(), off);
    if (policy.isName("AllOff")) return !std::all_of(list.begin(), list.end(), off);
    return std::all_of(list.begin(), list.end(), off);
}
std::shared_ptr<const std::string> Interpreter::content(const Object& stream) {
    const auto number = stream.payload->number;
    if (number)
        if (const auto it = forms_.find(number); it != forms_.end()) return it->second;
    auto data = std::make_shared<std::string>();
    switch (document_.stream(stream, *data)) {
        case Document::StreamStatus::ok: break;
        case Document::StreamStatus::unsupported: Fail(Error::unsupported_filter);
        default: Fail(Error::corrupt_stream);
    }
    if (number) {
        formBytes_ += data->size() + 64;
        if (formBytes_ > 32u * 1024 * 1024) {
            forms_.clear();
            formBytes_ = data->size() + 64;
        }
        forms_[number] = data;
    }
    return data;
}
PageText Interpreter::page(const Object& page, const Object& resources, const PageBox& box) {
    text_ = {};
    pageGlyphs_ = 0;
    const double w = box.x1 - box.x0, h = box.y1 - box.y0;
    Matrix base;
    switch (box.rotate) {
        case 90: base = {0, 1, 1, 0, -box.y0, -box.x0}; width_ = h; height_ = w; break;
        case 180: base = {-1, 0, 0, 1, box.x1, -box.y0}; width_ = w; height_ = h; break;
        case 270: base = {0, -1, -1, 0, box.y1, box.x1}; width_ = h; height_ = w; break;
        default: base = {1, 0, 0, -1, -box.x0, box.y1}; width_ = w; height_ = h; break;
    }
    const auto reset = [&] {
        state_ = {};
        state_.ctm = base;
        textMatrix_ = lineMatrix_ = {};
        marked_.clear();
        hidden_ = 0;
        actualDepth_ = 0;
        actualSeen_ = false;
    };
    reset();
    const auto contents = document_.get(page, "Contents");
    if (contents.is(Type::array)) {
        std::string all; // operators may be split between streams only at token boundaries
        for (const auto& item : contents.items()) {
            const auto part = document_.resolve(item);
            if (!part.is(Type::stream)) {
                ++document_.statistics().missingObjects;
                if (document_.statistics().repaired) Fail(Error::damaged_structure);
                continue;
            }
            all += *content(part);
            all += '\n';
            if (all.size() > document_.limits().maximumStreamBytes) Fail(Error::expansion_limit);
        }
        run(all, resources, 0);
    } else if (contents.is(Type::stream)) run(*content(contents), resources, 0);
    else if (!page.raw("Contents").is(Type::null)) {
        ++document_.statistics().missingObjects;
        if (document_.statistics().repaired) Fail(Error::damaged_structure);
    }
    while (!marked_.empty()) endMarked();
    reset();
    annotations(page, base, box);
    return std::move(text_);
}
void Interpreter::annotations(const Object& page, const Matrix& base, const PageBox&) {
    const auto list = document_.get(page, "Annots");
    for (const auto& item : list.items()) {
        work(8);
        const auto annotation = document_.resolve(item);
        if (!annotation.isDict()) continue;
        const auto flags = document_.get(annotation, "F").whole(0);
        const auto rectangle = document_.get(annotation, "Rect");
        if (rectangle.items().size() != 4) continue;
        double r[4];
        for (std::size_t i = 0; i < 4; ++i) {
            r[i] = document_.resolve(rectangle.items()[i]).number();
            if (!std::isfinite(r[i])) r[i] = 0;
        }
        if (r[0] > r[2]) std::swap(r[0], r[2]);
        if (r[1] > r[3]) std::swap(r[1], r[3]);
        const auto subtype = document_.get(annotation, "Subtype");
        if (subtype.isName("Link")) {
            const auto action = document_.get(annotation, "A");
            const auto uri = document_.get(action, "URI");
            if (uri.is(Type::string) && !uri.text().empty() && uri.text().size() <= 4096 && text_.links.size() < 4096) {
                work(uri.text().size() / 16);
                const double x0 = r[0] * base.a + r[1] * base.c + base.e, y0 = r[0] * base.b + r[1] * base.d + base.f;
                const double x1 = r[2] * base.a + r[3] * base.c + base.e, y1 = r[2] * base.b + r[3] * base.d + base.f;
                text_.links.push_back({std::min(x0, x1), std::min(y0, y1), std::max(x0, x1), std::max(y0, y1), TextString(uri.text())});
            }
        }
        if ((flags & (2 | 32)) || subtype.isName("Popup") || layerHidden(annotation.raw("OC"))) continue;
        const bool widget = subtype.isName("Widget");
        if (!widget && !subtype.isName("Link") && !subtype.isName("FreeText") && !document_.get(annotation, "Contents").text().empty()) ++document_.statistics().commentsDropped;
        auto appearance = document_.get(document_.get(annotation, "AP"), "N");
        if (appearance.is(Type::dictionary)) appearance = document_.get(appearance, document_.get(annotation, "AS").text());
        if (!appearance.is(Type::stream)) {
            if (widget && fieldHasText(annotation)) ++document_.statistics().fieldsWithoutAppearance;
            else if (subtype.isName("FreeText") && !document_.get(annotation, "Contents").text().empty()) ++document_.statistics().commentsDropped;
            continue;
        }
        // ISO 32000-1 12.5.5: the transformed form box is mapped onto the annotation rectangle.
        const auto boxArray = document_.get(appearance, "BBox"), matrixArray = document_.get(appearance, "Matrix");
        Matrix matrix;
        if (matrixArray.items().size() == 6) {
            std::vector<Object> numbers;
            for (const auto& n : matrixArray.items()) numbers.push_back(document_.resolve(n));
            matrix = SixNumbers(numbers);
        }
        double x0 = 1e30, y0 = 1e30, x1 = -1e30, y1 = -1e30;
        if (boxArray.items().size() != 4) continue;
        double b[4];
        for (std::size_t i = 0; i < 4; ++i) b[i] = std::clamp(document_.resolve(boxArray.items()[i]).number(), -1e9, 1e9);
        for (int corner = 0; corner < 4; ++corner) {
            const double px = b[(corner & 1) ? 2 : 0], py = b[(corner & 2) ? 3 : 1];
            const double tx = px * matrix.a + py * matrix.c + matrix.e, ty = px * matrix.b + py * matrix.d + matrix.f;
            x0 = std::min(x0, tx); x1 = std::max(x1, tx);
            y0 = std::min(y0, ty); y1 = std::max(y1, ty);
        }
        if (!(x1 > x0) || !(y1 > y0)) continue;
        const double sx = (r[2] - r[0]) / (x1 - x0), sy = (r[3] - r[1]) / (y1 - y0);
        const auto before = pageGlyphs_;
        state_ = {};
        state_.ctm = Matrix{sx, 0, 0, sy, r[0] - x0 * sx, r[1] - y0 * sy}.then(base);
        form(appearance, {}, 1);
        while (!marked_.empty()) endMarked();
        if (pageGlyphs_ != before) ++document_.statistics().annotationsRead;
    }
}
// A text or choice field with a value; both may be inherited from the parent field.
bool Interpreter::fieldHasText(Object field) {
    Object type, value;
    for (int level = 0; level < 16 && field.isDict(); ++level) {
        if (type.is(Type::null)) type = document_.get(field, "FT");
        if (value.is(Type::null)) value = document_.get(field, "V");
        field = document_.get(field, "Parent");
    }
    if (type.isName("Btn") || type.isName("Sig")) return false;
    return value.is(Type::stream) || (value.is(Type::string) && !value.text().empty()) || !value.items().empty();
}
void Interpreter::form(const Object& object, const Object& resources, unsigned depth) {
    if (depth > document_.limits().maximumFormDepth) { ++document_.statistics().contentIssues; return; }
    const bool concealed = !object.raw("OC").is(Type::null) && layerHidden(object.raw("OC"));
    if (concealed) ++hidden_;
    const auto saved = state_;
    const auto savedText = textMatrix_, savedLine = lineMatrix_;
    const auto matrix = document_.get(object, "Matrix");
    if (matrix.items().size() == 6) {
        std::vector<Object> numbers;
        for (const auto& n : matrix.items()) numbers.push_back(document_.resolve(n));
        state_.ctm = SixNumbers(numbers).then(state_.ctm);
    }
    const auto own = document_.get(object, "Resources");
    const auto data = content(object);
    run(*data, own.isDict() ? own : resources, depth);
    state_ = saved;
    textMatrix_ = savedText;
    lineMatrix_ = savedLine;
    if (concealed) --hidden_;
}
void Interpreter::useFont(const Object& reference) {
    if (reference.is(Type::reference)) {
        const auto number = static_cast<std::uint32_t>(reference.integer);
        if (const auto it = fonts_.find(number); it != fonts_.end()) { state_.font = it->second; return; }
        const auto dictionary = document_.resolve(reference);
        work(1000);
        state_.font = dictionary.isDict() ? Font::load(dictionary, document_) : nullptr;
        if (state_.font) fontWeight_ += state_.font->weight();
        if (fontWeight_ > 4096) { fonts_.clear(); fontWeight_ = 0; }
        fonts_[number] = state_.font;
        return;
    }
    work(1000);
    state_.font = reference.isDict() ? Font::load(reference, document_) : nullptr;
}
void Interpreter::selectFont(const Object& resources, std::string_view name) {
    useFont(lookup(resources, "Font", name, false));
}
void Interpreter::advance(double x, double y) {
    textMatrix_.e += x * textMatrix_.a + y * textMatrix_.c;
    textMatrix_.f += x * textMatrix_.b + y * textMatrix_.d;
}
void Interpreter::add(Glyph glyph, std::string_view text) {
    glyph.textAt = static_cast<std::uint32_t>(text_.text.size());
    glyph.textSize = static_cast<std::uint32_t>(text.size());
    text_.text += text;
    if (text_.text.size() > document_.limits().maximumTextBytes) Fail(Error::text_limit);
    text_.glyphs.push_back(glyph);
}
void Interpreter::show(std::string_view bytes) {
    auto& statistics = document_.statistics();
    if (!state_.font) {
        work(1 + bytes.size());
        statistics.unmappedGlyphs += bytes.size();
        ++statistics.fontProblems;
        return;
    }
    const auto& font = *state_.font;
    std::string text, clean;
    while (!bytes.empty()) {
        const auto code = font.next(bytes, text);
        work(font.codeCost() + text.size() / 4);
        bytes.remove_prefix(code.length);
        const Matrix local{state_.size * state_.scale, 0, 0, state_.size, 0, state_.rise};
        const auto m = local.then(textMatrix_).then(state_.ctm);
        Glyph glyph;
        glyph.x = m.e;
        glyph.y = m.f;
        glyph.bold = font.bold;
        glyph.italic = font.italic;
        double tx = 0, ty = 0;
        // Character spacing belongs to the advance: letterspaced text is not a row of words.
        const double spacing = std::fabs(state_.size) > 1e-9 ? state_.charSpace / state_.size : 0;
        double ux = m.a, uy = m.b, size = std::hypot(m.c, m.d) * font.sizeFactor;
        if (font.vertical()) {
            glyph.vertical = true;
            const double along = code.width + spacing;
            glyph.dx = m.c * along;
            glyph.dy = m.d * along;
            ux = -m.c;
            uy = -m.d;
            size = std::hypot(m.a, m.b);
            ty = code.width * state_.size + state_.charSpace + (code.space ? state_.wordSpace : 0);
        } else {
            glyph.dx = m.a * (code.width + spacing);
            glyph.dy = m.b * (code.width + spacing);
            tx = (code.width * state_.size + state_.charSpace + (code.space ? state_.wordSpace : 0)) * state_.scale;
        }
        advance(tx, ty);
        if (code.mapping == Mapping::unmapped || code.mapping == Mapping::unmappedPredefined) text = "\xef\xbf\xbd";
        const double length = std::hypot(ux, uy);
        const double cx = glyph.x + glyph.dx / 2, cy = glyph.y + glyph.dy / 2;
        const bool usable = std::isfinite(cx) && std::isfinite(cy) && std::isfinite(length) && std::isfinite(size) && length > 1e-9 && size > 1e-6 && size < 1e7;
        const double slack = usable ? std::min(size, 20.0) : 0;
        if (!usable || cx < -slack || cy < -slack || cx > width_ + slack || cy > height_ + slack) { ++statistics.outsidePageGlyphs; continue; }
        if (hidden_) { ++statistics.hiddenLayerGlyphs; continue; }
        glyph.ux = static_cast<float>(ux / length);
        glyph.uy = static_cast<float>(uy / length);
        glyph.size = static_cast<float>(size);
        if (++pageGlyphs_ > document_.limits().maximumPageGlyphs) Fail(Error::text_limit);
        if (statistics.glyphs + statistics.unmappedGlyphs > document_.limits().maximumGlyphs) Fail(Error::text_limit);
        if (state_.mode == 3 || state_.mode == 7) ++statistics.invisibleGlyphs;
        if (actualDepth_) {
            // The replacement text stands for every glyph of the sequence.
            if (!actualSeen_) { actualGlyph_ = glyph; actualSeen_ = true; }
            else {
                const double along = (glyph.x + glyph.dx - actualGlyph_.x) * actualGlyph_.ux + (glyph.y + glyph.dy - actualGlyph_.y) * actualGlyph_.uy;
                const double have = actualGlyph_.dx * actualGlyph_.ux + actualGlyph_.dy * actualGlyph_.uy;
                if (along > have) { actualGlyph_.dx = along * actualGlyph_.ux; actualGlyph_.dy = along * actualGlyph_.uy; }
            }
            ++statistics.glyphs;
            continue;
        }
        switch (code.mapping) {
            case Mapping::unmappedPredefined: ++statistics.unmappedPredefinedCMap; [[fallthrough]];
            case Mapping::unmapped: ++statistics.unmappedGlyphs; break;
            case Mapping::assumed: ++statistics.assumedEncodingGlyphs; ++statistics.glyphs; break;
            case Mapping::fontTable: ++statistics.fontTableGlyphs; [[fallthrough]];
            case Mapping::mapped: ++statistics.glyphs; break;
        }
        // Whitespace separates words; other control characters carry no text.
        bool blank = true;
        clean.clear();
        for (std::size_t i = 0; i < text.size(); ++i) {
            const auto c = static_cast<unsigned char>(text[i]);
            const auto following = i + 1 < text.size() ? static_cast<unsigned char>(text[i + 1]) : 0u;
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') clean.push_back(' ');
            else if (c == 0xc2 && following == 0xa0) { clean.push_back(' '); ++i; }
            else if (c == 0xe2 && following == 0x80 && i + 2 < text.size() && static_cast<unsigned char>(text[i + 2]) >= 0x80 && static_cast<unsigned char>(text[i + 2]) <= 0x8a) { clean.push_back(' '); i += 2; }
            else if (text.compare(i, 3, "\xe2\x80\xaf") == 0 || text.compare(i, 3, "\xe2\x81\x9f") == 0 || text.compare(i, 3, "\xe3\x80\x80") == 0) { clean.push_back(' '); i += 2; }
            else if (c < 0x20 || c == 0x7f) ++statistics.controlCharacters;
            else if (c == 0xc2 && following >= 0x80 && following < 0xa0) { ++statistics.controlCharacters; ++i; }
            else { clean.push_back(text[i]); blank = false; }
        }
        if (text.empty() && !text_.glyphs.empty()) { // part of the cluster before it: only its width counts
            auto& last = text_.glyphs.back();
            if (!last.spaceAfter && std::hypot(glyph.x - last.x - last.dx, glyph.y - last.y - last.dy) < 0.05 * size) { last.dx += glyph.dx; last.dy += glyph.dy; }
            continue;
        }
        if (blank) {
            if (!clean.empty() && !text_.glyphs.empty()) {
                auto& last = text_.glyphs.back();
                const double gap = std::hypot(glyph.x - last.x - last.dx, glyph.y - last.y - last.dy);
                const double before = std::hypot(last.x - glyph.x - glyph.dx, last.y - glyph.y - glyph.dy);
                // A space whose advance is cancelled (negative spacing) is not visible.
                const bool visible = font.vertical() || tx * state_.size * state_.scale > 0.03 * state_.size * state_.size * state_.scale * state_.scale;
                // Right-to-left text placed in logical order has its spaces on the other side.
                if (before < gap && before < last.size && visible) last.spaceBefore = true;
                else if (gap < last.size && visible) last.spaceAfter = true;
            }
            continue;
        }
        while (!clean.empty() && clean.back() == ' ') { clean.pop_back(); glyph.spaceAfter = true; }
        add(glyph, clean);
    }
}
void Interpreter::beginMarked(const std::vector<Object>& operands, bool properties, const Object& resources) {
    Marked marked;
    if (properties && operands.size() >= 2) {
        const auto& tag = operands[operands.size() - 2];
        const auto& argument = operands.back();
        const auto raw = argument.is(Type::name) ? lookup(resources, "Properties", argument.text(), false) : argument;
        if (tag.isName("OC")) marked.hidden = layerHidden(raw);
        else {
            const auto dictionary = document_.resolve(raw);
            const auto actual = document_.get(dictionary, "ActualText");
            if (actual.is(Type::string) && actual.text().size() <= 65536 && !actualDepth_) {
                marked.actual = true;
                work(actual.text().size() / 4);
                actualText_ = TextString(actual.text());
                actualSeen_ = false;
            }
        }
    }
    if (marked_.size() >= 100'000) Fail(Error::nesting_limit);
    if (marked.hidden) ++hidden_;
    if (marked.actual || actualDepth_) ++actualDepth_;
    marked_.push_back(marked);
}
void Interpreter::endMarked() {
    if (marked_.empty()) return;
    const auto marked = marked_.back();
    marked_.pop_back();
    if (marked.hidden) --hidden_;
    if (actualDepth_) --actualDepth_;
    if (!marked.actual || !actualSeen_) return;
    actualSeen_ = false;
    std::string clean;
    for (const char c : actualText_) {
        if (c == '\n' || c == '\r' || c == '\t') clean.push_back(' ');
        else if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) ++document_.statistics().controlCharacters;
        else clean.push_back(c);
    }
    if (clean.find_first_not_of(' ') == std::string::npos) {
        if (!clean.empty() && !text_.glyphs.empty()) text_.glyphs.back().spaceAfter = true;
        return;
    }
    while (clean.back() == ' ') { clean.pop_back(); actualGlyph_.spaceAfter = true; }
    if (clean.front() == ' ' && !text_.glyphs.empty()) text_.glyphs.back().spaceAfter = true;
    clean.erase(0, clean.find_first_not_of(' '));
    add(actualGlyph_, clean);
}
void Interpreter::run(std::string_view data, const Object& resources, unsigned depth) {
    document_.spend(data.size()); // white space, comments and operands cost time without an operator
    Lexer lexer(data);
    std::vector<Object> operands;
    std::vector<State> saved;
    std::uint64_t unsaved = 0; // q beyond the bound, matched by their own Q
    const std::size_t markedBase = marked_.size();
    const auto textOf = [&](std::size_t fromEnd) { return fromEnd < operands.size() ? operands[operands.size() - 1 - fromEnd].text() : std::string_view(); };
    const auto nextLine = [&](double x, double y) {
        lineMatrix_ = Matrix{1, 0, 0, 1, x, y}.then(lineMatrix_);
        textMatrix_ = lineMatrix_;
    };
    for (;;) {
        auto token = lexer.next(false);
        if (token.is(Type::end)) break;
        if (!token.is(Type::keyword)) {
            if (token.payload) document_.spend(lexer.nodes() * 8);
            if (operands.size() < 64) operands.push_back(std::move(token));
            else work(1);
            continue;
        }
        work(1);
        const auto op = token.text();
        if (op == "q") {
            if (saved.size() < document_.limits().maximumGraphicsStates) saved.push_back(state_);
            else { ++unsaved; ++document_.statistics().contentIssues; }
        } else if (op == "Q") {
            if (unsaved) --unsaved;
            else if (!saved.empty()) { state_ = std::move(saved.back()); saved.pop_back(); }
        } else if (op == "cm") state_.ctm = SixNumbers(operands).then(state_.ctm);
        else if (op == "BT") textMatrix_ = lineMatrix_ = {};
        else if (op == "ET") {}
        else if (op == "Tf") {
            if (operands.size() >= 2) {
                state_.size = Number(operands, 0);
                selectFont(resources, textOf(1));
            } else ++document_.statistics().contentIssues;
        } else if (op == "Td") nextLine(Number(operands, 1), Number(operands, 0));
        else if (op == "TD") { state_.leading = -Number(operands, 0); nextLine(Number(operands, 1), Number(operands, 0)); }
        else if (op == "Tm") textMatrix_ = lineMatrix_ = SixNumbers(operands);
        else if (op == "T*") nextLine(0, -state_.leading);
        else if (op == "Tj") show(textOf(0));
        else if (op == "'") { nextLine(0, -state_.leading); show(textOf(0)); }
        else if (op == "\"") {
            state_.wordSpace = Number(operands, 2);
            state_.charSpace = Number(operands, 1);
            nextLine(0, -state_.leading);
            show(textOf(0));
        } else if (op == "TJ") {
            if (!operands.empty())
                for (const auto& item : operands.back().items()) {
                    if (item.is(Type::string)) { show(item.text()); continue; }
                    if (!item.isNumber()) continue;
                    const double shift = -std::clamp(item.number(), -1e9, 1e9) / 1000 * state_.size;
                    if (state_.font && state_.font->vertical()) advance(0, shift);
                    else advance(shift * state_.scale, 0);
                }
        } else if (op == "Tc") state_.charSpace = Number(operands, 0);
        else if (op == "Tw") state_.wordSpace = Number(operands, 0);
        else if (op == "Tz") state_.scale = Number(operands, 0) / 100;
        else if (op == "TL") state_.leading = Number(operands, 0);
        else if (op == "Ts") state_.rise = Number(operands, 0);
        else if (op == "Tr") state_.mode = static_cast<int>(std::clamp(Number(operands, 0), 0.0, 7.0));
        else if (op == "gs") {
            const auto font = document_.get(lookup(resources, "ExtGState", textOf(0)), "Font");
            if (font.items().size() == 2) {
                state_.size = document_.resolve(font.items()[1]).number();
                useFont(font.items()[0]);
            }
        } else if (op == "Do") {
            const auto object = lookup(resources, "XObject", textOf(0));
            if (object.is(Type::stream)) {
                if (document_.get(object, "Subtype").isName("Form")) form(object, resources, depth + 1);
                else ++document_.statistics().imagesSkipped;
            } else ++document_.statistics().missingObjects;
        } else if (op == "BDC" || op == "BMC") beginMarked(operands, op == "BDC", resources);
        else if (op == "EMC") {
            if (marked_.size() > markedBase) endMarked();
        } else if (op == "BI") {
            ++document_.statistics().imagesSkipped;
            for (;;) {
                const auto item = lexer.next(false);
                if (item.is(Type::end) || item.isKeyword("ID")) break;
            }
            // Image data is binary: accept an "EI" set off by white space and followed by text.
            std::size_t at = lexer.position() + 1, end = data.size(), resume = data.size();
            for (std::size_t p = at < data.size() ? data.find("EI", at) : std::string_view::npos; p != std::string_view::npos; p = data.find("EI", p + 1)) {
                if ((p > at && !IsSpace(data[p - 1])) || (p + 2 < data.size() && !IsSpace(data[p + 2]))) continue;
                bool plain = true;
                for (std::size_t k = p + 2; k < data.size() && k < p + 18; ++k) {
                    const auto c = static_cast<unsigned char>(data[k]);
                    plain = plain && ((c >= 0x20 && c < 0x7f) || c == '\n' || c == '\r' || c == '\t');
                }
                if (!plain) continue;
                end = p;
                resume = p + 2;
                break;
            }
            if (end == data.size()) ++document_.statistics().contentIssues;
            lexer.seek(resume);
        }
        operands.clear();
    }
    while (marked_.size() > markedBase && depth > 0) endMarked();
    if (!saved.empty() && depth > 0) state_ = saved.front();
}
} // namespace arken::fmt::pdf::detail
