#pragma once

#include "markdown/document.h"

#include <compare>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The edits the visual Markdown editor makes: typing, line and block breaks, styles on a selection, block kinds,
// lists, quotes and undo. It knows nothing of the screen; positions are byte offsets in a block's text, and the
// view hands in the character steps it lays out (backspace(from), deleteForward(to)).
namespace luciole::markdown {
  struct Position {
    std::size_t block = 0;
    std::size_t offset = 0;
    auto operator<=>(const Position&) const = default;
  };

  struct Selection {
    Position anchor;
    Position caret;
    [[nodiscard]] Position begin() const { return std::min(anchor, caret); }
    [[nodiscard]] Position end() const { return std::max(anchor, caret); }
    [[nodiscard]] bool empty() const { return anchor == caret; }
    bool operator==(const Selection&) const = default;
  };

  // Paragraphs and headings carry styles; code blocks and kept source are plain text; a rule holds none.
  bool styledBlock(BlockKind kind);

  // Per block, the number an ordered list shows on the item it starts; 0 for every other block.
  std::vector<int> itemNumbers(const std::vector<Block>& blocks);

  class Editor {
  public:
    explicit Editor(Document document);

    [[nodiscard]] const std::vector<Block>& blocks() const { return m_document.blocks; }
    [[nodiscard]] const Selection& selection() const { return m_selection; }
    [[nodiscard]] const Block& caretBlock() const { return m_document.blocks[m_selection.caret.block]; }
    // Changed since it was loaded or last saved; undoing back to that point clears it.
    [[nodiscard]] bool modified() const { return m_revision != m_savedRevision; }
    // Bumps on every change, including undo, so a view can tell when to redraw.
    [[nodiscard]] std::uint64_t revision() const { return m_revision; }
    [[nodiscard]] std::string markdown() const { return serialize(m_document); }
    void markSaved() { m_savedRevision = m_revision; }

    // Moves the selection; styles chosen for the next typing are dropped.
    void select(Selection selection);
    void select(Position caret) { select({caret, caret}); }
    void selectAll();

    // Replaces the selection with `text`; its line breaks start new paragraphs (new lines in code).
    void type(std::string_view text);
    // Enter: splits the block, or leaves an empty list item or quote.
    void enter();
    // Shift+Enter: a line break inside the paragraph.
    void lineBreak();
    // Backspace: removes the selection, else [from, caret) in the caret's block; at a block's start it drops a
    // heading or code block to a paragraph, a task's box, the list item or quote around it, or joins it to the block
    // before.
    void backspace(std::size_t from);
    // Delete: removes the selection, else [caret, to); at a block's end it joins the next block on.
    void deleteForward(std::size_t to);
    void eraseSelection();

    // Whether the whole selection has the style; with no selection, whether typing would get it.
    [[nodiscard]] bool active(Style style) const;
    // Sets or clears the style on the selection; with no selection, on what is typed next.
    void toggle(Style style);
    // The target of the link at the selection's start.
    [[nodiscard]] std::optional<std::string> link() const;
    // Links the selection to `target`; an empty target removes the link. With no selection it changes the link at
    // the caret, or inserts the target as linked text.
    void setLink(const std::string& target);
    // An image in the text: the file or address it shows, and the words that describe it.
    struct Picture {
      std::string target;
      std::string description;
      bool operator==(const Picture&) const = default;
    };
    // The image the selection holds alone; with no selection, the one just after the caret, else just before it.
    [[nodiscard]] std::optional<Picture> image() const;
    // Changes that image, or with none puts a new one in place of the selection; an empty target removes it.
    void setImage(const Picture& asked);
    // New images at the caret, in place of the selection, as one undo step: dropped pictures. Even beside an image,
    // these never change it.
    void insertImages(std::span<const Picture> asked);

    // Level 1-6 turns the selected blocks into headings, 0 into paragraphs; choosing the level they all have
    // already turns them back into paragraphs.
    void setHeading(int level);
    void toggleCodeBlock();
    void toggleList(Container::Kind kind);
    void toggleTask();
    void setChecked(std::size_t block, bool checked);
    void toggleQuote();
    // Tab and Shift+Tab on list items; false when no selected block is a list item.
    bool indent();
    bool outdent();
    void insertRule();

