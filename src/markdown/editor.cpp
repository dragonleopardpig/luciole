#include "markdown/editor.h"

#include "markdown/inline_text.h"

#include <algorithm>
#include <array>
#include <glib.h>
#include <span>
#include <utility>

namespace luciole::markdown {
  namespace {
    constexpr std::size_t kHistory = 200;

    bool list(const Container& container) { return container.kind != Container::Kind::Quote; }

    Container newList(Container::Kind kind) {
      return {.kind = kind, .marker = kind == Container::Kind::Ordered ? '.' : '-', .start = 1, .tight = true};
    }

    bool itemStart(const Block& block) { return itemDepth(block) >= 0 && !block.continues; }

    // Whether `next`, the block right after `previous`, sits in the container at `depth` around `previous`.
    bool shares(const Block& previous, const Block& next, std::size_t depth) {
      return depth < sharedContainers(previous, next);
    }

    // The first block of the container at `depth` around block `index`, and one past its last.
    std::size_t runBegin(const std::vector<Block>& blocks, std::size_t index, std::size_t depth) {
      while (index > 0 && shares(blocks[index - 1], blocks[index], depth)) {
        --index;
      }
      return index;
    }

    std::size_t runEnd(const std::vector<Block>& blocks, std::size_t index, std::size_t depth) {
      auto end = index + 1;
      while (end < blocks.size() && shares(blocks[end - 1], blocks[end], depth)) {
        ++end;
      }
      return end;
    }

    // One past the last block of the item that `first` starts at list depth `depth`: its later blocks and what
    // is nested in it.
    std::size_t itemEnd(const std::vector<Block>& blocks, std::size_t first, std::size_t depth) {
      auto end = first + 1;
      while (end < blocks.size() && shares(blocks[end - 1], blocks[end], depth)) {
        const auto inner = itemDepth(blocks[end]);
        if (inner > static_cast<int>(depth) || (inner == static_cast<int>(depth) && blocks[end].continues)) {
          ++end;
        } else {
          break;
        }
      }
      return end;
    }

    // The blocks the writer writes, in order: Markdown meets them one after another.
    std::vector<std::size_t> writtenOrder(const std::vector<Block>& blocks) {
      std::vector<std::size_t> order;
      for (std::size_t i = 0; i < blocks.size(); ++i) {
        if (!leftOut(blocks[i])) {
          order.push_back(i);
        }
      }
      return order;
    }

    // The positions in `order` of the first and the last written block of the container at `depth` around
    // the written block at position `k`.
    std::pair<std::size_t, std::size_t> writtenRun(
        const std::vector<Block>& blocks, const std::vector<std::size_t>& order, std::size_t k, std::size_t depth
    ) {
      auto first = k;
      while (first > 0 && shares(blocks[order[first - 1]], blocks[order[first]], depth)) {
        --first;
      }
      auto last = k;
      while (last + 1 < order.size() && shares(blocks[order[last]], blocks[order[last + 1]], depth)) {
        ++last;
      }
      return {first, last};
    }

    // Gives `changed` to the blocks from `from` to `to`, both included, whose container at `depth` is one of
    // `old` inside the outer containers of `reference`; returns those blocks.
    std::vector<std::size_t> setContainer(
        std::vector<Block>& blocks, std::size_t from, std::size_t to, const Block& reference, std::size_t depth,
        std::span<const Container> old, const Container& changed
    ) {
      std::vector<std::size_t> set;
      for (auto j = from; j <= to; ++j) {
        auto& path = blocks[j].path;
        if (path.size() > depth
            && std::equal(path.begin(), path.begin() + static_cast<long>(depth), reference.path.begin())
            && std::ranges::contains(old, path[depth])) {
          path[depth] = changed;
          set.push_back(j);
        }
      }
      return set;
    }

    // A blank line before an empty item leaves its list tight; any other one between blocks of a list loosens it.
    // None can come between the cells of a table.
    bool loosens(const Block& next) {
      if (next.kind == BlockKind::Cell && !tableStart(next)) {
        return false;
      }
      return !blankParagraph(next) || !itemStart(next) || next.task;
    }

    // The list a blank line between two neighbours would loosen: the deepest container both are in, when it
    // is a list; -1 for none, as a blank line in a quote loosens no list around it.
    int deepestShared(const Block& left, const Block& right) {
      const auto shared = sharedContainers(left, right);
      return shared > 0 && list(left.path[shared - 1]) ? static_cast<int>(shared) - 1 : -1;
    }

    std::vector<Span> slice(const std::vector<Span>& spans, std::size_t begin, std::size_t end) {
      std::vector<Span> out;
      for (const auto& span : spans) {
        const auto from = std::max(span.begin, begin);
        const auto to = std::min(span.end, end);
        if (from < to) {
          auto part = span;
          part.begin = from - begin;
          part.end = to - begin;
          out.push_back(std::move(part));
        }
      }
      return out;
    }

    void removeStyle(std::vector<Span>& spans, std::size_t begin, std::size_t end, Style style) {
      std::vector<Span> out;
      for (const auto& span : spans) {
        if (span.style != style || span.end <= begin || span.begin >= end) {
          out.push_back(span);
          continue;
        }
        if (span.begin < begin) {
          auto head = span;
          head.end = begin;
          out.push_back(std::move(head));
        }
        if (span.end > end) {
          auto tail = span;
          tail.begin = end;
          out.push_back(std::move(tail));
        }
      }
      spans = std::move(out);
      normalizeSpans(spans);
    }

    void addStyle(std::vector<Span>& spans, std::size_t begin, std::size_t end, Style style, std::string target = {}) {
      if (begin >= end) {
        return;
      }
      if (atomic(style)) {
        // Code and math hold no other styles: a style reaching partly into the range stops at it.
        for (const auto other : {Style::Bold, Style::Italic, Style::Strike, Style::Link, Style::Code, Style::Math}) {
          const bool covers = std::ranges::any_of(spans, [&](const Span& span) {
            return span.style == other && span.begin <= begin && span.end >= end;
          });
          if (!covers || atomic(other)) {
            removeStyle(spans, begin, end, other);
          }
        }
      }
      spans.push_back({begin, end, style, std::move(target), {}});
      normalizeSpans(spans);
    }

    bool blankByte(char c) { return c == ' ' || c == '\t' || c == '\n'; }

    // Text as plain lines, for code blocks and kept source: line breaks as new lines, images as their description.
    std::string plainText(const Block& block) {
      std::string out;
      for (std::size_t i = 0; i < block.text.size();) {
        const auto rest = std::string_view(block.text).substr(i);
        if (rest.starts_with(kLineBreak)) {
          out += '\n';
          i += kLineBreak.size();
          continue;
        }
        if (rest.starts_with(kObject)) {
          const auto image = std::ranges::find_if(block.spans, [&](const Span& span) {
            return span.style == Style::Image && span.begin == i;
          });
          if (image != block.spans.end()) {
            out += image->title;
            i += kObject.size();
            continue;
          }
        }
        out += block.text[i++];
      }
      return out;
    }

    // Plain lines as paragraph text: each new line a line break.
    std::string paragraphText(std::string_view plain) {
      std::string out;
      for (const char c : plain) {
        if (c == '\n') {
          out += kLineBreak;
        } else {
          out += c;
        }
      }
      return out;
    }

    // Appends `tail` to `head`, styles too when both hold them.
    void append(Block& head, const Block& tail) {
      if (styledBlock(head.kind) && styledBlock(tail.kind)) {
        const auto shift = head.text.size();
        head.text += tail.text;
        for (auto span : tail.spans) {
          span.begin += shift;
          span.end += shift;
          head.spans.push_back(std::move(span));
        }
        normalizeSpans(head.spans);
      } else if (styledBlock(head.kind)) {
        head.text += paragraphText(plainText(tail));
      } else {
        head.text += plainText(tail);
      }
    }

    void toParagraph(Block& block) {
      if (block.kind == BlockKind::CodeBlock) {
        block.text = paragraphText(block.text);
        block.spans.clear();
        block.info.clear();
      }
      if (block.kind == BlockKind::CodeBlock || block.kind == BlockKind::Heading) {
        block.kind = BlockKind::Paragraph;
        block.level = 0;
      }
    }

    // A heading is one line: its line breaks become spaces.
    void oneLine(Block& block) {
      for (std::size_t at = 0; at < block.text.size(); ++at) {
        if (block.text[at] == '\n') {
          block.text[at] = ' ';
        } else if (std::string_view(block.text).substr(at).starts_with(kLineBreak)) {
          eraseText(block.text, block.spans, at, at + kLineBreak.size());
          insertText(block.text, block.spans, at, " ", {});
        }
      }
    }

    void toHeading(Block& block, int level) {
      if (block.kind == BlockKind::CodeBlock) {
        block.text = plainText(block);
        block.spans.clear();
        block.info.clear();
      }
      oneLine(block);
      block.kind = BlockKind::Heading;
      block.level = level;
    }

    std::string cleanText(std::string_view text) {
      std::string out;
      for (std::size_t i = 0; i < text.size(); ++i) {
        const auto c = static_cast<unsigned char>(text[i]);
        if (c == '\r') {
          if (i + 1 >= text.size() || text[i + 1] != '\n') {
            out += '\n';
          }
        } else if (c >= 0x20 || c == '\n' || c == '\t') {
          out += text[i];
        }
      }
      return g_utf8_validate(out.data(), static_cast<gssize>(out.size()), nullptr) ? out : std::string{};
    }

