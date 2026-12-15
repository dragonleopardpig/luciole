#include "markdown/tex_markup.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <utility>

namespace luciole::markdown {
  namespace {
    constexpr std::string_view kThin = "\xE2\x80\x89";   // U+2009
    constexpr std::string_view kMedium = "\xE2\x81\x9F"; // U+205F
    constexpr std::string_view kQuad = "\xE2\x80\x83";   // U+2003
    constexpr int kMaxDepth = 32;

    // How a symbol sits among its neighbours: relations and binary operators get thin space on both sides.
    enum class Kind : std::uint8_t { Ordinary, Binary, Relation };

    struct Symbol {
      std::string_view name;
      std::string_view text;
      Kind kind = Kind::Ordinary;
    };

    constexpr std::array kSymbols = std::to_array<Symbol>({
        {"alpha", "α"},
        {"beta", "β"},
        {"gamma", "γ"},
        {"delta", "δ"},
        {"epsilon", "ϵ"},
        {"varepsilon", "ε"},
        {"zeta", "ζ"},
        {"eta", "η"},
        {"theta", "θ"},
        {"vartheta", "ϑ"},
        {"iota", "ι"},
        {"kappa", "κ"},
        {"lambda", "λ"},
        {"mu", "μ"},
        {"nu", "ν"},
        {"xi", "ξ"},
        {"pi", "π"},
        {"varpi", "ϖ"},
        {"rho", "ρ"},
        {"varrho", "ϱ"},
        {"sigma", "σ"},
        {"varsigma", "ς"},
        {"tau", "τ"},
        {"upsilon", "υ"},
        {"phi", "ϕ"},
        {"varphi", "φ"},
        {"chi", "χ"},
        {"psi", "ψ"},
        {"omega", "ω"},
        {"Gamma", "Γ"},
        {"Delta", "Δ"},
        {"Theta", "Θ"},
        {"Lambda", "Λ"},
        {"Xi", "Ξ"},
        {"Pi", "Π"},
        {"Sigma", "Σ"},
        {"Upsilon", "Υ"},
        {"Phi", "Φ"},
        {"Psi", "Ψ"},
        {"Omega", "Ω"},
        {"times", "×", Kind::Binary},
        {"cdot", "⋅", Kind::Binary},
        {"pm", "±", Kind::Binary},
        {"mp", "∓", Kind::Binary},
        {"div", "÷", Kind::Binary},
        {"ast", "∗", Kind::Binary},
        {"star", "⋆", Kind::Binary},
        {"circ", "∘", Kind::Binary},
        {"bullet", "∙", Kind::Binary},
        {"oplus", "⊕", Kind::Binary},
        {"otimes", "⊗", Kind::Binary},
        {"cup", "∪", Kind::Binary},
        {"cap", "∩", Kind::Binary},
        {"setminus", "∖", Kind::Binary},
        {"land", "∧", Kind::Binary},
        {"wedge", "∧", Kind::Binary},
        {"lor", "∨", Kind::Binary},
        {"vee", "∨", Kind::Binary},
        {"leq", "≤", Kind::Relation},
        {"le", "≤", Kind::Relation},
        {"geq", "≥", Kind::Relation},
        {"ge", "≥", Kind::Relation},
        {"neq", "≠", Kind::Relation},
        {"ne", "≠", Kind::Relation},
        {"approx", "≈", Kind::Relation},
        {"equiv", "≡", Kind::Relation},
        {"sim", "∼", Kind::Relation},
        {"simeq", "≃", Kind::Relation},
        {"cong", "≅", Kind::Relation},
        {"propto", "∝", Kind::Relation},
        {"ll", "≪", Kind::Relation},
        {"gg", "≫", Kind::Relation},
        {"in", "∈", Kind::Relation},
        {"notin", "∉", Kind::Relation},
        {"ni", "∋", Kind::Relation},
        {"subset", "⊂", Kind::Relation},
        {"supset", "⊃", Kind::Relation},
        {"subseteq", "⊆", Kind::Relation},
        {"supseteq", "⊇", Kind::Relation},
        {"perp", "⊥", Kind::Relation},
        {"parallel", "∥", Kind::Relation},
        {"mid", "∣", Kind::Relation},
        {"to", "→", Kind::Relation},
        {"rightarrow", "→", Kind::Relation},
        {"leftarrow", "←", Kind::Relation},
        {"gets", "←", Kind::Relation},
        {"leftrightarrow", "↔", Kind::Relation},
        {"Rightarrow", "⇒", Kind::Relation},
        {"implies", "⇒", Kind::Relation},
        {"Leftarrow", "⇐", Kind::Relation},
        {"Leftrightarrow", "⇔", Kind::Relation},
        {"iff", "⇔", Kind::Relation},
        {"mapsto", "↦", Kind::Relation},
        {"infty", "∞"},
        {"partial", "∂"},
        {"nabla", "∇"},
        {"sum", "∑"},
        {"prod", "∏"},
        {"coprod", "∐"},
        {"int", "∫"},
        {"iint", "∬"},
        {"iiint", "∭"},
        {"oint", "∮"},
        {"bigcup", "⋃"},
        {"bigcap", "⋂"},
        {"forall", "∀"},
        {"exists", "∃"},
        {"nexists", "∄"},
        {"neg", "¬"},
        {"lnot", "¬"},
        {"emptyset", "∅"},
        {"varnothing", "∅"},
        {"ldots", "…"},
        {"dots", "…"},
        {"cdots", "⋯"},
        {"vdots", "⋮"},
        {"ddots", "⋱"},
        {"angle", "∠"},
        {"degree", "°"},
        {"prime", "′"},
        {"hbar", "ℏ"},
        {"ell", "ℓ"},
        {"Re", "ℜ"},
        {"Im", "ℑ"},
        {"aleph", "ℵ"},
        {"dagger", "†"},
        {"langle", "⟨"},
        {"rangle", "⟩"},
        {"lfloor", "⌊"},
        {"rfloor", "⌋"},
        {"lceil", "⌈"},
        {"rceil", "⌉"},
        {"vert", "|"},
        {"Vert", "‖"},
        {"lbrace", "{"},
        {"rbrace", "}"},
        {"backslash", "\\"},
    });

