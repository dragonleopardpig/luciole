#include "markdown/document.h"
#include "markdown/inline_text.h"
#include "test_check.h"

#include <array>
#include <filesystem>
#include <fstream>
#include <print>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace md = luciole::markdown;

namespace {
  using Kind = md::Container::Kind;

  std::vector<std::string> chunkTexts(std::string_view text) {
    std::vector<std::string> chunks;
    for (const auto& range : md::chunkRanges(text)) {
      chunks.emplace_back(text.substr(range.begin, range.end - range.begin));
    }
    return chunks;
  }

  // The Markdown the editor writes for a fragment once every block of it counts as changed.
  std::string rewritten(std::string_view text) {
    auto document = md::parse(text);
    for (auto& chunk : document.chunks) {
      chunk.dirty = true;
    }
    return md::serialize(document);
  }

  std::vector<md::Block> withoutChunks(std::vector<md::Block> blocks) {
    for (auto& block : blocks) {
      block.chunk = 0;
    }
    return blocks;
  }

  void chunks() {
    const std::string text =
        "---\ntitle: x\n---\n# Title\nFirst line\nlazy line\n\n- one\n\n  more of one\n- two\n"
        "```\ncode\n\nstill code\n```\n> quote\nlazy\n\n<div>\nraw\n</div>\n\n| a | b |\n|---|---|\n"
        "| 1 | 2 |\n\nSetext\n===\nafter\n***\n";
    TEST_CHECK(
        chunkTexts(text)
        == (std::vector<std::string>{
            "---\ntitle: x\n---\n",
            "# Title\n",
            "First line\nlazy line\n",
            "- one\n\n  more of one\n- two\n",
            "```\ncode\n\nstill code\n```\n",
            "> quote\nlazy\n",
            "<div>\nraw\n</div>\n",
            "| a | b |\n|---|---|\n| 1 | 2 |\n",
            "Setext\n===\n",
            "after\n",
            "***\n",
        })
    );
    // An unclosed fence runs to the end; nothing after it is a chunk of its own.
    TEST_CHECK((chunkTexts("```\na\n\n# not a heading\n") == std::vector<std::string>{"```\na\n\n# not a heading\n"}));
    TEST_CHECK(chunkTexts("").empty() && chunkTexts("\n\n").empty());
    // A fence after a list marker opens inside the item, and its closing line ends it there.
    TEST_CHECK(
        chunkTexts("- ```\n  a\n\n  ```\n- b\n\nc\n\n```\nd\n```\n")
        == (std::vector<std::string>{"- ```\n  a\n\n  ```\n- b\n", "c\n", "```\nd\n```\n"})
    );
  }