    // A spreadsheet's copied cells: rows of tab-separated cells, every row as wide, at least two cells wide. A cell
    // holding a tab, a line break or a quote comes quoted, `"say ""hi"""`. Line breaks in a cell become line
    // breaks, tabs spaces.
    std::optional<std::vector<std::vector<std::string>>> spreadsheetCells(std::string_view text) {
      constexpr std::size_t kMostRows = 500;
      constexpr std::size_t kMostColumns = 30;
      std::string clean = cleanText(text);
      if (clean.ends_with('\n')) {
        clean.pop_back();
      }
      if (clean.empty() || !clean.contains('\t')) {
        return std::nullopt;
      }
      std::vector<std::vector<std::string>> rows(1);
      std::string cell;
      std::size_t i = 0;
      const auto put = [&] { rows.back().push_back(std::exchange(cell, {})); };
      while (i <= clean.size()) {
        if (i < clean.size() && clean[i] == '"' && cell.empty()) {
          // A quoted cell runs to the quote that a tab, a line's end or the text's end follows.
          auto j = i + 1;
          std::string quoted;
          bool closed = false;
          while (j < clean.size()) {
            if (clean[j] == '"' && j + 1 < clean.size() && clean[j + 1] == '"') {
              quoted += '"';
              j += 2;
            } else if (clean[j] == '"') {
              closed = j + 1 == clean.size() || clean[j + 1] == '\t' || clean[j + 1] == '\n';
              break;
            } else {
              quoted += clean[j++];
            }
          }
          if (!closed) {
            return std::nullopt;
          }
          cell = std::move(quoted);
          i = j + 1;
          continue;
        }
        if (i == clean.size() || clean[i] == '\t' || clean[i] == '\n') {
          put();
          if (i < clean.size() && clean[i] == '\n') {
            rows.emplace_back();
          }
          ++i;
          continue;
        }
        cell += clean[i++];
      }
      const auto columns = rows.front().size();
      if (columns < 2 || columns > kMostColumns || rows.size() > kMostRows) {
        return std::nullopt;
      }
      for (auto& row : rows) {
        if (row.size() != columns) {
          return std::nullopt;
        }
        for (auto& text : row) {
          std::string out;
          for (const char c : text) {
            if (c == '\n') {
              out += kLineBreak;
            } else {
              out += c == '\t' ? ' ' : c;
            }
          }
          text = std::move(out);
        }
      }
      return rows;
    }
  } // namespace

  bool styledBlock(BlockKind kind) {
    return kind == BlockKind::Paragraph || kind == BlockKind::Heading || kind == BlockKind::Cell;
  }

  std::vector<int> itemNumbers(const std::vector<Block>& blocks) {
    std::vector<int> numbers(blocks.size(), 0);
    std::vector<int> counters;
    const Block* previous = nullptr;
    for (std::size_t i = 0; i < blocks.size(); ++i) {
      const auto& block = blocks[i];
      const auto shared = previous != nullptr ? sharedContainers(*previous, block) : 0;
      counters.resize(block.path.size());
      for (auto depth = shared; depth < block.path.size(); ++depth) {
        counters[depth] = block.path[depth].start - 1;
      }
      if (const auto depth = itemDepth(block); depth >= 0 && !block.continues) {
        const auto index = static_cast<std::size_t>(depth);
        ++counters[index];
        numbers[i] = block.path[index].kind == Container::Kind::Ordered ? counters[index] : 0;
      }
      previous = &block;
    }
    return numbers;
  }

  Editor::Editor(Document document) : m_document(std::move(document)) {
    if (m_document.blocks.empty()) {
      // An empty file still has a paragraph to type into; on its own it writes nothing.
      m_document.chunks.push_back({.before = {}, .source = {}, .dirty = true});
      m_document.blocks.push_back({.chunk = m_document.chunks.size() - 1});
    }
  }

  // ── Bookkeeping ───────────────────────────────────────────────────────────────────────────────────────────────

  Editor::Snapshot Editor::snapshot() const {
    Snapshot state{.blocks = m_document.blocks, .dirty = {}, .selection = m_selection, .revision = m_revision};
    for (const auto& chunk : m_document.chunks) {
      state.dirty.push_back(chunk.dirty);
    }
    return state;
  }

  void Editor::restore(const Snapshot& state) {
    m_document.blocks = state.blocks;
    for (std::size_t i = 0; i < m_document.chunks.size() && i < state.dirty.size(); ++i) {
      m_document.chunks[i].dirty = state.dirty[i];
    }
    m_selection = state.selection;
    m_revision = state.revision;
    m_typingOn.clear();
    m_typingOff.clear();
    m_lastKind = EditKind::Other;
  }

  void Editor::record(EditKind kind) {
    const bool continues = kind != EditKind::Other
        && kind == m_lastKind
        && m_selection.empty()
        && m_selection.caret == m_lastCaret
        && !m_undo.empty();
    if (!continues) {
      m_undo.push_back(snapshot());
      if (m_undo.size() > kHistory) {
        m_undo.erase(m_undo.begin());
      }
    }
    m_redo.clear();
    m_lastKind = kind;
    m_revision = ++m_nextRevision;
  }

  void Editor::touch(std::size_t block) { m_document.chunks[m_document.blocks[block].chunk].dirty = true; }

  void Editor::insertBlock(std::size_t at, Block block, std::size_t chunkFrom) {
    block.chunk = m_document.blocks[chunkFrom].chunk;
    m_document.chunks[block.chunk].dirty = true;
    m_document.blocks.insert(m_document.blocks.begin() + static_cast<long>(at), std::move(block));
  }

  Position Editor::clamp(Position position) const {
    const auto& blocks = m_document.blocks;
    position.block = std::min(position.block, blocks.size() - 1);
    const auto& text = blocks[position.block].text;
    position.offset = std::min(position.offset, text.size());
    while (position.offset > 0 && position.offset < text.size() && (text[position.offset] & 0xC0) == 0x80) {
      --position.offset;
    }
    return position;
  }

  void Editor::settle() {
    tidyTables();
    auto& blocks = m_document.blocks;
    const auto dirty = [&](std::size_t i) { return m_document.chunks[blocks[i].chunk].dirty; };
    for (std::size_t i = 0; i < blocks.size(); ++i) {
      // A block is checked when it changed or the one before it did: what it is in depends on what precedes it.
      if (!dirty(i) && (i == 0 || !dirty(i - 1))) {
        continue;
      }
      const auto before = blocks[i];
      // A table's later cells sit where its first does.
      if (blocks[i].kind == BlockKind::Cell
          && !tableStart(blocks[i])
          && i > 0
          && blocks[i - 1].kind == BlockKind::Cell) {
        blocks[i].path = blocks[i - 1].path;
        blocks[i].continues = itemDepth(blocks[i]) >= 0;
        if (blocks[i] != before) {
          touch(i);
        }
        continue;
      }
      // A list starts with an item: a block that would open an outer list without one leaves that list.
      for (std::size_t depth = 0; depth < blocks[i].path.size();) {
        const bool outer = list(blocks[i].path[depth]) && static_cast<int>(depth) < itemDepth(blocks[i]);
        if (outer && (i == 0 || !shares(blocks[i - 1], blocks[i], depth))) {
          blocks[i].path.erase(blocks[i].path.begin() + static_cast<long>(depth));
        } else {
          ++depth;
        }
      }
      // A list's first block starts an item.
      if (const auto depth = itemDepth(blocks[i]); depth >= 0
          && blocks[i].continues
          && (i == 0 || !shares(blocks[i - 1], blocks[i], static_cast<std::size_t>(depth)))) {
        blocks[i].continues = false;
      }
      if (itemDepth(blocks[i]) < 0) {
        blocks[i].continues = blocks[i].task = blocks[i].checked = false;
      }
      if (blocks[i].kind == BlockKind::Heading) {
        oneLine(blocks[i]);
      }
      // Only the item's own paragraph can follow a task's box: `- [ ] ```` is no code block, `- [ ] > a` no quote.
      if (blocks[i].continues
          || blocks[i].kind != BlockKind::Paragraph
          || itemDepth(blocks[i]) + 1 != static_cast<int>(blocks[i].path.size())) {
        blocks[i].task = blocks[i].checked = false;
      }
      if (blocks[i] != before) {
        touch(i);
      }
    }
    // An empty item opens the quotes that a list in it starts in: `-` over `  > - a` reads as `- > - a`, while
    // the quote of `- >` holds nothing and is no quote. Each empty item is checked once the blocks after it are
    // settled, whether or not it changed: what it opens depends on what follows it.
    for (std::size_t i = 0; i < blocks.size(); ++i) {
      const auto before = blocks[i];
      if (const auto depth = itemDepth(blocks[i]);
          itemStart(blocks[i]) && !blocks[i].task && blankParagraph(blocks[i])) {
        const auto at = static_cast<std::size_t>(depth);
        auto j = i + 1;
        while (j < blocks.size() && leftOut(blocks[j])) {
          ++j;
        }
        const auto opens = [&] {
          if (j == blocks.size() || !itemStart(blocks[j]) || itemDepth(blocks[j]) <= depth) {
            return false;
          }
          const auto& next = blocks[j].path;
          const auto inner = static_cast<std::size_t>(itemDepth(blocks[j]));
          return std::equal(next.begin(), next.begin() + static_cast<long>(at) + 1, blocks[i].path.begin())
              && std::none_of(next.begin() + static_cast<long>(at) + 1, next.begin() + static_cast<long>(inner), list);
        };
        if (opens()) {
          const auto& next = blocks[j].path;
          blocks[i].path.assign(next.begin(), next.begin() + itemDepth(blocks[j]));
        } else {
          blocks[i].path.resize(at + 1);
        }
      }
      if (blocks[i] != before) {
        touch(i);
      }
    }
    // An empty item's later blocks have nowhere to go in Markdown: the first of them starts the item instead.
    for (std::size_t i = 0; i + 1 < blocks.size(); ++i) {
      if (!itemStart(blocks[i]) || blocks[i].task || !blankParagraph(blocks[i])) {
        continue;
      }
      // The next block written, and whether the edit touched either or what lies between.
      auto j = i + 1;
      bool edited = dirty(i);
      while (j < blocks.size() && leftOut(blocks[j])) {
        edited = edited || dirty(j);
        ++j;
      }
      const auto depth = itemDepth(blocks[i]);
      if (j == blocks.size()
          || !(edited || dirty(j))
          || itemDepth(blocks[j]) != depth
          || !blocks[j].continues
          || !shares(blocks[i], blocks[j], static_cast<std::size_t>(depth))) {
        continue;
      }
      touch(j);
      blocks[j].continues = false;
      touch(i);
      blocks.erase(blocks.begin() + static_cast<long>(i));
      for (auto* position : {&m_selection.anchor, &m_selection.caret}) {
        if (position->block == i) {
          *position = {i, 0};
        } else if (position->block > i) {
          --position->block;
        }
      }
    }
    // Lists of one kind and marker that meet are one list in Markdown: one container for both, loose if either was.
    // Blocks meet when the writer writes nothing between them.
    const auto edited = [&](std::size_t from, std::size_t to) {
      for (auto j = from; j <= to; ++j) {
        if (dirty(j)) {
          return true;
        }
      }
      return false;
    };
    const auto order = writtenOrder(blocks);
    for (std::size_t k = 1; k < order.size(); ++k) {
      if (!edited(order[k - 1], order[k])) {
        continue;
      }
      for (std::size_t depth = 0; static_cast<int>(depth) <= itemDepth(blocks[order[k]]); ++depth) {
        const auto before = blocks[order[k - 1]];
        const auto after = blocks[order[k]];
        if (before.path.size() <= depth
            || !std::equal(after.path.begin(), after.path.begin() + static_cast<long>(depth), before.path.begin())) {
          break;
        }
        const auto& left = before.path[depth];
        const auto& right = after.path[depth];
        if (left == right) {
          continue;
        }
        if (!list(left) || !list(right) || left.kind != right.kind || left.marker != right.marker) {
          break;
        }
        auto joined = left;
        joined.tight = left.tight && right.tight;
        const auto first = writtenRun(blocks, order, k - 1, depth).first;
        const auto last = writtenRun(blocks, order, k, depth).second;
        for (const auto j :
             setContainer(blocks, order[first], order[last], after, depth, std::array{left, right}, joined)) {
          touch(j);
        }
      }
    }
    tidyTables();
    writeTogether();
    fixTightness();
    writeTogether();
    m_selection = {clamp(m_selection.anchor), clamp(m_selection.caret)};
    m_lastCaret = m_selection.caret;
  }

