#include "config/keybinds.h"
#include "core/input/key_modifiers.h"
#include "markdown/editor.h"
#include "render/core/renderer.h"
#include "render/scene/input_area.h"
#include "render/scene/input_dispatcher.h"
#include "test_check.h"
#include "ui/controls/button.h"
#include "ui/controls/input.h"
#include "ui/controls/label.h"
#include "ui/controls/markdown_editor_surface.h"
#include "ui/controls/markdown_editor_view.h"
#include "ui/palette_file.h"

#include <algorithm>
#include <cstdlib>
#include <linux/input-event-codes.h>
#include <memory>
#include <print>
#include <string>
#include <string_view>
#include <variant>
#include <xkbcommon/xkbcommon-keysyms.h>

// The preview's Edit formatted: the file is drawn as it reads, and the user never types Markdown. They select a word
// and press Bold, pick Heading 2, make a task and tick its box, link a word, and save; the editor writes the
// Markdown. Every step goes through the pointer and keys as the user gives them: presses on the laid-out buttons
// and text, and key presses to the focused control.
namespace {
  constexpr float kWidth = 640.0F, kHeight = 480.0F;

  std::string plain(std::string_view markup) {
    std::string out;
    for (std::size_t i = 0; i < markup.size(); ++i) {
      if (markup[i] == '<') {
        i = markup.find('>', i);
        continue;
      }
      if (markup[i] == '&') {
        const auto end = markup.find(';', i);
        const auto entity = markup.substr(i, end - i + 1);
        out += entity == "&lt;"  ? "<"
            : entity == "&gt;"   ? ">"
            : entity == "&quot;" ? "\""
            : entity == "&#39;"  ? "'"
                                 : "&";
        i = end;
        continue;
      }
      out += markup[i];
    }
    return out;
  }

  // Text rises this share of its size above the baseline and hangs the rest below.
  constexpr float kAscent = 0.8F;

  TextMetrics metrics(float width, float size) {
    return {
        .width = width,
        .top = -kAscent * size,
        .bottom = (1.0F - kAscent) * size,
        .inkTop = -0.7F * size,
        .inkBottom = 0.1F * size,
        .capHeight = 0.7F * size,
        .lineCount = 1,
    };
  }

  // One line of fixed-width characters: byte i starts at i * advance.
  class FixedLayout final : public TextSelectionLayout {
  public:
    FixedLayout(std::string text, float size) : m_text(std::move(text)), m_advance(size * 0.5F), m_size(size) {}
    std::string_view text() const override { return m_text; }
    std::size_t indexAt(Vec2 point) const override {
      const auto index = std::lround(point.x / m_advance);
      auto at = static_cast<std::size_t>(std::clamp(index, 0L, static_cast<long>(m_text.size())));
      while (at > 0 && at < m_text.size() && (static_cast<unsigned char>(m_text[at]) & 0xC0U) == 0x80U) {
        --at;
      }
      return at;
    }
    std::vector<TextSelectionRect> rects(std::size_t begin, std::size_t end) const override {
      return {
          {static_cast<float>(begin) * m_advance, kAscent * -m_size, static_cast<float>(end - begin) * m_advance,
           m_size}
      };
    }
    TextCaret caret(std::size_t index) const override {
      return {
          .x = static_cast<float>(std::min(index, m_text.size())) * m_advance, .y = kAscent * -m_size, .height = m_size
      };
    }

  private:
    std::string m_text;
    float m_advance, m_size;
  };

  class MetricsRenderer final : public Renderer {
  public:
    TextMetrics measureText(
        std::string_view text, float size, const TextFont&, float width, int, TextAlign, TextEllipsize, bool markup
    ) override {
      const float natural = static_cast<float>(markup ? plain(text).size() : text.size()) * size * 0.5F;
      return metrics(width > 0 ? std::min(width, natural) : natural, size);
    }
    TextMetrics measureFont(float size, const TextFont&) override { return metrics(0.0F, size); }
    TextMetrics measureGlyph(char32_t, float size) override { return {.width = size, .bottom = size}; }
    void measureTextCursorStops(
        std::string_view, float, const std::vector<std::size_t>&, std::vector<float>&, const TextFont&
    ) override {}
    void measureTextCursorStopsWrapped(
        std::string_view, float, const std::vector<std::size_t>&, float, std::vector<TextCursorStop>&, const TextFont&
    ) override {}
    std::unique_ptr<TextSelectionLayout> makeTextSelectionLayout(
        std::string_view text, float size, const TextFont&, float, int, TextAlign, TextEllipsize, bool markup
    ) override {
      return std::make_unique<FixedLayout>(markup ? plain(text) : std::string(text), size);
    }
    TextureManager& textureManager() override { std::abort(); }
    float renderScale() const noexcept override { return 1; }
  };

