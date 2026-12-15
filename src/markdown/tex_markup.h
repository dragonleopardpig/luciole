#pragma once

#include <string>
#include <string_view>

// A TeX formula drawn as text: what the formatted editor shows for math the caret is not in.
namespace luciole::markdown {
  struct TexText {
    // Pango markup: letters in italics, ^ and _ as raised and lowered text, \frac as a⁄b, \sqrt as √(x), Greek
    // letters and symbols as their characters, and what it cannot read kept as written.
    std::string markup;
    // The text the markup shows, without its tags.
    std::string text;
  };

  // With `afterOperand`, the text follows an operand, as after a fraction: a minus at its start is a binary minus.
  TexText texText(std::string_view tex, bool afterOperand = false);
} // namespace luciole::markdown