  void Editor::tidyTables() {
    auto& blocks = m_document.blocks;
    for (std::size_t i = 0; i < blocks.size();) {
      if (blocks[i].kind != BlockKind::Cell) {
        ++i;
        continue;
      }
      auto end = i + 1;
      while (end < blocks.size() && blocks[end].kind == BlockKind::Cell && !tableStart(blocks[end])) {
        ++end;
      }
      std::size_t columns = 0;
      while (i + columns < end && blocks[i + columns].row == 0) {
        ++columns;
      }
      bool table = tableStart(blocks[i]) && columns > 0 && (end - i) % columns == 0;
      for (auto k = i; table && k < end; ++k) {
        table = std::cmp_equal(blocks[k].row, (k - i) / columns) && std::cmp_equal(blocks[k].column, (k - i) % columns);
      }
      const auto path = blocks[i].path;
      const bool continues = blocks[i].continues;
      const auto chunk = blocks[i].chunk;
      for (auto k = i; k < end; ++k) {
        auto cell = blocks[k];
        if (table) {
          cell.path = path;
          cell.continues = k == i ? continues : itemDepth(cell) >= 0;
          cell.align = blocks[i + (k - i) % columns].align;
          cell.task = cell.checked = false;
          cell.level = 0;
          cell.info.clear();
          cell.chunk = chunk;
          std::ranges::replace(cell.text, '\n', ' ');
        } else {
          cell.kind = BlockKind::Paragraph;
          cell.row = cell.column = 0;
          cell.align = '\0';
        }
        if (cell != blocks[k]) {
          touch(k);
          blocks[k] = std::move(cell);
          touch(k);
        }
      }
      i = end;
    }
  }

  void Editor::fixTightness() {
    auto& blocks = m_document.blocks;
    const auto order = writtenOrder(blocks);
    std::vector<std::pair<std::size_t, std::size_t>> done;
    for (std::size_t k = 0; k < order.size(); ++k) {
      const auto i = order[k];
      if (!m_document.chunks[blocks[i].chunk].dirty) {
        continue;
      }
      for (std::size_t depth = 0; depth < blocks[i].path.size(); ++depth) {
        if (!list(blocks[i].path[depth])) {
          continue;
        }
        const auto [first, last] = writtenRun(blocks, order, k, depth);
        if (std::ranges::contains(done, std::pair{first, depth})) {
          continue;
        }
        done.emplace_back(first, depth);
        const auto reference = blocks[i];
        // What md4c will read from what the writer writes: loose when a blank line Markdown needs would loosen
        // it, tight when no blank line could; otherwise as the file had it.
        bool needed = false;
        bool possible = false;
        for (auto j = first + 1; j <= last; ++j) {
          const auto& previous = blocks[order[j - 1]];
          const auto& next = blocks[order[j]];
          if (deepestShared(previous, next) == static_cast<int>(depth)
              && loosens(next)
              && !opensEmptyItem(previous, next)) {
            possible = true;
            needed = needed || needsBlankLine(previous, next);
          }
        }
        const bool tight = needed ? false : !possible ? true : reference.path[depth].tight;
        if (tight == reference.path[depth].tight) {
          continue;
        }
        auto changed = reference.path[depth];
        changed.tight = tight;
        for (const auto j : setContainer(
                 blocks, order[first], order[last], reference, depth, std::array{reference.path[depth]}, changed
             )) {
          touch(j);
        }
      }
    }
  }

  void Editor::writeTogether() {
    auto& blocks = m_document.blocks;
    const auto dirty = [&](std::size_t i) { return m_document.chunks[blocks[i].chunk].dirty; };
    for (bool changed = true; changed;) {
      changed = false;
      const auto order = writtenOrder(blocks);
      for (std::size_t k = 0; k + 1 < order.size(); ++k) {
        const auto from = order[k];
        const auto to = order[k + 1];
        if (!shares(blocks[from], blocks[to], 0)) {
          continue;
        }
        bool some = false;
        bool all = true;
        for (auto j = from; j <= to; ++j) {
          if (dirty(j)) {
            some = true;
          } else {
            all = false;
          }
        }
        if (some && !all) {
          for (auto j = from; j <= to; ++j) {
            touch(j);
          }
          changed = true;
        }
      }
    }
  }

  std::pair<std::size_t, std::size_t> Editor::selectedBlocks() const {
    const auto begin = m_selection.begin();
    auto end = m_selection.end();
    if (end.block > begin.block && end.offset == 0) {
      --end.block;
    }
    return {begin.block, end.block};
  }

  std::pair<std::size_t, std::size_t> Editor::rangeIn(std::size_t index) const {
    const auto begin = m_selection.begin();
    const auto end = m_selection.end();
    const auto size = m_document.blocks[index].text.size();
    return {index == begin.block ? begin.offset : 0, index == end.block ? end.offset : size};
  }

  void Editor::select(Selection selection) {
    m_selection = {clamp(selection.anchor), clamp(selection.caret)};
    m_typingOn.clear();
    m_typingOff.clear();
    m_lastKind = EditKind::Other;
  }

  void Editor::selectAll() {
    const auto last = m_document.blocks.size() - 1;
    select({{0, 0}, {last, m_document.blocks[last].text.size()}});
  }

  // ── Text ──────────────────────────────────────────────────────────────────────────────────────────────────────

  void Editor::eraseRange(Position begin, Position end) {
    auto& blocks = m_document.blocks;
    if (begin >= end) {
      return;
    }
    for (auto i = begin.block; i <= end.block; ++i) {
      touch(i);
    }
    const bool cells = std::any_of(
        blocks.begin() + static_cast<long>(begin.block), blocks.begin() + static_cast<long>(end.block) + 1,
        [](const Block& block) { return block.kind == BlockKind::Cell; }
    );
    if (begin.block == end.block) {
      auto& block = blocks[begin.block];
      eraseText(block.text, block.spans, begin.offset, end.offset);
    } else if (cells) {
      eraseAcrossTables(begin, end);
      return;
    } else {
      auto& first = blocks[begin.block];
      const auto& last = blocks[end.block];
      Block tail = last;
      tail.text = last.text.substr(end.offset);
      tail.spans = slice(last.spans, end.offset, last.text.size());
      if (first.kind == BlockKind::Rule) {
        // The rest of the last block takes the rule's place.
        tail.chunk = first.chunk;
        first = std::move(tail);
      } else {
        first.text.erase(begin.offset);
        first.spans = slice(first.spans, 0, begin.offset);
        append(first, tail);
      }
      blocks.erase(
          blocks.begin() + static_cast<long>(begin.block) + 1, blocks.begin() + static_cast<long>(end.block) + 1
      );
    }
    m_selection = {begin, begin};
  }

  void Editor::eraseAcrossTables(Position begin, Position end) {
    auto& blocks = m_document.blocks;
    const auto first = begin.block;
    const auto last = end.block;
    const auto shape = blocks[first];
    std::vector<bool> drop(last - first + 1, false);
    for (auto i = first; i <= last; ++i) {
      auto& block = blocks[i];
      const auto k = i - first;
      if (block.kind == BlockKind::Cell) {
        const auto table = tableAt(blocks, i);
        const bool whole =
            begin <= Position{table.begin, 0} && end >= Position{table.end - 1, blocks[table.end - 1].text.size()};
        if (whole) {
          drop[k] = true;
        } else {
          eraseText(block.text, block.spans, i == first ? begin.offset : 0, i == last ? end.offset : block.text.size());
        }
      } else if (i != first && i != last) {
        drop[k] = true;
      } else if (block.kind == BlockKind::Rule) {
        // A rule the range starts on goes; one it ends on, at its start, stays.
        drop[k] = i == first;
      } else if (i == first) {
        eraseText(block.text, block.spans, begin.offset, block.text.size());
      } else {
        eraseText(block.text, block.spans, 0, end.offset);
      }
    }
    if (!drop.front()
        && !drop.back()
        && blocks[first].kind != BlockKind::Cell
        && blocks[last].kind != BlockKind::Cell) {
      append(blocks[first], blocks[last]);
      drop.back() = true;
    }
    for (auto k = drop.size(); k-- > 0;) {
      if (drop[k]) {
        blocks.erase(blocks.begin() + static_cast<long>(first + k));
      }
    }
    if (!drop.front()) {
      m_selection = {begin, begin};
      return;
    }
    // What the range started on went: the caret goes to what now stands there, or to a new line at the end.
    if (first >= blocks.size()) {
      Block paragraph{.path = shape.path, .continues = shape.continues};
      paragraph.chunk = shape.chunk;
      m_document.chunks[shape.chunk].dirty = true;
      blocks.push_back(std::move(paragraph));
    }
    m_selection = {{first, 0}, {first, 0}};
  }