  void blocks() {
    const auto document = md::parse(
        "# Plan **now**\n\nSome *soft*\nbreak and `code` with [a link](https://x.org \"T\") and $x_1$.\n\n"
        "1. first\n2. [ ] task\n   - nested\n\n> quoted\n\n```cpp\nint x;\n```\n\n---\n\n![alt text](img.png)\n"
    );
    const auto& blocks = document.blocks;
    TEST_CHECK(blocks.size() == 9);
    TEST_CHECK(blocks[0].kind == md::BlockKind::Heading && blocks[0].level == 1 && blocks[0].text == "Plan now");
    TEST_CHECK((blocks[0].spans == std::vector<md::Span>{{5, 8, md::Style::Bold, {}, {}}}));
    const auto& paragraph = blocks[1];
    TEST_CHECK(paragraph.text == "Some soft\nbreak and code with a link and x_1.");
    TEST_CHECK(
        (paragraph.spans
         == std::vector<md::Span>{
             {5, 9, md::Style::Italic, {}, {}},
             {20, 24, md::Style::Code, {}, {}},
             {30, 36, md::Style::Link, "https://x.org", "T"},
             {41, 44, md::Style::Math, {}, {}},
         })
    );
    const md::Container ordered{.kind = Kind::Ordered, .marker = '.', .start = 1, .tight = true};
    TEST_CHECK(blocks[2].text == "first" && (blocks[2].path == std::vector{ordered}) && !blocks[2].continues);
    TEST_CHECK(blocks[3].text == "task" && blocks[3].task && !blocks[3].checked);
    TEST_CHECK(blocks[4].text == "nested" && blocks[4].path.size() == 2 && blocks[4].path[1].kind == Kind::Bullet);
    TEST_CHECK(blocks[5].text == "quoted" && blocks[5].path.size() == 1 && blocks[5].path[0].kind == Kind::Quote);
    TEST_CHECK(blocks[6].kind == md::BlockKind::CodeBlock && blocks[6].info == "cpp" && blocks[6].text == "int x;");
    TEST_CHECK(blocks[7].kind == md::BlockKind::Rule);
    TEST_CHECK(blocks[8].kind == md::BlockKind::Paragraph && blocks[8].text == md::kObject);
    const auto image = md::parseBlocks("![alt text](img.png)");
    TEST_CHECK(image.size() == 1 && image[0].text == md::kObject);
    TEST_CHECK((image[0].spans == std::vector<md::Span>{{0, 3, md::Style::Image, "img.png", "alt text"}}));
    // Simple HTML styles read as styles; others keep the chunk as source.
    const auto html = md::parseBlocks("a <b>bold</b> b<br>c");
    TEST_CHECK(
        html.size() == 1
        && html[0].text
            == "a bold b\xE2\x80\xA8"
               "c"
    );
    TEST_CHECK((html[0].spans == std::vector<md::Span>{{2, 6, md::Style::Bold, {}, {}}}));
    const auto raw = md::parse("a <span>x</span>\n\n| a |\n|---|\n");
    TEST_CHECK(
        raw.blocks.size() == 2 && raw.blocks[0].kind == md::BlockKind::Raw && raw.blocks[0].text == "a <span>x</span>"
    );
    TEST_CHECK(raw.blocks[1].kind == md::BlockKind::Cell && raw.blocks[1].text == "a" && raw.blocks[1].chunk == 1);
    // md4c 0.5.3 ends this item at the blank line, as the heading's text starts at byte 4; Markdown keeps `b` in it.
    for (const auto* markdown : {"- # a\n\n  b\n", "1. #\n\n   1. b\n"}) {
      const auto item = md::parse(markdown).blocks;
      TEST_CHECK(item.size() == 2 && item[1].text == "b" && !item[1].path.empty());
    }
    // A task's box stays on its item when a quote opens the rest of the item.
    const auto task = md::parse("- [ ]\n\n  > -\n  > - x\n").blocks;
    TEST_CHECK(task.size() == 3 && task[0].task && task[0].path.size() == 1 && !task[1].task && task[2].text == "x");

    // A link whose text holds an escaped bracket and a colon defines nothing: it reads as the link, not as source.
    const auto bracket = md::parseBlocks("[a \\[x\\]://e.org](https://e.org) b");
    TEST_CHECK(
        bracket.size() == 1 && bracket[0].kind == md::BlockKind::Paragraph && bracket[0].text == "a [x]://e.org b"
    );
    // A code line's tabs stay tabs, where md4c 0.5.3 gives the indentation as spaces: at the top, in a list item and
    // in a quote, on blank lines first, between and last.
    const auto tabs =
        md::parse("```\n\t\n\tif x\n\n  \ty\n\t\n```\n\n- ```\n  \tw\n  ```\n\n> ```\n> \tq\n> ```\n").blocks;
    TEST_CHECK(tabs.size() == 3 && tabs[0].text == "\t\n\tif x\n\n  \ty\n\t");
    TEST_CHECK(tabs.size() == 3 && tabs[1].text == "\tw" && tabs[2].text == "\tq");
    // Blocks of blank lines only find their lines from their fences, one after another and in a quote.
    const auto blank = md::parse("Text `a`\n\n```\n\t\n```\n\n```\n \t\n\n```\n\n> ```\n>\n> \t\n>\n> ```\n").blocks;
    TEST_CHECK(blank.size() == 4 && blank[1].text == "\t" && blank[2].text == " \t\n" && blank[3].text == "\n\t\n");
    // A real definition still serves the links that use it.
    const auto defined = md::parse("[see][x]\n\n[x]: https://x.org\n").blocks;
    TEST_CHECK(!defined.empty() && defined[0].kind == md::BlockKind::Paragraph);
    TEST_CHECK(!defined.empty() && defined[0].spans.size() == 1 && defined[0].spans[0].target == "https://x.org");
  }

