#include "markdown/editor.h"
#include "markdown/inline_text.h"
#include "test_check.h"

#include <array>
#include <cstdlib>
#include <functional>
#include <print>
#include <random>
#include <string>
#include <vector>

namespace md = luciole::markdown;

namespace {
  using Kind = md::Container::Kind;
  using md::Position;
  using md::Style;

  md::Editor open(std::string_view text) { return md::Editor(md::parse(text)); }

  void expect(const md::Editor& editor, std::string_view want, int line) {
    const auto got = editor.markdown();
    if (got != want) {
      std::println(stderr, "line {}: wrote {:?}\n          want {:?}", line, got, want);
    }
    TEST_CHECK(got == want);
  }
#define EXPECT(editor, want) expect(editor, want, __LINE__)

  // Select "world", press Bold: the file says **world**; press it again or undo and it is as it was.
  void boldSelection() {
    auto editor = open("Hello world\n");
    editor.select({{0, 6}, {0, 11}});
    TEST_CHECK(!editor.active(Style::Bold));
    editor.toggle(Style::Bold);
    TEST_CHECK(editor.active(Style::Bold) && editor.modified());
    EXPECT(editor, "Hello **world**\n");
    editor.toggle(Style::Bold);
    EXPECT(editor, "Hello world\n");
    editor.toggle(Style::Bold);
    TEST_CHECK(editor.undo() && editor.undo());
    EXPECT(editor, "Hello **world**\n");
    TEST_CHECK(editor.undo() && !editor.modified());
    TEST_CHECK(editor.redo());
    EXPECT(editor, "Hello **world**\n");
    editor.markSaved();
    TEST_CHECK(!editor.modified());
  }

  // Styles chosen with no selection apply to what is typed next.
  void typingStyles() {
    auto editor = open("Hello world\n");
    editor.select(Position{0, 11});
    editor.toggle(Style::Bold);
    TEST_CHECK(editor.active(Style::Bold));
    editor.type(" again");
    EXPECT(editor, "Hello world **again**\n");
    editor.toggle(Style::Bold);
    editor.type(" plain");
    EXPECT(editor, "Hello world **again** plain\n");
    editor.select(Position{0, 0});
    editor.toggle(Style::Code);
    editor.type("ls");
    editor.select(Position{0, 2});
    editor.type(" ");
    EXPECT(editor, "`ls` Hello world **again** plain\n");
    // Typing at the end of a bold run carries the bold on.
    auto more = open("**bold**\n");
    more.select(Position{0, 4});
    more.type("er");
    EXPECT(more, "**bolder**\n");
  }

  void italicStrikeCodeAndLinks() {
    auto editor = open("one two three four\n");
    editor.select({{0, 0}, {0, 3}});
    editor.toggle(Style::Italic);
    editor.select({{0, 4}, {0, 7}});
    editor.toggle(Style::Strike);
    editor.select({{0, 8}, {0, 13}});
    editor.toggle(Style::Code);
    editor.select({{0, 14}, {0, 18}});
    editor.setLink("https://example.org/a b");
    EXPECT(editor, "*one* ~~two~~ `three` [four](<https://example.org/a b>)\n");
    editor.select(Position{0, 16});
    TEST_CHECK(editor.link() == "https://example.org/a b");
    editor.setLink("https://x.org");
    EXPECT(editor, "*one* ~~two~~ `three` [four](https://x.org)\n");
    editor.setLink("");
    EXPECT(editor, "*one* ~~two~~ `three` four\n");
    // A link with no selection inserts its address as linked text.
    editor.select(Position{0, 0});
    editor.setLink("https://y.org");
    editor.type(" ");
    EXPECT(editor, "<https://y.org> *one* ~~two~~ `three` four\n");
  }

  void headingsCodeAndQuotes() {
    auto editor = open("Title\n\nx = 1\ny = 2\n");
    editor.select(Position{0, 2});
    editor.setHeading(2);
    EXPECT(editor, "## Title\n\nx = 1\ny = 2\n");
    editor.setHeading(2);
    EXPECT(editor, "Title\n\nx = 1\ny = 2\n");
    editor.setHeading(1);
    editor.select(Position{1, 0});
    editor.toggleCodeBlock();
    EXPECT(editor, "# Title\n\n```\nx = 1\ny = 2\n```\n");
    // Enter on the empty last line of code leaves it.
    editor.select(Position{1, 11});
    editor.enter();
    editor.enter();
    editor.type("after");
    EXPECT(editor, "# Title\n\n```\nx = 1\ny = 2\n```\n\nafter\n");
    editor.toggleQuote();
    EXPECT(editor, "# Title\n\n```\nx = 1\ny = 2\n```\n\n> after\n");
    editor.enter();
    editor.type("more");
    EXPECT(editor, "# Title\n\n```\nx = 1\ny = 2\n```\n\n> after\n>\n> more\n");
    // Enter on an empty paragraph in a quote leaves the quote.
    editor.enter();
    editor.enter();
    editor.type("out");
    EXPECT(editor, "# Title\n\n```\nx = 1\ny = 2\n```\n\n> after\n>\n> more\n\nout\n");
  }