  void Editor::insertStyled(std::string_view text) {
    const auto at = m_selection.caret;
    auto& block = m_document.blocks[at.block];
    std::vector<Style> grow{Style::Bold, Style::Italic, Style::Strike};
    std::erase_if(grow, [&](Style style) { return std::ranges::contains(m_typingOff, style); });
    insertText(block.text, block.spans, at.offset, text, grow);
    const auto end = at.offset + text.size();
    for (const auto style : m_typingOn) {
      addStyle(block.spans, at.offset, end, style);
    }
    for (const auto style : m_typingOff) {
      removeStyle(block.spans, at.offset, end, style);
    }
    touch(at.block);
    m_selection = {{at.block, end}, {at.block, end}};
  }

  void Editor::insertPlain(std::string_view text) {
    auto& blocks = m_document.blocks;
    if (blocks[m_selection.caret.block].kind == BlockKind::Rule) {
      // Typing on a rule writes into a new paragraph after it.
      const auto at = m_selection.caret.block;
      auto paragraph = Block{.path = blocks[at].path, .continues = itemDepth(blocks[at]) >= 0};
      insertBlock(at + 1, std::move(paragraph), at);
      m_selection = {{at + 1, 0}, {at + 1, 0}};
    }
    const auto at = m_selection.caret;
    auto& block = blocks[at.block];
    if (block.kind == BlockKind::Cell) {
      // A table row is one line.
      std::string line(text);
      std::ranges::replace(line, '\n', ' ');
      insertStyled(line);
      return;
    }
    if (!styledBlock(block.kind)) {
      block.text.insert(at.offset, text);
      touch(at.block);
      m_selection = {{at.block, at.offset + text.size()}, {at.block, at.offset + text.size()}};
      return;
    }
    std::size_t begin = 0;
    while (true) {
      const auto end = text.find('\n', begin);
      insertStyled(text.substr(begin, end == std::string_view::npos ? std::string_view::npos : end - begin));
      if (end == std::string_view::npos) {
        break;
      }
      split();
      begin = end + 1;
    }
  }

  void Editor::split() {
    auto& blocks = m_document.blocks;
    const auto at = m_selection.caret;
    auto& block = blocks[at.block];
    Block tail = block;
    tail.text = block.text.substr(at.offset);
    tail.spans = slice(block.spans, at.offset, block.text.size());
    block.text.erase(at.offset);
    block.spans = slice(block.spans, 0, at.offset);
    if (tail.kind == BlockKind::Heading && tail.text.empty()) {
      tail.kind = BlockKind::Paragraph;
      tail.level = 0;
    }
    if (itemDepth(block) >= 0) {
      // The new block is the next item.
      tail.continues = false;
      tail.task = block.task;
      tail.checked = false;
    }
    touch(at.block);
    insertBlock(at.block + 1, std::move(tail), at.block);
    m_selection = {{at.block + 1, 0}, {at.block + 1, 0}};
  }

  void Editor::type(std::string_view text) {
    const auto clean = cleanText(text);
    if (clean.empty() && m_selection.empty()) {
      return;
    }
    record(m_selection.empty() && !clean.contains('\n') ? EditKind::Typing : EditKind::Other);
    eraseRange(m_selection.begin(), m_selection.end());
    insertPlain(clean);
    settle();
  }

  void Editor::enter() {
    auto& blocks = m_document.blocks;
    if (m_selection.empty() && inTable()) {
      // Enter moves down the table; in its last row it leaves the table for a line after it.
      const auto at = m_selection.caret;
      const auto table = tableAt(blocks, at.block);
      const auto cell = caretBlock();
      if (cell.row + 1 < table.rows) {
        const auto below = at.block + static_cast<std::size_t>(table.columns);
        select(Position{below, blocks[below].text.size()});
        return;
      }
      if (table.end < blocks.size()
          && blankParagraph(blocks[table.end])
          && blocks[table.end].path == cell.path
          && !itemStart(blocks[table.end])) {
        select(Position{table.end, 0});
        return;
      }
      record(EditKind::Other);
      insertBlock(table.end, Block{.path = cell.path, .continues = itemDepth(cell) >= 0}, at.block);
      m_selection = {{table.end, 0}, {table.end, 0}};
      settle();
      return;
    }
    record(EditKind::Other);
    eraseRange(m_selection.begin(), m_selection.end());
    const auto at = m_selection.caret;
    auto& block = blocks[at.block];
    const bool inList = itemDepth(block) >= 0;
    switch (block.kind) {
    case BlockKind::CodeBlock:
      if (at.offset == block.text.size() && (block.text.empty() || block.text.ends_with('\n'))) {
        // Enter on an empty last line leaves the code block.
        if (!block.text.empty()) {
          block.text.pop_back();
        }
        touch(at.block);
        insertBlock(at.block + 1, Block{.path = block.path, .continues = inList}, at.block);
        m_selection = {{at.block + 1, 0}, {at.block + 1, 0}};
      } else {
        insertPlain("\n");
      }
      break;
    case BlockKind::Raw:
      insertPlain("\n");
      break;
    case BlockKind::Rule:
      insertBlock(at.block + 1, Block{.path = block.path, .continues = inList}, at.block);
      m_selection = {{at.block + 1, 0}, {at.block + 1, 0}};
      break;
    case BlockKind::Cell:
      // Enter over a selection in a table only removes it.
      break;
    default:
      if (block.text.empty() && itemStart(block)) {
        liftItem(at.block, static_cast<std::size_t>(itemDepth(block)), false);
      } else if (block.text.empty() && !block.path.empty() && block.path.back().kind == Container::Kind::Quote) {
        block.path.pop_back();
        touch(at.block);
      } else {
        split();
      }
      break;
    }
    settle();
  }

  void Editor::lineBreak() {
    const auto kind = caretBlock().kind;
    if (kind == BlockKind::Paragraph || kind == BlockKind::Cell) {
      record(EditKind::Other);
      eraseRange(m_selection.begin(), m_selection.end());
      // Erasing a whole table can leave the caret on a rule, which holds no text.
      if (caretBlock().kind == BlockKind::Paragraph || caretBlock().kind == BlockKind::Cell) {
        insertStyled(kLineBreak);
      }
      settle();
    } else if (kind == BlockKind::CodeBlock || kind == BlockKind::Raw) {
      type("\n");
    } else {
      enter();
    }
  }

  void Editor::eraseSelection() {
    if (m_selection.empty()) {
      return;
    }
    record(EditKind::Other);
    eraseRange(m_selection.begin(), m_selection.end());
    settle();
  }

  void Editor::backspace(std::size_t from) {
    if (!m_selection.empty()) {
      eraseSelection();
      return;
    }
    auto& blocks = m_document.blocks;
    const auto at = m_selection.caret;
    if (at.offset > 0) {
      record(EditKind::Deleting);
      eraseRange({at.block, std::min(from, at.offset)}, at);
      settle();
      return;
    }
    auto& block = blocks[at.block];
    if (block.kind == BlockKind::Cell) {
      // Nothing joins at a cell's start.
      return;
    }
    const bool firstInContainer =
        !block.path.empty() && (at.block == 0 || !shares(blocks[at.block - 1], block, block.path.size() - 1));
    if (block.kind == BlockKind::Heading || block.kind == BlockKind::CodeBlock) {
      record(EditKind::Other);
      toParagraph(block);
      touch(at.block);
    } else if (block.task) {
      record(EditKind::Other);
      block.task = block.checked = false;
      touch(at.block);
    } else if (itemStart(block)) {
      record(EditKind::Other);
      liftItem(at.block, static_cast<std::size_t>(itemDepth(block)), false);
    } else if (firstInContainer && block.path.back().kind == Container::Kind::Quote) {
      record(EditKind::Other);
      block.path.pop_back();
      touch(at.block);
    } else if (at.block > 0 && blocks[at.block - 1].kind == BlockKind::Cell) {
      // Text after a table stays out of it; an empty line there goes, the caret into the last cell.
      if (!blankParagraph(block)) {
        return;
      }
      record(EditKind::Other);
      touch(at.block);
      blocks.erase(blocks.begin() + static_cast<long>(at.block));
      const auto end = blocks[at.block - 1].text.size();
      m_selection = {{at.block - 1, end}, {at.block - 1, end}};
    } else if (at.block > 0) {
      record(EditKind::Other);
      auto& previous = blocks[at.block - 1];
      if (previous.kind == BlockKind::Rule) {
        touch(at.block - 1);
        blocks.erase(blocks.begin() + static_cast<long>(at.block) - 1);
        m_selection = {{at.block - 1, 0}, {at.block - 1, 0}};
      } else {
        eraseRange({at.block - 1, previous.text.size()}, at);
      }
    } else {
      return;
    }
    settle();
  }

  void Editor::deleteForward(std::size_t to) {
    if (!m_selection.empty()) {
      eraseSelection();
      return;
    }
    auto& blocks = m_document.blocks;
    const auto at = m_selection.caret;
    const auto& block = blocks[at.block];
    if (at.offset < block.text.size()) {
      record(EditKind::Deleting);
      eraseRange(at, {at.block, std::clamp(to, at.offset, block.text.size())});
    } else if (block.kind == BlockKind::Cell) {
      return;
    } else if (at.block + 1 < blocks.size() && blocks[at.block + 1].kind == BlockKind::Cell) {
      // Nothing joins onto a table; an empty line before one goes.
      if (!blankParagraph(block)) {
        return;
      }
      record(EditKind::Other);
      touch(at.block);
      blocks.erase(blocks.begin() + static_cast<long>(at.block));
      m_selection = {{at.block, 0}, {at.block, 0}};
    } else if (block.kind == BlockKind::Rule && blocks.size() > 1) {
      record(EditKind::Other);
      touch(at.block);
      blocks.erase(blocks.begin() + static_cast<long>(at.block));
      m_selection = {clamp({at.block, 0}), clamp({at.block, 0})};
    } else if (at.block + 1 < blocks.size()) {
      record(EditKind::Other);
      if (blocks[at.block + 1].kind == BlockKind::Rule) {
        touch(at.block + 1);
        blocks.erase(blocks.begin() + static_cast<long>(at.block) + 1);
      } else {
        eraseRange(at, {at.block + 1, 0});
      }
    } else {
      return;
    }
    settle();
  }