  // What the editor writes for blocks it changed reads back as the same blocks.
  void writing() {
    const auto check = [](std::string_view markdown, std::string_view expected) {
      const auto written = rewritten(markdown);
      if (written != expected) {
        std::println(stderr, "rewrote {:?}\n     as {:?}\n   want {:?}", markdown, written, expected);
      }
      TEST_CHECK(written == expected);
      TEST_CHECK(withoutChunks(md::parse(written).blocks) == withoutChunks(md::parse(markdown).blocks));
    };
    check("Setext\n======\n", "# Setext\n");
    check("_one_ __two__ ~three~\n", "*one* **two** ~~three~~\n");
    check("* a\n* b\n\n\n1) x\n7) y\n", "* a\n* b\n\n1) x\n2) y\n");
    check("- a\n\n- b\n", "- a\n\n- b\n");
    check("- [x] done\n- [ ] open\n", "- [x] done\n- [ ] open\n");
    check("> - a\n>   - b\n>\n> c\n", "> - a\n>   - b\n>\n> c\n");
    check("- a\n\n  second\n", "- a\n\n  second\n");
    check("-\n- b\n", "-\n- b\n");
    check("    indented\n", "```\nindented\n```\n");
    check("a  \nb\\\nc\n", "a\\\nb\\\nc\n");
    check("`` a`b ``\n", "``a`b``\n");
    check("`` `x` ``\n", "`` `x` ``\n");
    check("[x](<a b> \"t \\\"q\\\"\")\n", "[x](<a b> \"t \\\"q\\\"\")\n");
    check("<https://x.org/a_b>\n", "<https://x.org/a_b>\n");
    check("1\\. not a list\n\n\\# not a heading\n", "1\\. not a list\n\n\\# not a heading\n");
    check("snake_case and \\_x\\_ and 2\\*3\n", "snake_case and \\_x\\_ and 2\\*3\n");
    check("$$\nE = mc^2\n$$\n", "$$\nE = mc^2\n$$\n");
  }

  // Tables read as their cells, row by row, and are written back as tables lined up in their columns.
  void tables() {
    const auto cells = md::parse("| Name | Size |\n|:--|--:|\n| a **b** | 1 |\n| `x\\|y` c\\|d |\n").blocks;
    TEST_CHECK(cells.size() == 6);
    TEST_CHECK(md::tableStart(cells[0]) && cells[0].text == "Name" && cells[0].align == 'l' && cells[1].align == 'r');
    TEST_CHECK(cells[2].row == 1 && cells[2].column == 0 && cells[2].text == "a b" && cells[2].spans.size() == 1);
    TEST_CHECK(cells[3].row == 1 && cells[3].column == 1 && cells[3].align == 'r');
    // A pipe in a cell is `\|`, inside code as well.
    TEST_CHECK(cells[4].text == "x|y c|d" && cells[4].spans.size() == 1 && cells[4].spans[0].end == 3);
    const auto table = md::tableAt(cells, 3);
    TEST_CHECK(table.begin == 0 && table.end == 6 && table.rows == 3 && table.columns == 2);
    // Short rows are filled; a table in a list item continues it after its first cell.
    const auto item = md::parse("- intro\n\n  | a | b |\n  | - | - |\n  | 1 |\n").blocks;
    TEST_CHECK(item.size() == 5 && item[1].kind == md::BlockKind::Cell && item[1].continues);
    TEST_CHECK(item[4].row == 1 && item[4].text.empty() && item[4].continues && item[4].path.size() == 1);
    const auto check = [](std::string_view markdown, std::string_view expected) {
      const auto written = rewritten(markdown);
      if (written != expected) {
        std::println(stderr, "rewrote {:?}\n     as {:?}\n   want {:?}", markdown, written, expected);
      }
      TEST_CHECK(written == expected);
      TEST_CHECK(withoutChunks(md::parse(written).blocks) == withoutChunks(md::parse(markdown).blocks));
    };
    check("|a|b|\n|-|:-:|\n|long cell|x|\n", "| a         |  b  |\n| --------- | :-: |\n| long cell |  x  |\n");
    check("| `a\\|b` | <b>x</b><br>y |\n|---|---|\n", "| `a\\|b` | **x**<br>y |\n| ------ | ---------- |\n");
    check("> | q |\n> |---|\n> | 1 |\n", "> | q   |\n> | --- |\n> | 1   |\n");
    check("- | a |\n  |---|\n", "- | a   |\n  | --- |\n");
    check("| 表 | x |\n|--|--|\n", "| 表  | x   |\n| --- | --- |\n");
    // Two tables keep the blank line between them, and the line after a table one of its own.
    check("| a |\n|---|\n\n| b |\n|---|\n\nafter\n", "| a   |\n| --- |\n\n| b   |\n| --- |\n\nafter\n");
  }

