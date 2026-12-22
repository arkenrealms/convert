#pragma once
#include "detail.hpp"

namespace arken::fmt::markupr::detail {
class Rst {
public:
    explicit Rst(Builder& builder) : b(builder) {}
    void read(sv text);

private:
    struct Substitution { std::string text, link; bool image = false; };
    struct Marker { std::size_t length = 0, indentation = 0; char kind = 0; }; // list item or explicit markup opening
    void collect(const Lines&);
    void blocks(const Lines&, const Context&);
    std::size_t explicitMarkup(const Lines&, std::size_t, const Context&);
    void directive(sv name, sv argument, const Region& body, const Lines& all, std::size_t from, std::size_t to, const Context&);
    std::size_t literal(const Lines&, std::size_t, const Context&);
    std::size_t gridTable(const Lines&, std::size_t, const Context&);
    std::size_t simpleTable(const Lines&, std::size_t, const Context&);
    bool listTable(const Lines&, const Context&);
    void image(sv address, const Lines& options, const Context&);
    doc::Cell cell(const Lines&, unsigned depth);
    std::size_t title(const Lines&, std::size_t);
    void heading(const std::string& style, sv text);

    // rst_inline.cpp
    Runs inlineRuns(sv text);
    void inlineInto(Runs& out, sv text, unsigned depth);
    bool phrase(Runs& out, sv text, std::size_t& at, sv role);
    void refer(Runs& out, sv text, sv name);
    bool resolve(sv name, std::string& target) const;
    static std::string normalized(sv name);
    static bool opens(sv text, std::size_t at, std::size_t length);
    static bool closes(sv text, std::size_t at, std::size_t length);

    static Marker bullet(sv line);
    static Marker enumerator(sv line);
    static bool field(sv line, std::size_t& nameEnd, std::size_t& bodyStart);
    static std::size_t option(sv line);
    static bool adornment(sv line);

    Builder& b;
    std::vector<std::string> styles_;
    std::map<std::string, std::string, std::less<>> targets_; // name -> address, "name_" for an alias
    std::map<std::string, Substitution, std::less<>> substitutions_;
    std::vector<std::string> anonymous_;
    std::size_t nextAnonymous_ = 0;
};
} // namespace arken::fmt::markupr::detail