    constexpr std::array kFunctions = std::to_array<std::string_view>({
        "sin",    "cos", "tan", "cot", "sec", "csc",    "sinh",   "cosh", "tanh", "coth", "arcsin", "arccos",
        "arctan", "log", "ln",  "lg",  "exp", "lim",    "max",    "min",  "sup",  "inf",  "det",    "dim",
        "ker",    "arg", "deg", "gcd", "lcm", "limsup", "liminf", "Pr",   "mod",  "tr",
    });

    // Combining marks a command puts over or under what follows it.
    constexpr std::array<std::pair<std::string_view, std::string_view>, 10> kAccents{{
        {"hat", "\xCC\x82"},
        {"widehat", "\xCC\x82"},
        {"bar", "\xCC\x84"},
        {"overline", "\xCC\x85"},
        {"underline", "\xCC\xB2"},
        {"vec", "\xE2\x83\x97"},
        {"dot", "\xCC\x87"},
        {"ddot", "\xCC\x88"},
        {"tilde", "\xCC\x83"},
        {"widetilde", "\xCC\x83"},
    }};

    constexpr std::array<std::pair<char, std::string_view>, 7> kBlackboard{{
        {'R', "ℝ"},
        {'N', "ℕ"},
        {'Z', "ℤ"},
        {'Q', "ℚ"},
        {'C', "ℂ"},
        {'P', "ℙ"},
        {'H', "ℍ"},
    }};

    bool letter(char c) { return std::isalpha(static_cast<unsigned char>(c)) != 0; }
    bool digit(char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; }

    class Reader {
    public:
      Reader(std::string_view tex, bool operand) : m_tex(tex), m_operand(operand) {}

      TexText read() {
        sequence(false);
        return std::move(m_out);
      }

    private:
      std::string_view m_tex;
      std::size_t m_at = 0;
      TexText m_out;
      int m_depth = 0;
      // The last thing put was something an operator can stand after: a binary sign after nothing is a sign.
      bool m_operand = false;

      void put(std::string_view text) {
        for (const char c : text) {
          switch (c) {
          case '&':
            m_out.markup += "&amp;";
            break;
          case '<':
            m_out.markup += "&lt;";
            break;
          case '>':
            m_out.markup += "&gt;";
            break;
          default:
            m_out.markup += c;
            break;
          }
        }
        m_out.text += text;
      }

      void tag(std::string_view markup) { m_out.markup += markup; }

      void spaced(std::string_view text, Kind kind) {
        const bool around = kind == Kind::Relation || (kind == Kind::Binary && m_operand);
        if (around) {
          put(kThin);
        }
        put(text);
        if (around) {
          put(kThin);
        }
        m_operand = false;
      }

      void skipSpaces() {
        while (m_at < m_tex.size() && std::isspace(static_cast<unsigned char>(m_tex[m_at])) != 0) {
          ++m_at;
        }
      }

      // What `read` puts, apart: for a fraction or root to look at before it is placed.
      template <typename Read> TexText capture(Read read) {
        auto saved = std::exchange(m_out, {});
        const bool operand = std::exchange(m_operand, false);
        read();
        m_operand = operand;
        return std::exchange(m_out, std::move(saved));
      }

      void place(const TexText& part) {
        m_out.markup += part.markup;
        m_out.text += part.text;
      }

