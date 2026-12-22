#include "internal.hpp"
#include <algorithm>

// TeX text <-> Unicode for bibliography fields. NOTES.md documents the tables.
namespace arken::fmt::biblio::detail {
namespace {
struct Composition {
    char32_t base, mark, composed;
};
constexpr Composition compositions[] = {
#include "accents.inc"
};
char32_t Compose(char32_t base, char32_t mark) {
    const auto* end = compositions + std::size(compositions);
    const auto* it = std::lower_bound(compositions, end, std::pair(base, mark),
        [](const Composition& c, const std::pair<char32_t, char32_t>& key) { return std::pair(c.base, c.mark) < key; });
    return it != end && it->base == base && it->mark == mark ? it->composed : 0;
}
const std::unordered_map<char32_t, const Composition*>& Decompositions() {
    static const auto table = [] {
        std::unordered_map<char32_t, const Composition*> t;
        for (const auto& c : compositions) t.emplace(c.composed, &c);
        return t;
    }();
    return table;
}
struct Accent {
    char symbol; // the control symbol or one-letter command
    char32_t mark;
};
constexpr Accent accents[] = {{'`', 0x300}, {'\'', 0x301}, {'^', 0x302}, {'~', 0x303}, {'=', 0x304}, {'u', 0x306}, {'.', 0x307}, {'"', 0x308},
    {'h', 0x309}, {'r', 0x30a}, {'H', 0x30b}, {'v', 0x30c}, {'d', 0x323}, {'c', 0x327}, {'k', 0x328}, {'b', 0x331}};
char32_t AccentMark(std::string_view command) {
    if (command.size() == 1)
        for (const auto& a : accents)
            if (a.symbol == command.front()) return a.mark;
    if (command == "textcommabelow") return 0x326;
    if (command == "horn") return 0x31b;
    if (command == "ocirc") return 0x30a; // MathSciNet names
    if (command == "polhk") return 0x328;
    return command == "t" ? 0x361 : 0;
}
struct Symbol {
    std::string_view command, text;
    bool math = false;
};
// The first row for a text is the one that the writer uses.
constexpr Symbol symbols[] = {
    {"ss", "ß"}, {"SS", "ẞ"}, {"ae", "æ"}, {"AE", "Æ"}, {"oe", "œ"}, {"OE", "Œ"}, {"aa", "å"}, {"AA", "Å"}, {"o", "ø"}, {"O", "Ø"},
    {"l", "ł"}, {"L", "Ł"}, {"i", "ı"}, {"j", "ȷ"}, {"dh", "ð"}, {"DH", "Ð"}, {"dj", "đ"}, {"DJ", "Đ"}, {"ng", "ŋ"}, {"NG", "Ŋ"}, {"th", "þ"}, {"TH", "Þ"},
    {"textendash", "–"}, {"textemdash", "—"}, {"textquoteleft", "‘"}, {"textquoteright", "’"}, {"textquotedblleft", "“"}, {"textquotedblright", "”"},
    {"lq", "‘"}, {"rq", "’"}, {"quotesinglbase", "‚"}, {"quotedblbase", "„"}, {"glqq", "„"}, {"grqq", "“"}, {"glq", "‚"}, {"grq", "‘"},
    {"guillemotleft", "«"}, {"guillemotright", "»"}, {"guillemetleft", "«"}, {"guillemetright", "»"}, {"flqq", "«"}, {"frqq", "»"},
    {"guilsinglleft", "‹"}, {"guilsinglright", "›"}, {"textexclamdown", "¡"}, {"textquestiondown", "¿"},
    {"ldots", "…"}, {"dots", "…"}, {"textellipsis", "…"}, {"textbackslash", "\\"}, {"textasciitilde", "~"}, {"textasciicircum", "^"}, {"textasciigrave", "`"},
    {"textbraceleft", "{"}, {"textbraceright", "}"}, {"lbrace", "{"}, {"rbrace", "}"}, {"textless", "<"}, {"textgreater", ">"}, {"textbar", "|"},
    {"textunderscore", "_"}, {"textdollar", "$"}, {"textquotedbl", "\""}, {"textquotesingle", "'"}, {"textpercent", "%"}, {"textampersand", "&"}, {"slash", "/"}, {"hyphen", "-"}, {"textasciimacron", "¯"}, {"textasciidieresis", "¨"}, {"textasciiacute", "´"}, {"textasciicedilla", "¸"}, {"cprime", "ʹ"}, {"textprime", "′"},
    {"textregistered", "®"}, {"texttrademark", "™"}, {"textcopyright", "©"}, {"copyright", "©"}, {"pounds", "£"}, {"textsterling", "£"},
    {"texteuro", "€"}, {"euro", "€"}, {"EUR", "€"}, {"textyen", "¥"}, {"textcent", "¢"}, {"S", "§"}, {"textsection", "§"}, {"P", "¶"}, {"textparagraph", "¶"},
    {"dag", "†"}, {"textdagger", "†"}, {"ddag", "‡"}, {"textdaggerdbl", "‡"}, {"textbullet", "•"}, {"textperiodcentered", "·"}, {"textdegree", "°"}, {"degree", "°"},
    {"textordfeminine", "ª"}, {"textordmasculine", "º"}, {"textonehalf", "½"}, {"textonequarter", "¼"}, {"textthreequarters", "¾"}, {"textmu", "µ"}, {"textonesuperior", "¹"},
    {"texttwosuperior", "²"}, {"textthreesuperior", "³"}, {"textnumero", "№"}, {"textperthousand", "‰"}, {"textminus", "−"}, {"textohm", "Ω"}, {"textcurrency", "¤"}, {"textbrokenbar", "¦"},
    {"TeX", "TeX"}, {"LaTeX", "LaTeX"}, {"BibTeX", "BibTeX"}, {"LaTeXe", "LaTeX2e"}, {"quad", " "}, {"qquad", " "}, {"space", " "}, {"newline", " "}, {"par", "\n"}, {"thinspace", "\u2009"},
    // Mathematics
    {"alpha", "α", true}, {"beta", "β", true}, {"gamma", "γ", true}, {"delta", "δ", true}, {"epsilon", "ε", true}, {"varepsilon", "ε", true}, {"zeta", "ζ", true},
    {"eta", "η", true}, {"theta", "θ", true}, {"vartheta", "ϑ", true}, {"iota", "ι", true}, {"kappa", "κ", true}, {"lambda", "λ", true}, {"mu", "μ", true}, {"nu", "ν", true},
    {"xi", "ξ", true}, {"pi", "π", true}, {"rho", "ρ", true}, {"varrho", "ϱ", true}, {"sigma", "σ", true}, {"varsigma", "ς", true}, {"tau", "τ", true}, {"upsilon", "υ", true},
    {"phi", "φ", true}, {"varphi", "ϕ", true}, {"chi", "χ", true}, {"psi", "ψ", true}, {"omega", "ω", true}, {"Gamma", "Γ", true}, {"Delta", "Δ", true}, {"Theta", "Θ", true},
    {"Lambda", "Λ", true}, {"Xi", "Ξ", true}, {"Pi", "Π", true}, {"Sigma", "Σ", true}, {"Upsilon", "Υ", true}, {"Phi", "Φ", true}, {"Psi", "Ψ", true}, {"Omega", "Ω", true},
    {"pm", "±", true}, {"mp", "∓", true}, {"times", "×", true}, {"div", "÷", true}, {"cdot", "⋅", true}, {"ast", "∗", true}, {"star", "⋆", true}, {"circ", "∘", true},
    {"leq", "≤", true}, {"le", "≤", true}, {"geq", "≥", true}, {"ge", "≥", true}, {"neq", "≠", true}, {"ne", "≠", true}, {"approx", "≈", true}, {"sim", "∼", true}, {"simeq", "≃", true},
    {"equiv", "≡", true}, {"propto", "∝", true}, {"ll", "≪", true}, {"gg", "≫", true}, {"infty", "∞", true}, {"partial", "∂", true}, {"nabla", "∇", true}, {"sum", "∑", true},
    {"prod", "∏", true}, {"int", "∫", true}, {"in", "∈", true}, {"notin", "∉", true}, {"subset", "⊂", true}, {"subseteq", "⊆", true}, {"cup", "∪", true}, {"cap", "∩", true},
    {"forall", "∀", true}, {"exists", "∃", true}, {"emptyset", "∅", true}, {"wedge", "∧", true}, {"vee", "∨", true}, {"neg", "¬", true}, {"oplus", "⊕", true}, {"otimes", "⊗", true},
    {"rightarrow", "→", true}, {"to", "→", true}, {"leftarrow", "←", true}, {"leftrightarrow", "↔", true}, {"Rightarrow", "⇒", true}, {"Leftarrow", "⇐", true}, {"Leftrightarrow", "⇔", true},
    {"uparrow", "↑", true}, {"downarrow", "↓", true}, {"longrightarrow", "⟶", true}, {"mapsto", "↦", true}, {"ell", "ℓ", true}, {"hbar", "ℏ", true}, {"Re", "ℜ", true}, {"Im", "ℑ", true}, {"aleph", "ℵ", true},
    {"angle", "∠", true}, {"perp", "⊥", true}, {"parallel", "∥", true}, {"langle", "⟨", true}, {"rangle", "⟩", true}, {"prime", "′", true}, {"dagger", "†", true}, {"ddagger", "‡", true}, {"bullet", "∙", true}, {"cdots", "⋯", true},
    {"flat", "♭", true}, {"sharp", "♯", true}, {"natural", "♮", true}, {"checkmark", "✓", true},
    {"sin", "sin", true}, {"cos", "cos", true}, {"tan", "tan", true}, {"log", "log", true}, {"ln", "ln", true}, {"exp", "exp", true}, {"min", "min", true}, {"max", "max", true}, {"lim", "lim", true}, {"det", "det", true}, {"dim", "dim", true}, {"ker", "ker", true}, {"mid", "|", true},
};
const Symbol* FindSymbol(std::string_view command) {
    static const auto table = [] {
        std::unordered_map<std::string_view, const Symbol*> t;
        for (const auto& s : symbols) t.emplace(s.command, &s);
        return t;
    }();
    const auto it = table.find(command);
    return it == table.end() ? nullptr : it->second;
}
struct Style {
    std::string_view command, open, close;
};
constexpr std::string_view smallCaps = "<span style=\"font-variant:small-caps;\">", nocase = "<span class=\"nocase\">";
constexpr Style styles[] = {{"emph", "<i>", "</i>"}, {"textit", "<i>", "</i>"}, {"textsl", "<i>", "</i>"}, {"mkbibemph", "<i>", "</i>"}, {"mkbibitalic", "<i>", "</i>"},
    {"textbf", "<b>", "</b>"}, {"mkbibbold", "<b>", "</b>"}, {"textsuperscript", "<sup>", "</sup>"}, {"mkbibsuperscript", "<sup>", "</sup>"}, {"textsubscript", "<sub>", "</sub>"},
    {"mkbibsubscript", "<sub>", "</sub>"}, {"textsc", smallCaps, "</span>"}, {"enquote", "“", "”"}, {"mkbibquote", "“", "”"}, {"mkbibparens", "(", ")"}, {"mkbibbrackets", "[", "]"},
    {"textrm", "", ""}, {"textsf", "", ""}, {"texttt", "", ""}, {"text", "", ""}, {"textnormal", "", ""}, {"textup", "", ""}, {"textmd", "", ""}, {"mbox", "", ""}, {"hbox", "", ""},
    {"uppercase", "", ""}, {"MakeUppercase", "", ""}, {"lowercase", "", ""}, {"MakeLowercase", "", ""}, {"url", "", ""}, {"nolinkurl", "", ""}, {"path", "", ""}, {"underline", "", ""},
    {"cite", "", ""}, {"citet", "", ""}, {"citep", "", ""}, {"footnote", " (", ")"}, {"relax", "", ""}, {"protect", "", ""}, {"nobreak", "", ""}, {"BibTeXNoCase", "", ""}};
constexpr Style declarations[] = {{"em", "<i>", "</i>"}, {"it", "<i>", "</i>"}, {"sl", "<i>", "</i>"}, {"itshape", "<i>", "</i>"}, {"slshape", "<i>", "</i>"}, {"bf", "<b>", "</b>"},
    {"bfseries", "<b>", "</b>"}, {"sc", smallCaps, "</span>"}, {"scshape", smallCaps, "</span>"}, {"rm", "", ""}, {"tt", "", ""}, {"sf", "", ""}, {"normalfont", "", ""},
    {"upshape", "", ""}, {"mdseries", "", ""}, {"rmfamily", "", ""}, {"sffamily", "", ""}, {"ttfamily", "", ""}, {"small", "", ""}, {"footnotesize", "", ""}, {"tiny", "", ""}, {"scriptsize", "", ""}, {"large", "", ""}, {"normalsize", "", ""}};
constexpr std::string_view mathWrappers[] = {"mathrm", "mathit", "mathbf", "mathcal", "mathbb", "mathsf", "mathtt", "mathfrak", "mathscr", "boldsymbol", "bm", "text", "textrm", "textit", "textbf",
    "textsc", "textnormal", "mbox", "hbox", "ensuremath", "operatorname", "rm", "it", "bf", "cal", "left", "right", "big", "Big", "displaystyle", "textstyle", "scriptstyle", "mathop", "limits"};

class Decoder {
public:
    Decoder(Context& context, std::string_view s, bool keepCase, bool plainSpaces) : context_(context), s_(s), keepCase_(keepCase), plain_(plainSpaces) {}
    std::string run() {
        sequence(0, false);
        // Trim and collapse; a blank line in the source is one line break.
        std::string out;
        std::size_t breaks = 0, spaces = 0;
        for (const char c : out_) {
            if (c == '\n') ++breaks;
            else if (c == ' ' || c == '\t') ++spaces;
            else {
                if (!out.empty() && breaks) out += '\n';
                else if (!out.empty() && spaces) out += ' ';
                breaks = spaces = 0;
                out += c;
            }
        }
        return out;
    }

private:
    void sequence(std::uint32_t depth, bool group) { // up to the closing brace of a group
        if (depth > context_.limits.maximumDepth) Fail("nesting_limit", "The TeX groups are nested too deeply.");
        std::vector<std::string_view> closing; // of declarations such as \em
        while (at_ < s_.size()) {
            const char c = s_[at_];
            if (c == '}') {
                ++at_;
                if (group) break;
                continue;
            }
            if (c == '{') {
                braces(depth);
                continue;
            }
            if (c == '\\') {
                command(depth, closing);
                continue;
            }
            if (c == '$' && math()) continue;
            if (IsSpace(c)) {
                std::size_t lines = 0;
                while (at_ < s_.size() && IsSpace(s_[at_])) lines += s_[at_++] == '\n';
                out_ += lines > 1 ? '\n' : ' ';
                continue;
            }
            ++at_;
            if (c == '~') {
                if (plain_) out_ += ' ';
                else out_ += "\u00a0";
            } else if (c == '-' && next('-')) {
                if (next('-')) out_ += "—";
                else out_ += "–";
            } else if (c == '`') out_ += next('`') ? "“" : "‘";
            else if (c == '\'' && next('\'')) out_ += "”";
            else if ((c == '?' || c == '!') && next('`')) out_ += c == '?' ? "¿" : "¡";
            else out_ += c;
        }
        for (auto it = closing.rbegin(); it != closing.rend(); ++it) out_ += *it;
    }
    bool next(char c) {
        if (at_ >= s_.size() || s_[at_] != c) return false;
        ++at_;
        return true;
    }
    void braces(std::uint32_t depth) {
        ++at_;
        const bool special = at_ < s_.size() && s_[at_] == '\\';
        const auto start = out_.size();
        const bool outer = !special && !protected_;
        if (outer) protected_ = true;
        sequence(depth + 1, true);
        if (!outer) return;
        protected_ = false;
        const bool capital = std::any_of(out_.begin() + static_cast<std::ptrdiff_t>(start), out_.end(), [](char c) { return c >= 'A' && c <= 'Z'; });
        if (!capital) return;
        if (keepCase_) {
            out_.insert(start, nocase);
            out_ += "</span>";
        } else ++caseGroups;
    }
    // The argument of an accent or a style: a group, a command or one character.
    void argument(std::uint32_t depth) {
        while (at_ < s_.size() && IsSpace(s_[at_])) ++at_;
        if (at_ >= s_.size() || s_[at_] == '}') return;
        if (s_[at_] == '{') {
            ++at_;
            const bool before = std::exchange(protected_, true);
            sequence(depth + 1, true);
            protected_ = before;
        } else if (s_[at_] == '\\') {
            if (depth >= context_.limits.maximumDepth) Fail("nesting_limit", "The TeX commands are nested too deeply.");
            std::vector<std::string_view> closing;
            command(depth + 1, closing);
            for (auto it = closing.rbegin(); it != closing.rend(); ++it) out_ += *it;
        } else {
            const auto start = at_;
            (void)NextCodePoint(s_, at_);
            out_ += s_.substr(start, at_ - start);
        }
    }
    void accent(char32_t mark, std::uint32_t depth) {
        const auto start = out_.size();
        argument(depth);
        const std::string text = out_.substr(start);
        out_.resize(start);
        std::size_t at = 0;
        while (at < text.size() && IsSpace(text[at])) ++at;
        if (at >= text.size()) { // an accent over nothing: the spacing character
            out_ += mark == 0x303 ? "~" : mark == 0x302 ? "^" : mark == 0x300 ? "`" : mark == 0x301 ? "´" : mark == 0x308 ? "¨" : mark == 0x327 ? "¸" : "";
            return;
        }
        char32_t base = NextCodePoint(text, at);
        if (base == 0x131 && mark != 0x323 && mark != 0x331 && mark != 0x327 && mark != 0x328) base = 'i';
        if (base == 0x237) base = 'j';
        if (const auto composed = Compose(base, mark)) AppendUtf8(out_, composed);
        else {
            AppendUtf8(out_, base);
            AppendUtf8(out_, mark);
        }
        out_ += text.substr(at);
    }
    void skipOptional() { // [...]
        if (at_ >= s_.size() || s_[at_] != '[') return;
        const auto end = s_.substr(at_, 256).find(']');
        if (end != std::string_view::npos && s_.substr(at_, end).find_first_of("{}") == std::string_view::npos) at_ += end + 1;
    }
    void command(std::uint32_t depth, std::vector<std::string_view>& closing) {
        ++at_;
        if (at_ >= s_.size()) {
            out_ += '\\';
            return;
        }
        const char c = s_[at_];
        if (!IsAlpha(c)) {
            if (static_cast<unsigned char>(c) >= 0x80) {
                out_ += '\\';
                return;
            }
            ++at_;
            if (const auto mark = AccentMark(std::string_view(&c, 1))) accent(mark, depth);
            else if (c == '\\' || IsSpace(c)) out_ += ' ';
            else if (c == ',') out_ += "\u2009";
            else if (c == ';' || c == ':') out_ += ' ';
            else if (c == '(' || c == ')' || c == '[' || c == ']' || c == '-' || c == '/' || c == '!' || c == '@' || c == '*') return; // break and spacing hints
            else out_ += c; // \& \% \$ \# \_ \{ \} and the like
            return;
        }
        const auto start = at_;
        while (at_ < s_.size() && IsAlpha(s_[at_])) ++at_;
        const auto name = s_.substr(start, at_ - start);
        const auto afterName = at_;
        if (at_ < s_.size() && s_[at_] == '*') ++at_; // starred form
        while (at_ < s_.size() && IsSpace(s_[at_])) ++at_;
        if (name.size() == 1 || name == "textcommabelow" || name == "horn" || name == "ocirc" || name == "polhk")
            if (const auto mark = AccentMark(name)) {
                accent(mark, depth);
                return;
            }
        const auto* symbol = FindSymbol(name);
        if (!symbol && name.starts_with("text")) { // \texttimes, \textalpha
            symbol = FindSymbol(name.substr(4));
            if (symbol && !symbol->math) symbol = nullptr;
        }
        if (symbol) {
            out_ += symbol->text;
            return;
        }
        for (const auto& declaration : declarations)
            if (declaration.command == name) {
                out_ += declaration.open;
                if (!declaration.close.empty()) closing.push_back(declaration.close);
                return;
            }
        for (const auto& style : styles)
            if (style.command == name) {
                skipOptional();
                out_ += style.open;
                argument(depth);
                out_ += style.close;
                return;
            }
        if (name == "href" || name == "textcolor" || name == "foreignlanguage" || name == "noopsort" || name == "SortNoop" || name == "singleletter" || name == "phantom" || name == "vphantom" || name == "hphantom" || name == "hspace" || name == "vspace") {
            const auto mark = out_.size();
            argument(depth); // address, colour, sort key: not text
            const std::string first = out_.substr(mark);
            out_.resize(mark);
            if (name == "href" || name == "textcolor" || name == "foreignlanguage") argument(depth);
            if (name == "href" && out_.compare(mark, std::string::npos, first) != 0) out_ += " (" + first + ")";
            else if (name != "href") context_.tally.add("tex_hidden_arguments_dropped");
            return;
        }
        if (name == "symbol" || name == "discretionary") {
            const auto mark = out_.size();
            for (int i = 0; i < (name == "symbol" ? 1 : 3) && at_ < s_.size() && s_[at_] == '{'; ++i) argument(depth);
            const auto code = out_.substr(mark);
            out_.resize(mark);
            if (name == "symbol" && (code.size() == 2 || code.size() == 3) && std::all_of(code.begin(), code.end(), IsDigit) && std::stoi(code) >= 32 && std::stoi(code) < 127)
                out_ += static_cast<char>(std::stoi(code));
            return;
        }
        if (name == "ensuremath") {
            if (at_ < s_.size() && s_[at_] == '{') {
                std::size_t end = at_ + 1;
                for (std::size_t open = 1; end < s_.size(); ++end) {
                    if (s_[end] == '{') ++open;
                    else if (s_[end] == '}' && --open == 0) break;
                }
                const auto inner = s_.substr(at_ + 1, end - at_ - 1);
                formula(inner);
                at_ = std::min(end + 1, s_.size());
            }
            return;
        }
        // Unknown command: the source text stays readable.
        context_.tally.add("unknown_tex_commands");
        context_.tally.name("unknown_tex_command", name);
        out_ += '\\';
        out_ += name;
        if (at_ < s_.size() && s_[at_] == '{') {
            out_ += '{';
            argument(depth);
            out_ += '}';
        } else at_ = afterName;
    }
    void formula(std::string_view inner) {
        std::string text;
        if (mathText(inner, text, 0)) out_ += text;
        else {
            context_.tally.add("formulas_kept_as_tex");
            out_ += '$';
            for (const char c : inner) out_ += IsSpace(c) ? ' ' : c;
            out_ += '$';
        }
    }
    // $...$ with Pandoc's guard: "$5 and $6" is money, not a formula.
    bool math() {
        if (noMoreMath_) return false;
        auto start = at_ + 1;
        const bool display = start < s_.size() && s_[start] == '$';
        if (display) ++start;
        if (start >= s_.size()) return false;
        std::size_t end = start;
        std::int64_t depth = 0;
        for (; end < s_.size(); ++end) {
            if (s_[end] == '\\') ++end;
            else if (s_[end] == '{') ++depth;
            else if (s_[end] == '}') {
                if (--depth < 0) return false;
            }
            else if (s_[end] == '$' && depth == 0) break;
        }
        if (end >= s_.size()) {
            noMoreMath_ = true;
            return false;
        }
        const bool money = !display && end + 1 < s_.size() && IsDigit(s_[end + 1]) && IsSpace(s_[end - 1]);
        if (end == start || money) return false;
        formula(Trim(s_.substr(start, end - start)));
        at_ = std::min(end + (display && end + 1 < s_.size() && s_[end + 1] == '$' ? 2 : 1), s_.size());
        return true;
    }
    bool mathText(std::string_view m, std::string& out, std::uint32_t depth) const {
        if (depth > 16) return false;
        std::size_t i = 0;
        const auto group = [&](std::string_view& inner) { // at '{'
            std::size_t open = 0;
            for (std::size_t k = i; k < m.size(); ++k) {
                if (m[k] == '{') ++open;
                else if (m[k] == '}' && --open == 0) {
                    inner = m.substr(i + 1, k - i - 1);
                    i = k + 1;
                    return true;
                }
            }
            return false;
        };
        while (i < m.size()) {
            const char c = m[i];
            if (c == '{') {
                std::string_view inner;
                if (!group(inner) || !mathText(inner, out, depth + 1)) return false;
            } else if (c == '}' || c == '&') return false;
            else if (c == '^' || c == '_') {
                ++i;
                while (i < m.size() && IsSpace(m[i])) ++i;
                if (i >= m.size()) return false;
                std::string_view inner;
                if (m[i] == '{') {
                    if (!group(inner)) return false;
                } else {
                    const auto from = i;
                    if (m[i] == '\\') {
                        ++i;
                        while (i < m.size() && IsAlpha(m[i])) ++i;
                    } else (void)NextCodePoint(m, i);
                    inner = m.substr(from, i - from);
                }
                out += c == '^' ? "<sup>" : "<sub>";
                if (!mathText(inner, out, depth + 1)) return false;
                out += c == '^' ? "</sup>" : "</sub>";
            } else if (c == '\\') {
                const auto from = ++i;
                while (i < m.size() && IsAlpha(m[i])) ++i;
                const auto name = m.substr(from, i - from);
                if (name.empty()) {
                    if (i >= m.size()) return false;
                    const char e = m[i++];
                    if (e == ',' || e == ';' || e == ':' || e == ' ') out += ' ';
                    else if (e == '%' || e == '$' || e == '#' || e == '&' || e == '_' || e == '{' || e == '}') out += e;
                    else if (e != '!') return false;
                    continue;
                }
                if (std::find(std::begin(mathWrappers), std::end(mathWrappers), name) != std::end(mathWrappers)) {
                    while (i < m.size() && IsSpace(m[i])) ++i;
                    continue;
                }
                const auto* symbol = FindSymbol(name);
                if (!symbol || AccentMark(name)) return false;
                out += symbol->text;
                while (i < m.size() && IsSpace(m[i])) ++i;
            } else {
                out += c == '~' || IsSpace(c) ? ' ' : c;
                ++i;
            }
        }
        return true;
    }

