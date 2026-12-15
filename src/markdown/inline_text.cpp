#include "markdown/inline_text.h"

#include <algorithm>
#include <cctype>
#include <glib.h>
#include <tuple>

namespace luciole::markdown {
  namespace {
    bool wrapping(Style style) { return !atomic(style); }

    bool sameRun(const Span& left, const Span& right) {
      return left.style == right.style
          && left.style != Style::Image
          && (left.style != Style::Link || (left.target == right.target && left.title == right.title));
    }

    bool blankByte(char c) { return c == ' ' || c == '\t'; }

    // The width of the line break at `at`: 1 for '\n', 3 for U+2028, 0 for anything else.
    std::size_t breakAt(std::string_view text, std::size_t at) {
      if (at < text.size() && text[at] == '\n') {
        return 1;
      }
      return text.substr(at).starts_with(kLineBreak) ? kLineBreak.size() : 0;
    }

    bool spaceAt(std::string_view text, std::size_t at) { return at < text.size() && blankByte(text[at]); }

    bool insideAtomic(const std::vector<Span>& spans, std::size_t at) {
      return std::ranges::any_of(spans, [&](const Span& span) {
        return atomic(span.style) && span.begin <= at && at < span.end;
      });
    }

    // Removes what Markdown drops: whitespace at the ends of the text and around line breaks, breaks right after a
    // break, and breaks at either end. Text inside code, math and images stays.
    void trimBreaks(std::string& text, std::vector<Span>& spans) {
      const auto loose = [&](std::size_t at) { return !insideAtomic(spans, at); };
      const auto skippable = [&](std::size_t at) {
        return at < text.size() && loose(at) && (blankByte(text[at]) || breakAt(text, at) > 0);
      };
      const auto step = [&](std::size_t at) { return std::max<std::size_t>(1, breakAt(text, at)); };
      for (std::size_t i = 0; i < text.size();) {
        const auto width = breakAt(text, i);
        if (width == 0 || !loose(i)) {
          ++i;
          continue;
        }
        auto before = i;
        while (before > 0 && blankByte(text[before - 1]) && loose(before - 1)) {
          --before;
        }
        auto after = i + width;
        while (skippable(after)) {
          after += step(after);
        }
        eraseText(text, spans, i + width, after);
        eraseText(text, spans, before, i);
        i = before + width;
      }
      auto end = text.size();
      while (end > 0 && loose(end - 1)) {
        if (blankByte(text[end - 1]) || text[end - 1] == '\n') {
          --end;
        } else if (std::string_view(text).substr(0, end).ends_with(kLineBreak)) {
          end -= kLineBreak.size();
        } else {
          break;
        }
      }
      eraseText(text, spans, end, text.size());
      std::size_t begin = 0;
      while (skippable(begin)) {
        begin += step(begin);
      }
      eraseText(text, spans, 0, begin);
    }

    bool trimmable(std::string_view text, std::size_t at) { return spaceAt(text, at) || breakAt(text, at) > 0; }

    gunichar charAt(std::string_view text, std::size_t at) {
      return at < text.size() ? g_utf8_get_char_validated(text.data() + at, static_cast<gssize>(text.size() - at))
                              : gunichar{0};
    }

    gunichar charBefore(std::string_view text, std::size_t at) {
      if (at == 0) {
        return 0;
      }
      const auto* previous = g_utf8_find_prev_char(text.data(), text.data() + at);
      return previous != nullptr ? g_utf8_get_char(previous) : gunichar{0};
    }

    bool alphanumeric(gunichar c) { return c != 0 && g_unichar_isalnum(c) != 0; }

    bool entityLike(std::string_view text, std::size_t at) {
      std::size_t i = at + 1;
      if (i < text.size() && text[i] == '#') {
        ++i;
      }
      const auto start = i;
      while (i < text.size() && g_ascii_isalnum(text[i]) != 0) {
        ++i;
      }
      return i > start && i < text.size() && text[i] == ';';
    }

    bool lineStartAt(std::string_view text, std::size_t at) {
      return at == 0 || text[at - 1] == '\n' || text.substr(0, at).ends_with(kLineBreak);
    }