  // ── Styles ────────────────────────────────────────────────────────────────────────────────────────────────────

  bool Editor::active(Style style) const {
    const auto& blocks = m_document.blocks;
    if (m_selection.empty()) {
      if (std::ranges::contains(m_typingOn, style)) {
        return true;
      }
      if (std::ranges::contains(m_typingOff, style)) {
        return false;
      }
      const auto at = m_selection.caret;
      const bool grows = style == Style::Bold || style == Style::Italic || style == Style::Strike;
      return std::ranges::any_of(blocks[at.block].spans, [&](const Span& span) {
        return span.style == style
            && span.begin < at.offset
            && (at.offset < span.end || (grows && at.offset == span.end));
      });
    }
    bool any = false;
    const auto [first, last] = selectedBlocks();
    for (auto i = first; i <= last; ++i) {
      const auto& block = blocks[i];
      if (!styledBlock(block.kind)) {
        continue;
      }
      const auto [begin, end] = rangeIn(i);
      for (auto at = begin; at < end; ++at) {
        if (blankByte(block.text[at]) || (block.text[at] & 0xC0) == 0x80) {
          continue;
        }
        any = true;
        const bool covered = std::ranges::any_of(block.spans, [&](const Span& span) {
          return span.style == style && span.begin <= at && at < span.end;
        });
        if (!covered) {
          return false;
        }
      }
    }
    return any;
  }

  void Editor::toggle(Style style) {
    auto& blocks = m_document.blocks;
    if (m_selection.empty()) {
      if (!styledBlock(caretBlock().kind)) {
        return;
      }
      const bool on = !active(style);
      std::erase(m_typingOn, style);
      std::erase(m_typingOff, style);
      (on ? m_typingOn : m_typingOff).push_back(style);
      return;
    }
    const bool on = !active(style);
    record(EditKind::Other);
    const auto [first, last] = selectedBlocks();
    for (auto i = first; i <= last; ++i) {
      auto& block = blocks[i];
      if (!styledBlock(block.kind)) {
        continue;
      }
      const auto [begin, end] = rangeIn(i);
      if (on) {
        // Code over an image would show the image's stand-in character.
        const bool image = std::ranges::any_of(block.spans, [&](const Span& span) {
          return span.style == Style::Image && span.begin < end && span.end > begin;
        });
        if (atomic(style) && image) {
          continue;
        }
        addStyle(block.spans, begin, end, style);
      } else {
        removeStyle(block.spans, begin, end, style);
      }
      touch(i);
    }
    settle();
  }

  std::optional<std::string> Editor::link() const {
    const auto at = m_selection.begin();
    const auto& block = m_document.blocks[at.block];
    for (const auto& span : block.spans) {
      if (span.style == Style::Link && span.begin <= at.offset && at.offset <= span.end) {
        return span.target;
      }
    }
    return std::nullopt;
  }

  void Editor::setLink(const std::string& target) {
    auto& blocks = m_document.blocks;
    if (!m_selection.empty()) {
      record(EditKind::Other);
      const auto [first, last] = selectedBlocks();
      for (auto i = first; i <= last; ++i) {
        if (!styledBlock(blocks[i].kind)) {
          continue;
        }
        const auto [begin, end] = rangeIn(i);
        removeStyle(blocks[i].spans, begin, end, Style::Link);
        if (!target.empty()) {
          addStyle(blocks[i].spans, begin, end, Style::Link, target);
        }
        touch(i);
      }
      settle();
      return;
    }
    const auto at = m_selection.caret;
    auto& block = blocks[at.block];
    if (!styledBlock(block.kind)) {
      return;
    }
    const auto existing = std::ranges::find_if(block.spans, [&](const Span& span) {
      return span.style == Style::Link && span.begin <= at.offset && at.offset <= span.end;
    });
    if (existing == block.spans.end() && target.empty()) {
      return;
    }
    record(EditKind::Other);
    if (existing != block.spans.end()) {
      if (target.empty()) {
        block.spans.erase(existing);
      } else {
        existing->target = target;
      }
    } else {
      insertText(block.text, block.spans, at.offset, target, {});
      addStyle(block.spans, at.offset, at.offset + target.size(), Style::Link, target);
      m_selection = {{at.block, at.offset + target.size()}, {at.block, at.offset + target.size()}};
    }
    touch(at.block);
    settle();
  }

  std::optional<std::pair<std::size_t, std::size_t>> Editor::imageAt() const {
    const auto begin = m_selection.begin();
    const auto end = m_selection.end();
    const auto& spans = m_document.blocks[begin.block].spans;
    const auto find = [&](auto test) -> std::optional<std::pair<std::size_t, std::size_t>> {
      for (std::size_t k = 0; k < spans.size(); ++k) {
        if (spans[k].style == Style::Image && test(spans[k])) {
          return std::pair{begin.block, k};
        }
      }
      return std::nullopt;
    };
    if (!m_selection.empty()) {
      if (begin.block != end.block) {
        return std::nullopt;
      }
      return find([&](const Span& span) { return span.begin == begin.offset && span.end == end.offset; });
    }
    if (const auto after = find([&](const Span& span) { return span.begin == begin.offset; })) {
      return after;
    }
    return find([&](const Span& span) { return span.end == begin.offset; });
  }

  std::optional<Editor::Picture> Editor::image() const {
    const auto at = imageAt();
    if (!at) {
      return std::nullopt;
    }
    const auto& span = m_document.blocks[at->first].spans[at->second];
    return Picture{.target = span.target, .description = span.title};
  }

  void Editor::setImage(const Picture& asked) {
    auto& blocks = m_document.blocks;
    // An address and a description are one line each.
    auto picture = asked;
    for (auto* text : {&picture.target, &picture.description}) {
      std::ranges::replace_if(*text, [](char c) { return static_cast<unsigned char>(c) < 0x20U; }, ' ');
    }
    if (const auto at = imageAt()) {
      auto& block = blocks[at->first];
      auto& span = block.spans[at->second];
      if (!picture.target.empty() && span.target == picture.target && span.title == picture.description) {
        return;
      }
      record(EditKind::Other);
      if (picture.target.empty()) {
        const auto begin = span.begin;
        eraseText(block.text, block.spans, begin, span.end);
        m_selection = {{at->first, begin}, {at->first, begin}};
      } else {
        span.target = picture.target;
        span.title = picture.description;
      }
      touch(at->first);
      settle();
      return;
    }
    insertImages(std::span(&picture, 1));
  }

  void Editor::insertImages(std::span<const Picture> asked) {
    auto& blocks = m_document.blocks;
    std::vector<Picture> pictures;
    for (auto picture : asked) {
      for (auto* text : {&picture.target, &picture.description}) {
        std::ranges::replace_if(*text, [](char c) { return static_cast<unsigned char>(c) < 0x20U; }, ' ');
      }
      if (!picture.target.empty()) {
        pictures.push_back(std::move(picture));
      }
    }
    if (pictures.empty() || !styledBlock(blocks[m_selection.begin().block].kind)) {
      return;
    }
    record(EditKind::Other);
    eraseRange(m_selection.begin(), m_selection.end());
    const auto at = m_selection.caret;
    auto& block = blocks[at.block];
    if (!styledBlock(block.kind)) {
      settle();
      return;
    }
    auto offset = at.offset;
    for (const auto& picture : pictures) {
      const auto end = offset + kObject.size();
      insertText(block.text, block.spans, offset, kObject, {});
      // Code and math hold no images: one around the caret stops on either side of it.
      for (const auto style : {Style::Code, Style::Math, Style::DisplayMath}) {
        removeStyle(block.spans, offset, end, style);
      }
      block.spans.push_back({offset, end, Style::Image, picture.target, picture.description});
      normalizeSpans(block.spans);
      offset = end;
    }
    touch(at.block);
    m_selection = {{at.block, offset}, {at.block, offset}};
    settle();
  }

  // ── Blocks ────────────────────────────────────────────────────────────────────────────────────────────────────

  void Editor::setHeading(int level) {
    auto& blocks = m_document.blocks;
    const auto [first, last] = selectedBlocks();
    bool all = true;
    bool any = false;
    for (auto i = first; i <= last; ++i) {
      const auto kind = blocks[i].kind;
      if (kind == BlockKind::Rule || kind == BlockKind::Raw || kind == BlockKind::Cell) {
        continue;
      }
      any = true;
      all = all && kind == BlockKind::Heading && blocks[i].level == level;
    }
    if (!any) {
      return;
    }
    record(EditKind::Other);
    for (auto i = first; i <= last; ++i) {
      auto& block = blocks[i];
      if (block.kind == BlockKind::Rule || block.kind == BlockKind::Raw || block.kind == BlockKind::Cell) {
        continue;
      }
      if (level <= 0 || all) {
        toParagraph(block);
      } else {
        toHeading(block, std::min(level, 6));
      }
      touch(i);
    }
    settle();
  }

  void Editor::toggleCodeBlock() {
    auto& blocks = m_document.blocks;
    const auto [first, last] = selectedBlocks();
    if (std::any_of(
            blocks.begin() + static_cast<long>(first), blocks.begin() + static_cast<long>(last) + 1,
            [](const Block& block) { return block.kind == BlockKind::Cell; }
        )) {
      return;
    }
    const bool all = std::all_of(
        blocks.begin() + static_cast<long>(first), blocks.begin() + static_cast<long>(last) + 1,
        [](const Block& block) { return block.kind == BlockKind::CodeBlock || block.kind == BlockKind::Rule; }
    );
    record(EditKind::Other);
    if (all) {
      for (auto i = first; i <= last; ++i) {
        toParagraph(blocks[i]);
        touch(i);
      }
      settle();
      return;
    }
    // The selected blocks become one code block of their text.
    const auto caret = m_selection.caret;
    std::string text;
    std::size_t caretOffset = 0;
    for (auto i = first; i <= last; ++i) {
      touch(i);
      if (blocks[i].kind == BlockKind::Rule) {
        continue;
      }
      if (i == caret.block) {
        caretOffset = text.size()
            + plainText({.text = blocks[i].text.substr(0, caret.offset),
                         .spans = slice(blocks[i].spans, 0, caret.offset)})
                  .size();
      }
      if (!text.empty() || i > first) {
        text += '\n';
      }
      text += plainText(blocks[i]);
    }
    auto& block = blocks[first];
    block.kind = BlockKind::CodeBlock;
    block.level = 0;
    block.text = std::move(text);
    block.spans.clear();
    blocks.erase(blocks.begin() + static_cast<long>(first) + 1, blocks.begin() + static_cast<long>(last) + 1);
    m_selection = {{first, caretOffset}, {first, caretOffset}};
    settle();
  }

