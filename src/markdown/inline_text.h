#pragma once

#include "markdown/document.h"

#include <span>
#include <string>
#include <string_view>
#include <vector>

// A block's text with its styled ranges: the edits the editor makes to them and the Markdown written for them.
namespace luciole::markdown {
  // Code, math and images are written as they are: nothing styles inside them.
  bool atomic(Style style);
  // Sorts the spans and joins overlapping or touching ones of a style (links only with the same target); drops the
  // empty ones, except an image's.
  void normalizeSpans(std::vector<Span>& spans);
  // Removes bytes [begin, end) and moves the spans with the text after them.
  void eraseText(std::string& text, std::vector<Span>& spans, std::size_t begin, std::size_t end);
  // Inserts `insert` at `at`. A span ending at `at` grows over the new text when `grow` names its style.
  void insertText(
      std::string& text, std::vector<Span>& spans, std::size_t at, std::string_view insert,
      const std::vector<Style>& grow
  );
  // The text and spans as Markdown reads them back: no whitespace at the ends of the text or around line breaks,
  // none at the ends of bold, italic and strikethrough, and a style that partly covers code or math covers all of it.
  void canonicalizeInline(std::string& text, std::vector<Span>& spans);

  // How a bold, italic or strikethrough range is marked: `**`/`*`/`~~`, `__`/`_`/`~`, or `<b>`/`<i>`/`<s>`.
  enum class Delimiters : std::uint8_t { Stars, Underscores, Html };
  // Markdown for canonical inline text, with `delimiters[i]` marking `spans[i]` (Stars where it is missing).
  // `continuation` follows each line break: the quote marks and list indents. A table `cell` is one line: line
  // breaks are `<br>`, and pipes are escaped everywhere.
  std::string writeInline(
      std::string_view text, const std::vector<Span>& spans, std::string_view continuation,
      std::span<const Delimiters> delimiters, bool cell = false
  );
} // namespace luciole::markdown