    // At a line's start, a run of 1-9 digits ending at `at` would make the `.` or `)` there a list marker.
    bool orderedMarkerAt(std::string_view text, std::size_t at) {
      auto start = at;
      while (start > 0 && g_ascii_isdigit(text[start - 1]) != 0) {
        --start;
      }
      return at > start && at - start <= 9 && lineStartAt(text, start);
    }

    void escapeInto(std::string& out, std::string_view text, std::size_t at, bool lineAware) {
      const char c = text[at];
      bool escape = false;
      switch (c) {
      case '\\':
      case '`':
      case '*':
      case '[':
      case ']':
      case '<':
      case '$':
      case '~':
      case '|':
        escape = true;
        break;
      case '_':
        escape = !(alphanumeric(charBefore(text, at)) && alphanumeric(charAt(text, at + 1)));
        break;
      case '&':
        escape = entityLike(text, at);
        break;
      case '#':
      case '>':
      case '+':
      case '-':
      case '=':
        escape = lineAware && lineStartAt(text, at);
        break;
      case '.':
      case ')':
        escape = lineAware && orderedMarkerAt(text, at);
        break;
      default:
        break;
      }
      if (escape) {
        out += '\\';
      }
      out += c;
    }

    // Plain text, escaped so nothing in it reads as Markdown.
    void writeText(
        std::string& out, std::string_view text, std::size_t begin, std::size_t end, std::string_view continuation,
        bool lineAware, bool cell = false
    ) {
      for (std::size_t i = begin; i < end;) {
        if (text[i] == '\n') {
          // A table row is one line.
          out += cell ? " " : "\n";
          out += cell ? "" : continuation;
          ++i;
        } else if (text.substr(i).starts_with(kLineBreak)) {
          out += cell ? "<br>" : "\\\n";
          out += cell ? "" : continuation;
          i += kLineBreak.size();
        } else if (static_cast<unsigned char>(text[i]) < 0x80) {
          escapeInto(out, text, i, lineAware);
          ++i;
        } else {
          out += text[i];
          ++i;
        }
      }
    }

    // Literal text (code, math) whose line breaks still need the continuation.
    // In a table cell every pipe is escaped, as GFM reads `\|` in a cell as a pipe even in code and math.
    void writeLiteral(std::string& out, std::string_view text, std::string_view continuation, bool cell = false) {
      for (const char c : text) {
        if (cell && c == '|') {
          out += '\\';
        }
        out += c;
        if (c == '\n') {
          out += continuation;
        }
      }
    }

    std::string codeSpan(std::string_view content, std::string_view continuation, bool cell) {
      std::size_t longest = 0;
      for (std::size_t i = 0; i < content.size();) {
        if (content[i] != '`') {
          ++i;
          continue;
        }
        const auto run = content.find_first_not_of('`', i);
        const auto length = (run == std::string_view::npos ? content.size() : run) - i;
        longest = std::max(longest, length);
        i += length;
      }
      const std::string fence(longest + 1, '`');
      const bool allSpaces = std::ranges::all_of(content, [](char c) { return c == ' '; });
      const bool pad = !content.empty()
          && (content.front() == '`'
              || content.back() == '`'
              || (content.front() == ' ' && content.back() == ' ' && !allSpaces));
      std::string out = fence;
      if (pad) {
        out += ' ';
      }
      writeLiteral(out, content, continuation, cell);
      if (pad) {
        out += ' ';
      }
      out += fence;
      return out;
    }

    std::string destination(std::string_view url, bool cell) {
      const bool angled =
          url.empty() || std::ranges::any_of(url, [](char c) {
            return c == ' ' || c == '<' || c == '>' || c == '(' || c == ')' || static_cast<unsigned char>(c) < 0x20;
          });
      std::string out = angled ? "<" : "";
      for (const char c : url) {
        if (c == '\\' || (angled && (c == '<' || c == '>')) || (cell && c == '|')) {
          out += '\\';
        }
        out += c;
      }
      if (angled) {
        out += '>';
      }
      return out;
    }

    std::string linkEnd(const Span& span, bool cell) {
      std::string out = "](" + destination(span.target, cell);
      if (!span.title.empty()) {
        out += " \"";
        for (const char c : span.title) {
          if (c == '"' || c == '\\' || (cell && c == '|')) {
            out += '\\';
          }
          out += c;
        }
        out += '"';
      }
      out += ')';
      return out;
    }