  bool shown(const Node* node) {
    for (; node; node = node->parent()) {
      if (!node->visible()) {
        return false;
      }
    }
    return true;
  }

  const Button* tool(const Node& node, std::string_view tooltip) {
    if (const auto* button = dynamic_cast<const Button*>(&node); button && shown(button)) {
      const auto content = button->inputArea()->tooltipContent();
      if (const auto* text = std::get_if<std::string>(&content); text && *text == tooltip) {
        return button;
      }
    }
    for (const auto& child : node.children()) {
      if (const auto* found = tool(*child, tooltip)) {
        return found;
      }
    }
    return nullptr;
  }

  const Button* labelled(const Node& node, std::string_view text) {
    if (const auto* button = dynamic_cast<const Button*>(&node);
        button && shown(button) && button->label() != nullptr && button->label()->text() == text) {
      return button;
    }
    for (const auto& child : node.children()) {
      if (const auto* found = labelled(*child, text)) {
        return found;
      }
    }
    return nullptr;
  }

  struct Harness {
    MetricsRenderer renderer;
    Node root;
    InputDispatcher input;
    MarkdownEditorView* view = nullptr;
    int saves = 0, closes = 0, changes = 0;
    std::uint32_t serial = 1, time = 10;

    explicit Harness(std::string_view markdown) {
      root.setSize(kWidth, kHeight);
      auto owned = std::make_unique<MarkdownEditorView>(
          false, "Edit formatted", "/home/user/notes.md",
          MarkdownEditorView::Actions{
              .changed = [this] { ++changes; },
              .save = [this] { ++saves; },
              .close = [this] { ++closes; },
              .discard = {},
              .focus = [this](InputArea* area) { input.setFocus(area); },
          }
      );
      view = owned.get();
      root.addChild(std::move(owned));
      input.setSceneRoot(&root);
      view->load(markdown);
      view->sync(false, {}, false);
      layout();
    }

    void layout() { view->arrange(renderer, {0.0F, 0.0F, kWidth, kHeight}); }

    // A click of its own: a second after the last, so never part of a double click.
    void click(float x, float y) {
      time += 1000;
      input.pointerEnter(x, y, serial++);
      input.pointerMotion(x, y, serial++);
      input.pointerButton(x, y, BTN_LEFT, true, serial++, time++, false);
      input.pointerButton(x, y, BTN_LEFT, false, serial++, time++, false);
      layout();
    }

    void press(std::string_view tooltip) {
      const auto* button = tool(*view, tooltip);
      if (!button) {
        std::println(stderr, "no button {}", tooltip);
      }
      TEST_CHECK(button != nullptr);
      pressButton(*button);
    }

    void pressButton(const Button& button) {
      float left = 0, top = 0, right = 0, bottom = 0;
      Node::transformedBounds(button.inputArea(), left, top, right, bottom);
      TEST_CHECK(right > left && bottom > top);
      click((left + right) / 2.0F, (top + bottom) / 2.0F);
    }

    // The scene point of a text position, found as the pointer finds it: along the block's middle line.
    std::pair<float, float> point(std::size_t block, std::size_t offset) {
      auto& surface = view->surface();
      const auto rect = surface.blockRect(block);
      TEST_CHECK(rect.has_value());
      float originX = 0, originY = 0;
      Node::absolutePosition(&surface, originX, originY);
      const float y = rect->y + rect->height / 2.0F;
      for (float x = rect->x; x < rect->x + rect->width; x += 0.5F) {
        const auto at = surface.positionAt(x, y);
        if (at.block == block && at.offset == offset) {
          return {originX + x, originY + y};
        }
      }
      std::println(stderr, "no point for {}:{}", block, offset);
      TEST_CHECK(false);
      return {};
    }

