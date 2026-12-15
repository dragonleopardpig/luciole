#include "markdown/tex_tree.h"

#include <algorithm>
#include <array>
#include <optional>
#include <utility>

namespace luciole::markdown {
  namespace {
    // Deeper than this is not a formula: the rest stays text.
    constexpr int kMaxDepth = 40;

    struct BigOperator {
      std::string_view name;
      std::string_view text;
      bool limits = true;
      bool big = true;
    };

    constexpr std::array kOperators = std::to_array<BigOperator>({
        {"sum", "∑"},
        {"prod", "∏"},
        {"coprod", "∐"},
        {"bigcup", "⋃"},
        {"bigcap", "⋂"},
        {"bigoplus", "⨁"},
        {"bigotimes", "⨂"},
        {"bigodot", "⨀"},
        {"biguplus", "⨄"},
        {"bigsqcup", "⨆"},
        {"bigvee", "⋁"},
        {"bigwedge", "⋀"},
        {"int", "∫", false},
        {"iint", "∬", false},
        {"iiint", "∭", false},
        {"oint", "∮", false},
        {"lim", "lim", true, false},
        {"limsup", "lim\xE2\x80\x89sup", true, false},
        {"liminf", "lim\xE2\x80\x89inf", true, false},
        {"max", "max", true, false},
        {"min", "min", true, false},
        {"sup", "sup", true, false},
        {"inf", "inf", true, false},
        {"det", "det", true, false},
        {"gcd", "gcd", true, false},
        {"Pr", "Pr", true, false},
        {"argmax", "arg\xE2\x80\x89max", true, false},
        {"argmin", "arg\xE2\x80\x89min", true, false},
    });

    constexpr std::array kDelimiters = std::to_array<std::pair<std::string_view, std::string_view>>({
        {"(", "("},       {")", ")"},        {"[", "["},           {"]", "]"},        {"\\{", "{"},
        {"\\}", "}"},     {"\\lbrace", "{"}, {"\\rbrace", "}"},    {"\\lbrack", "["}, {"\\rbrack", "]"},
        {"|", "|"},       {"\\|", "‖"},      {"\\vert", "|"},      {"\\Vert", "‖"},   {"\\lvert", "|"},
        {"\\rvert", "|"}, {"\\lVert", "‖"},  {"\\rVert", "‖"},     {"\\langle", "⟨"}, {"\\rangle", "⟩"},
        {"<", "⟨"},       {">", "⟩"},        {"\\lfloor", "⌊"},    {"\\rfloor", "⌋"}, {"\\lceil", "⌈"},
        {"\\rceil", "⌉"}, {"/", "/"},        {"\\backslash", "∖"}, {".", ""},
    });

    // Commands whose argument is text, read as it is.
    constexpr std::array kTextArguments = std::to_array<std::string_view>(
        {"text", "textrm", "mathrm", "operatorname", "textup", "mbox", "mathbb", "textbf", "textit"}
    );

    struct Environment {
      std::string_view name;
      std::string_view left;
      std::string_view right;
      std::string_view align;
      bool equations = false;
    };

    constexpr std::array kEnvironments = std::to_array<Environment>({
        {"matrix", "", "", "c"},          {"smallmatrix", "", "", "c"},   {"pmatrix", "(", ")", "c"},
        {"bmatrix", "[", "]", "c"},       {"Bmatrix", "{", "}", "c"},     {"vmatrix", "|", "|", "c"},
        {"Vmatrix", "‖", "‖", "c"},       {"cases", "{", "", "l"},        {"dcases", "{", "", "l"},
        {"rcases", "", "}", "l"},         {"array", "", "", "c"},         {"aligned", "", "", "rl", true},
        {"align", "", "", "rl", true},    {"align*", "", "", "rl", true}, {"alignat", "", "", "rl", true},
        {"alignat*", "", "", "rl", true}, {"split", "", "", "rl", true},  {"gathered", "", "", "c"},
        {"gather", "", "", "c"},          {"gather*", "", "", "c"},       {"equation", "", "", "c"},
        {"equation*", "", "", "c"},
    });

    bool letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
    bool digit(char c) { return c >= '0' && c <= '9'; }
    bool space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

    MathNode made(MathNode::Kind kind) {
      MathNode node;
      node.kind = kind;
      return node;
    }

    bool plain(const MathNode& row) {
      return std::ranges::all_of(row.children, [](const MathNode& child) {
        return child.kind == MathNode::Kind::Text;
      });
    }

    class Reader {
    public:
      explicit Reader(std::string_view tex) : m_tex(tex) {}

      MathNode read() { return row(Stop::End); }

    private:
      enum class Stop : std::uint8_t { End, Brace, Bracket, Right, Cell };

