#include "markdown/document.h"
#include "markdown/inline_text.h"

#include <algorithm>

namespace luciole::markdown {
  namespace {
    bool list(const Container& container) { return container.kind != Container::Kind::Quote; }

    std::size_t sharedDepth(const std::vector<Container>& left, const std::vector<Container>& right) {
      std::size_t depth = 0;
      while (depth < left.size() && depth < right.size() && left[depth] == right[depth]) {
        ++depth;
      }
      return depth;
    }

    // The deepest list in the path: the one whose item the block starts or continues.
    int itemDepth(const Block& block) {
      for (auto depth = static_cast<int>(block.path.size()) - 1; depth >= 0; --depth) {
        if (list(block.path[static_cast<std::size_t>(depth)])) {
          return depth;
        }
      }
      return -1;
    }

    std::string marker(const Container& container, int number) {
      return container.kind == Container::Kind::Bullet ? std::string(1, container.marker)
                                                       : std::to_string(number) + container.marker;
    }

    void trimRight(std::string& text) {
      while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) {
        text.pop_back();
      }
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
        if (skipped(block)) {
          return;
        }
        number(block);
        if (m_previous != nullptr) {
          out += '\n';
          if (blankBetween(*m_previous, block)) {
            auto blank = prefix(block, sharedDepth(m_previous->path, block.path), false);
            trimRight(blank);
            out += blank;
            out += '\n';
          }
        }
        write(block);
        m_previous = &block;
      }

    private:
      const Block* m_previous = nullptr;
      // Per path depth: the number of the current item of an ordered list there.
      std::vector<int> m_numbers;

      // Markdown has no empty paragraph; an empty list item is one.
      static bool skipped(const Block& block) {
        return block.kind == BlockKind::Paragraph && block.text.empty() && (block.continues || itemDepth(block) < 0);
      }

      void number(const Block& block) {
        const auto shared = m_previous != nullptr ? sharedDepth(m_previous->path, block.path) : 0;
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

      bool blankBetween(const Block& previous, const Block& next) const {
        if (previous.kind == BlockKind::Raw
            || next.kind == BlockKind::Raw
            || next.kind == BlockKind::Rule
            || (next.continues && next.kind == BlockKind::Paragraph)) {
          return true;
        }
        const auto shared = sharedDepth(previous.path, next.path);
        int deepest = -1;
        for (std::size_t depth = 0; depth < shared; ++depth) {
          if (list(previous.path[depth])) {
            deepest = static_cast<int>(depth);
          }
        }
        if (deepest < 0) {
          return true;
        }
        const auto loose = [&](const std::vector<Container>& path) {
          return std::ranges::any_of(path.begin() + deepest, path.end(), [](const Container& container) {
            return list(container) && !container.tight;
          });
        };
        return loose(previous.path) || loose(next.path);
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
          out += "---";
          break;
        case BlockKind::Raw:
          lines(block.text, continuation);
          break;
        }
        trimTrailingLine();
      }

      void heading(const Block& block) {
        out.append(static_cast<std::size_t>(std::clamp(block.level, 1, 6)), '#');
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
      static std::string inlineMarkdown(std::string text, std::vector<Span> spans, const std::string& continuation) {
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
          const auto back = parseBlocks(writeInline(text, spans, {}, chosen));
          const bool paragraph = back.size() == 1 && back.front().kind == BlockKind::Paragraph;
          if (text.empty() || (paragraph && back.front().text == text && back.front().spans == spans)) {
            return writeInline(text, spans, continuation, chosen);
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
        return writeInline(text, spans, continuation, chosen);
      }
    };
  } // namespace

  std::string serializeBlocks(std::span<const Block> blocks) {
    Writer writer;
    for (const auto& block : blocks) {
      writer.add(block);
    }
    return std::move(writer.out);
  }
} // namespace luciole::markdown