  void lists() {
    auto editor = open("a\n\nb\n");
    editor.select({{0, 0}, {1, 1}});
    editor.toggleList(Kind::Bullet);
    EXPECT(editor, "- a\n- b\n");
    editor.toggleList(Kind::Ordered);
    EXPECT(editor, "1. a\n2. b\n");
    editor.toggleList(Kind::Ordered);
    EXPECT(editor, "a\n\nb\n");
    // Enter at an item's end starts the next; Enter on the empty item leaves the list.
    auto numbered = open("1. one\n");
    numbered.select(Position{0, 3});
    numbered.enter();
    numbered.type("two");
    EXPECT(numbered, "1. one\n2. two\n");
    numbered.enter();
    numbered.enter();
    numbered.type("after");
    EXPECT(numbered, "1. one\n2. two\n\nafter\n");
    // Tab and Shift+Tab nest an item under the one before and bring it back.
    auto nested = open("- a\n- b\n- c\n");
    nested.select(Position{1, 0});
    TEST_CHECK(nested.indent());
    EXPECT(nested, "- a\n  - b\n- c\n");
    nested.select(Position{2, 0});
    TEST_CHECK(nested.indent());
    EXPECT(nested, "- a\n  - b\n  - c\n");
    TEST_CHECK(nested.outdent());
    EXPECT(nested, "- a\n  - b\n- c\n");
    nested.select(Position{0, 0});
    TEST_CHECK(!nested.indent());
    TEST_CHECK(nested.outdent());
    EXPECT(nested, "a\n\n- b\n- c\n");
    // A paragraph after a list joins it as an item.
    auto join = open("- a\n\nb\n");
    join.select(Position{1, 0});
    join.toggleList(Kind::Bullet);
    EXPECT(join, "- a\n- b\n");
    // Backspace at an item's start takes it out of the list; again joins it to the item before.
    auto out = open("- a\n- b\n");
    out.select(Position{1, 0});
    out.backspace(0);
    EXPECT(out, "- a\n\nb\n");
    out.backspace(0);
    EXPECT(out, "- ab\n");
  }

  void tasks() {
    auto editor = open("- a\n- b\n");
    editor.select({{0, 0}, {1, 1}});
    editor.toggleTask();
    EXPECT(editor, "- [ ] a\n- [ ] b\n");
    editor.setChecked(1, true);
    EXPECT(editor, "- [ ] a\n- [x] b\n");
    editor.select(Position{1, 1});
    editor.enter();
    editor.type("c");
    EXPECT(editor, "- [ ] a\n- [x] b\n- [ ] c\n");
    editor.select({{0, 0}, {2, 1}});
    editor.toggleTask();
    EXPECT(editor, "- a\n- b\n- c\n");
    // A plain paragraph becomes a task in one step.
    auto plain = open("todo\n");
    plain.toggleTask();
    EXPECT(plain, "- [ ] todo\n");
    TEST_CHECK(plain.undo());
    EXPECT(plain, "todo\n");
  }

  void breaksAndJoins() {
    auto editor = open("ab\n");
    editor.select(Position{0, 1});
    editor.enter();
    EXPECT(editor, "a\n\nb\n");
    editor.backspace(0);
    EXPECT(editor, "ab\n");
    editor.lineBreak();
    EXPECT(editor, "a\\\nb\n");
    editor.backspace(1);
    EXPECT(editor, "ab\n");
    editor.select(Position{0, 2});
    editor.deleteForward(2);
    EXPECT(editor, "ab\n");
    editor.type("\nc\nd");
    EXPECT(editor, "ab\n\nc\n\nd\n");
    editor.select({{0, 1}, {2, 0}});
    editor.eraseSelection();
    EXPECT(editor, "ad\n");
    // Backspace at a heading's start makes it a paragraph.
    auto heading = open("# Head\n");
    heading.backspace(0);
    EXPECT(heading, "Head\n");
  }

