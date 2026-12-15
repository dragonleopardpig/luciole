#include "markdown/document.h"
#include "markdown/inline_text.h"

#include <algorithm>
#include <glib.h>

namespace luciole::markdown {
  namespace {
    bool list(const Container& container) { return container.kind != Container::Kind::Quote; }

    std::string marker(const Container& container, int number) {
      return container.kind == Container::Kind::Bullet ? std::string(1, container.marker)
                                                       : std::to_string(number) + container.marker;
    }

    void trimRight(std::string& text) {
      while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) {
        text.pop_back();
      }
    }

    // Columns a monospace font gives the text: a table's source lines up in them.
    std::size_t displayWidth(std::string_view text) {
      std::size_t width = 0;
      for (const char* at = text.data(); at < text.data() + text.size(); at = g_utf8_next_char(at)) {
        const auto c = g_utf8_get_char(at);
        width += g_unichar_iszerowidth(c) ? 0 : g_unichar_iswide(c) ? 2 : 1;
      }
      return width;
    }

    // The spans read back from text that is `text` with marks shown as characters, moved onto `text`; empty when
    // the read-back text is something else.
    std::vector<Span> alignedSpans(std::string_view text, const Block& back) {
      std::vector<std::size_t> map(back.text.size() + 1);
      std::size_t at = 0;
      for (std::size_t i = 0; i < back.text.size(); ++i) {
        map[i] = at;
        if (at < text.size() && text[at] == back.text[i]) {
          ++at;
        }
      }
      map[back.text.size()] = at;
      if (at != text.size()) {
        return {};
      }
      auto spans = back.spans;
      for (auto& span : spans) {
        span.begin = map[span.begin];
        span.end = map[span.end];
      }
      return spans;
    }

    class Writer {
    public:
      std::string out;

      void add(const Block& block) {
        if (leftOut(block)) {
          return;
        }
        number(block);
        if (m_previous != nullptr) {
          out += '\n';
          if (blankBetween(*m_previous, block)) {
            auto blank = prefix(block, sharedContainers(*m_previous, block), false);
            trimRight(blank);
            out += blank;
            out += '\n';
          }
        }
        write(block);
        m_previous = &block;
      }

      // A table: its cells, from its first.
      void table(std::span<const Block> cells) {
        const auto& first = cells.front();
        number(first);
        if (m_previous != nullptr) {
          out += '\n';
          if (blankBetween(*m_previous, first)) {
            auto blank = prefix(first, sharedContainers(*m_previous, first), false);
            trimRight(blank);
            out += blank;
            out += '\n';
          }
        }
        std::size_t rows = 0;
        std::size_t columns = 0;
        for (const auto& cell : cells) {
          rows = std::max(rows, static_cast<std::size_t>(cell.row) + 1);
          columns = std::max(columns, static_cast<std::size_t>(cell.column) + 1);
        }
        std::vector<std::vector<std::string>> texts(rows, std::vector<std::string>(columns));
        std::vector<char> aligns(columns, '\0');
        for (const auto& cell : cells) {
          const auto column = static_cast<std::size_t>(cell.column);
          texts[static_cast<std::size_t>(cell.row)][column] = inlineMarkdown(cell.text, cell.spans, {}, true);
          if (cell.row == 0) {
            aligns[column] = cell.align;
          }
        }
        std::vector<std::size_t> widths(columns, 3);
        for (const auto& row : texts) {
          for (std::size_t column = 0; column < columns; ++column) {
            widths[column] = std::max(widths[column], displayWidth(row[column]));
          }
        }
        const auto continuation = prefix(first, first.path.size(), false);
        out += prefix(first, first.path.size(), true);
        tableRow(texts.front(), aligns, widths);
        out += '\n';
        out += continuation;
        out += '|';
        for (std::size_t column = 0; column < columns; ++column) {
          std::string dashes(widths[column], '-');
          if (aligns[column] == 'l' || aligns[column] == 'c') {
            dashes.front() = ':';
          }
          if (aligns[column] == 'c' || aligns[column] == 'r') {
            dashes.back() = ':';
          }
          out += ' ' + dashes + " |";
        }
        for (std::size_t row = 1; row < rows; ++row) {
          out += '\n';
          out += continuation;
          tableRow(texts[row], aligns, widths);
        }
        m_previous = &cells.back();
      }