      // One letter, number or symbol needs no brackets around it.
      static bool simple(const TexText& part) {
        const auto& text = part.text;
        if (text.empty()) {
          return true;
        }
        if (std::ranges::all_of(text, [](char c) { return digit(c) || c == '.'; })
            || std::ranges::all_of(text, letter)) {
          return true;
        }
        // One UTF-8 character.
        const auto lead = static_cast<unsigned char>(text.front());
        const std::size_t length = lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
        return text.size() == length;
      }

      void bracketed(const TexText& part) {
        if (simple(part)) {
          place(part);
        } else {
          put("(");
          place(part);
          put(")");
        }
      }

      // Atoms until the end, or until the closing brace of a group.
      void sequence(bool group) {
        while (m_at < m_tex.size()) {
          skipSpaces();
          if (m_at >= m_tex.size()) {
            return;
          }
          const char c = m_tex[m_at];
          if (c == '}') {
            ++m_at;
            if (group) {
              return;
            }
            put("}");
            continue;
          }
          if (c == '^' || c == '_') {
            ++m_at;
            script(c == '^');
            continue;
          }
          base();
          scripts();
        }
      }

      void scripts() {
        while (true) {
          skipSpaces();
          if (m_at >= m_tex.size() || (m_tex[m_at] != '^' && m_tex[m_at] != '_')) {
            return;
          }
          script(m_tex[m_at++] == '^');
        }
      }

      void script(bool up) {
        tag(up ? "<sup>" : "<sub>");
        argument();
        tag(up ? "</sup>" : "</sub>");
        m_operand = true;
      }

      // A group, a command, or one character.
      void argument() {
        skipSpaces();
        if (m_at >= m_tex.size()) {
          return;
        }
        if (m_tex[m_at] == '{') {
          group();
          return;
        }
        if (letter(m_tex[m_at])) {
          // One letter: `x^ab` raises only the a.
          tag("<i>");
          put(m_tex.substr(m_at++, 1));
          tag("</i>");
          m_operand = true;
          return;
        }
        if (digit(m_tex[m_at])) {
          put(m_tex.substr(m_at++, 1));
          m_operand = true;
          return;
        }
        base();
      }

      // A group starts afresh: a minus at its start is a sign, as in 10^{-3}.
      void group() {
        ++m_at;
        m_operand = false;
        if (++m_depth > kMaxDepth) {
          // Too deep to be a formula: the rest stays as written.
          put(m_tex.substr(m_at));
          m_at = m_tex.size();
        } else {
          sequence(true);
        }
        --m_depth;
      }

      // The text of a group as written, for \text and \mathbb.
      std::string_view rawGroup() {
        skipSpaces();
        if (m_at >= m_tex.size()) {
          return {};
        }
        if (m_tex[m_at] != '{') {
          return m_tex.substr(m_at++, 1);
        }
        const auto begin = ++m_at;
        int depth = 1;
        while (m_at < m_tex.size()) {
          depth += m_tex[m_at] == '{' ? 1 : m_tex[m_at] == '}' ? -1 : 0;
          if (depth == 0) {
            break;
          }
          ++m_at;
        }
        const auto text = m_tex.substr(begin, m_at - begin);
        if (m_at < m_tex.size()) {
          ++m_at;
        }
        return text;
      }

      void base() {
        const char c = m_tex[m_at];
        if (c == '{') {
          group();
          m_operand = true;
          return;
        }
        if (c == '\\') {
          command();
          return;
        }
        if (letter(c)) {
          const auto begin = m_at;
          while (m_at < m_tex.size() && letter(m_tex[m_at])) {
            ++m_at;
          }
          tag("<i>");
          put(m_tex.substr(begin, m_at - begin));
          tag("</i>");
          m_operand = true;
          return;
        }
        if (digit(c) || c == '.') {
          const auto begin = m_at;
          while (m_at < m_tex.size() && (digit(m_tex[m_at]) || m_tex[m_at] == '.')) {
            ++m_at;
          }
          put(m_tex.substr(begin, m_at - begin));
          m_operand = true;
          return;
        }
        ++m_at;
        switch (c) {
        case '=':
        case '<':
        case '>':
          spaced(std::string_view(&c, 1), Kind::Relation);
          return;
        case '+':
          spaced("+", Kind::Binary);
          return;
        case '-':
          spaced("−", Kind::Binary);
          return;
        case '*':
          spaced("∗", Kind::Binary);
          return;
        case '\'':
          put("′");
          m_operand = true;
          return;
        case '~':
          put("\xC2\xA0");
          return;
        case '&':
          put(" ");
          return;
        case '(':
        case '[':
          put(std::string_view(&c, 1));
          m_operand = false;
          return;
        default:
          break;
        }
        // Any other character, all of its UTF-8 bytes.
        auto end = m_at;
        while (end < m_tex.size() && (static_cast<unsigned char>(m_tex[end]) & 0xC0U) == 0x80U) {
          ++end;
        }
        put(m_tex.substr(m_at - 1, end - m_at + 1));
        m_at = end;
        m_operand = true;
      }