  void rules() {
    auto editor = open("a\n");
    editor.select(Position{0, 1});
    editor.insertRule();
    editor.type("b");
    EXPECT(editor, "a\n\n---\n\nb\n");
    editor.select(Position{2, 0});
    editor.backspace(0);
    EXPECT(editor, "a\n\nb\n");
  }

  // Parts of the file nobody edited keep their bytes.
  void untouchedChunks() {
    const std::string text = "Intro  with  spaces  \n\n| t |\n|---|\n\nEdit me\n\n* star list\n";
    auto editor = open(text);
    TEST_CHECK(editor.markdown() == text && !editor.modified());
    editor.select({{2, 0}, {2, 4}});
    editor.toggle(Style::Bold);
    EXPECT(editor, "Intro  with  spaces  \n\n| t |\n|---|\n\n**Edit** me\n\n* star list\n");
  }

  void copyPaste() {
    auto editor = open("**a** b\n\nc\n");
    editor.select({{0, 0}, {0, 1}});
    const auto copied = editor.copy();
    TEST_CHECK(copied == "**a**");
    editor.select(Position{1, 1});
    editor.paste(copied);
    EXPECT(editor, "**a** b\n\nc**a**\n");
    // Other text goes in as typed: its marks are characters.
    editor.select(Position{1, 0});
    editor.paste("*x*");
    EXPECT(editor, "**a** b\n\n\\*x\\*c**a**\n");
    // Several blocks come back as blocks.
    auto blocks = open("# H\n\n- one\n- two\n\nend\n");
    blocks.select({{1, 0}, {2, 3}});
    const auto list = blocks.copy();
    TEST_CHECK(list == "- one\n- two");
    blocks.select(Position{3, 3});
    blocks.paste(list);
    EXPECT(blocks, "# H\n\n- one\n- two\n\nendone\n\n- two\n");
    TEST_CHECK(blocks.undo());
    blocks.enter();
    blocks.paste(list);
    EXPECT(blocks, "# H\n\n- one\n- two\n\nend\n\n- one\n- two\n");
  }

  void typingUndoesTogether() {
    auto editor = open("x\n");
    editor.select(Position{0, 1});
    editor.type("a");
    editor.type("b");
    editor.type("c");
    EXPECT(editor, "xabc\n");
    TEST_CHECK(editor.undo());
    EXPECT(editor, "x\n");
    TEST_CHECK(!editor.undo());
  }

  void emptyFile() {
    auto editor = open("");
    TEST_CHECK(editor.blocks().size() == 1 && editor.markdown().empty());
    editor.type("new");
    EXPECT(editor, "new\n");
  }

  // ── Random edits ──────────────────────────────────────────────────────────────────────────────────────────────

  // What the file says once read back, against what the editor shows: the same blocks, once tidied the way
  // Markdown tidies them (no empty paragraphs, no whitespace at the ends of styles or lines).
  std::vector<md::Block> canonical(std::vector<md::Block> blocks) {
    std::vector<md::Block> out;
    for (auto& block : blocks) {
      block.chunk = 0;
      if (md::styledBlock(block.kind)) {
        md::canonicalizeInline(block.text, block.spans);
      }
      const bool item = md::itemDepth(block) >= 0 && !block.continues;
      if (md::blankParagraph(block) && !item) {
        continue;
      }
      out.push_back(std::move(block));
    }
    return out;
  }

  std::string describe(const std::vector<md::Block>& blocks) {
    std::string out;
    for (const auto& block : blocks) {
      out += std::format(
          "  [{} L{} c{} t{}{}", static_cast<int>(block.kind), block.level, block.continues, block.task, block.checked
      );
      for (const auto& container : block.path) {
        out += std::format(
            " {}{}{}{}", static_cast<int>(container.kind), container.marker, container.start,
            container.tight ? "t" : "l"
        );
      }
      out += std::format("] {:?}", block.text);
      for (const auto& span : block.spans) {
        out += std::format(" {}-{}:{}", span.begin, span.end, static_cast<int>(span.style));
      }
      out += '\n';
    }
    return out;
  }