    bool autolink(std::string_view text, const Span& span, const std::vector<Span>& spans, bool cell) {
      if (span.style != Style::Link || !span.title.empty()) {
        return false;
      }
      const auto label = text.substr(span.begin, span.end - span.begin);
      const bool url = label.contains("://") || label.starts_with("mailto:");
      // An autolink reads no escapes, so in a table cell it can hold no pipe.
      return url
          && label == span.target
          && label.find_first_of(cell ? " <>\n|" : " <>\n") == std::string_view::npos
          && std::ranges::none_of(spans, [&](const Span& other) {
               return &other != &span && other.begin < span.end && other.end > span.begin;
             });
    }

    std::string_view opener(Style style, Delimiters delimiters) {
      const bool html = delimiters == Delimiters::Html;
      const bool stars = delimiters == Delimiters::Stars;
      switch (style) {
      case Style::Bold:
        return html ? "<b>" : stars ? "**" : "__";
      case Style::Italic:
        return html ? "<i>" : stars ? "*" : "_";
      case Style::Strike:
        return html ? "<s>" : stars ? "~~" : "~";
      case Style::Link:
        return "[";
      default:
        return {};
      }
    }

    std::string closer(const Span& span, Delimiters delimiters, bool cell) {
      if (span.style == Style::Link) {
        return linkEnd(span, cell);
      }
      if (delimiters == Delimiters::Html) {
        return span.style == Style::Bold ? "</b>" : span.style == Style::Italic ? "</i>" : "</s>";
      }
      return std::string(opener(span.style, delimiters));
    }

    void
    writeAtomic(std::string& out, std::string_view text, const Span& span, std::string_view continuation, bool cell) {
      const auto content = text.substr(span.begin, span.end - span.begin);
      switch (span.style) {
      case Style::Code:
        out += codeSpan(content, continuation, cell);
        return;
      case Style::Math:
        out += '$';
        writeLiteral(out, content, continuation, cell);
        out += '$';
        return;
      case Style::DisplayMath: {
        // Markdown reads the line breaks in math as spaces, so spaces at the ends can be the usual own-line layout;
        // only when the first line cannot start a block of its own.
        const auto inner = content.size() > 2 ? content.substr(1, content.size() - 2) : std::string_view{};
        const bool ownLines = !cell
            && content.size() > 2
            && content.front() == ' '
            && content.back() == ' '
            && (g_ascii_isalnum(inner.front()) != 0
                || inner.front() == '\\'
                || inner.front() == '{'
                || inner.front() == '(')
            && inner.back() != ' ';
        out += "$$";
        if (ownLines) {
          out += '\n';
          out += continuation;
          writeLiteral(out, inner, continuation);
          out += '\n';
          out += continuation;
        } else {
          writeLiteral(out, content, continuation, cell);
        }
        out += "$$";
        return;
      }
      case Style::Image:
        out += "![";
        writeText(out, span.title, 0, span.title.size(), {}, false, cell);
        out += linkEnd({.style = Style::Image, .target = span.target}, cell);
        return;
      case Style::Link:
        out += '<';
        out += content;
        out += '>';
        return;
      default:
        return;
      }
    }
  } // namespace

  bool atomic(Style style) {
    return style == Style::Code || style == Style::Math || style == Style::DisplayMath || style == Style::Image;
  }

  void normalizeSpans(std::vector<Span>& spans) {
    std::erase_if(spans, [](const Span& span) { return span.begin >= span.end; });
    std::ranges::sort(spans, [](const Span& left, const Span& right) {
      return std::tie(left.style, left.begin, left.end) < std::tie(right.style, right.begin, right.end);
    });
    std::vector<Span> merged;
    for (auto& span : spans) {
      if (!merged.empty() && sameRun(merged.back(), span) && span.begin <= merged.back().end) {
        merged.back().end = std::max(merged.back().end, span.end);
        continue;
      }
      merged.push_back(std::move(span));
    }
    std::ranges::sort(merged, [](const Span& left, const Span& right) {
      return std::tie(left.begin, left.style, left.end) < std::tie(right.begin, right.style, right.end);
    });
    spans = std::move(merged);
  }

