#include "markdown/document.h"

#include "markdown/inline_text.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <format>
#include <glib.h>
#include <md4c.h>
#include <optional>
#include <ranges>
#include <utility>

namespace luciole::markdown {
  namespace {
    // ── Lines ───────────────────────────────────────────────────────────────────────────────────────────────────

    struct Line {
      std::size_t begin = 0;
      std::size_t end = 0;   // through the line break
      std::string_view text; // without the line break
    };

    std::vector<Line> splitLines(std::string_view text) {
      std::vector<Line> lines;
      std::size_t begin = 0;
      while (begin < text.size()) {
        const auto newline = text.find('\n', begin);
        const auto end = newline == std::string_view::npos ? text.size() : newline + 1;
        auto content = text.substr(begin, (newline == std::string_view::npos ? text.size() : newline) - begin);
        if (!content.empty() && content.back() == '\r') {
          content.remove_suffix(1);
        }
        lines.push_back({begin, end, content});
        begin = end;
      }
      return lines;
    }

    bool blank(std::string_view line) {
      return std::ranges::all_of(line, [](char c) { return c == ' ' || c == '\t'; });
    }

    // Columns of leading whitespace (tabs to the next multiple of 4) and the first other character's index.
    std::pair<int, std::size_t> indentation(std::string_view line) {
      int columns = 0;
      std::size_t i = 0;
      for (; i < line.size() && (line[i] == ' ' || line[i] == '\t'); ++i) {
        columns = line[i] == '\t' ? (columns / 4 + 1) * 4 : columns + 1;
      }
      return {columns, i};
    }

    std::string_view afterIndent(std::string_view line, int maxColumns = 3) {
      const auto [columns, index] = indentation(line);
      return columns > maxColumns ? std::string_view{} : line.substr(index);
    }

    struct Fence {
      char marker = '`';
      std::size_t length = 0;
    };

    std::optional<Fence> fenceOpening(std::string_view line) {
      const auto rest = afterIndent(line);
      if (rest.size() < 3 || (rest[0] != '`' && rest[0] != '~')) {
        return std::nullopt;
      }
      const auto length = rest.find_first_not_of(rest[0]);
      const auto run = length == std::string_view::npos ? rest.size() : length;
      if (run < 3 || (rest[0] == '`' && rest.substr(run).contains('`'))) {
        return std::nullopt;
      }
      return Fence{rest[0], run};
    }

    bool fenceClosing(std::string_view line, const Fence& fence) {
      const auto rest = afterIndent(line);
      const auto run = rest.find_first_not_of(fence.marker);
      const auto length = run == std::string_view::npos ? rest.size() : run;
      return length >= fence.length && blank(rest.substr(length));
    }

    bool atxHeading(std::string_view line) {
      const auto rest = afterIndent(line);
      const auto hashes = rest.find_first_not_of('#');
      const auto count = hashes == std::string_view::npos ? rest.size() : hashes;
      return count >= 1 && count <= 6 && (count == rest.size() || rest[count] == ' ' || rest[count] == '\t');
    }

    bool thematicBreak(std::string_view line) {
      const auto rest = afterIndent(line);
      if (rest.empty() || (rest[0] != '-' && rest[0] != '*' && rest[0] != '_')) {
        return false;
      }
      int count = 0;
      for (const char c : rest) {
        if (c == rest[0]) {
          ++count;
        } else if (c != ' ' && c != '\t') {
          return false;
        }
      }
      return count >= 3;
    }

    bool setextUnderline(std::string_view line) {
      const auto rest = afterIndent(line);
      if (rest.empty() || (rest[0] != '=' && rest[0] != '-')) {
        return false;
      }
      const auto run = rest.find_first_not_of(rest[0]);
      return run == std::string_view::npos || blank(rest.substr(run));
    }

    // A list item's marker: `-`, `+`, `*`, or 1-9 digits and `.` or `)`, then a space, a tab or the line's end.
    // `interrupting` asks whether it may end a paragraph: an ordered one only from 1, and never an empty item.
    bool listItem(std::string_view line, bool interrupting = false) {
      const auto rest = afterIndent(line);
      if (rest.empty()) {
        return false;
      }
      std::size_t marker = 0;
      if (rest[0] == '-' || rest[0] == '+' || rest[0] == '*') {
        marker = 1;
      } else {
        const auto digits = rest.find_first_not_of("0123456789");
        if (digits == 0
            || digits == std::string_view::npos
            || digits > 9
            || (rest[digits] != '.' && rest[digits] != ')')) {
          return false;
        }
        if (interrupting && rest.substr(0, digits) != "1") {
          return false;
        }
        marker = digits + 1;
      }
      if (marker < rest.size() && rest[marker] != ' ' && rest[marker] != '\t') {
        return false;
      }
      return !interrupting || !blank(rest.substr(marker));
    }

    bool quoteLine(std::string_view line) {
      const auto rest = afterIndent(line);
      return !rest.empty() && rest[0] == '>';
    }

    constexpr std::array kHtmlBlockTags{
        "address", "article", "aside",    "blockquote", "body",    "center",  "details", "dialog",   "dd", "div",
        "dl",      "dt",      "fieldset", "figcaption", "figure",  "footer",  "form",    "h1",       "h2", "h3",
        "h4",      "h5",      "h6",       "header",     "hr",      "html",    "iframe",  "legend",   "li", "main",
        "nav",     "ol",      "p",        "pre",        "section", "summary", "table",   "tbody",    "td", "tfoot",
        "th",      "thead",   "title",    "tr",         "ul",      "script",  "style",   "textarea",
    };