      std::string_view m_tex;
      std::size_t m_at = 0;
      int m_depth = 0;

      [[nodiscard]] bool at(std::string_view text) const { return m_tex.substr(m_at).starts_with(text); }

      void skipSpaces() {
        while (m_at < m_tex.size() && space(m_tex[m_at])) {
          ++m_at;
        }
      }

      // A command's name at the cursor, after its backslash; one character when it is not letters.
      [[nodiscard]] std::string_view nameAt(std::size_t from) const {
        auto end = from;
        while (end < m_tex.size() && letter(m_tex[end])) {
          ++end;
        }
        if (end == from && from < m_tex.size()) {
          ++end;
        }
        return m_tex.substr(from, end - from);
      }

      // Whether the row ends here; a closing brace or bracket is taken.
      bool ends(Stop stop, int& brackets) {
        const char c = m_tex[m_at];
        switch (stop) {
        case Stop::Brace:
          if (c == '}') {
            ++m_at;
            return true;
          }
          return false;
        case Stop::Bracket:
          brackets += c == '[' ? 1 : 0;
          if (c == ']' && brackets-- == 0) {
            ++m_at;
            return true;
          }
          return false;
        case Stop::Right:
          return at("\\right") && !letter(m_at + 6 < m_tex.size() ? m_tex[m_at + 6] : ' ');
        case Stop::Cell:
          return c == '&' || at("\\\\") || (at("\\end") && !letter(m_at + 4 < m_tex.size() ? m_tex[m_at + 4] : ' '));
        case Stop::End:
          return false;
        }
        return false;
      }

      MathNode row(Stop stop) {
        auto out = made(MathNode::Kind::Row);
        if (++m_depth > kMaxDepth) {
          out.children.push_back(text(m_tex.substr(m_at), false));
          m_at = m_tex.size();
          --m_depth;
          return out;
        }
        std::size_t raw = m_at;
        bool operand = false;
        int brackets = 0;
        // The text since the last part, without the spaces around it: they never count in a formula.
        const auto flush = [&](std::size_t end) {
          auto run = m_tex.substr(raw, end > raw ? end - raw : 0);
          const auto first = run.find_first_not_of(" \t\r\n");
          if (first != std::string_view::npos) {
            run = run.substr(first, run.find_last_not_of(" \t\r\n") - first + 1);
            out.children.push_back(text(run, operand));
          }
        };
        while (m_at < m_tex.size()) {
          const auto begin = m_at;
          if (ends(stop, brackets)) {
            flush(begin);
            raw = m_at;
            --m_depth;
            return out;
          }
          auto part = atom();
          const auto scripted = m_at;
          skipSpaces();
          const bool scripts = m_at < m_tex.size() && (m_tex[m_at] == '^' || m_tex[m_at] == '_');
          if (!part && !scripts) {
            continue;
          }
          if (part && part->kind == MathNode::Kind::Style) {
            flush(begin);
            out.children.push_back(std::move(*part));
            raw = m_at;
            continue;
          }
          std::optional<MathNode> up;
          std::optional<MathNode> down;
          if (scripts) {
            readScripts(up, down);
          }
          const bool plainScripts = (!up || plain(*up)) && (!down || plain(*down));
          if (!part && plainScripts) {
            continue;
          }
          flush(begin);
          MathNode node = part ? std::move(*part) : text(m_tex.substr(begin, scripted - begin), operand);
          if (up || down) {
            auto base = std::move(node);
            node = made(MathNode::Kind::Scripts);
            node.children.push_back(std::move(base));
            node.children.push_back(up ? std::move(*up) : made(MathNode::Kind::Row));
            node.children.push_back(down ? std::move(*down) : made(MathNode::Kind::Row));
          }
          const bool isOperator = node.kind == MathNode::Kind::Operator
              || (node.kind == MathNode::Kind::Scripts && node.children[0].kind == MathNode::Kind::Operator);
          out.children.push_back(std::move(node));
          operand = !isOperator;
          raw = m_at;
        }
        flush(m_at);
        --m_depth;
        return out;
      }

      static MathNode text(std::string_view tex, bool operand) {
        auto node = made(MathNode::Kind::Text);
        node.tex = tex;
        node.afterOperand = operand;
        return node;
      }

      // Raised and lowered parts after an atom, at most one of each; the last one written wins.
      void readScripts(std::optional<MathNode>& up, std::optional<MathNode>& down) {
        while (true) {
          skipSpaces();
          if (m_at >= m_tex.size() || (m_tex[m_at] != '^' && m_tex[m_at] != '_')) {
            return;
          }
          const bool raised = m_tex[m_at++] == '^';
          (raised ? up : down) = argument();
        }
      }