    private:
      const Block* m_previous = nullptr;
      // Per path depth: the number of the current item of an ordered list there.
      std::vector<int> m_numbers;

      void number(const Block& block) {
        const auto shared = m_previous != nullptr ? sharedContainers(*m_previous, block) : 0;
        m_numbers.resize(block.path.size());
        for (auto depth = shared; depth < block.path.size(); ++depth) {
          m_numbers[depth] = block.path[depth].start - 1;
        }
        if (const auto depth = itemDepth(block); depth >= 0 && !block.continues) {
          ++m_numbers[static_cast<std::size_t>(depth)];
        }
      }

      // The quote marks and list indents of the first `depth` containers; `first` puts the item marker in.
      std::string prefix(const Block& block, std::size_t depth, bool first) const {
        std::string text;
        const auto item = itemDepth(block);
        for (std::size_t i = 0; i < depth && i < block.path.size(); ++i) {
          const auto& container = block.path[i];
          if (!list(container)) {
            text += "> ";
            continue;
          }
          const auto mark = marker(container, m_numbers[i]);
          if (first && static_cast<int>(i) == item && !block.continues) {
            text += mark + ' ';
            if (block.task) {
              text += block.checked ? "[x] " : "[ ] ";
            }
          } else {
            text.append(mark.size() + 1, ' ');
          }
        }
        return text;
      }

      // A row's cells padded to their columns, as their alignment places them.
      void tableRow(
          const std::vector<std::string>& texts, const std::vector<char>& aligns, const std::vector<std::size_t>& widths
      ) {
        out += '|';
        for (std::size_t column = 0; column < texts.size(); ++column) {
          const auto pad = widths[column] - displayWidth(texts[column]);
          const auto left = aligns[column] == 'r' ? pad : aligns[column] == 'c' ? pad / 2 : 0;
          out += ' ';
          out.append(left, ' ');
          out += texts[column];
          out.append(pad - left, ' ');
          out += " |";
        }
      }

      bool blankBetween(const Block& previous, const Block& next) const {
        if (opensEmptyItem(previous, next)) {
          return false;
        }
        if (needsBlankLine(previous, next)) {
          return true;
        }
        // Only the deepest container holding both says how they are spaced: a loose list nested in a tight item
        // leaves the outer list tight, and a quote is spaced like the document.
        const auto shared = sharedContainers(previous, next);
        return shared == 0 || !list(previous.path[shared - 1]) || !previous.path[shared - 1].tight;
      }

      void write(const Block& block) {
        const auto first = prefix(block, block.path.size(), true);
        const auto continuation = prefix(block, block.path.size(), false);
        out += first;
        switch (block.kind) {
        case BlockKind::Paragraph:
          out += inlineMarkdown(block.text, block.spans, continuation);
          break;
        case BlockKind::Heading:
          heading(block);
          break;
        case BlockKind::CodeBlock:
          code(block, continuation);
          break;
        case BlockKind::Rule:
          // `- ---` would read as a rule outside the list.
          out += itemDepth(block) >= 0 && !block.continues ? "***" : "---";
          break;
        case BlockKind::Raw:
          lines(block.text, continuation);
          break;
        case BlockKind::Cell:
          // Cells are written as their table, by table().
          out += inlineMarkdown(block.text, block.spans, continuation, true);
          break;
        }
        trimTrailingLine();
      }

      void heading(const Block& block) {
        auto text = block.text;
        auto spans = block.spans;
        for (auto& c : text) {
          c = c == '\n' ? ' ' : c;
        }
        for (auto at = text.find(kLineBreak); at != std::string::npos; at = text.find(kLineBreak, at)) {
          eraseText(text, spans, at, at + kLineBreak.size());
          insertText(text, spans, at, " ", {});
        }
        auto written = inlineMarkdown(text, spans, {});
        out.append(static_cast<std::size_t>(std::clamp(block.level, 1, 6)), '#');
        // A `#` ending the text would read as the heading's closing marks.
        if (written.ends_with('#')) {
          std::size_t slashes = 0;
          while (slashes + 1 < written.size() && written[written.size() - 2 - slashes] == '\\') {
            ++slashes;
          }
          if (slashes % 2 == 0) {
            written.insert(written.size() - 1, "\\");
          }
        }
        if (!written.empty()) {
          out += ' ';
          out += written;
        }
      }