    void clickText(std::size_t block, std::size_t offset) {
      const auto [x, y] = point(block, offset);
      click(x, y);
    }

    // Two presses on one spot a moment apart: the word there is selected.
    void doubleClick(std::size_t block, std::size_t offset) {
      const auto [x, y] = point(block, offset);
      click(x, y);
      input.pointerButton(x, y, BTN_LEFT, true, serial++, time + 150, false);
      input.pointerButton(x, y, BTN_LEFT, false, serial++, time + 200, false);
      time += 200;
      layout();
    }

    // Presses at one position and lets go at another: the selection runs between them.
    void drag(std::size_t block, std::size_t from, std::size_t to) {
      const auto [x0, y0] = point(block, from);
      const auto [x1, y1] = point(block, to);
      time += 1000;
      input.pointerEnter(x0, y0, serial++);
      input.pointerMotion(x0, y0, serial++);
      input.pointerButton(x0, y0, BTN_LEFT, true, serial++, time++, false);
      input.pointerMotion(x1, y1, serial++);
      input.pointerButton(x1, y1, BTN_LEFT, false, serial++, time++, false);
      layout();
    }

    void key(std::uint32_t sym, std::uint32_t utf32 = 0, std::uint32_t modifiers = 0) {
      input.keyEvent(sym, utf32, modifiers, true, false);
      input.keyEvent(sym, utf32, modifiers, false, false);
      layout();
    }

    void type(std::string_view text) {
      for (const char c : text) {
        key(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(c));
      }
    }

    [[nodiscard]] std::string markdown() const { return view->markdown(); }
  };

  bool same(const std::string& got, std::string_view want) {
    if (got != want) {
      std::println(stderr, "got:\n{}\nwant:\n{}", got, want);
      return false;
    }
    return true;
  }
} // namespace

namespace {
  void boldButton() {
    Harness h("# Notes\n\nSome text here.\n");
    // Untouched, the file is written back byte for byte.
    TEST_CHECK(same(h.markdown(), "# Notes\n\nSome text here.\n"));
    h.drag(1, 5, 9);
    TEST_CHECK(h.input.focusedArea() == h.view->editorInput());
    h.press("Bold (Ctrl+B)");
    TEST_CHECK(same(h.markdown(), "# Notes\n\nSome **text** here.\n"));
    TEST_CHECK(h.view->modified() && h.changes == 1);
    // The button shows the style at the selection, and the text keeps the keyboard for the next key.
    TEST_CHECK(h.input.focusedArea() == h.view->editorInput());
    const auto* bold = tool(*h.view, "Bold (Ctrl+B)");
    TEST_CHECK(bold != nullptr && bold->selected());
    // Undo takes the bold off again, and the file reads as it did.
    h.press("Undo (Ctrl+Z)");
    TEST_CHECK(same(h.markdown(), "# Notes\n\nSome text here.\n"));
    TEST_CHECK(!h.view->modified());
    h.key(XKB_KEY_i, 'i', KeyMod::Ctrl);
    TEST_CHECK(same(h.markdown(), "# Notes\n\nSome *text* here.\n"));
    // A double click picks the word under the pointer for the next button.
    h.doubleClick(1, 12);
    h.press("Strikethrough (Ctrl+Shift+X)");
    TEST_CHECK(same(h.markdown(), "# Notes\n\nSome *text* ~~here~~.\n"));
    h.key(XKB_KEY_s, 's', KeyMod::Ctrl);
    TEST_CHECK(h.saves == 1);
  }