  void eraseText(std::string& text, std::vector<Span>& spans, std::size_t begin, std::size_t end) {
    end = std::min(end, text.size());
    if (begin >= end) {
      return;
    }
    const auto removed = end - begin;
    text.erase(begin, removed);
    const auto move = [&](std::size_t at) { return at <= begin ? at : at >= end ? at - removed : begin; };
    for (auto& span : spans) {
      span.begin = move(span.begin);
      span.end = move(span.end);
    }
    // An image whose stand-in character went goes with it.
    std::erase_if(spans, [&](const Span& span) {
      return span.style == Style::Image && text.substr(span.begin, span.end - span.begin) != kObject;
    });
    normalizeSpans(spans);
  }

  void insertText(
      std::string& text, std::vector<Span>& spans, std::size_t at, std::string_view insert,
      const std::vector<Style>& grow
  ) {
    if (insert.empty()) {
      return;
    }
    text.insert(at, insert);
    for (auto& span : spans) {
      if (span.begin > at || (span.begin == at && span.end > at)) {
        span.begin += insert.size();
        span.end += insert.size();
      } else if (span.end > at || (span.end == at && std::ranges::contains(grow, span.style))) {
        span.end += insert.size();
      }
    }
    normalizeSpans(spans);
  }

  void canonicalizeInline(std::string& text, std::vector<Span>& spans) {
    normalizeSpans(spans);
    // Markdown opens a formula only after a space, punctuation or the line's start, and closes one only before
    // them: a formula inside a word can only be written as its plain text. So can one holding what ends it early: a
    // dollar sign, a backtick (code is read first, across a whole table row), a backslash at its end that escapes
    // the closing dollar, or in a link a bracket that ends the link's text.
    const auto apart = [&](std::size_t at, bool before) {
      const auto side = before ? std::string_view(text).substr(0, at) : std::string_view(text).substr(at);
      if (side.empty()) {
        return true;
      }
      const auto c = static_cast<unsigned char>(before ? side.back() : side.front());
      if (c < 0x80U) {
        return std::isspace(c) != 0 || std::ispunct(c) != 0;
      }
      return before ? side.ends_with(kLineBreak) || side.ends_with(kObject)
                    : side.starts_with(kLineBreak) || side.starts_with(kObject);
    };
    const auto unwritable = [&](const Span& span) {
      if (span.style != Style::Math && span.style != Style::DisplayMath) {
        return false;
      }
      const auto inner = std::string_view(text).substr(span.begin, span.end - span.begin);
      const auto backslashes = inner.size() - std::min(inner.size(), inner.find_last_not_of('\\') + 1);
      const bool linked = std::ranges::any_of(spans, [&](const Span& link) {
        return link.style == Style::Link && link.begin < span.end && span.begin < link.end;
      });
      return inner.find_first_of("$`") != std::string_view::npos
          || backslashes % 2 == 1
          || (linked && inner.find_first_of("[]") != std::string_view::npos)
          || !apart(span.begin, true)
          || !apart(span.end, false);
    };
    std::vector<Span> kept;
    for (const auto& span : spans) {
      if (!unwritable(span)) {
        kept.push_back(span);
      }
    }
    spans = std::move(kept);
    // Markdown reads a line break inside code or math as a space.
    for (const auto& span : spans) {
      if (span.style == Style::Code || span.style == Style::Math || span.style == Style::DisplayMath) {
        std::replace(
            text.begin() + static_cast<long>(span.begin), text.begin() + static_cast<long>(span.end), '\n', ' '
        );
      }
    }
    for (int pass = 0; pass < 2; ++pass) {
      // Links do not nest: a link that runs into an earlier one starts after it.
      std::size_t lastLink = 0;
      for (auto& span : spans) {
        if (span.style == Style::Link) {
          span.begin = std::max(span.begin, lastLink);
          lastLink = std::max(lastLink, span.end);
        }
      }
      normalizeSpans(spans);
      // A style can wrap code or math but not cut into it.
      for (auto& span : spans) {
        if (!wrapping(span.style)) {
          continue;
        }
        for (const auto& leaf : spans) {
          if (atomic(leaf.style) && leaf.begin < span.end && leaf.end > span.begin) {
            span.begin = std::min(span.begin, leaf.begin);
            span.end = std::max(span.end, leaf.end);
          }
        }
      }
      normalizeSpans(spans);
    }
    trimBreaks(text, spans);
    // Bold, italic and strikethrough marks need text, not whitespace, on their inner side.
    const auto atomicBegins = [&](std::size_t at) {
      return std::ranges::any_of(spans, [&](const Span& leaf) { return atomic(leaf.style) && leaf.begin == at; });
    };
    const auto atomicEnds = [&](std::size_t at) {
      return std::ranges::any_of(spans, [&](const Span& leaf) { return atomic(leaf.style) && leaf.end == at; });
    };
    for (auto& span : spans) {
      if (span.style != Style::Bold && span.style != Style::Italic && span.style != Style::Strike) {
        continue;
      }
      while (span.begin < span.end && !atomicBegins(span.begin) && trimmable(text, span.begin)) {
        span.begin += std::max<std::size_t>(1, breakAt(text, span.begin));
      }
      while (span.end > span.begin && !atomicEnds(span.end)) {
        if (blankByte(text[span.end - 1]) || text[span.end - 1] == '\n') {
          --span.end;
        } else if (std::string_view(text).substr(span.begin, span.end - span.begin).ends_with(kLineBreak)) {
          span.end -= kLineBreak.size();
        } else {
          break;
        }
      }
    }
    normalizeSpans(spans);
  }