  void Editor::liftItem(std::size_t first, std::size_t depth, bool asItem) {
    auto& blocks = m_document.blocks;
    const auto end = itemEnd(blocks, first, depth);
    for (auto i = first; i < end; ++i) {
      auto& block = blocks[i];
      const bool continuation = itemDepth(block) == static_cast<int>(depth);
      block.path.erase(block.path.begin() + static_cast<long>(depth));
      if (i == first) {
        block.continues = !asItem && itemDepth(block) >= 0;
        if (!asItem) {
          block.task = block.checked = false;
        }
      } else if (continuation) {
        block.continues = itemDepth(block) >= 0;
      }
      touch(i);
    }
  }

  void Editor::toggleList(Container::Kind kind) {
    auto& blocks = m_document.blocks;
    const auto [first, last] = selectedBlocks();
    const auto editable = [&](const Block& block) {
      return block.kind != BlockKind::Raw && block.kind != BlockKind::Rule && block.kind != BlockKind::Cell;
    };
    const auto inKind = [&](const Block& block) {
      const auto depth = itemDepth(block);
      return depth >= 0 && block.path[static_cast<std::size_t>(depth)].kind == kind;
    };
    bool all = true;
    bool any = false;
    for (auto i = first; i <= last; ++i) {
      if (editable(blocks[i])) {
        any = true;
        all = all && inKind(blocks[i]);
      }
    }
    if (!any) {
      return;
    }
    record(EditKind::Other);
    if (all) {
      // Leave the list: each selected item, with what is nested in it, from the last one up.
      std::vector<std::pair<std::size_t, std::size_t>> starts;
      for (auto i = first; i <= last; ++i) {
        if (!editable(blocks[i])) {
          continue;
        }
        const auto depth = static_cast<std::size_t>(itemDepth(blocks[i]));
        auto start = i;
        while (start > 0
               && (itemDepth(blocks[start]) != static_cast<int>(depth) || blocks[start].continues)
               && shares(blocks[start - 1], blocks[start], depth)) {
          --start;
        }
        if (!std::ranges::contains(starts, std::pair{start, depth})) {
          starts.emplace_back(start, depth);
        }
      }
      // Deeper items first, so lifting one leaves the indices of the others alone.
      std::ranges::sort(starts, [](const auto& left, const auto& right) {
        return std::pair(left.second, left.first) > std::pair(right.second, right.first);
      });
      for (const auto& [start, depth] : starts) {
        liftItem(start, depth, false);
      }
      settle();
      return;
    }
    for (auto i = first; i <= last; ++i) {
      auto& block = blocks[i];
      if (!editable(block) || inKind(block)) {
        continue;
      }
      if (const auto depth = itemDepth(block); depth >= 0) {
        // Another kind of list: the whole list changes.
        const auto at = static_cast<std::size_t>(depth);
        const auto begin = runBegin(blocks, i, at);
        const auto end = runEnd(blocks, i, at);
        auto changed = newList(kind);
        changed.tight = block.path[at].tight;
        for (auto j = begin; j < end; ++j) {
          blocks[j].path[at] = changed;
          touch(j);
        }
        continue;
      }
      // Not in a list: a new item, joining a list of this kind just before it.
      auto container = newList(kind);
      const auto depth = block.path.size();
      if (i > 0) {
        const auto& previous = blocks[i - 1];
        if (previous.path.size() > depth
            && std::equal(block.path.begin(), block.path.end(), previous.path.begin())
            && previous.path[depth].kind == kind) {
          container = previous.path[depth];
        }
      }
      block.path.push_back(container);
      block.continues = false;
      touch(i);
      // A list of this kind right after joins it too.
      const auto next = i + 1;
      if (i == last && next < blocks.size()) {
        const auto reference = blocks[next];
        if (reference.path.size() > depth
            && std::equal(block.path.begin(), block.path.begin() + static_cast<long>(depth), reference.path.begin())
            && reference.path[depth].kind == kind
            && reference.path[depth].marker == container.marker
            && reference.path[depth] != container) {
          const auto end = runEnd(blocks, next, depth);
          for (auto j = next; j < end; ++j) {
            blocks[j].path[depth] = container;
            touch(j);
          }
        }
      }
    }
    settle();
  }

  void Editor::toggleTask() {
    auto& blocks = m_document.blocks;
    const auto [first, last] = selectedBlocks();
    bool all = true;
    bool any = false;
    for (auto i = first; i <= last; ++i) {
      if (blocks[i].kind != BlockKind::Paragraph || blocks[i].continues) {
        continue;
      }
      any = true;
      all = all && blocks[i].task;
    }
    if (!any) {
      return;
    }
    if (!all) {
      bool outside = false;
      for (auto i = first; i <= last; ++i) {
        outside = outside
            || (itemDepth(blocks[i]) < 0
                && blocks[i].kind != BlockKind::Raw
                && blocks[i].kind != BlockKind::Rule
                && blocks[i].kind != BlockKind::Cell);
      }
      if (outside) {
        // Making the list records the undo step for both.
        toggleList(Container::Kind::Bullet);
      } else {
        record(EditKind::Other);
      }
    } else {
      record(EditKind::Other);
    }
    for (auto i = first; i <= last; ++i) {
      if (itemStart(blocks[i]) && blocks[i].kind == BlockKind::Paragraph) {
        blocks[i].task = !all;
        blocks[i].checked = false;
        touch(i);
      }
    }
    settle();
  }

  void Editor::setChecked(std::size_t block, bool checked) {
    if (block >= m_document.blocks.size()
        || !m_document.blocks[block].task
        || m_document.blocks[block].checked == checked) {
      return;
    }
    record(EditKind::Other);
    m_document.blocks[block].checked = checked;
    touch(block);
    settle();
  }

  void Editor::toggleQuote() {
    auto& blocks = m_document.blocks;
    auto [first, last] = selectedBlocks();
    // A table goes into a quote or out of it whole.
    if (blocks[first].kind == BlockKind::Cell) {
      first = tableAt(blocks, first).begin;
    }
    if (blocks[last].kind == BlockKind::Cell) {
      last = tableAt(blocks, last).end - 1;
    }
    const auto quoted = [](const Block& block) {
      return !block.path.empty() && block.path.front().kind == Container::Kind::Quote;
    };
    bool all = true;
    bool any = false;
    for (auto i = first; i <= last; ++i) {
      if (blocks[i].kind != BlockKind::Raw) {
        any = true;
        all = all && quoted(blocks[i]);
      }
    }
    if (!any) {
      return;
    }
    record(EditKind::Other);
    for (auto i = first; i <= last; ++i) {
      auto& block = blocks[i];
      if (block.kind == BlockKind::Raw) {
        continue;
      }
      if (all) {
        block.path.erase(block.path.begin());
      } else if (!quoted(block)) {
        block.path.insert(block.path.begin(), Container{.kind = Container::Kind::Quote});
      }
      touch(i);
    }
    settle();
  }

  bool Editor::indent() {
    auto& blocks = m_document.blocks;
    const auto [first, last] = selectedBlocks();
    std::vector<std::size_t> items;
    std::size_t covered = 0;
    for (auto i = first; i <= last; ++i) {
      if (i < covered || !itemStart(blocks[i])) {
        continue;
      }
      const auto depth = static_cast<std::size_t>(itemDepth(blocks[i]));
      // Only an item with one before it in its list can go under that one.
      if (i == 0 || !shares(blocks[i - 1], blocks[i], depth)) {
        continue;
      }
      items.push_back(i);
      covered = itemEnd(blocks, i, depth);
    }
    if (items.empty()) {
      return false;
    }
    record(EditKind::Other);
    for (const auto i : items) {
      const auto depth = static_cast<std::size_t>(itemDepth(blocks[i]));
      const auto end = itemEnd(blocks, i, depth);
      auto nested = blocks[i].path[depth];
      nested.start = 1;
      // Join the list already nested in the item before.
      const auto& before = blocks[i - 1];
      if (before.path.size() > depth + 1 && list(before.path[depth + 1])) {
        nested = before.path[depth + 1];
      }
      for (auto j = i; j < end; ++j) {
        blocks[j].path.insert(blocks[j].path.begin() + static_cast<long>(depth) + 1, nested);
        touch(j);
      }
    }
    settle();
    return true;
  }

  bool Editor::outdent() {
    auto& blocks = m_document.blocks;
    const auto [first, last] = selectedBlocks();
    std::vector<std::size_t> items;
    std::size_t covered = 0;
    for (auto i = first; i <= last; ++i) {
      if (i >= covered && itemStart(blocks[i])) {
        items.push_back(i);
        covered = itemEnd(blocks, i, static_cast<std::size_t>(itemDepth(blocks[i])));
      }
    }
    if (items.empty()) {
      return false;
    }
    record(EditKind::Other);
    for (const auto i : items) {
      const auto depth = static_cast<std::size_t>(itemDepth(blocks[i]));
      const bool outer = std::any_of(blocks[i].path.begin(), blocks[i].path.begin() + static_cast<long>(depth), list);
      liftItem(i, depth, outer);
    }
    settle();
    return true;
  }