  void typingAndBlocks() {
    Harness h("Intro\n");
    h.clickText(0, 5);
    h.key(XKB_KEY_Return);
    h.type("milk");
    TEST_CHECK(same(h.markdown(), "Intro\n\nmilk\n"));
    h.press("Task list");
    TEST_CHECK(same(h.markdown(), "Intro\n\n- [ ] milk\n"));
    h.key(XKB_KEY_Return);
    h.type("eggs");
    TEST_CHECK(same(h.markdown(), "Intro\n\n- [ ] milk\n- [ ] eggs\n"));
    // The box is ticked as it is clicked, left of the item's text.
    // The caret at the item's start finds where its text begins; the box sits in the indent before it.
    h.clickText(1, 2);
    h.key(XKB_KEY_Home);
    const auto caret = h.view->surface().caretRect();
    float surfaceX = 0, surfaceY = 0;
    Node::absolutePosition(&h.view->surface(), surfaceX, surfaceY);
    h.click(surfaceX + caret.x - 14.0F, surfaceY + caret.y + caret.height / 2.0F);
    TEST_CHECK(same(h.markdown(), "Intro\n\n- [x] milk\n- [ ] eggs\n"));
    h.clickText(0, 2);
    h.press("Heading 2 (Ctrl+2)");
    TEST_CHECK(same(h.markdown(), "## Intro\n\n- [x] milk\n- [ ] eggs\n"));
    const auto* heading = tool(*h.view, "Heading 2 (Ctrl+2)");
    TEST_CHECK(heading != nullptr && heading->selected());
    h.press("Paragraph (Ctrl+0)");
    h.press("Quote");
    TEST_CHECK(same(h.markdown(), "> Intro\n\n- [x] milk\n- [ ] eggs\n"));
    // Tab indents the list item under the one before; Shift+Tab takes it back out.
    h.clickText(2, 1);
    h.key(XKB_KEY_Tab);
    TEST_CHECK(same(h.markdown(), "> Intro\n\n- [x] milk\n  - [ ] eggs\n"));
    h.key(XKB_KEY_ISO_Left_Tab, 0, KeyMod::Shift);
    TEST_CHECK(same(h.markdown(), "> Intro\n\n- [x] milk\n- [ ] eggs\n"));
  }

  void linkRow() {
    Harness h("See the docs.\n");
    h.drag(0, 8, 12);
    h.press("Link (Ctrl+K)");
    // The address row takes the keyboard; Enter links the selection to what was typed.
    TEST_CHECK(h.input.focusedArea() != h.view->editorInput());
    h.type("https://example.com");
    h.key(XKB_KEY_Return);
    TEST_CHECK(same(h.markdown(), "See the [docs](https://example.com).\n"));
    TEST_CHECK(h.input.focusedArea() == h.view->editorInput());
    const auto* link = tool(*h.view, "Link (Ctrl+K)");
    TEST_CHECK(link != nullptr && link->selected());
    // Ctrl+K on the link, then Remove link, leaves the word plain.
    h.key(XKB_KEY_k, 'k', KeyMod::Ctrl);
    const auto* remove = tool(*h.view, "Remove link");
    TEST_CHECK(remove != nullptr);
    h.pressButton(*remove);
    TEST_CHECK(same(h.markdown(), "See the docs.\n"));
  }

  void savingLocks() {
    Harness h("Draft\n");
    h.clickText(0, 5);
    h.view->sync(true, {}, false);
    h.type("!");
    h.press("Bold (Ctrl+B)");
    TEST_CHECK(same(h.markdown(), "Draft\n"));
    h.view->sync(false, {}, false);
    // A press on a greyed out button leaves nothing focused: the user clicks back into the text.
    h.clickText(0, 5);
    h.type("!");
    TEST_CHECK(same(h.markdown(), "Draft!\n"));
    // Escape asks the pane to close; the Save button saves.
    h.key(XKB_KEY_Escape);
    TEST_CHECK(h.closes == 1);
    const auto* save = labelled(*h.view, "Save");
    TEST_CHECK(save != nullptr);
    h.pressButton(*save);
    TEST_CHECK(h.saves == 1);
  }

} // namespace

int main() {
  setPalette(luciole::defaultPalette(luciole::ColorScheme::Dark));
  // Enter submits an input as the app sets it up.
  Input::setValidateKeyMatcher([](std::uint32_t sym, std::uint32_t modifiers) {
    return luciole::keybindMatches(luciole::KeybindCommand::Validate, sym, modifiers);
  });
  boldButton();
  typingAndBlocks();
  linkRow();
  savingLocks();
  std::println("Formatted editor checks passed");
}