    Context& context_;
    std::string_view s_;
    bool keepCase_, plain_, protected_ = false, noMoreMath_ = false;
    std::size_t at_ = 0;
    std::string out_;

public:
    std::uint64_t caseGroups = 0;
};

const std::unordered_map<std::string_view, const Symbol*>& WriterSymbols() {
    static const auto table = [] {
        std::unordered_map<std::string_view, const Symbol*> t;
        for (const auto& s : symbols)
            if (static_cast<unsigned char>(s.text.front()) >= 0x80) t.emplace(s.text, &s);
        return t;
    }();
    return table;
}
// One non-ASCII character as TeX, false when there is no command for it.
bool EncodeCharacter(std::string& out, char32_t c, bool dotless, int depth = 0) {
    std::string utf8;
    AppendUtf8(utf8, c);
    if (const auto it = WriterSymbols().find(utf8); it != WriterSymbols().end()) {
        const auto& symbol = *it->second;
        if (symbol.math) out.append("\\ensuremath{\\").append(symbol.command).append("}");
        else out.append("{\\").append(symbol.command).append("}");
        return true;
    }
    const auto it = Decompositions().find(c);
    if (it == Decompositions().end() || depth > 3) return false;
    const auto& parts = *it->second;
    std::string_view command = parts.mark == 0x326 ? "textcommabelow" : parts.mark == 0x31b ? "horn" : "";
    char single = 0;
    for (const auto& a : accents)
        if (a.mark == parts.mark) single = a.symbol;
    if (single) command = std::string_view(&single, 1);
    if (command.empty()) return false;
    std::string base;
    const bool above = parts.mark != 0x323 && parts.mark != 0x331 && parts.mark != 0x327 && parts.mark != 0x328;
    if (dotless && above && (parts.base == 'i' || parts.base == 'j')) base = parts.base == 'i' ? "\\i" : "\\j";
    else if (parts.base < 0x80) base = static_cast<char>(parts.base);
    else if (!EncodeCharacter(base, parts.base, dotless, depth + 1)) return false;
    out.append("{\\").append(command);
    if (IsAlpha(command.front()) || (base.size() > 1 && base.front() != '\\')) out.append("{").append(base).append("}");
    else out += base;
    out += '}';
    return true;
}
}

char32_t BaseLetter(char32_t c) {
    for (int i = 0; i < 4 && c >= 0x80; ++i) {
        const auto it = Decompositions().find(c);
        if (it == Decompositions().end()) break;
        c = it->second->base;
    }
    switch (c) {
        case 0xdf: return 's';
        case 0xe6: case 0xe5: return 'a';
        case 0xc6: case 0xc5: return 'A';
        case 0xf8: case 0x153: return 'o';
        case 0xd8: case 0x152: return 'O';
        case 0x142: return 'l';
        case 0x141: return 'L';
        case 0x111: case 0xf0: return 'd';
        case 0x110: case 0xd0: return 'D';
        case 0x131: return 'i';
        case 0xfe: return 't';
        case 0xde: return 'T';
        default: return c;
    }
}
bool StartsLower(std::string_view text) {
    for (std::size_t at = 0; at < text.size();) {
        const auto raw = NextCodePoint(text, at);
        const auto c = BaseLetter(raw);
        if (c >= 'a' && c <= 'z') return true;
        if ((c >= 'A' && c <= 'Z') || (c >= 0x80 && !(raw >= 0x2010 && raw <= 0x2027))) return (raw >= 0x3b1 && raw <= 0x3c9) || (raw >= 0x430 && raw <= 0x45f);
    }
    return false;
}
std::string DecodeTex(Context& context, std::string_view text, bool keepCase, bool plainSpaces) {
    context.text(text.size()); // the decoded copy is charged again when it is stored
    Decoder decoder(context, text, keepCase, plainSpaces);
    auto out = decoder.run();
    if (!plainSpaces) context.tally.add("case_protection_dropped", decoder.caseGroups); // in names the braces only group
    return out;
}
std::string DecodeTexVerbatim(std::string_view text) {
    text = Trim(text);
    for (const std::string_view wrapper : {"\\url{", "\\path{", "\\nolinkurl{", "{"})
        if (text.size() > wrapper.size() && text.substr(0, wrapper.size()) == wrapper && text.back() == '}'
            && BalancedBraces(text.substr(wrapper.size(), text.size() - wrapper.size() - 1)))
            text = Trim(text.substr(wrapper.size(), text.size() - wrapper.size() - 1));
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '{') { // "{\_}", "{~}" and "{\%}": one character in its own group
            const auto rest = text.substr(i + 1, 3);
            if (rest.size() >= 2 && rest[0] != '\\' && rest[0] != '{' && rest[0] != '}' && rest[1] == '}') {
                out += rest[0];
                i += 2;
                continue;
            }
            if (rest.size() == 3 && rest[0] == '\\' && !IsAlpha(rest[1]) && rest[1] != '{' && rest[1] != '}' && rest[2] == '}') {
                out += rest[1];
                i += 3;
                continue;
            }
        }
        if (text[i] == '\\' && i + 1 < text.size()) {
            const char c = text[i + 1];
            if (c == '~') { // \~{}
                out += '~';
                i += text.substr(i + 2, 2) == "{}" ? 3 : 1;
                continue;
            }
            if (c == '_' || c == '%' || c == '&' || c == '#' || c == '$' || c == '{' || c == '}') continue;
            if (text.substr(i, 15) == "\\textasciitilde") {
                out += '~';
                i += 14;
                if (text.substr(i + 1, 2) == "{}") i += 2;
                continue;
            }
        }
        if (IsSpace(text[i])) {
            if (text[i] == '\n') while (i + 1 < text.size() && IsSpace(text[i + 1])) ++i; // a wrapped address
            else out += ' ';
            continue;
        }
        out += text[i];
    }
    return out;
}
bool BalancedBraces(std::string_view s) {
    std::size_t open = 0;
    for (const char c : s) {
        if (c == '{') ++open;
        else if (c == '}' && open-- == 0) return false;
    }
    return open == 0;
}
void EncodeTex(Context& context, std::string& out, std::string_view text, const TexEncoding& encoding) {
    struct Tag {
        std::string_view open, close, tex;
    };
    static constexpr Tag tags[] = {{"<i>", "</i>", "\\emph{"}, {"<b>", "</b>", "\\textbf{"}, {"<sup>", "</sup>", "\\textsuperscript{"}, {"<sub>", "</sub>", "\\textsubscript{"},
        {smallCaps, "</span>", "\\textsc{"}, {"<span style=\"font-variant: small-caps;\">", "</span>", "\\textsc{"}, {nocase, "</span>", "{"}};
    std::vector<const Tag*> open;
    std::size_t at = 0;
    bool wordStart = true, protectedWord = false;
    std::size_t wordOpen = 0; // tags open when the protected word began
    const auto endWord = [&] {
        if (protectedWord) out += '}';
        protectedWord = false;
    };
    // The end of the closing tag that matches an opening tag, looked up once per tag kind.
    std::map<std::string_view, std::size_t> lastClose;
    const auto closes = [&](const Tag& tag) {
        const auto [it, added] = lastClose.try_emplace(tag.close, 0);
        if (added) it->second = text.rfind(tag.close);
        return it->second != std::string_view::npos && it->second > at;
    };
    while (at < text.size()) {
        CheckOutput(context, out.size());
        const char c = text[at];
        const auto rest = text.substr(at);
        if (c == '<') {
            bool handled = false;
            if (!open.empty() && rest.substr(0, open.back()->close.size()) == open.back()->close) {
                if (protectedWord && wordOpen == open.size()) endWord();
                out += '}';
                at += open.back()->close.size();
                open.pop_back();
                handled = true;
            } else if (open.size() < 32)
                for (const auto& tag : tags)
                    if (rest.substr(0, tag.open.size()) == tag.open && closes(tag)) {
                        out += tag.tex;
                        at += tag.open.size();
                        open.push_back(&tag);
                        if (tag.open == nocase) endWord();
                        handled = true;
                        break;
                    }
            if (handled) continue;
        }
        if (c == '$') { // a formula that the reader kept as TeX
            const auto end = text.find('$', at + 1);
            const auto inner = end == std::string_view::npos ? std::string_view() : text.substr(at + 1, end - at - 1);
            if (inner.size() < 4096 && inner.find('\\') != std::string_view::npos && BalancedBraces(inner) && inner.back() != '\\') {
                out.append(text.substr(at, end + 1 - at));
                at = end + 1;
                continue;
            }
        }
        if (IsSpace(c)) {
            if (protectedWord && wordOpen == open.size()) endWord();
            wordStart = true;
            ++at;
            if (c == '\n') out += "\n\n";
            else out += ' ';
            continue;
        }
        if (wordStart && encoding.protectCase && !protectedWord) {
            wordStart = false;
            bool first = true, capital = false;
            for (std::size_t k = at; k < text.size() && !IsSpace(text[k]) && text[k] != '<' && k < at + 200;) {
                const auto letter = BaseLetter(NextCodePoint(text, k));
                if (letter >= 'A' && letter <= 'Z' && !first) capital = true;
                if ((letter >= 'A' && letter <= 'Z') || (letter >= 'a' && letter <= 'z')) first = false;
            }
            const bool inNocase = std::any_of(open.begin(), open.end(), [](const Tag* t) { return t->open == nocase; });
            if (capital && !inNocase) {
                out += '{';
                // "{\" starts a special character that BibTeX would still recase.
                protectedWord = true;
                wordOpen = open.size();
            }
        }
        wordStart = false;
        if (static_cast<unsigned char>(c) >= 0x80) {
            const auto start = at;
            const auto point = NextCodePoint(text, at);
            if (point == 0xa0) out += '~';
            else if (!encoding.ascii) out += text.substr(start, at - start);
            else if (point == 0x2013) out += "--";
            else if (point == 0x2014) out += "---";
            else if (point == 0x201c) out += "``";
            else if (point == 0x201d) out += "''";
            else if (point == 0x2009) out += "\\,";
            else {
                std::string encoded;
                if (EncodeCharacter(encoded, point, true)) out += encoded;
                else {
                    out += text.substr(start, at - start);
                    context.tally.add("non_ascii_characters_kept");
                }
            }
            continue;
        }
        ++at;
        switch (c) {
            case '\\': out += "\\textbackslash{}"; break;
            case '{': out += "\\textbraceleft{}"; break;
            case '}': out += "\\textbraceright{}"; break;
            case '~': out += "\\textasciitilde{}"; break;
            case '^': out += "\\textasciicircum{}"; break;
            case '`': out += "\\textasciigrave{}"; break;
            case '#': case '%': case '&': case '_': case '$': out += '\\'; out += c; break;
            case '-': case '\'':
                out += c;
                if (at < text.size() && text[at] == c) out += "{}";
                break;
            default: out += c;
        }
    }
    endWord();
    for (std::size_t i = 0; i < open.size(); ++i) out += '}';
}
} // namespace arken::fmt::biblio::detail