  // Styles the editor sets on any range are written so they read back.
  void styledRanges() {
    const auto written = [](std::string text, std::vector<md::Span> spans) {
      md::Block block{.text = std::move(text), .spans = std::move(spans)};
      const auto markdown = md::serializeBlocks(std::span(&block, 1));
      auto expected = block;
      md::canonicalizeInline(expected.text, expected.spans);
      const auto back = md::parseBlocks(markdown);
      TEST_CHECK(back.size() == 1 && back[0].text == expected.text && back[0].spans == expected.spans);
      return markdown;
    };
    using S = md::Style;
    // Bold over part of an italic run.
    TEST_CHECK(!written("aaaaa bbbbb ccccc", {{0, 11, S::Bold, {}, {}}, {6, 17, S::Italic, {}, {}}}).empty());
    // Within a word, around punctuation and over trailing spaces.
    written("abcdef", {{2, 4, S::Bold, {}, {}}});
    written("say \"hi\" now", {{4, 8, S::Bold, {}, {}}});
    TEST_CHECK(written("bold  rest", {{0, 6, S::Bold, {}, {}}}) == "**bold**  rest");
    written("x bold y", {{2, 6, S::Bold, {}, {}}, {2, 6, S::Italic, {}, {}}, {2, 6, S::Strike, {}, {}}});
    // A range Markdown marks cannot close takes an HTML tag; the other ranges keep their marks.
    TEST_CHECK(
        written("word.x and more", {{0, 5, S::Bold, {}, {}}, {11, 15, S::Italic, {}, {}}}) == "<b>word.</b>x and *more*"
    );
    TEST_CHECK(written("snake_case", {{0, 5, S::Italic, {}, {}}}) == "*snake*_case");
    // A link with styles inside, and code inside bold.
    written("see the docs now", {{4, 12, S::Link, "https://d.org/a b", {}}, {8, 12, S::Bold, {}, {}}});
    written("run ls -l here", {{0, 14, S::Bold, {}, {}}, {4, 9, S::Code, {}, {}}});
    // Characters that would be Markdown are escaped.
    TEST_CHECK(written("# 1. *a* [b] <c> $d$ ~e~ `f`", {}) == "\\# 1. \\*a\\* \\[b\\] \\<c> \\$d\\$ \\~e\\~ \\`f\\`");
    TEST_CHECK(written("-1\n2. two\n= x", {}) == "\\-1\n2\\. two\n\\= x");
  }

