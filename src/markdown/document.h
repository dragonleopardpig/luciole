#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// A Markdown file as the visual editor shows it: blocks of plain text with styled ranges, inside quotes and lists.
// The file is cut into chunks (a top-level block with the lines it spans); a chunk nobody edits is written back
// byte for byte, so only what the user changed takes the editor's Markdown style.
namespace luciole::markdown {
  // U+FFFC stands in a block's text for an image; U+2028 is a hard line break, '\n' a soft one.
  inline constexpr std::string_view kObject = "\xEF\xBF\xBC";
  inline constexpr std::string_view kLineBreak = "\xE2\x80\xA8";

  enum class Style : std::uint8_t { Bold, Italic, Strike, Code, Link, Math, DisplayMath, Image };

  // Bytes [begin, end) of a block's text. Spans of one style never overlap or touch; a Link or Image span carries
  // its target, and an Image span covers one kObject with its description in `title`.
  struct Span {
    std::size_t begin = 0;
    std::size_t end = 0;
    Style style = Style::Bold;
    // Empty initialisers let designated initializers leave these out.
    std::string target = {}; // NOLINT(readability-redundant-member-init)
    std::string title = {};  // NOLINT(readability-redundant-member-init)
    bool operator==(const Span&) const = default;
  };

  struct Container {
    enum class Kind : std::uint8_t { Quote, Bullet, Ordered };
    Kind kind = Kind::Quote;
    // Bullet: '-', '*' or '+'. Ordered: '.' or ')'.
    char marker = '-';
    int start = 1;
    // A list without blank lines between its items.
    bool tight = true;
    bool operator==(const Container&) const = default;
  };

  // Raw holds source the editor does not shape (HTML, front matter, link definitions, tables it cannot write back):
  // its text is the chunk's Markdown, edited as plain text. A Cell is one cell of a table: a table is its cells in
  // a row, row by row, starting with the cell at row 0 and column 0, every row as long as the first.
  enum class BlockKind : std::uint8_t { Paragraph, Heading, CodeBlock, Rule, Raw, Cell };

  struct Block {
    BlockKind kind = BlockKind::Paragraph;
    int level = 0;
    std::vector<Container> path = {}; // NOLINT(readability-redundant-member-init)
    // A later block of the innermost list's item: it has no marker of its own.
    bool continues = false;
    bool task = false;
    bool checked = false;
    std::string text = {};        // NOLINT(readability-redundant-member-init)
    std::vector<Span> spans = {}; // NOLINT(readability-redundant-member-init)
    // A code block's language.
    std::string info = {}; // NOLINT(readability-redundant-member-init)
    // A cell's place, row 0 being the header, and its column's alignment: 0 for none, or 'l', 'c' or 'r'. Its
    // other blocks continue the list item the table is in, as a paragraph after the first would.
    int row = 0;
    int column = 0;
    char align = 0;
    std::size_t chunk = 0;
    bool operator==(const Block&) const = default;
  };

  struct Chunk {
    // The blank lines between the previous chunk and this one.
    std::string before;
    // The chunk's text through its last line break.
    std::string source;
    bool dirty = false;
  };

  struct Document {
    std::vector<Chunk> chunks;
    // In file order; each names its chunk, and a chunk's blocks are consecutive.
    std::vector<Block> blocks;
    // Blank lines after the last chunk.
    std::string after;
  };

  // Byte ranges of the top-level blocks of `markdown`, each through its last line break.
  struct ChunkRange {
    std::size_t begin = 0;
    std::size_t end = 0;
    bool operator==(const ChunkRange&) const = default;
  };
  std::vector<ChunkRange> chunkRanges(std::string_view markdown);

  Document parse(std::string_view markdown);
  // Untouched chunks as read; changed ones written from their blocks.
  std::string serialize(const Document& document);
  // The Markdown of blocks written together, as the editor writes a changed chunk. No final line break.
  std::string serializeBlocks(std::span<const Block> blocks);
  // How many of the containers around `next` are those around `previous`, the block before it: their paths'
  // common start, except that a block starting an item is in none of the containers inside the item before.
  std::size_t sharedContainers(const Block& previous, const Block& next);
  // A paragraph Markdown writes as nothing: only whitespace and line breaks, no code, math or image.
  bool blankParagraph(const Block& block);
  // Markdown has no empty paragraph: the writer leaves out a blank one that starts no item.
  bool leftOut(const Block& block);
  // Whether `next` is the first content inside the empty item `previous` opens: an item opening with an empty
  // line ends at the first blank line, so none may come between them.
  bool opensEmptyItem(const Block& previous, const Block& next);
  // Whether Markdown needs a blank line between these neighbours however tight their list is.
  bool needsBlankLine(const Block& previous, const Block& next);
  // The index in the block's path of its deepest list, the one whose item it starts or continues; -1 outside lists.
  int itemDepth(const Block& block);
  // Blocks of a Markdown fragment parsed on its own: what serializeBlocks must give back.
  std::vector<Block> parseBlocks(std::string_view markdown);

  // The first cell of a table.
  bool tableStart(const Block& block);
  // The table holding cell `index`: its first cell and one past its last.
  struct TableSpan {
    std::size_t begin = 0;
    std::size_t end = 0;
    int rows = 0;
    int columns = 0;
  };
  TableSpan tableAt(std::span<const Block> blocks, std::size_t index);
} // namespace luciole::markdown