    // Tables. insertTable puts an empty table, its first row the header, after the caret's block, or in its place
    // when that is an empty line, with the caret in its first cell. The rest act on the table the caret is in and do
    // nothing elsewhere; removing a table's last row or column removes the table.
    [[nodiscard]] bool inTable() const { return caretBlock().kind == BlockKind::Cell; }
    void insertTable(int rows, int columns);
    void insertRow(bool below);
    void insertColumn(bool after);
    void removeRow();
    void removeColumn();
    void removeTable();
    // Aligns the columns the selection covers: 0 for none, 'l', 'c' or 'r'.
    void setAlignment(char align);
    // The alignment of the caret's column; 0 outside tables.
    [[nodiscard]] char alignment() const { return inTable() ? caretBlock().align : '\0'; }
    // Tab and Shift+Tab in a table: the text of the next or the previous cell selected; Tab in the last cell adds a
    // row first. False outside tables.
    bool nextCell(bool backward);

    bool undo();
    bool redo();
    [[nodiscard]] bool canUndo() const { return !m_undo.empty(); }
    [[nodiscard]] bool canRedo() const { return !m_redo.empty(); }

    // The selection as Markdown (plain text inside code). Pasting that same text back keeps its styles and blocks;
    // other pasted text goes in as typed.
    std::string copy();
    // Cells copied from a spreadsheet, rows of tab-separated text, fill the table's cells from the caret's, adding
    // rows and columns as they need, or outside a table make a new one.
    void paste(std::string_view text);

  private:
    enum class EditKind : std::uint8_t { Typing, Deleting, Other };
    struct Snapshot {
      std::vector<Block> blocks;
      std::vector<bool> dirty;
      Selection selection;
      std::uint64_t revision = 0;
    };
    struct Clip {
      std::string markdown;
      std::vector<Block> blocks;
    };

    [[nodiscard]] Snapshot snapshot() const;
    void restore(const Snapshot& state);
    // Saves the state to undo, unless this edit continues the last one of its kind at the same caret.
    void record(EditKind kind);
    // Tidies lists and rewritten chunks after an edit.
    void settle();
    // Sets each edited list tight or loose as Markdown will read it back.
    void fixTightness();
    // Marks the blocks of a list or quote edited when some of them are, so the writer writes them together.
    void writeTogether();
    void touch(std::size_t block);
    void insertBlock(std::size_t at, Block block, std::size_t chunkFrom);
    [[nodiscard]] Position clamp(Position position) const;
    // The blocks the selection covers; a selection ending at a block's start leaves that block out.
    [[nodiscard]] std::pair<std::size_t, std::size_t> selectedBlocks() const;
    // The bytes of block `index` inside the selection.
    [[nodiscard]] std::pair<std::size_t, std::size_t> rangeIn(std::size_t index) const;

    void eraseRange(Position begin, Position end);
    void insertPlain(std::string_view text);
    void insertStyled(std::string_view text);
    void split();
    void liftItem(std::size_t first, std::size_t depth, bool asItem);
    void insertFragment(const std::vector<Block>& fragment);
    // The range's text goes; tables it covers whole go too, and the cells of one it covers in part stay, emptied
    // in the range. The ends join only when neither is a cell.
    void eraseAcrossTables(Position begin, Position end);
    // Where image() finds its image: the block and the span's index.
    [[nodiscard]] std::optional<std::pair<std::size_t, std::size_t>> imageAt() const;
    // Every run of cells read as a table, the way Markdown will: one path and one item for all, each column with
    // the header's alignment. A run that is no table becomes paragraphs.
    void tidyTables();
    // The table holding the caret, as rows of cells.
    [[nodiscard]] std::vector<std::vector<Block>> grid(const TableSpan& table) const;
    // Puts `rows` in place of `table`, numbered and shaped as one table, the caret in cell (row, column).
    void replaceTable(const TableSpan& table, std::vector<std::vector<Block>> rows, int row, int column);
    // Puts a table of `rows` at the caret as insertTable does, as one undo step; returns its first cell's index.
    std::optional<std::size_t> placeTable(std::vector<std::vector<Block>> rows);
    bool pasteCells(const std::vector<std::vector<std::string>>& cells);
    // Pastes what copy() last gave, with its styles and blocks.
    void pasteClip();

    Document m_document;
    Selection m_selection;
    std::vector<Style> m_typingOn;
    std::vector<Style> m_typingOff;
    std::vector<Snapshot> m_undo;
    std::vector<Snapshot> m_redo;
    EditKind m_lastKind = EditKind::Other;
    Position m_lastCaret;
    std::uint64_t m_revision = 0;
    std::uint64_t m_savedRevision = 0;
    std::uint64_t m_nextRevision = 0;
    std::optional<Clip> m_clip;
  };
} // namespace luciole::markdown