    // An HTML block start that may end a paragraph; the closing marker for the kinds that run past blank lines.
    std::optional<std::string_view> htmlBlock(std::string_view line) {
      const auto rest = afterIndent(line);
      if (rest.size() < 2 || rest[0] != '<') {
        return std::nullopt;
      }
      if (rest.starts_with("<!--")) {
        return "-->";
      }
      auto name = rest.substr(rest[1] == '/' ? 2 : 1);
      const auto length = name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789");
      name = name.substr(0, length == std::string_view::npos ? name.size() : length);
      std::string lower(name);
      std::ranges::transform(lower, lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
      for (const auto* tag : kHtmlBlockTags) {
        if (lower == tag) {
          if (lower == "script" || lower == "style" || lower == "pre" || lower == "textarea") {
            return lower == "script" ? "</script>"
                : lower == "style"   ? "</style>"
                : lower == "pre"     ? "</pre>"
                                     : "</textarea>";
          }
          return "";
        }
      }
      return std::nullopt;
    }

    bool interruptsParagraph(std::string_view line) {
      return atxHeading(line)
          || fenceOpening(line)
          || thematicBreak(line)
          || quoteLine(line)
          || listItem(line, true)
          || htmlBlock(line).has_value();
    }

    bool frontMatterFence(std::string_view line) {
      return line == "---" || line.starts_with("--- ") || line == "---\t";
    }

    std::size_t frontMatterEnd(const std::vector<Line>& lines) {
      if (lines.empty() || lines.front().text != "---") {
        return 0;
      }
      for (std::size_t i = 1; i < lines.size(); ++i) {
        if (frontMatterFence(lines[i].text) || lines[i].text == "...") {
          return i + 1;
        }
      }
      return 0;
    }

    // ── Chunks ──────────────────────────────────────────────────────────────────────────────────────────────────

    std::size_t fencedEnd(const std::vector<Line>& lines, std::size_t i, const Fence& fence) {
      for (std::size_t j = i + 1; j < lines.size(); ++j) {
        if (fenceClosing(lines[j].text, fence)) {
          return j + 1;
        }
      }
      return lines.size();
    }

    std::size_t untilBlank(const std::vector<Line>& lines, std::size_t i) {
      while (i < lines.size() && !blank(lines[i].text)) {
        ++i;
      }
      return i;
    }

    // A list runs on through blank lines while what follows is indented or another item.
    // A line inside lists and quotes without their marks and indentation: what a fence inside an item looks like.
    std::string_view containerContent(std::string_view line) {
      while (true) {
        const auto start = line.find_first_not_of(" \t");
        if (start == std::string_view::npos) {
          return {};
        }
        line.remove_prefix(start);
        if (line.starts_with('>')) {
          line.remove_prefix(1);
          continue;
        }
        if (listItem(line)) {
          const auto marker = line.find_first_of(" \t");
          line.remove_prefix(marker == std::string_view::npos ? line.size() : marker);
          continue;
        }
        return line;
      }
    }

    std::size_t listEnd(const std::vector<Line>& lines, std::size_t i) {
      std::optional<Fence> fence = fenceOpening(containerContent(lines[i].text));
      ++i;
      while (i < lines.size()) {
        const auto& text = lines[i].text;
        if (fence) {
          if (fenceClosing(containerContent(text), *fence)) {
            fence.reset();
          }
          ++i;
          continue;
        }
        if (blank(text)) {
          auto next = i;
          while (next < lines.size() && blank(lines[next].text)) {
            ++next;
          }
          if (next == lines.size() || (indentation(lines[next].text).first == 0 && !listItem(lines[next].text))) {
            return i;
          }
          i = next;
          continue;
        }
        if (indentation(text).first == 0 && !listItem(text) && interruptsParagraph(text)) {
          return i;
        }
        fence = fenceOpening(containerContent(text));
        ++i;
      }
      return i;
    }

    std::size_t paragraphEnd(const std::vector<Line>& lines, std::size_t i) {
      for (++i; i < lines.size(); ++i) {
        const auto& text = lines[i].text;
        if (blank(text)) {
          return i;
        }
        if (setextUnderline(text)) {
          return i + 1;
        }
        if (interruptsParagraph(text)) {
          return i;
        }
      }
      return i;
    }

    std::size_t htmlEnd(const std::vector<Line>& lines, std::size_t i, std::string_view closing) {
      if (closing.empty()) {
        return untilBlank(lines, i);
      }
      for (std::size_t j = i; j < lines.size(); ++j) {
        if (lines[j].text.contains(closing)) {
          return j + 1;
        }
      }
      return lines.size();
    }

    std::size_t chunkEnd(const std::vector<Line>& lines, std::size_t i) {
      const auto& text = lines[i].text;
      if (const auto fence = fenceOpening(text)) {
        return fencedEnd(lines, i, *fence);
      }
      if (atxHeading(text) || thematicBreak(text)) {
        return i + 1;
      }
      if (const auto closing = htmlBlock(text)) {
        return htmlEnd(lines, i, *closing);
      }
      if (listItem(text)) {
        return listEnd(lines, i);
      }
      if (quoteLine(text)) {
        return untilBlank(lines, i);
      }
      if (indentation(text).first >= 4) {
        // Indented code runs on through blank lines while the next text is still indented.
        auto end = i + 1;
        while (end < lines.size()) {
          if (!blank(lines[end].text) && indentation(lines[end].text).first < 4) {
            break;
          }
          ++end;
        }
        while (end > i + 1 && blank(lines[end - 1].text)) {
          --end;
        }
        return end;
      }
      return paragraphEnd(lines, i);
    }

    // ── md4c to blocks ─────────────────────────────────────────────────────────────────────────────────────────

    std::string attribute(const MD_ATTRIBUTE& value) {
      return value.text != nullptr ? std::string(value.text, value.size) : std::string{};
    }

    struct NamedEntity {
      std::string_view name;
      std::string_view text;
    };
    constexpr std::array kEntities{
        NamedEntity{"&amp;", "&"},    NamedEntity{"&lt;", "<"},         NamedEntity{"&gt;", ">"},
        NamedEntity{"&quot;", "\""},  NamedEntity{"&apos;", "'"},       NamedEntity{"&nbsp;", " "},
        NamedEntity{"&copy;", "©"},   NamedEntity{"&reg;", "®"},        NamedEntity{"&trade;", "™"},
        NamedEntity{"&hellip;", "…"}, NamedEntity{"&mdash;", "\u2014"}, NamedEntity{"&ndash;", "–"},
        NamedEntity{"&laquo;", "«"},  NamedEntity{"&raquo;", "»"},      NamedEntity{"&ldquo;", "“"},
        NamedEntity{"&rdquo;", "”"},  NamedEntity{"&lsquo;", "‘"},      NamedEntity{"&rsquo;", "’"},
        NamedEntity{"&times;", "×"},  NamedEntity{"&divide;", "÷"},     NamedEntity{"&deg;", "°"},
        NamedEntity{"&plusmn;", "±"}, NamedEntity{"&middot;", "·"},     NamedEntity{"&bull;", "•"},
        NamedEntity{"&euro;", "€"},   NamedEntity{"&pound;", "£"},      NamedEntity{"&yen;", "¥"},
        NamedEntity{"&cent;", "¢"},   NamedEntity{"&sect;", "§"},       NamedEntity{"&para;", "¶"},
    };

    // The character an entity stands for; nullopt for a name not in the table.
    std::optional<std::string> entity(std::string_view text) {
      if (text.starts_with("&#")) {
        const bool hex = text.size() > 3 && (text[2] == 'x' || text[2] == 'X');
        const auto digits = std::string(text.substr(hex ? 3 : 2, text.size() - (hex ? 4 : 3)));
        char* end = nullptr;
        const auto value = std::strtoul(digits.c_str(), &end, hex ? 16 : 10);
        if (digits.empty() || *end != '\0') {
          return std::nullopt;
        }
        const auto codepoint = value == 0 || value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF)
            ? gunichar{0xFFFD}
            : static_cast<gunichar>(value);
        std::array<char, 6> utf8{};
        const auto length = g_unichar_to_utf8(codepoint, utf8.data());
        return std::string(utf8.data(), static_cast<std::size_t>(length));
      }
      for (const auto& named : kEntities) {
        if (named.name == text) {
          return std::string(named.text);
        }
      }
      return std::nullopt;
    }