  void Editor::insertRule() {
    if (m_document.blocks[m_selection.begin().block].kind == BlockKind::Cell
        || m_document.blocks[m_selection.end().block].kind == BlockKind::Cell) {
      return;
    }
    record(EditKind::Other);
    eraseRange(m_selection.begin(), m_selection.end());
    auto& blocks = m_document.blocks;
    auto at = m_selection.caret;
    // A rule stays in the quotes around the caret but leaves its lists.
    auto path = blocks[at.block].path;
    const auto firstList = std::ranges::find_if(path, list);
    path.erase(firstList, path.end());
    const auto& block = blocks[at.block];
    if (block.kind == BlockKind::Paragraph && block.text.empty() && block.path == path) {
      blocks[at.block].kind = BlockKind::Rule;
      touch(at.block);
    } else if (at.offset == 0 && !block.text.empty()) {
      insertBlock(at.block, Block{.kind = BlockKind::Rule, .path = path}, at.block);
      m_selection = {{at.block + 1, 0}, {at.block + 1, 0}};
      settle();
      return;
    } else {
      if (at.offset < block.text.size() && block.kind != BlockKind::Rule) {
        split();
        insertBlock(at.block + 1, Block{.kind = BlockKind::Rule, .path = path}, at.block);
        m_selection = {{at.block + 2, 0}, {at.block + 2, 0}};
        settle();
        return;
      }
      insertBlock(at.block + 1, Block{.kind = BlockKind::Rule, .path = path}, at.block);
      ++at.block;
    }
    // Something to type into after the rule.
    if (at.block + 1 >= blocks.size() || !styledBlock(blocks[at.block + 1].kind)) {
      insertBlock(at.block + 1, Block{.path = path}, at.block);
    }
    m_selection = {{at.block + 1, 0}, {at.block + 1, 0}};
    settle();
  }

  // ── Tables ────────────────────────────────────────────────────────────────────────────────────────────────────

  std::vector<std::vector<Block>> Editor::grid(const TableSpan& table) const {
    std::vector<std::vector<Block>> rows(static_cast<std::size_t>(table.rows));
    for (auto i = table.begin; i < table.end; ++i) {
      rows[static_cast<std::size_t>(m_document.blocks[i].row)].push_back(m_document.blocks[i]);
    }
    return rows;
  }

  void Editor::replaceTable(const TableSpan& table, std::vector<std::vector<Block>> rows, int row, int column) {
    auto& blocks = m_document.blocks;
    const auto first = blocks[table.begin];
    touch(table.begin);
    std::vector<Block> cells;
    for (std::size_t r = 0; r < rows.size(); ++r) {
      for (std::size_t c = 0; c < rows[r].size(); ++c) {
        auto cell = std::move(rows[r][c]);
        cell.kind = BlockKind::Cell;
        cell.row = static_cast<int>(r);
        cell.column = static_cast<int>(c);
        cell.path = first.path;
        cell.continues = r == 0 && c == 0 ? first.continues : itemDepth(first) >= 0;
        cell.align = r == 0 ? cell.align : cells[c].align;
        cell.task = cell.checked = false;
        cell.chunk = first.chunk;
        cells.push_back(std::move(cell));
      }
    }
    const auto columns = rows.front().size();
    blocks.erase(blocks.begin() + static_cast<long>(table.begin), blocks.begin() + static_cast<long>(table.end));
    blocks.insert(blocks.begin() + static_cast<long>(table.begin), cells.begin(), cells.end());
    const auto index = table.begin + static_cast<std::size_t>(row) * columns + static_cast<std::size_t>(column);
    m_selection = {{index, 0}, {index, 0}};
  }

  void Editor::insertTable(int rows, int columns) {
    rows = std::clamp(rows, 1, 100);
    columns = std::clamp(columns, 1, 30);
    const auto first =
        placeTable(std::vector(static_cast<std::size_t>(rows), std::vector<Block>(static_cast<std::size_t>(columns))));
    if (first) {
      m_selection = {{*first, 0}, {*first, 0}};
      settle();
    }
  }

  std::optional<std::size_t> Editor::placeTable(std::vector<std::vector<Block>> rows) {
    auto& blocks = m_document.blocks;
    if (blocks[m_selection.begin().block].kind == BlockKind::Cell
        || blocks[m_selection.end().block].kind == BlockKind::Cell
        || rows.empty()
        || rows.front().empty()) {
      return std::nullopt;
    }
    record(EditKind::Other);
    eraseRange(m_selection.begin(), m_selection.end());
    auto at = m_selection.caret;
    // Mid-line, the table goes between the two halves.
    if (styledBlock(blocks[at.block].kind) && at.offset > 0 && at.offset < blocks[at.block].text.size()) {
      split();
    }
    at = m_selection.caret;
    const auto block = blocks[at.block];
    const bool replace = block.kind == BlockKind::Paragraph && blankParagraph(block) && !block.task;
    const auto index = replace ? at.block : at.block + 1;
    const bool inItem = itemDepth(block) >= 0;
    std::vector<Block> cells;
    for (std::size_t r = 0; r < rows.size(); ++r) {
      for (std::size_t c = 0; c < rows[r].size(); ++c) {
        auto cell = std::move(rows[r][c]);
        cell.kind = BlockKind::Cell;
        cell.path = block.path;
        cell.continues = r == 0 && c == 0 && replace ? block.continues : inItem;
        cell.row = static_cast<int>(r);
        cell.column = static_cast<int>(c);
        cell.chunk = block.chunk;
        cells.push_back(std::move(cell));
      }
    }
    touch(at.block);
    if (replace) {
      blocks.erase(blocks.begin() + static_cast<long>(at.block));
    }
    blocks.insert(blocks.begin() + static_cast<long>(index), cells.begin(), cells.end());
    // A line to go on writing on after the table.
    const auto after = index + cells.size();
    if (after == blocks.size() || blocks[after].kind == BlockKind::Cell) {
      insertBlock(after, Block{.path = block.path, .continues = inItem}, index);
    }
    return index;
  }

  void Editor::insertRow(bool below) {
    if (!inTable()) {
      return;
    }
    const auto table = tableAt(m_document.blocks, m_selection.caret.block);
    const auto cell = caretBlock();
    record(EditKind::Other);
    auto rows = grid(table);
    std::vector<Block> fresh;
    for (const auto& above : rows.front()) {
      fresh.push_back({.kind = BlockKind::Cell, .align = above.align});
    }
    const auto at = cell.row + (below ? 1 : 0);
    rows.insert(rows.begin() + at, std::move(fresh));
    replaceTable(table, std::move(rows), at, cell.column);
    settle();
  }

  void Editor::insertColumn(bool after) {
    if (!inTable()) {
      return;
    }
    const auto table = tableAt(m_document.blocks, m_selection.caret.block);
    const auto cell = caretBlock();
    record(EditKind::Other);
    auto rows = grid(table);
    const auto at = cell.column + (after ? 1 : 0);
    for (auto& row : rows) {
      row.insert(row.begin() + at, Block{.kind = BlockKind::Cell});
    }
    replaceTable(table, std::move(rows), cell.row, at);
    settle();
  }

  void Editor::removeRow() {
    if (!inTable()) {
      return;
    }
    const auto table = tableAt(m_document.blocks, m_selection.caret.block);
    if (table.rows == 1) {
      removeTable();
      return;
    }
    const auto cell = caretBlock();
    record(EditKind::Other);
    auto rows = grid(table);
    rows.erase(rows.begin() + cell.row);
    const auto row = std::min(cell.row, static_cast<int>(rows.size()) - 1);
    replaceTable(table, std::move(rows), row, cell.column);
    settle();
  }

  void Editor::removeColumn() {
    if (!inTable()) {
      return;
    }
    const auto table = tableAt(m_document.blocks, m_selection.caret.block);
    if (table.columns == 1) {
      removeTable();
      return;
    }
    const auto cell = caretBlock();
    record(EditKind::Other);
    auto rows = grid(table);
    for (auto& row : rows) {
      row.erase(row.begin() + cell.column);
    }
    const auto column = std::min(cell.column, static_cast<int>(rows.front().size()) - 1);
    replaceTable(table, std::move(rows), cell.row, column);
    settle();
  }

  void Editor::removeTable() {
    if (!inTable()) {
      return;
    }
    auto& blocks = m_document.blocks;
    const auto table = tableAt(blocks, m_selection.caret.block);
    record(EditKind::Other);
    const auto first = blocks[table.begin];
    touch(table.begin);
    blocks.erase(blocks.begin() + static_cast<long>(table.begin), blocks.begin() + static_cast<long>(table.end));
    // An empty line where the table was, in the list item or quote it was in.
    Block paragraph{.path = first.path, .continues = first.continues};
    paragraph.chunk = first.chunk;
    blocks.insert(blocks.begin() + static_cast<long>(table.begin), std::move(paragraph));
    m_selection = {{table.begin, 0}, {table.begin, 0}};
    settle();
  }

  void Editor::setAlignment(char align) {
    if (!inTable()) {
      return;
    }
    auto& blocks = m_document.blocks;
    const auto table = tableAt(blocks, m_selection.caret.block);
    const auto begin = m_selection.begin().block;
    const auto end = m_selection.end().block;
    auto from = caretBlock().column;
    auto to = from;
    if (begin >= table.begin && end < table.end) {
      // A selection in one row covers its columns; one over rows covers them all.
      from = blocks[begin].row == blocks[end].row ? std::min(blocks[begin].column, blocks[end].column) : 0;
      to =
          blocks[begin].row == blocks[end].row ? std::max(blocks[begin].column, blocks[end].column) : table.columns - 1;
    }
    const auto covered = [&](const Block& cell) { return cell.column >= from && cell.column <= to; };
    if (std::all_of(
            blocks.begin() + static_cast<long>(table.begin), blocks.begin() + static_cast<long>(table.end),
            [&](const Block& cell) { return !covered(cell) || cell.align == align; }
        )) {
      return;
    }
    record(EditKind::Other);
    for (auto i = table.begin; i < table.end; ++i) {
      if (covered(blocks[i])) {
        blocks[i].align = align;
        touch(i);
      }
    }
    settle();
  }

  bool Editor::nextCell(bool backward) {
    if (!inTable()) {
      return false;
    }
    auto& blocks = m_document.blocks;
    auto index = m_selection.caret.block;
    const auto table = tableAt(blocks, index);
    if (backward) {
      index = index > table.begin ? index - 1 : index;
    } else if (index + 1 < table.end) {
      ++index;
    } else {
      insertRow(true);
      index = table.end;
    }
    select({{index, 0}, {index, blocks[index].text.size()}});
    return true;
  }