      void command() {
        ++m_at;
        if (m_at >= m_tex.size()) {
          put("\\");
          return;
        }
        if (!letter(m_tex[m_at])) {
          const char c = m_tex[m_at++];
          switch (c) {
          case ',':
            put(kThin);
            return;
          case ';':
          case ':':
          case '>':
            put(kMedium);
            return;
          case '!':
            return;
          case ' ':
          case '\\':
            put(" ");
            return;
          case '|':
            put("‖");
            return;
          default:
            put(std::string_view(&c, 1));
            m_operand = true;
            return;
          }
        }
        const auto begin = m_at;
        while (m_at < m_tex.size() && letter(m_tex[m_at])) {
          ++m_at;
        }
        const auto name = m_tex.substr(begin, m_at - begin);
        if (name == "frac" || name == "dfrac" || name == "tfrac" || name == "cfrac") {
          const auto top = capture([this] { argument(); });
          const auto bottom = capture([this] { argument(); });
          bracketed(top);
          put("⁄");
          bracketed(bottom);
          m_operand = true;
          return;
        }
        if (name == "binom") {
          const auto top = capture([this] { argument(); });
          const auto bottom = capture([this] { argument(); });
          put("(");
          place(top);
          put(" ");
          place(bottom);
          put(")");
          m_operand = true;
          return;
        }
        if (name == "sqrt") {
          skipSpaces();
          if (m_at < m_tex.size() && m_tex[m_at] == '[') {
            const auto close = m_tex.find(']', m_at);
            const auto index = m_tex.substr(m_at + 1, close == std::string_view::npos ? 0 : close - m_at - 1);
            m_at = close == std::string_view::npos ? m_tex.size() : close + 1;
            tag("<sup>");
            put(index);
            tag("</sup>");
          }
          const auto inner = capture([this] { argument(); });
          put("√");
          bracketed(inner);
          m_operand = true;
          return;
        }
        if (name == "text"
            || name == "textrm"
            || name == "mathrm"
            || name == "operatorname"
            || name == "textup"
            || name == "mbox") {
          put(rawGroup());
          m_operand = true;
          return;
        }
        if (name == "mathbb") {
          for (const char c : rawGroup()) {
            const auto* const found = std::ranges::find(kBlackboard, c, &std::pair<char, std::string_view>::first);
            put(found != kBlackboard.end() ? found->second : std::string_view(&c, 1));
          }
          m_operand = true;
          return;
        }
        if (name == "mathbf" || name == "boldsymbol" || name == "textbf" || name == "bm") {
          tag("<b>");
          argument();
          tag("</b>");
          m_operand = true;
          return;
        }
        if (name == "mathit"
            || name == "textit"
            || name == "mathcal"
            || name == "mathscr"
            || name == "mathfrak"
            || name == "mathsf"
            || name == "mathtt") {
          argument();
          m_operand = true;
          return;
        }
        if (name == "left"
            || name == "right"
            || name == "middle"
            || name == "big"
            || name == "Big"
            || name == "bigg"
            || name == "Bigg"
            || name == "bigl"
            || name == "bigr"
            || name == "Bigl"
            || name == "Bigr") {
          // The delimiter that follows is drawn as itself; `\left.` draws none.
          skipSpaces();
          if (m_at < m_tex.size() && m_tex[m_at] == '.') {
            ++m_at;
          }
          return;
        }
        if (name == "quad" || name == "qquad") {
          put(kQuad);
          if (name == "qquad") {
            put(kQuad);
          }
          return;
        }
        if (const auto* const accent =
                std::ranges::find(kAccents, name, &std::pair<std::string_view, std::string_view>::first);
            accent != kAccents.end()) {
          argument();
          put(accent->second);
          m_operand = true;
          return;
        }
        if (std::ranges::contains(kFunctions, name)) {
          put(name);
          put(kThin);
          m_operand = false;
          return;
        }
        if (const auto* const symbol = std::ranges::find(kSymbols, name, &Symbol::name); symbol != kSymbols.end()) {
          if (symbol->kind == Kind::Ordinary) {
            put(symbol->text);
            m_operand = true;
          } else {
            spaced(symbol->text, symbol->kind);
          }
          return;
        }
        // A command it does not know stays as written.
        put("\\");
        put(name);
        m_operand = true;
      }
    };
  } // namespace

  TexText texText(std::string_view tex, bool afterOperand) { return Reader(tex, afterOperand).read(); }
} // namespace luciole::markdown
