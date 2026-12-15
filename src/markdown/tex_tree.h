#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// A TeX formula read into the parts TeX stacks: fractions, roots, scripts, big operators, delimiters as tall as
// what they hold, lines over and under, and matrices. What sits on one line between them stays TeX, for texText.
namespace luciole::markdown {
  struct MathNode {
    enum class Kind : std::uint8_t {
      // Children side by side.
      Row,
      // TeX on one line, in `tex`; `afterOperand` when an operand stands before it.
      Text,
      // children[0] over children[1], with a bar unless `rule` is false.
      Fraction,
      // children[0] under a root sign; children[1] its index, an empty row for none.
      Root,
      // children[0] with children[1] raised and children[2] lowered; empty rows for none.
      Scripts,
      // A big operator, `tex` its character or name; `limits` when its scripts go over and under it in display.
      Operator,
      // children[0] between `left` and `right`; an empty one draws nothing.
      Fenced,
      // children[0] with a line over it, or under it when `under`.
      Bar,
      // `columns` wide, its cells row by row; `align` holds a column's l, c or r, the last one for the rest.
      Grid,
      // The rest of the row in a style: `tex` is d, t, s or ss.
      Style,
    };

    Kind kind = Kind::Row;
    std::string tex;
    std::vector<MathNode> children;
    std::string left;
    std::string right;
    std::string align;
    std::size_t columns = 0;
    // For a fraction, the style its parts take: d as \dfrac, t as \tfrac, else as the fraction's.
    char style = 0;
    bool rule = true;
    bool limits = false;
    bool under = false;
    bool afterOperand = false;
    // A grid as aligned equations: columns go right, left, right, left, with no room inside a pair.
    bool equations = false;
    // A big operator drawn larger in display, as an integral or sum, not one written as a name, as lim.
    bool big = false;
  };

  // The formula as a row of parts.
  MathNode readTex(std::string_view tex);

  // Whether the formula has a part only drawing it stacked shows: a fraction, root, binomial, matrix or cases, a
  // line over or under, delimiters around one of these, or in display a big operator.
  bool stackedMath(std::string_view tex, bool display);
} // namespace luciole::markdown