  // ── History and clipboard ─────────────────────────────────────────────────────────────────────────────────────

  bool Editor::undo() {
    if (m_undo.empty()) {
      return false;
    }
    m_redo.push_back(snapshot());
    restore(m_undo.back());
    m_undo.pop_back();
    return true;
  }

  bool Editor::redo() {
    if (m_redo.empty()) {
      return false;
    }
    m_undo.push_back(snapshot());
    restore(m_redo.back());
    m_redo.pop_back();
    return true;
  }

  std::string Editor::copy() {
    m_clip.reset();
    if (m_selection.empty()) {
      return {};
    }
    const auto& blocks = m_document.blocks;
    const auto begin = m_selection.begin();
    const auto end = m_selection.end();
    if (begin.block == end.block) {
      const auto& block = blocks[begin.block];
      if (!styledBlock(block.kind)) {
        return block.text.substr(begin.offset, end.offset - begin.offset);
      }
      Block piece{
          .text = block.text.substr(begin.offset, end.offset - begin.offset),
          .spans = slice(block.spans, begin.offset, end.offset)
      };
      m_clip = Clip{.markdown = serializeBlocks(std::span(&piece, 1)), .blocks = {piece}};
      return m_clip->markdown;
    }
    std::vector<Block> fragment;
    for (auto i = begin.block; i <= end.block; ++i) {
      auto piece = blocks[i];
      const auto from = i == begin.block ? begin.offset : 0;
      const auto to = i == end.block ? end.offset : piece.text.size();
      piece.spans = slice(piece.spans, from, to);
      piece.text = piece.text.substr(from, to - from);
      piece.chunk = 0;
      fragment.push_back(std::move(piece));
    }
    // Cells of a table copied in part come as lines of their text; a whole table comes as a table.
    for (auto i = begin.block; i <= end.block; ++i) {
      if (blocks[i].kind != BlockKind::Cell) {
        continue;
      }
      const auto table = tableAt(blocks, i);
      const bool whole =
          begin <= Position{table.begin, 0} && end >= Position{table.end - 1, blocks[table.end - 1].text.size()};
      if (!whole) {
        auto& piece = fragment[i - begin.block];
        piece.kind = BlockKind::Paragraph;
        piece.row = piece.column = 0;
        piece.align = '\0';
      }
    }
    // The containers every piece sits in are where the copy came from, not part of it.
    auto shared = fragment.front().path.size();
    for (const auto& piece : fragment) {
      std::size_t same = 0;
      while (same < shared && same < piece.path.size() && piece.path[same] == fragment.front().path[same]) {
        ++same;
      }
      shared = same;
    }
    // A list they all sit in is what was copied: its items come along.
    for (auto depth = shared; depth > 0; --depth) {
      if (list(fragment.front().path[depth - 1])) {
        shared = depth - 1;
        break;
      }
    }
    for (auto& piece : fragment) {
      piece.path.erase(piece.path.begin(), piece.path.begin() + static_cast<long>(shared));
      if (itemDepth(piece) < 0) {
        piece.continues = piece.task = piece.checked = false;
      }
    }
    m_clip = Clip{.markdown = serializeBlocks(fragment), .blocks = std::move(fragment)};
    return m_clip->markdown;
  }

  void Editor::insertFragment(const std::vector<Block>& fragment) {
    auto& blocks = m_document.blocks;
    const auto at = m_selection.caret;
    const bool intoCell = blocks[at.block].kind == BlockKind::Cell;
    if (!styledBlock(blocks[at.block].kind)
        || (fragment.size() == 1 && !styledBlock(fragment.front().kind))
        || (intoCell && fragment.size() > 1)) {
      std::string text;
      for (const auto& piece : fragment) {
        text += (text.empty() ? "" : "\n") + plainText(piece);
      }
      insertPlain(text);
      return;
    }
    if (fragment.size() == 1) {
      auto& block = blocks[at.block];
      const Block& piece = fragment.front();
      Block tail{
          .kind = block.kind,
          .text = block.text.substr(at.offset),
          .spans = slice(block.spans, at.offset, block.text.size())
      };
      block.text.erase(at.offset);
      block.spans = slice(block.spans, 0, at.offset);
      append(block, piece);
      const auto caret = block.text.size();
      append(block, tail);
      if (intoCell) {
        std::ranges::replace(block.text, '\n', ' ');
      }
      touch(at.block);
      m_selection = {{at.block, caret}, {at.block, caret}};
      return;
    }
    split();
    const auto head = at.block;
    const auto base = blocks[head].path;
    const bool inItem = itemDepth(blocks[head]) >= 0;
    // Pieces go inside the list item or quote the caret was in.
    const auto rebase = [&](Block piece) {
      if (piece.path.empty()) {
        piece.continues = inItem;
      }
      piece.path.insert(piece.path.begin(), base.begin(), base.end());
      return piece;
    };
    // Tables come whole: every piece goes between the two halves of the line.
    if (std::ranges::any_of(fragment, [](const Block& piece) { return piece.kind == BlockKind::Cell; })) {
      for (std::size_t k = 0; k < fragment.size(); ++k) {
        insertBlock(head + 1 + k, rebase(fragment[k]), head);
      }
      const auto last = head + fragment.size();
      m_selection = {{last, blocks[last].text.size()}, {last, blocks[last].text.size()}};
      return;
    }
    // On an empty line the pieces at the ends come whole; otherwise their text joins the line's.
    const auto whole = [&](std::size_t index, const Block& piece) {
      auto& block = blocks[index];
      if (!block.text.empty() || !styledBlock(block.kind)) {
        return false;
      }
      if (piece.path.empty() && styledBlock(piece.kind)) {
        block.kind = piece.kind;
        block.level = piece.level;
        block.text = piece.text;
        block.spans = piece.spans;
      } else {
        const auto chunk = block.chunk;
        block = rebase(piece);
        block.chunk = chunk;
      }
      return true;
    };
    if (!whole(head, fragment.front())) {
      append(blocks[head], fragment.front());
    }
    touch(head);
    for (std::size_t k = 1; k + 1 < fragment.size(); ++k) {
      insertBlock(head + k, rebase(fragment[k]), head);
    }
    const auto tailIndex = head + fragment.size() - 1;
    if (whole(tailIndex, fragment.back())) {
      touch(tailIndex);
      const auto end = blocks[tailIndex].text.size();
      m_selection = {{tailIndex, end}, {tailIndex, end}};
      return;
    }
    auto& tail = blocks[tailIndex];
    Block merged = fragment.back();
    merged.kind = tail.kind;
    merged.level = tail.level;
    const auto caret = merged.text.size();
    if (!styledBlock(merged.kind)) {
      merged.text = plainText(merged);
      merged.spans.clear();
    }
    append(merged, tail);
    tail.text = std::move(merged.text);
    tail.spans = std::move(merged.spans);
    touch(tailIndex);
    m_selection = {{tailIndex, caret}, {tailIndex, caret}};
  }

  void Editor::paste(std::string_view text) {
    if (m_clip && text == m_clip->markdown) {
      pasteClip();
      return;
    }
    const auto kind = m_document.blocks[m_selection.caret.block].kind;
    if (const auto cells = spreadsheetCells(text);
        cells && kind != BlockKind::CodeBlock && kind != BlockKind::Raw && pasteCells(*cells)) {
      return;
    }
    type(text);
  }

  bool Editor::pasteCells(const std::vector<std::vector<std::string>>& cells) {
    const auto& blocks = m_document.blocks;
    const auto begin = m_selection.begin();
    const auto end = m_selection.end();
    const bool fromCell = blocks[begin.block].kind == BlockKind::Cell;
    // Outside tables, the cells make a new table, the first row its header, and the caret goes on after it.
    if (!fromCell && blocks[end.block].kind != BlockKind::Cell) {
      std::vector<std::vector<Block>> rows;
      for (const auto& row : cells) {
        auto& made = rows.emplace_back();
        for (const auto& text : row) {
          made.push_back(Block{.text = text});
        }
      }
      const auto columns = cells.front().size();
      const auto first = placeTable(std::move(rows));
      if (!first) {
        return false;
      }
      const auto after = *first + cells.size() * columns;
      m_selection = {{after, 0}, {after, 0}};
      settle();
      return true;
    }
    // In a table, they fill cells from the selection's first cell right and down, the table growing to hold them.
    const auto table = tableAt(blocks, begin.block);
    if (!fromCell || end.block < table.begin || end.block >= table.end) {
      return false;
    }
    record(EditKind::Other);
    const auto top = blocks[begin.block].row;
    const auto left = blocks[begin.block].column;
    auto rows = grid(table);
    const auto wide = static_cast<std::size_t>(left) + cells.front().size();
    while (rows.size() < static_cast<std::size_t>(top) + cells.size()) {
      std::vector<Block> fresh;
      for (const auto& above : rows.front()) {
        fresh.push_back({.kind = BlockKind::Cell, .align = above.align});
      }
      rows.push_back(std::move(fresh));
    }
    for (auto& row : rows) {
      row.resize(std::max(row.size(), wide), Block{.kind = BlockKind::Cell});
    }
    for (std::size_t r = 0; r < cells.size(); ++r) {
      for (std::size_t c = 0; c < cells[r].size(); ++c) {
        auto& cell = rows[static_cast<std::size_t>(top) + r][static_cast<std::size_t>(left) + c];
        cell.text = cells[r][c];
        cell.spans.clear();
      }
    }
    const auto lastRow = top + static_cast<int>(cells.size()) - 1;
    const auto lastColumn = static_cast<int>(wide) - 1;
    const auto size = rows[static_cast<std::size_t>(lastRow)][static_cast<std::size_t>(lastColumn)].text.size();
    replaceTable(table, std::move(rows), lastRow, lastColumn);
    m_selection.anchor.offset = m_selection.caret.offset = size;
    settle();
    return true;
  }

  void Editor::pasteClip() {
    record(EditKind::Other);
    eraseRange(m_selection.begin(), m_selection.end());
    const auto fragment = m_clip->blocks;
    insertFragment(fragment);
    settle();
  }
} // namespace luciole::markdown