      void code(const Block& block, const std::string& continuation) {
        std::size_t longest = 0;
        for (std::size_t i = 0; i < block.text.size();) {
          const auto run = block.text.find_first_not_of('`', i);
          const auto length = (run == std::string::npos ? block.text.size() : run) - i;
          longest = std::max(longest, length);
          i += std::max<std::size_t>(length, 1);
        }
        const std::string fence(std::max<std::size_t>(3, longest + 1), '`');
        out += fence + block.info;
        out += '\n';
        if (!block.text.empty()) {
          lines(block.text, continuation, true);
          out += '\n';
        }
        out += continuation + fence;
      }

      // Each line after the first gets the continuation; with `all`, the first does too.
      void lines(const std::string& text, const std::string& continuation, bool all = false) {
        std::size_t begin = 0;
        bool first = !all;
        while (true) {
          const auto end = text.find('\n', begin);
          const auto line =
              std::string_view(text).substr(begin, end == std::string::npos ? std::string::npos : end - begin);
          if (!first) {
            auto lead = continuation;
            if (line.empty()) {
              trimRight(lead);
            }
            out += lead;
          }
          out += line;
          first = false;
          if (end == std::string::npos) {
            return;
          }
          out += '\n';
          begin = end + 1;
        }
      }

      void trimTrailingLine() {
        const auto start = out.rfind('\n') == std::string::npos ? 0 : out.rfind('\n') + 1;
        auto end = out.size();
        while (end > start && (out[end - 1] == ' ' || out[end - 1] == '\t')) {
          --end;
        }
        out.resize(end);
      }