  std::string writeInline(
      std::string_view text, const std::vector<Span>& spans, std::string_view continuation,
      std::span<const Delimiters> delimiters, bool cell
  ) {
    const auto marks = [&](const Span* span) {
      const auto index = static_cast<std::size_t>(span - spans.data());
      return index < delimiters.size() ? delimiters[index] : Delimiters::Stars;
    };
    std::vector<const Span*> leaves;
    std::vector<const Span*> wraps;
    for (const auto& span : spans) {
      (atomic(span.style) || autolink(text, span, spans, cell) ? leaves : wraps).push_back(&span);
    }
    std::vector<std::size_t> cuts{0, text.size()};
    for (const auto& span : spans) {
      cuts.push_back(span.begin);
      cuts.push_back(span.end);
    }
    std::ranges::sort(cuts);
    cuts.erase(std::ranges::unique(cuts).begin(), cuts.end());
    std::erase_if(cuts, [&](std::size_t cut) {
      return std::ranges::any_of(leaves, [&](const Span* leaf) { return cut > leaf->begin && cut < leaf->end; });
    });

    std::string out;
    std::vector<const Span*> open;
    for (std::size_t i = 0; i + 1 < cuts.size(); ++i) {
      const auto from = cuts[i];
      const auto to = cuts[i + 1];
      const auto covers = [&](const Span* span) { return span->begin <= from && span->end >= to; };
      std::size_t keep = 0;
      while (keep < open.size() && covers(open[keep])) {
        ++keep;
      }
      while (open.size() > keep) {
        out += closer(*open.back(), marks(open.back()), cell);
        open.pop_back();
      }
      std::vector<const Span*> starting;
      for (const auto* span : wraps) {
        if (covers(span) && !std::ranges::contains(open, span)) {
          starting.push_back(span);
        }
      }
      // The longest range opens first, so it closes last; a link opens before the styles inside it.
      std::ranges::sort(starting, [](const Span* left, const Span* right) {
        return std::tuple(-static_cast<long>(left->end), left->style != Style::Link)
            < std::tuple(-static_cast<long>(right->end), right->style != Style::Link);
      });
      for (const auto* span : starting) {
        // A `!` right before a link's `[` would make it an image.
        if (span->style == Style::Link && out.ends_with('!')) {
          out.insert(out.size() - 1, "\\");
        }
        out += opener(span->style, marks(span));
        open.push_back(span);
      }
      const auto leaf = std::ranges::find_if(leaves, [&](const Span* span) { return span->begin == from; });
      if (leaf != leaves.end() && (*leaf)->end == to) {
        writeAtomic(out, text, **leaf, continuation, cell);
      } else {
        writeText(out, text, from, to, continuation, true, cell);
      }
    }
    while (!open.empty()) {
      out += closer(*open.back(), marks(open.back()), cell);
      open.pop_back();
    }
    return out;
  }
} // namespace luciole::markdown