      // A group, a command, or one character, as a row.
      MathNode argument() {
        skipSpaces();
        if (m_at >= m_tex.size()) {
          return made(MathNode::Kind::Row);
        }
        if (m_tex[m_at] == '{') {
          ++m_at;
          return row(Stop::Brace);
        }
        auto out = made(MathNode::Kind::Row);
        const auto begin = m_at;
        if (m_tex[m_at] == '\\') {
          if (auto part = atom()) {
            out.children.push_back(std::move(*part));
            return out;
          }
        } else {
          // One character, all of its UTF-8 bytes.
          ++m_at;
          while (m_at < m_tex.size() && (static_cast<unsigned char>(m_tex[m_at]) & 0xC0U) == 0x80U) {
            ++m_at;
          }
        }
        out.children.push_back(text(m_tex.substr(begin, m_at - begin), false));
        return out;
      }

      // What the delimiter after \left or \right draws.
      std::string delimiter() {
        skipSpaces();
        for (const auto& [name, drawn] : kDelimiters) {
          if (at(name)
              && (!name.starts_with('\\')
                  || name.size() == 2
                  || m_at + name.size() >= m_tex.size()
                  || !letter(m_tex[m_at + name.size()]))) {
            m_at += name.size();
            return std::string(drawn);
          }
        }
        return {};
      }

      // The braces' text after \begin or \end.
      std::string_view braced() {
        skipSpaces();
        if (m_at >= m_tex.size() || m_tex[m_at] != '{') {
          return {};
        }
        const auto close = m_tex.find('}', m_at);
        if (close == std::string_view::npos) {
          return {};
        }
        const auto name = m_tex.substr(m_at + 1, close - m_at - 1);
        m_at = close + 1;
        return name;
      }

      void skipGroup() {
        skipSpaces();
        if (m_at >= m_tex.size()) {
          return;
        }
        if (m_tex[m_at] != '{') {
          ++m_at;
          return;
        }
        int depth = 0;
        do {
          depth += m_tex[m_at] == '{' ? 1 : m_tex[m_at] == '}' ? -1 : 0;
          ++m_at;
        } while (m_at < m_tex.size() && depth > 0);
      }

      // One atom at the cursor: a part to stack, or none when it is text that stays in the row.
      std::optional<MathNode> atom() {
        const char c = m_tex[m_at];
        if (space(c)) {
          skipSpaces();
          return std::nullopt;
        }
        if (c == '{') {
          ++m_at;
          auto group = row(Stop::Brace);
          if (plain(group)) {
            return std::nullopt;
          }
          return group;
        }
        if (c == '\\') {
          return command();
        }
        if (letter(c) || digit(c)) {
          const bool word = letter(c);
          while (m_at < m_tex.size() && (word ? letter(m_tex[m_at]) : digit(m_tex[m_at]) || m_tex[m_at] == '.')) {
            ++m_at;
          }
          return std::nullopt;
        }
        if (c == '^' || c == '_') {
          // A script with nothing before it: the row reads it.
          return std::nullopt;
        }
        ++m_at;
        while (m_at < m_tex.size() && (static_cast<unsigned char>(m_tex[m_at]) & 0xC0U) == 0x80U) {
          ++m_at;
        }
        return std::nullopt;
      }

      std::optional<MathNode> command() {
        const auto name = nameAt(m_at + 1);
        m_at += 1 + name.size();
        if (name == "frac" || name == "dfrac" || name == "tfrac" || name == "cfrac") {
          auto node = made(MathNode::Kind::Fraction);
          node.style = name == "dfrac" || name == "cfrac" ? 'd' : name == "tfrac" ? 't' : 0;
          node.children.push_back(argument());
          node.children.push_back(argument());
          return node;
        }
        if (name == "binom" || name == "dbinom" || name == "tbinom") {
          auto fraction = made(MathNode::Kind::Fraction);
          fraction.rule = false;
          fraction.style = name == "dbinom" ? 'd' : name == "tbinom" ? 't' : 0;
          fraction.children.push_back(argument());
          fraction.children.push_back(argument());
          auto node = made(MathNode::Kind::Fenced);
          node.left = "(";
          node.right = ")";
          node.children.push_back(std::move(fraction));
          return node;
        }
        if (name == "sqrt") {
          auto node = made(MathNode::Kind::Root);
          skipSpaces();
          MathNode index = made(MathNode::Kind::Row);
          if (m_at < m_tex.size() && m_tex[m_at] == '[') {
            ++m_at;
            index = row(Stop::Bracket);
          }
          node.children.push_back(argument());
          node.children.push_back(std::move(index));
          return node;
        }
        if (name == "left") {
          auto node = made(MathNode::Kind::Fenced);
          node.left = delimiter();
          node.children.push_back(row(Stop::Right));
          if (at("\\right")) {
            m_at += 6;
            node.right = delimiter();
          }
          return node;
        }
        if (name == "overline" || name == "underline") {
          auto node = made(MathNode::Kind::Bar);
          node.under = name == "underline";
          node.children.push_back(argument());
          return node;
        }
        if (name == "displaystyle" || name == "textstyle" || name == "scriptstyle" || name == "scriptscriptstyle") {
          auto node = made(MathNode::Kind::Style);
          node.tex = name == "displaystyle" ? "d" : name == "textstyle" ? "t" : name == "scriptstyle" ? "s" : "ss";
          return node;
        }
        if (name == "begin") {
          return environment();
        }
        if (const auto* const found = std::ranges::find(kOperators, name, &BigOperator::name);
            found != kOperators.end()) {
          auto node = made(MathNode::Kind::Operator);
          node.tex = found->text;
          node.limits = found->limits;
          node.big = found->big;
          while (true) {
            skipSpaces();
            if (at("\\limits") || at("\\nolimits")) {
              node.limits = at("\\limits");
              m_at += node.limits ? 7 : 9;
              continue;
            }
            break;
          }
          return node;
        }
        if (std::ranges::contains(kTextArguments, name)) {
          skipGroup();
        }
        return std::nullopt;
      }

