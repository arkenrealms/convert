#pragma once
#include "detail.hpp"
#include <array>
#include <deque>

namespace arken::fmt::markupr::detail {
class Asciidoc {
public:
    explicit Asciidoc(Builder& builder);
    void read(sv text);

private:
    // One block attribute line and block title waiting for their block.
    struct Attributes {
        std::string style, language, attribution, columns, format, separator;
        std::string title;
        bool header = false, any = false;
    };
    void preprocess(const Lines&, Region&);
    void blocks(const Lines&, const Context&);
    void parse(sv line, Attributes&);
    void titled(Attributes&, const Context&);
    void table(const Lines&, std::size_t from, std::size_t to, char separator, const Attributes&, const Context&);
    doc::Cell cell(sv text);
    bool entry(sv line); // ":name: value"
    static bool entryName(sv line, sv& name, sv& value);

    // asciidoc_inline.cpp
    std::string attributes(sv text); // {name} replaced where the name is known
    Runs runs(sv text);
    void inlineInto(Runs& out, sv text, const Style&, unsigned depth);
    bool macro(Runs& out, sv text, std::size_t& at, const Style&, unsigned depth, std::size_t& noBracket); // no "]" from noBracket on

    Builder& b;
    std::map<std::string, std::string, std::less<>> values_;
    std::deque<std::string> joined_; // attribute entries written over several lines
};
} // namespace arken::fmt::markupr::detail
