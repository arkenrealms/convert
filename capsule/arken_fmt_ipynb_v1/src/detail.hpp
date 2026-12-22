#pragma once
#include "arken_fmt_ipynb_v1/ipynb.hpp"

namespace arken::fmt::ipynb::detail {
// Internal control flow only; every public function converts it to a typed result.
struct Problem { Error error; };
[[noreturn]] inline void Raise(Error error) { throw Problem{error}; }

void AppendUtf8(std::string& out, std::uint32_t character);

struct Output {
    bool markdown = false; // text/markdown or text/latex; otherwise terminal or plain text
    std::string text;
};
enum class CellKind : std::uint8_t { code, markdown, raw };
struct Cell {
    CellKind kind = CellKind::code;
    std::string source;
    std::string language; // set only when the cell overrides the notebook's language
    std::vector<Output> outputs;
};
struct Notebook {
    std::string language;
    std::vector<Cell> cells;
    Counts counts;
};
// `outputs` false: saved outputs are counted as excluded and never decoded.
[[nodiscard]] Notebook Read(std::span<const std::byte>, bool outputs, const Limits&);

// Running total of what a document model holds, checked before each growth.
class Budget {
public:
    explicit Budget(const Limits& limits) : bytes_(limits.maximumModelBytes), items_(limits.maximumItems) {}
    void bytes(std::uint64_t count) {
        if (count > bytes_) Raise(Error::model_limit);
        bytes_ -= count;
    }
    void item() {
        if (items_ == 0) Raise(Error::item_limit);
        --items_;
        bytes(sizeof(arken::document::v1::Block));
    }
private:
    std::uint64_t bytes_, items_;
};
void ParseMarkdown(std::string_view source, std::vector<arken::document::v1::Block>& out, Budget&, Counts&);
} // namespace arken::fmt::ipynb::detail