      std::optional<MathNode> environment() {
        const auto begin = m_at;
        const auto name = braced();
        const auto* const found = std::ranges::find(kEnvironments, name, &Environment::name);
        if (found == kEnvironments.end()) {
          m_at = begin;
          return std::nullopt;
        }
        auto grid = made(MathNode::Kind::Grid);
        grid.align = found->align;
        grid.equations = found->equations;
        if (name == "array" || name.starts_with("alignat")) {
          const auto spec = braced();
          if (name == "array") {
            grid.align.clear();
            for (const char c : spec) {
              if (c == 'l' || c == 'c' || c == 'r') {
                grid.align.push_back(c);
              }
            }
            if (grid.align.empty()) {
              grid.align = "c";
            }
          }
        }
        std::vector<std::vector<MathNode>> rows(1);
        while (true) {
          rows.back().push_back(row(Stop::Cell));
          if (m_at >= m_tex.size()) {
            break;
          }
          if (m_tex[m_at] == '&') {
            ++m_at;
            continue;
          }
          if (at("\\\\")) {
            m_at += 2;
            skipSpaces();
            if (m_at < m_tex.size() && m_tex[m_at] == '[') {
              const auto close = m_tex.find(']', m_at);
              m_at = close == std::string_view::npos ? m_tex.size() : close + 1;
            }
            rows.emplace_back();
            continue;
          }
          m_at += 4;
          (void)braced();
          break;
        }
        const auto empty = [](const std::vector<MathNode>& cells) {
          return cells.size() == 1 && cells.front().children.empty();
        };
        while (rows.size() > 1 && empty(rows.back())) {
          rows.pop_back();
        }
        for (const auto& cells : rows) {
          grid.columns = std::max(grid.columns, cells.size());
        }
        for (auto& cells : rows) {
          cells.resize(grid.columns, made(MathNode::Kind::Row));
          for (auto& cell : cells) {
            grid.children.push_back(std::move(cell));
          }
        }
        if (found->left.empty() && found->right.empty()) {
          return grid;
        }
        auto node = made(MathNode::Kind::Fenced);
        node.left = found->left;
        node.right = found->right;
        node.children.push_back(std::move(grid));
        return node;
      }
    };

    bool stacked(const MathNode& node, bool display) {
      switch (node.kind) {
      case MathNode::Kind::Text:
      case MathNode::Kind::Style:
        return false;
      case MathNode::Kind::Fraction:
      case MathNode::Kind::Root:
      case MathNode::Kind::Bar:
      case MathNode::Kind::Grid:
        return true;
      case MathNode::Kind::Operator:
        return display && node.big;
      case MathNode::Kind::Scripts:
        if (node.children[0].kind == MathNode::Kind::Operator
            && display
            && (node.children[0].limits || node.children[0].big)) {
          return true;
        }
        break;
      case MathNode::Kind::Fenced:
      case MathNode::Kind::Row:
        break;
      }
      for (const auto& child : node.children) {
        if (child.kind == MathNode::Kind::Style) {
          display = child.tex == "d";
        }
        if (stacked(child, display)) {
          return true;
        }
      }
      return false;
    }
  } // namespace

  MathNode readTex(std::string_view tex) { return Reader(tex).read(); }

  bool stackedMath(std::string_view tex, bool display) { return stacked(readTex(tex), display); }
} // namespace luciole::markdown