  // Random text full of Markdown's own characters, with random styles over it: whatever the editor holds is written
  // so it reads back as the same text and styles, once tidied the way Markdown tidies it.
  void randomStyles() {
    const std::vector<std::string> pieces{
        "a",
        "b",
        "word",
        "1",
        "2.",
        " ",
        " ",
        "  ",
        "\t",
        "\n",
        std::string(md::kLineBreak),
        "*",
        "_",
        "`",
        "[",
        "]",
        "(",
        ")",
        "<",
        ">",
        "#",
        "-",
        "+",
        "=",
        "!",
        "$",
        "~",
        "\\",
        "&",
        "&amp;",
        ";",
        "|",
        ":",
        "\"",
        "'",
        ".",
        "\u00e9",
        "\u4e2d",
        "x_y",
        "http://e.org",
    };
    constexpr std::array kStyles{
        md::Style::Bold, md::Style::Italic, md::Style::Strike, md::Style::Code, md::Style::Link
    };
    std::mt19937 random(20261215);
    int failures = 0;
    for (int round = 0; round < 4000; ++round) {
      std::string text;
      std::vector<std::size_t> bounds{0};
      const auto length = std::uniform_int_distribution(0, 14)(random);
      for (int i = 0; i < length; ++i) {
        text += pieces[std::uniform_int_distribution<std::size_t>(0, pieces.size() - 1)(random)];
        bounds.push_back(text.size());
      }
      std::vector<md::Span> spans;
      const auto count = std::uniform_int_distribution(0, 4)(random);
      for (int i = 0; i < count; ++i) {
        auto a = bounds[std::uniform_int_distribution<std::size_t>(0, bounds.size() - 1)(random)];
        auto b = bounds[std::uniform_int_distribution<std::size_t>(0, bounds.size() - 1)(random)];
        const auto style = kStyles[std::uniform_int_distribution<std::size_t>(0, kStyles.size() - 1)(random)];
        spans.push_back(
            {std::min(a, b), std::max(a, b), style, style == md::Style::Link ? (i % 2 == 0 ? "x" : "y z") : ""}
        );
      }
      md::canonicalizeInline(text, spans);
      auto again = text;
      auto againSpans = spans;
      md::canonicalizeInline(again, againSpans);
      TEST_CHECK(again == text && againSpans == spans);
      md::Block block{.text = text, .spans = spans};
      const auto markdown = md::serializeBlocks(std::span(&block, 1));
      const auto back = md::parseBlocks(markdown);
      const bool same =
          text.empty() ? back.empty() : back.size() == 1 && back[0].text == text && back[0].spans == spans;
      if (!same && ++failures <= 6) {
        std::println(stderr, "text {:?} wrote {:?}", text, markdown);
        for (const auto& span : spans) {
          std::println(stderr, "  want {}-{} style {}", span.begin, span.end, static_cast<int>(span.style));
        }
        for (const auto& got : back) {
          std::println(stderr, "  got text {:?}", got.text);
          for (const auto& span : got.spans) {
            std::println(stderr, "    {}-{} style {}", span.begin, span.end, static_cast<int>(span.style));
          }
        }
      }
    }
    if (failures > 0) {
      std::println(stderr, "{} of 4000 random styled texts did not read back", failures);
    }
    TEST_CHECK(failures == 0);
  }

  // The project's own Markdown: untouched it is written back byte for byte, and rewritten it reads back the same.
  void corpus() {
    const fs::path root = LUCIOLE_SOURCE_ROOT;
    std::vector<fs::path> files{root / "README.md", root / "CONTRIBUTING.md", root / "PACKAGING.md"};
    for (const auto& entry : fs::directory_iterator(root / "docs" / "user")) {
      if (entry.path().extension() == ".md") {
        files.push_back(entry.path());
      }
    }
    std::size_t raw = 0;
    std::size_t total = 0;
    for (const auto& file : files) {
      std::ifstream input(file);
      std::stringstream buffer;
      buffer << input.rdbuf();
      const auto text = buffer.str();
      const auto document = md::parse(text);
      TEST_CHECK(md::serialize(document) == text);
      const auto again = rewritten(text);
      const auto reread = md::parse(again);
      if (withoutChunks(reread.blocks) != withoutChunks(document.blocks)) {
        for (std::size_t i = 0; i < std::min(reread.blocks.size(), document.blocks.size()); ++i) {
          if (reread.blocks[i].text != document.blocks[i].text) {
            std::println(
                stderr, "{}: block {} {:?}\n  became {:?}", file.string(), i, document.blocks[i].text,
                reread.blocks[i].text
            );
            break;
          }
        }
      }
      TEST_CHECK(withoutChunks(reread.blocks) == withoutChunks(document.blocks));
      TEST_CHECK(rewritten(again) == again);
      for (const auto& block : document.blocks) {
        raw += block.kind == md::BlockKind::Raw ? 1 : 0;
        ++total;
      }
    }
    std::println("{} blocks in {} files, {} kept as source", total, files.size(), raw);
    TEST_CHECK(total > 200 && raw * 10 < total);
  }
} // namespace

int main() {
  chunks();
  blocks();
  writing();
  tables();
  styledRanges();
  randomStyles();
  corpus();
  std::println("Markdown document checks passed");
  return 0;
}