      // Writes the text so it reads back as the same text and styles. Every range starts with `**`, `*` or `~~`;
      // a range that does not read back moves on to `__`, `_` or `~`, then to an HTML tag, so one awkward range
      // leaves the others as they are.
      // A table `cell` is checked read back in a table of its own.
      static std::string
      inlineMarkdown(std::string text, std::vector<Span> spans, const std::string& continuation, bool cell = false) {
        canonicalizeInline(text, spans);
        const auto marked = [](const Span& span) {
          return span.style == Style::Bold || span.style == Style::Italic || span.style == Style::Strike;
        };
        std::vector<Delimiters> chosen(spans.size(), Delimiters::Stars);
        const auto raise = [&](std::size_t index) {
          if (!marked(spans[index]) || chosen[index] == Delimiters::Html) {
            return false;
          }
          chosen[index] = chosen[index] == Delimiters::Stars ? Delimiters::Underscores : Delimiters::Html;
          return true;
        };
        for (int round = 0; round < 8; ++round) {
          const auto written = writeInline(text, spans, {}, chosen, cell);
          const auto back = parseBlocks(cell ? "| " + written + " |\n| --- |\n" : written);
          const bool paragraph =
              back.size() == 1 && back.front().kind == (cell ? BlockKind::Cell : BlockKind::Paragraph);
          if (text.empty() || (paragraph && back.front().text == text && back.front().spans == spans)) {
            return writeInline(text, spans, continuation, chosen, cell);
          }
          bool raised = false;
          const auto found = paragraph ? alignedSpans(text, back.front()) : std::vector<Span>{};
          for (std::size_t i = 0; i < spans.size(); ++i) {
            if (!std::ranges::contains(found, spans[i])) {
              raised = raise(i) || raised;
            }
          }
          // Every range read back, yet something else came out: move them all on.
          for (std::size_t i = 0; !raised && i < spans.size(); ++i) {
            raised = raise(i) || raised;
          }
          if (!raised) {
            break;
          }
        }
        chosen.assign(spans.size(), Delimiters::Html);
        return writeInline(text, spans, continuation, chosen, cell);
      }
    };
  } // namespace

  bool needsBlankLine(const Block& previous, const Block& next) {
    // A table cannot break into a paragraph, and a line right under a table is one more row of it.
    if (previous.kind == BlockKind::Raw
        || next.kind == BlockKind::Raw
        || next.kind == BlockKind::Rule
        || (next.continues && next.kind == BlockKind::Paragraph)
        || tableStart(next)
        || (previous.kind == BlockKind::Cell && next.kind != BlockKind::Cell)) {
      return true;
    }
    // An empty task box with more of its item under it: md4c sees no box over a quote or code block, and a
    // paragraph would join the box's. A list right in the item reads fine.
    if (previous.task && blankParagraph(previous)) {
      const auto at = static_cast<std::size_t>(itemDepth(previous));
      const bool inside =
          sharedContainers(previous, next) > at && (next.continues || itemDepth(next) > static_cast<int>(at));
      if (inside && (next.path.size() <= at + 1 || !list(next.path[at + 1]))) {
        return true;
      }
    }
    // md4c sees no task box right after a quote in the item before it.
    if (next.task) {
      const auto shared = sharedContainers(previous, next);
      if (static_cast<int>(shared) > itemDepth(next)
          && std::any_of(
              previous.path.begin() + static_cast<long>(shared), previous.path.end(),
              [](const Container& container) { return container.kind == Container::Kind::Quote; }
          )) {
        return true;
      }
    }
    // A list starting right under a paragraph's line must be one that can break into the paragraph: an empty
    // first item would be a setext underline, a number other than 1 more of the paragraph.
    const auto depth = itemDepth(next);
    if (depth < 0 || next.continues || previous.kind != BlockKind::Paragraph) {
      return false;
    }
    const auto at = static_cast<std::size_t>(depth);
    const bool starts = sharedContainers(previous, next) <= at;
    const auto& container = next.path[at];
    // A task's box is content: `- [ ]` is no empty item.
    const bool empty = blankParagraph(next) && !next.task;
    return starts && (empty || (container.kind == Container::Kind::Ordered && container.start != 1));
  }

  bool blankParagraph(const Block& block) {
    if (block.kind != BlockKind::Paragraph
        || std::ranges::any_of(block.spans, [](const Span& span) { return atomic(span.style); })) {
      return false;
    }
    for (std::size_t at = 0; at < block.text.size();) {
      if (std::string_view(block.text).substr(at).starts_with(kLineBreak)) {
        at += kLineBreak.size();
      } else if (block.text[at] == ' ' || block.text[at] == '\t' || block.text[at] == '\n') {
        ++at;
      } else {
        return false;
      }
    }
    return true;
  }

  bool leftOut(const Block& block) { return blankParagraph(block) && (block.continues || itemDepth(block) < 0); }

  bool opensEmptyItem(const Block& previous, const Block& next) {
    const auto depth = itemDepth(previous);
    if (depth < 0 || previous.continues || previous.task || !blankParagraph(previous)) {
      return false;
    }
    return sharedContainers(previous, next) > static_cast<std::size_t>(depth)
        && (next.continues || itemDepth(next) > depth);
  }

  std::size_t sharedContainers(const Block& previous, const Block& next) {
    std::size_t shared = 0;
    while (shared < previous.path.size() && shared < next.path.size() && previous.path[shared] == next.path[shared]) {
      ++shared;
    }
    // A block starting an item is in none of the containers inside the item before.
    if (const auto depth = itemDepth(next); depth >= 0 && !next.continues) {
      shared = std::min(shared, static_cast<std::size_t>(depth) + 1);
    }
    return shared;
  }

  int itemDepth(const Block& block) {
    for (auto depth = static_cast<int>(block.path.size()) - 1; depth >= 0; --depth) {
      if (list(block.path[static_cast<std::size_t>(depth)])) {
        return depth;
      }
    }
    return -1;
  }

  std::string serializeBlocks(std::span<const Block> blocks) {
    Writer writer;
    for (std::size_t i = 0; i < blocks.size();) {
      if (blocks[i].kind != BlockKind::Cell) {
        writer.add(blocks[i++]);
        continue;
      }
      auto end = i + 1;
      while (end < blocks.size() && blocks[end].kind == BlockKind::Cell && !tableStart(blocks[end])) {
        ++end;
      }
      writer.table(blocks.subspan(i, end - i));
      i = end;
    }
    return std::move(writer.out);
  }
} // namespace luciole::markdown