    // Inline HTML that the editor shows as a style; everything else makes the chunk raw.
    std::optional<std::pair<Style, bool>> htmlStyle(std::string_view tag) {
      std::string lower(tag);
      std::ranges::transform(lower, lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
      const bool closing = lower.starts_with("</");
      const auto name = std::string_view(lower).substr(closing ? 2 : 1, lower.size() - (closing ? 3 : 2));
      if (name == "b" || name == "strong") {
        return std::pair{Style::Bold, !closing};
      }
      if (name == "i" || name == "em") {
        return std::pair{Style::Italic, !closing};
      }
      if (name == "s" || name == "del" || name == "strike") {
        return std::pair{Style::Strike, !closing};
      }
      return std::nullopt;
    }

    bool htmlLineBreak(std::string_view tag) {
      std::string lower(tag);
      std::ranges::transform(lower, lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
      return lower == "<br>" || lower == "<br/>" || lower == "<br />";
    }

    class Builder {
    public:
      std::vector<Block> blocks;
      bool unsupported = false;

      explicit Builder(std::string_view source) : m_source(source) {}

      static int enterBlock(MD_BLOCKTYPE type, void* detail, void* self) {
        static_cast<Builder*>(self)->enter(type, detail);
        return 0;
      }
      static int leaveBlock(MD_BLOCKTYPE type, void* /*detail*/, void* self) {
        static_cast<Builder*>(self)->leave(type);
        return 0;
      }
      static int enterSpan(MD_SPANTYPE type, void* detail, void* self) {
        static_cast<Builder*>(self)->openSpan(type, detail);
        return 0;
      }
      static int leaveSpan(MD_SPANTYPE type, void* /*detail*/, void* self) {
        static_cast<Builder*>(self)->closeSpan(type);
        return 0;
      }
      static int text(MD_TEXTTYPE type, const MD_CHAR* text, MD_SIZE size, void* self) {
        static_cast<Builder*>(self)->append(type, std::string_view(text, size));
        return 0;
      }

    private:
      struct Item {
        bool started = false;
        bool task = false;
        bool checked = false;
      };
      struct Open {
        Style style;
        std::size_t begin;
        std::string target;
        std::string title;
      };

      std::vector<Container> m_path;
      std::vector<Item> m_items;
      std::optional<Block> m_leaf;
      // The text md4c reads, and in a code block the indentation it gave as spaces and where its last line ended.
      std::string_view m_source;
      std::size_t m_indent = 0;
      const char* m_codeEnd = nullptr;
      // Lines of the code block so far; the line m_codeEnd is on, the fence 0 and the block's lines from 1; blank
      // lines read before any other line is placed; and where the last text read from the source ended.
      std::size_t m_lines = 0;
      std::size_t m_codeLine = 0;
      const char* m_lastSource = nullptr;
      struct Blank {
        std::size_t at;
        std::size_t width;
        std::size_t line;
      };
      std::vector<Blank> m_blanks;
      std::vector<Open> m_open;
      int m_image = 0;
      std::string m_alt;
      int m_row = 0;
      int m_column = 0;

      void enter(MD_BLOCKTYPE type, void* detail) {
        switch (type) {
        case MD_BLOCK_DOC:
          return;
        case MD_BLOCK_QUOTE:
          finishLeaf();
          startTaskBox();
          m_path.push_back({.kind = Container::Kind::Quote});
          return;
        case MD_BLOCK_UL: {
          finishLeaf();
          startEmptyItem();
          const auto& list = *static_cast<MD_BLOCK_UL_DETAIL*>(detail);
          m_path.push_back({.kind = Container::Kind::Bullet, .marker = list.mark, .tight = list.is_tight != 0});
          return;
        }
        case MD_BLOCK_OL: {
          finishLeaf();
          startEmptyItem();
          const auto& list = *static_cast<MD_BLOCK_OL_DETAIL*>(detail);
          m_path.push_back(
              {.kind = Container::Kind::Ordered,
               .marker = list.mark_delimiter,
               .start = static_cast<int>(list.start),
               .tight = list.is_tight != 0}
          );
          return;
        }
        case MD_BLOCK_LI: {
          finishLeaf();
          const auto& item = *static_cast<MD_BLOCK_LI_DETAIL*>(detail);
          m_items.push_back({.task = item.is_task != 0, .checked = item.is_task != 0 && item.task_mark != ' '});
          return;
        }
        case MD_BLOCK_HR:
          finishLeaf();
          startTaskBox();
          startLeaf(BlockKind::Rule);
          finishLeaf();
          return;
        case MD_BLOCK_H:
          finishLeaf();
          startTaskBox();
          startLeaf(BlockKind::Heading);
          m_leaf->level = static_cast<int>(static_cast<MD_BLOCK_H_DETAIL*>(detail)->level);
          return;
        case MD_BLOCK_CODE:
          finishLeaf();
          startTaskBox();
          m_indent = 0;
          m_codeEnd = fenceLine(*static_cast<MD_BLOCK_CODE_DETAIL*>(detail));
          m_lines = m_codeLine = 0;
          m_blanks.clear();
          startLeaf(BlockKind::CodeBlock);
          m_leaf->info = attribute(static_cast<MD_BLOCK_CODE_DETAIL*>(detail)->info);
          return;
        case MD_BLOCK_P:
          finishLeaf();
          startLeaf(BlockKind::Paragraph);
          return;
        case MD_BLOCK_TABLE:
          finishLeaf();
          startTaskBox();
          m_row = -1;
          return;
        case MD_BLOCK_THEAD:
        case MD_BLOCK_TBODY:
          return;
        case MD_BLOCK_TR:
          ++m_row;
          m_column = -1;
          return;
        case MD_BLOCK_TH:
        case MD_BLOCK_TD: {
          finishLeaf();
          startLeaf(BlockKind::Cell);
          m_leaf->row = m_row;
          m_leaf->column = ++m_column;
          const auto align = static_cast<MD_BLOCK_TD_DETAIL*>(detail)->align;
          m_leaf->align = align == MD_ALIGN_LEFT ? 'l'
              : align == MD_ALIGN_CENTER         ? 'c'
              : align == MD_ALIGN_RIGHT          ? 'r'
                                                 : '\0';
          return;
        }
        default:
          // HTML blocks stay as their source.
          unsupported = true;
          return;
        }
      }

      void leave(MD_BLOCKTYPE type) {
        switch (type) {
        case MD_BLOCK_CODE:
          if (m_leaf) {
            finishCode();
          }
          finishLeaf();
          return;
        case MD_BLOCK_P:
        case MD_BLOCK_H:
        case MD_BLOCK_TH:
        case MD_BLOCK_TD:
        case MD_BLOCK_TABLE:
          finishLeaf();
          return;
        case MD_BLOCK_LI:
          finishLeaf();
          // An empty item is an empty paragraph with the item's marker.
          startEmptyItem();
          if (!m_items.empty()) {
            m_items.pop_back();
          }
          return;
        case MD_BLOCK_UL:
        case MD_BLOCK_OL:
        case MD_BLOCK_QUOTE:
          finishLeaf();
          if (!m_path.empty()) {
            m_path.pop_back();
          }
          return;
        default:
          return;
        }
      }

      // A task's box sits on its item's own paragraph: a box alone on its line has an empty one, before the quote
      // or code block that follows. (A tight list has no paragraph event for it.)
      void startTaskBox() {
        if (!m_items.empty() && !m_items.back().started && m_items.back().task) {
          startLeaf(BlockKind::Paragraph);
          finishLeaf();
        }
      }

      // An item whose first content is a list (`- - a`, or `-` over an indented list) starts with an empty line.
      void startEmptyItem() {
        if (!m_items.empty() && !m_items.back().started) {
          startLeaf(BlockKind::Paragraph);
          finishLeaf();
        }
      }

      void startLeaf(BlockKind kind) {
        Block block;
        block.kind = kind;
        block.path = m_path;
        if (!m_items.empty()) {
          auto& item = m_items.back();
          block.continues = item.started;
          if (!item.started) {
            block.task = item.task;
            block.checked = item.checked;
            item.started = true;
          }
        }
        m_leaf = std::move(block);
      }

      void finishLeaf() {
        if (!m_leaf) {
          return;
        }
        if (!m_open.empty()) {
          unsupported = true;
          m_open.clear();
        }
        if (m_leaf->kind == BlockKind::CodeBlock && m_leaf->text.ends_with('\n')) {
          m_leaf->text.pop_back();
        }
        blocks.push_back(std::move(*m_leaf));
        m_leaf.reset();
      }

      Block& leaf() {
        if (!m_leaf) {
          // Text straight inside a tight list's item.
          startLeaf(BlockKind::Paragraph);
        }
        return *m_leaf;
      }

      void openSpan(MD_SPANTYPE type, void* detail) {
        if (m_image > 0) {
          m_image += type == MD_SPAN_IMG ? 1 : 0;
          return;
        }
        const auto begin = leaf().text.size();
        switch (type) {
        case MD_SPAN_EM:
          m_open.push_back({Style::Italic, begin, {}, {}});
          return;
        case MD_SPAN_STRONG:
          m_open.push_back({Style::Bold, begin, {}, {}});
          return;
        case MD_SPAN_DEL:
          m_open.push_back({Style::Strike, begin, {}, {}});
          return;
        case MD_SPAN_CODE:
          m_open.push_back({Style::Code, begin, {}, {}});
          return;
        case MD_SPAN_LATEXMATH:
          m_open.push_back({Style::Math, begin, {}, {}});
          return;
        case MD_SPAN_LATEXMATH_DISPLAY:
          m_open.push_back({Style::DisplayMath, begin, {}, {}});
          return;
        case MD_SPAN_A: {
          const auto& link = *static_cast<MD_SPAN_A_DETAIL*>(detail);
          m_open.push_back({Style::Link, begin, attribute(link.href), attribute(link.title)});
          return;
        }
        case MD_SPAN_IMG: {
          const auto& image = *static_cast<MD_SPAN_IMG_DETAIL*>(detail);
          // The model has no room for an image's title beside its description: such a chunk stays as source.
          unsupported = unsupported || image.title.size > 0;
          m_open.push_back({Style::Image, begin, attribute(image.src), {}});
          m_image = 1;
          m_alt.clear();
          return;
        }
        default:
          unsupported = true;
          return;
        }
      }

      void closeSpan(MD_SPANTYPE type) {
        if (m_image > 1) {
          m_image -= type == MD_SPAN_IMG ? 1 : 0;
          return;
        }
        if (m_image == 1 && type != MD_SPAN_IMG) {
          return;
        }
        if (m_open.empty() || !m_leaf) {
          unsupported = true;
          return;
        }
        auto open = std::move(m_open.back());
        m_open.pop_back();
        auto& block = *m_leaf;
        if (open.style == Style::Image) {
          m_image = 0;
          block.text += kObject;
          // The description goes in `title`; a title attribute after the source is not kept apart from it.
          block.spans.push_back({open.begin, block.text.size(), Style::Image, std::move(open.target), m_alt});
          return;
        }
        // A table cell's `\|` is its pipe, inside code and math too, where Markdown keeps the backslash.
        if (block.kind == BlockKind::Cell
            && (open.style == Style::Code || open.style == Style::Math || open.style == Style::DisplayMath)) {
          std::string inner;
          const std::string_view literal = std::string_view(block.text).substr(open.begin);
          for (std::size_t i = 0; i < literal.size(); ++i) {
            if (literal[i] == '\\' && i + 1 < literal.size() && literal[i + 1] == '|') {
              continue;
            }
            inner += literal[i];
          }
          block.text.resize(open.begin);
          block.text += inner;
        }
        // A link with no text has nothing to click in the editor: the chunk stays as source.
        unsupported = unsupported || (open.style == Style::Link && block.text.size() == open.begin);
        if (block.text.size() > open.begin) {
          block.spans.push_back(
              {open.begin, block.text.size(), open.style, std::move(open.target), std::move(open.title)}
          );
        }
      }

      // md4c 0.5.3 gives a code line's indentation as spaces of its own, a tab too; CommonMark keeps the tab. The
      // spaces come from outside the source: the line's own whitespace, read in the source, takes their place.
      bool codeIndent(MD_TEXTTYPE type, std::string_view text) {
        if (type != MD_TEXT_CODE || !m_leaf || m_leaf->kind != BlockKind::CodeBlock) {
          return false;
        }
        const auto* const begin = m_source.data();
        const bool inSource = text.data() >= begin && text.data() + text.size() <= begin + m_source.size();
        if (!inSource && !text.empty() && text.find_first_not_of(' ') == std::string_view::npos) {
          m_indent += text.size();
          return true;
        }
        if (m_indent > 0) {
          const auto width = std::exchange(m_indent, 0);
          if (inSource) {
            m_leaf->text += sourceIndent(text.data(), width);
          } else if (m_codeEnd != nullptr) {
            // A blank line: it ends that many lines after the last line read.
            m_leaf->text += sourceIndent(newline(m_codeEnd, m_lines + 2 - m_codeLine, true), width);
          } else {
            // A blank line before any line read: its whitespace is found once one is.
            m_blanks.push_back({m_leaf->text.size(), width, m_lines});
          }
        }
        if (inSource) {
          for (const auto& blank : std::views::reverse(m_blanks)) {
            const auto* end = newline(text.data(), m_lines - blank.line, false);
            m_leaf->text.insert(blank.at, sourceIndent(end, blank.width));
          }
          m_blanks.clear();
          m_codeEnd = text.data() + text.size();
          m_codeLine = m_lines + 1;
        } else if (text == "\n") {
          ++m_lines;
        }
        return false;
      }

      // A fenced block's opening fence, in its info string or else the first fence after the text read last: a line
      // of three fence characters after only indentation and the markers of quotes and list items.
      [[nodiscard]] const char* fenceLine(const MD_BLOCK_CODE_DETAIL& detail) const {
        const auto* const begin = m_source.data();
        if (detail.fence_char == 0) {
          return nullptr;
        }
        if (detail.info.text != nullptr && detail.info.text >= begin && detail.info.text < begin + m_source.size()) {
          return detail.info.text;
        }
        auto line = std::size_t{0};
        if (m_lastSource != nullptr) {
          const auto next = m_source.find('\n', static_cast<std::size_t>(m_lastSource - begin));
          if (next == std::string_view::npos) {
            return nullptr;
          }
          line = next + 1;
        }
        const std::string fence(3, detail.fence_char);
        while (line < m_source.size()) {
          const auto end = std::min(m_source.find('\n', line), m_source.size());
          const auto text = m_source.substr(line, end - line);
          const auto lead = text.find_first_not_of(" \t>-*+.)0123456789");
          if (lead != std::string_view::npos && text.substr(lead).starts_with(fence)) {
            return begin + line;
          }
          line = end + 1;
        }
        return nullptr;
      }

      // The `count`th line end after `from`, or before it; null past the source.
      [[nodiscard]] const char* newline(const char* from, std::size_t count, bool forward) const {
        auto at = static_cast<std::size_t>(from - m_source.data());
        for (std::size_t i = 0; i < count; ++i) {
          if (forward) {
            at = m_source.find('\n', i == 0 ? at : at + 1);
          } else {
            at = at == 0 ? std::string_view::npos : m_source.rfind('\n', at - 1);
          }
          if (at == std::string_view::npos) {
            return nullptr;
          }
        }
        return m_source.data() + at;
      }

      // Blank lines no line placed keep md4c's spaces.
      void finishCode() {
        for (const auto& blank : std::views::reverse(m_blanks)) {
          m_leaf->text.insert(blank.at, std::string(blank.width, ' '));
        }
        m_blanks.clear();
        // The next fence is looked for after this block's closing one.
        if (m_codeEnd != nullptr) {
          if (const auto* closing = newline(m_codeEnd, m_lines + 2 - m_codeLine, true)) {
            m_lastSource = m_lastSource == nullptr ? closing : std::max(m_lastSource, closing);
          }
        }
      }

      // The whitespace ending at `end` that spans `width` columns, tabs stopping every 4 as md4c counts them; spaces
      // when a tab straddles the start.
      std::string sourceIndent(const char* end, std::size_t width) const {
        if (end == nullptr) {
          return std::string(width, ' ');
        }
        const auto stop = static_cast<std::size_t>(end - m_source.data());
        const auto newline = m_source.rfind('\n', stop == 0 ? 0 : stop - 1);
        const auto start = newline == std::string_view::npos || newline >= stop ? 0 : newline + 1;
        std::vector<std::size_t> column(stop - start + 1, 0);
        for (auto i = start; i < stop; ++i) {
          const auto at = column[i - start];
          column[i - start + 1] = m_source[i] == '\t' ? (at / 4 + 1) * 4 : at + 1;
        }
        if (column.back() < width) {
          return std::string(width, ' ');
        }
        const auto want = column.back() - width;
        auto from = stop;
        while (from > start
               && (m_source[from - 1] == ' ' || m_source[from - 1] == '\t')
               && column[from - 1 - start] >= want) {
          --from;
        }
        if (column[from - start] != want) {
          return std::string(width, ' ');
        }
        return std::string(m_source.substr(from, stop - from));
      }

      void append(MD_TEXTTYPE type, std::string_view text) {
        if (text.data() >= m_source.data() && text.data() + text.size() <= m_source.data() + m_source.size()) {
          m_lastSource = text.data() + text.size();
        }
        if (codeIndent(type, text)) {
          return;
        }
        if (m_image > 0) {
          if (type == MD_TEXT_NORMAL || type == MD_TEXT_CODE || type == MD_TEXT_LATEXMATH) {
            m_alt += text;
          } else if (type == MD_TEXT_ENTITY) {
            m_alt += entity(text).value_or(std::string(text));
          } else if (type == MD_TEXT_SOFTBR || type == MD_TEXT_BR) {
            m_alt += ' ';
          }
          return;
        }
        auto& block = leaf();
        switch (type) {
        case MD_TEXT_NULLCHAR:
          block.text += "�";
          return;
        case MD_TEXT_BR:
          block.text += kLineBreak;
          return;
        case MD_TEXT_SOFTBR:
          block.text += '\n';
          return;
        case MD_TEXT_ENTITY:
          if (auto value = entity(text)) {
            block.text += *value;
          } else {
            unsupported = true;
          }
          return;
        case MD_TEXT_HTML:
          html(block, text);
          return;
        default:
          block.text += text;
          return;
        }
      }

      void html(Block& block, std::string_view tag) {
        if (htmlLineBreak(tag)) {
          block.text += kLineBreak;
          return;
        }
        const auto style = htmlStyle(tag);
        if (!style) {
          unsupported = true;
          return;
        }
        if (style->second) {
          m_open.push_back({style->first, block.text.size(), {}, {}});
          return;
        }
        if (m_open.empty() || m_open.back().style != style->first) {
          unsupported = true;
          return;
        }
        const auto begin = m_open.back().begin;
        m_open.pop_back();
        if (block.text.size() > begin) {
          block.spans.push_back({begin, block.text.size(), style->first, {}, {}});
        }
      }
    };

    constexpr unsigned kFlags = MD_FLAG_TABLES | MD_FLAG_STRIKETHROUGH | MD_FLAG_TASKLISTS | MD_FLAG_LATEXMATHSPANS;

    // md4c's reading of a text as a flat list of events.
    class Reading {
    public:
      std::string events;

      static int enterBlock(MD_BLOCKTYPE type, void* /*detail*/, void* self) {
        if (type != MD_BLOCK_DOC) {
          static_cast<Reading*>(self)->events += std::format("<{}", static_cast<int>(type));
        }
        return 0;
      }
      static int leaveBlock(MD_BLOCKTYPE type, void* /*detail*/, void* self) {
        if (type != MD_BLOCK_DOC) {
          static_cast<Reading*>(self)->events += std::format(">{}", static_cast<int>(type));
        }
        return 0;
      }
      static int enterSpan(MD_SPANTYPE type, void* /*detail*/, void* self) {
        static_cast<Reading*>(self)->events += std::format("[{}", static_cast<int>(type));
        return 0;
      }
      static int leaveSpan(MD_SPANTYPE type, void* /*detail*/, void* self) {
        static_cast<Reading*>(self)->events += std::format("]{}", static_cast<int>(type));
        return 0;
      }
      static int text(MD_TEXTTYPE type, const MD_CHAR* text, MD_SIZE size, void* self) {
        static_cast<Reading*>(self)->events +=
            std::format("|{}:{}", static_cast<int>(type), std::string_view(text, size));
        return 0;
      }
    };

    // md4c's reading of `markdown` behind `shift` blank lines.
    std::string shiftedReading(std::string_view markdown, std::size_t shift) {
      std::string text(shift, '\n');
      text += markdown;
      Reading events;
      const MD_PARSER parser{
          .abi_version = 0,
          .flags = kFlags,
          .enter_block = &Reading::enterBlock,
          .leave_block = &Reading::leaveBlock,
          .enter_span = &Reading::enterSpan,
          .leave_span = &Reading::leaveSpan,
          .text = &Reading::text,
          .debug_log = nullptr,
          .syntax = nullptr,
      };
      md_parse(text.data(), static_cast<MD_SIZE>(text.size()), &parser, &events);
      return std::move(events.events);
    }

    // md4c 0.5.3 takes the line data of a heading or code block it has closed for a block header when a blank line
    // follows in a list item, and ends the item when a byte offset there happens to equal MD_BLOCK_LI. Blank lines
    // in front shift every offset and change no meaning: two shifts in a row read alike only without that slip.
    // Returns that shift and its reading.
    std::pair<std::size_t, std::string> steadyReading(std::string_view markdown) {
      constexpr std::size_t kTries = 8;
      auto previous = shiftedReading(markdown, 0);
      for (std::size_t shift = 1; shift < kTries; ++shift) {
        auto current = shiftedReading(markdown, shift);
        if (current == previous) {
          return {shift - 1, std::move(previous)};
        }
        previous = std::move(current);
      }
      return {kTries - 1, std::move(previous)};
    }

    std::string reading(std::string_view markdown, const std::string& definitions) {
      std::string text(markdown);
      if (!definitions.empty()) {
        text += "\n\n";
        text += definitions;
      }
      return steadyReading(text).second;
    }

    std::optional<std::vector<Block>> parseFragment(std::string_view markdown) {
      std::string text(steadyReading(markdown).first, '\n');
      text += markdown;
      Builder builder(text);
      const MD_PARSER parser{
          .abi_version = 0,
          .flags = kFlags,
          .enter_block = &Builder::enterBlock,
          .leave_block = &Builder::leaveBlock,
          .enter_span = &Builder::enterSpan,
          .leave_span = &Builder::leaveSpan,
          .text = &Builder::text,
          .debug_log = nullptr,
          .syntax = nullptr,
      };
      if (md_parse(text.data(), static_cast<MD_SIZE>(text.size()), &parser, &builder) != 0 || builder.unsupported) {
        return std::nullopt;
      }
      for (auto& block : builder.blocks) {
        normalizeSpans(block.spans);
        if (!g_utf8_validate(block.text.data(), static_cast<gssize>(block.text.size()), nullptr)) {
          return std::nullopt;
        }
      }
      return std::move(builder.blocks);
    }

    // Whether a line starts a reference link's definition, `[label]: target`: its label ends at the first `]` no
    // backslash escapes, holds no other bracket and is followed by the colon. `[a \]: b](u)` is a link instead.
    bool definitionLine(std::string_view rest) {
      if (!rest.starts_with('[') || rest.starts_with("[^")) {
        return false;
      }
      for (std::size_t i = 1; i < rest.size(); ++i) {
        if (rest[i] == '\\') {
          ++i;
        } else if (rest[i] == '[') {
          return false;
        } else if (rest[i] == ']') {
          return i > 1 && i + 1 < rest.size() && rest[i + 1] == ':';
        }
      }
      return false;
    }

    // Lines that define reference links, for the chunks whose links use them.
    std::string linkDefinitions(const std::vector<Line>& lines) {
      std::string definitions;
      for (const auto& line : lines) {
        const auto rest = afterIndent(line.text);
        if (definitionLine(rest)) {
          definitions += rest;
          definitions += '\n';
        }
      }
      return definitions;
    }

    bool sameBlocks(const std::vector<Block>& left, const std::vector<Block>& right) {
      return std::ranges::equal(left, right, [](Block a, Block b) {
        a.chunk = b.chunk = 0;
        return a == b;
      });
    }

    std::vector<Block> chunkBlocks(std::string_view source, const std::string& definitions) {
      const auto trimmed = source.ends_with('\n') ? source.substr(0, source.size() - 1) : source;
      const bool fenced = !source.empty() && fenceOpening(splitLines(source).front().text).has_value();
      std::string text(source);
      if (!definitions.empty() && !fenced && source.contains('[')) {
        text += "\n\n";
        text += definitions;
      }
      auto blocks = parseFragment(text);
      // A chunk the editor would write differently stays as its source: editing it then changes only its text.
      if (blocks && !blocks->empty()) {
        auto written = serializeBlocks(*blocks);
        if (!definitions.empty() && !fenced && written.contains('[')) {
          written += "\n\n";
          written += definitions;
        }
        if (const auto again = parseFragment(written); again && sameBlocks(*again, *blocks)) {
          return std::move(*blocks);
        }
      }
      return {Block{.kind = BlockKind::Raw, .text = std::string(trimmed)}};
    }
    // The line scan can cut inside a block (a fence it did not see open): a cut md4c does not read as two blocks
    // apart joins its chunks again.
    std::vector<ChunkRange> joinFalseCuts(
        std::string_view markdown, const std::vector<ChunkRange>& ranges, const std::string& definitions,
        bool frontMatter
    ) {
      std::vector<ChunkRange> out;
      std::string last;
      for (const auto& range : ranges) {
        const auto text = markdown.substr(range.begin, range.end - range.begin);
        auto events = reading(text, definitions);
        const bool checked = !out.empty() && (!frontMatter || out.size() != 1 || out.front().begin != 0);
        if (checked) {
          const auto joined = markdown.substr(out.back().begin, range.end - out.back().begin);
          auto together = reading(joined, definitions);
          if (together != last + events) {
            out.back().end = range.end;
            last = std::move(together);
            continue;
          }
        }
        out.push_back(range);
        last = std::move(events);
      }
      return out;
    }
  } // namespace

  std::vector<ChunkRange> chunkRanges(std::string_view markdown) {
    const auto lines = splitLines(markdown);
    std::vector<ChunkRange> ranges;
    std::size_t i = frontMatterEnd(lines);
    if (i > 0) {
      ranges.push_back({0, lines[i - 1].end});
    }
    while (i < lines.size()) {
      if (blank(lines[i].text)) {
        ++i;
        continue;
      }
      const auto end = std::max(chunkEnd(lines, i), i + 1);
      ranges.push_back({lines[i].begin, lines[end - 1].end});
      i = end;
    }
    return ranges;
  }

  std::vector<Block> parseBlocks(std::string_view markdown) {
    return parseFragment(markdown).value_or(std::vector<Block>{});
  }

  bool tableStart(const Block& block) { return block.kind == BlockKind::Cell && block.row == 0 && block.column == 0; }

  TableSpan tableAt(std::span<const Block> blocks, std::size_t index) {
    auto begin = index;
    while (begin > 0 && !tableStart(blocks[begin]) && blocks[begin - 1].kind == BlockKind::Cell) {
      --begin;
    }
    auto end = index + 1;
    while (end < blocks.size() && blocks[end].kind == BlockKind::Cell && !tableStart(blocks[end])) {
      ++end;
    }
    TableSpan table{.begin = begin, .end = end};
    for (auto i = begin; i < end; ++i) {
      table.rows = std::max(table.rows, blocks[i].row + 1);
      table.columns = std::max(table.columns, blocks[i].column + 1);
    }
    return table;
  }

  Document parse(std::string_view markdown) {
    Document document;
    const auto lines = splitLines(markdown);
    const auto definitions = linkDefinitions(lines);
    std::size_t position = 0;
    for (const auto& range : joinFalseCuts(markdown, chunkRanges(markdown), definitions, frontMatterEnd(lines) > 0)) {
      const auto index = document.chunks.size();
      document.chunks.push_back(
          {.before = std::string(markdown.substr(position, range.begin - position)),
           .source = std::string(markdown.substr(range.begin, range.end - range.begin)),
           .dirty = false}
      );
      position = range.end;
      for (auto& block : chunkBlocks(document.chunks.back().source, definitions)) {
        block.chunk = index;
        document.blocks.push_back(std::move(block));
      }
    }
    document.after = std::string(markdown.substr(position));
    return document;
  }

  std::string serialize(const Document& document) {
    std::string out;
    std::size_t next = 0;
    // The last chunk written was rewritten: what follows keeps a blank line from it.
    bool previousRewritten = false;
    const auto blocksOf = [&](std::size_t chunk) {
      while (next < document.blocks.size() && document.blocks[next].chunk == chunk) {
        ++next;
      }
    };
    for (std::size_t chunk = 0; chunk < document.chunks.size();) {
      const auto& part = document.chunks[chunk];
      const auto begin = next;
      if (!part.dirty) {
        blocksOf(chunk++);
        if (begin == next) {
          continue;
        }
        out += previousRewritten && part.before.empty() && !out.empty() ? std::string("\n") : part.before;
        out += part.source;
        if (!part.source.ends_with('\n') && chunk < document.chunks.size()) {
          out += '\n';
        }
        previousRewritten = false;
        continue;
      }
      // Rewritten chunks in a row are written together, so a list the editor joined across them stays one list.
      while (chunk < document.chunks.size() && document.chunks[chunk].dirty) {
        blocksOf(chunk++);
      }
      const auto written = serializeBlocks(std::span(document.blocks).subspan(begin, next - begin));
      if (written.empty()) {
        continue;
      }
      // A changed block never runs into its neighbours.
      out += part.before.empty() && !out.empty() ? std::string("\n") : part.before;
      out += written;
      out += '\n';
      previousRewritten = true;
    }
    out += document.after;
    return out;
  }
} // namespace luciole::markdown
