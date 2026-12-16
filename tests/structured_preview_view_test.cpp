#include "render/core/renderer.h"
#include "test_check.h"
#include "thumbnails/structured_preview.h"
#include "ui/browser/file_icon.h"
#include "ui/controls/box.h"
#include "ui/controls/label.h"
#include "ui/controls/selectable_label.h"
#include "ui/controls/structured_preview_view.h"
#include "ui/palette_file.h"

#include <cstdlib>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// The preview of a Markdown file draws lists and quotes as Edit formatted does: an item's bullet or number hangs in
// the gutter before its text, on the text's first line, a nested list stands one gutter further in, a quote's text
// stands beside a bar as tall as it, and the items of a tight list stand closer together than other blocks.
namespace {
  class MetricsRenderer final : public Renderer {
  public:
    TextMetrics measureText(
        std::string_view text, float size, const TextFont&, float width, int, TextAlign, TextEllipsize, bool
    ) override {
      const float natural = static_cast<float>(text.size()) * size * 0.5F;
      return {
          .width = width > 0 ? std::min(width, natural) : natural, .bottom = size, .capHeight = size, .lineCount = 1
      };
    }
    TextMetrics measureFont(float size, const TextFont&) override { return {.bottom = size, .capHeight = size}; }
    TextMetrics measureGlyph(char32_t, float size) override { return {.width = size, .bottom = size}; }
    void measureTextCursorStops(
        std::string_view, float, const std::vector<std::size_t>&, std::vector<float>&, const TextFont&
    ) override {}
    void measureTextCursorStopsWrapped(
        std::string_view, float, const std::vector<std::size_t>&, float, std::vector<TextCursorStop>&, const TextFont&
    ) override {}
    TextureManager& textureManager() override { std::abort(); }
    float renderScale() const noexcept override { return 1; }
  };

  struct Bounds {
    float left = 0, top = 0, right = 0, bottom = 0;
  };

  Bounds bounds(const Node* node) {
    Bounds result;
    Node::transformedBounds(node, result.left, result.top, result.right, result.bottom);
    return result;
  }

  // The label showing `text`, a marker's or a paragraph's.
  const Label* label(const Node& node, std::string_view text) {
    if (const auto* found = dynamic_cast<const Label*>(&node); found && found->text() == text) {
      return found;
    }
    for (const auto& child : node.children()) {
      if (const auto* found = label(*child, text)) {
        return found;
      }
    }
    return nullptr;
  }

  void boxes(const Node& node, std::vector<const Box*>& found) {
    if (const auto* box = dynamic_cast<const Box*>(&node)) {
      found.push_back(box);
    }
    for (const auto& child : node.children()) {
      boxes(*child, found);
    }
  }

  void checkLists() {
    using luciole::PreviewItem;
    MetricsRenderer renderer;
    luciole::FileIconCache icons;
    StructuredPreviewView view(icons);
    auto document = std::make_shared<luciole::StructuredPreview>();
    document->blocks = {
        std::string("Two methods:"),
        PreviewItem{.markup = "<b>Manual Design</b>:", .marker = "1.", .within = "l", .tight = false},
        PreviewItem{.markup = "Craft masks", .marker = "◦", .within = "ll", .tight = false},
        PreviewItem{.markup = "Suitable for phase", .marker = "◦", .within = "ll", .tight = true},
        PreviewItem{.markup = "Its second paragraph", .marker = "", .within = "l", .tight = false},
        PreviewItem{.markup = "A quoted line", .marker = "", .within = "q", .tight = false},
    };
    view.setDocument(document);
    view.setPresentation(400.0F, 100);
    view.arrange(renderer, {0.0F, 0.0F, 400.0F, 800.0F});

    const auto* number = label(view, "1.");
    const auto* manual = label(view, "<b>Manual Design</b>:");
    const auto* craft = label(view, "Craft masks");
    const auto* bullet = label(view, "◦");
    const auto* suitable = label(view, "Suitable for phase");
    const auto* second = label(view, "Its second paragraph");
    const auto* quoted = label(view, "A quoted line");
    TEST_CHECK(number && manual && craft && bullet && suitable && second && quoted);
    // The number stands 4 pixels into the first gutter, on the line of its item's text, which starts after the gutter.
    TEST_CHECK(bounds(number).left == 4.0F && bounds(manual).left == 26.0F);
    TEST_CHECK(bounds(number).top == bounds(manual).top);
    // A nested item is a gutter further in; an item's later paragraph lines up with its text, without a marker.
    TEST_CHECK(bounds(bullet).left == 30.0F && bounds(craft).left == 52.0F && bounds(second).left == 26.0F);
    TEST_CHECK(bounds(manual).right <= 400.0F && bounds(craft).right <= 400.0F);
    // A tight list's items stand 3 pixels apart, other blocks 8.
    TEST_CHECK(bounds(suitable).top - bounds(craft).bottom == 3.0F);
    TEST_CHECK(bounds(craft).top - bounds(manual).bottom == 8.0F);
    // A quote's text stands after its 18-pixel gutter, beside a 3-pixel bar as tall as the text.
    std::vector<const Box*> bars;
    boxes(view, bars);
    TEST_CHECK(bars.size() == 1);
    TEST_CHECK(bounds(quoted).left == 18.0F);
    TEST_CHECK(bounds(bars.front()).left == 2.0F && bounds(bars.front()).right == 5.0F);
    TEST_CHECK(bounds(bars.front()).top == bounds(quoted).top && bounds(bars.front()).bottom == bounds(quoted).bottom);

    // Zoom scales the gutters with the text.
    view.setPresentation(400.0F, 200);
    view.arrange(renderer, {0.0F, 0.0F, 400.0F, 800.0F});
    TEST_CHECK(bounds(number).left == 8.0F && bounds(manual).left == 52.0F && bounds(craft).left == 104.0F);
  }
} // namespace

int main() {
  setPalette(luciole::defaultPalette(luciole::ColorScheme::Dark));
  checkLists();
}