  void randomEdits() {
    const std::string start = "# Notes\n\nSome **bold** and *it* text with `code` and [a link](https://x.org).\n\n"
                              "- one\n- two\n  - nested\n- [ ] task\n\n1. first\n2. second\n\n> quoted\n> more\n\n"
                              "```sh\nls -l\n```\n\n---\n\nLast line.\n";
    const std::vector<std::string> pieces{"a", "word", " ", "\n", "*", "_", "#", "1.", "-", "`", "[x]", "!", "é", "$"};
    std::mt19937 random(1215);
    const auto pick = [&](std::size_t count) {
      return std::uniform_int_distribution<std::size_t>(0, count - 1)(random);
    };
    int failures = 0;
    const int runs = std::getenv("MARKDOWN_EDITOR_RUNS") != nullptr
        ? static_cast<int>(std::strtol(std::getenv("MARKDOWN_EDITOR_RUNS"), nullptr, 10))
        : 60;
    for (int run = 0; run < runs; ++run) {
      auto editor = open(start);
      std::vector<std::string> steps;
      for (int step = 0; step < 40 && failures < 4; ++step) {
        const auto& blocks = editor.blocks();
        const auto place = [&] {
          const auto block = pick(blocks.size());
          auto offset = pick(blocks[block].text.size() + 1);
          while (offset > 0 && offset < blocks[block].text.size() && (blocks[block].text[offset] & 0xC0) == 0x80) {
            --offset;
          }
          return Position{block, offset};
        };
        const auto anchor = place();
        const auto caret = pick(3) == 0 ? place() : anchor;
        editor.select({anchor, caret});
        const auto op = pick(19);
        steps.push_back(
            std::format("select {}:{}-{}:{} op {}", anchor.block, anchor.offset, caret.block, caret.offset, op)
        );
        const auto previous = [&] {
          const auto& text = editor.caretBlock().text;
          auto at = editor.selection().caret.offset;
          if (at > 0) {
            --at;
            while (at > 0 && (text[at] & 0xC0) == 0x80) {
              --at;
            }
          }
          return at;
        };
        const auto next = [&] {
          const auto& text = editor.caretBlock().text;
          auto at = editor.selection().caret.offset;
          if (at < text.size()) {
            ++at;
            while (at < text.size() && (text[at] & 0xC0) == 0x80) {
              ++at;
            }
          }
          return at;
        };
        switch (op) {
        case 0:
          editor.type(pieces[pick(pieces.size())] + pieces[pick(pieces.size())]);
          break;
        case 1:
          editor.enter();
          break;
        case 2:
          editor.lineBreak();
          break;
        case 3:
          editor.backspace(previous());
          break;
        case 4:
          editor.deleteForward(next());
          break;
        case 5:
          editor.toggle(std::array{Style::Bold, Style::Italic, Style::Strike, Style::Code}[pick(4)]);
          editor.type("z");
          break;
        case 6:
          editor.setLink(pick(2) == 0 ? "" : "https://e.org");
          break;
        case 7:
          editor.setHeading(static_cast<int>(pick(4)));
          break;
        case 8:
          editor.toggleCodeBlock();
          break;
        case 9:
          editor.toggleList(pick(2) == 0 ? Kind::Bullet : Kind::Ordered);
          break;
        case 10:
          editor.toggleTask();
          break;
        case 11:
          editor.toggleQuote();
          break;
        case 12:
          editor.indent();
          break;
        case 13:
          editor.outdent();
          break;
        case 14:
          editor.insertRule();
          break;
        case 15:
          editor.undo();
          break;
        case 16:
          editor.redo();
          break;
        case 17: {
          const auto copied = editor.copy();
          editor.select(place());
          editor.paste(copied);
          break;
        }
        default:
          editor.toggle(std::array{Style::Bold, Style::Italic, Style::Strike, Style::Code}[pick(4)]);
          break;
        }
        const auto written = editor.markdown();
        const auto shown = canonical(editor.blocks());
        const auto read = canonical(md::parse(written).blocks);
        if (shown != read) {
          ++failures;
          std::println(stderr, "run {} after:", run);
          for (const auto& line : steps) {
            std::println(stderr, "  {}", line);
          }
          std::println(
              stderr, "wrote {:?}\nshown\n{}read\n{}held\n{}", written, describe(shown), describe(read),
              describe(editor.blocks())
          );
        }
        // Writing what was read changes nothing more.
        TEST_CHECK(md::serialize(md::parse(written)) == written);
      }
    }
    TEST_CHECK(failures == 0);
  }
} // namespace

int main() {
  boldSelection();
  typingStyles();
  italicStrikeCodeAndLinks();
  headingsCodeAndQuotes();
  lists();
  tasks();
  breaksAndJoins();
  rules();
  untouchedChunks();
  copyPaste();
  typingUndoesTogether();
  emptyFile();
  randomEdits();
  std::println("Markdown editor checks passed");
  return 0;
}
