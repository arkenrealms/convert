#pragma once
#include "arken_document_extraction_v1/kit.hpp"
#include "arken_fmt_docxw_v1/docxw.hpp"

namespace arken::fmt::docxw::detail {
namespace kit = arken::document::v1::kit;

struct Failed { Error error; };

inline constexpr std::string_view xmlDeclaration = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n";
inline constexpr std::string_view wordNamespace = "http://schemas.openxmlformats.org/wordprocessingml/2006/main";
inline constexpr std::string_view officeRelationships = "http://schemas.openxmlformats.org/officeDocument/2006/relationships";

// One XML part under construction. Every append is checked against the part budget first.
class Part {
public:
    explicit Part(std::uint64_t maximum) : maximum_(maximum) { raw(xmlDeclaration); }
    Part& raw(std::string_view markup) {
        reserve(markup.size());
        text_ += markup;
        return *this;
    }
    Part& number(std::uint64_t value) { return raw(std::to_string(value)); }
    // Escaped text; what XML cannot carry becomes U+FFFD and is counted. Works in bounded
    // pieces so that expansion cannot overshoot the budget by more than one piece.
    std::uint64_t text(std::string_view value) {
        std::uint64_t replaced = 0;
        while (!value.empty()) {
            const auto piece = value.substr(0, boundary(value, 64 * 1024));
            reserve(piece.size());
            replaced += kit::AppendXmlText(text_, piece);
            reserve(0);
            value.remove_prefix(piece.size());
        }
        return replaced;
    }
    Part& attribute(std::string_view value) { // short values only: options and bounded link targets
        reserve(value.size());
        (void)kit::AppendXmlAttribute(text_, value);
        reserve(0);
        return *this;
    }
    [[nodiscard]] const std::string& bytes() const noexcept { return text_; }
    // Largest prefix of at most `maximum` bytes that does not cut a UTF-8 sequence.
    [[nodiscard]] static std::size_t boundary(std::string_view value, std::size_t maximum) noexcept {
        if (value.size() <= maximum) return value.size();
        for (std::size_t back = 0; back < 4; ++back)
            if ((static_cast<unsigned char>(value[maximum - back]) & 0xc0) != 0x80) return maximum - back;
        return maximum;
    }

private:
    void reserve(std::size_t more) const {
        if (text_.size() > maximum_ || more > maximum_ - text_.size()) throw Failed{Error::part_limit};
    }
    std::uint64_t maximum_;
    std::string text_;
};

struct Geometry { std::uint32_t pageWidth, pageHeight, margin; };
[[nodiscard]] Geometry PageGeometry(PageSize) noexcept; // twentieths of a point

// Numbering ids: 1 is the bullet list; each ordered sequence gets its own from 2 up.
struct Sequence { std::uint8_t level = 0; }; // the level that restarts at 1

void WriteStyles(Part&, const Options&);
void WriteNumbering(Part&, const std::vector<Sequence>&);
void WriteSettings(Part&);
void WriteCoreProperties(Part&, const Options&);
void WriteContentTypes(Part&);
void WritePackageRelationships(Part&);
void WriteDocumentRelationships(Part&, const std::vector<std::string_view>& links);
inline constexpr std::uint64_t firstLinkRelationship = 4;
} // namespace arken::fmt::docxw::detail
