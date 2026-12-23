#include "app/page/page_context.h"
#include "render/core/renderer.h"
#include "render/scene/glyph_node.h"
#include "render/text/glyph_registry.h"
#include "test_check.h"
#include "ui/controls/context_menu.h"
#include "ui/controls/label.h"
#include "ui/palette_file.h"

#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

// In a menu of radio entries, such as Sort, the chosen one reads bold across its whole row, label and shortcut, so
// it stands out from the rest; a ticked checkmark entry stays regular, and a heading stays bold. The menu is as wide
// as its bold row needs.
namespace {
  class MetricsRenderer final : public Renderer {
  public:
    TextMetrics measureText(
        std::string_view text, float size, const TextFont& font, float width, int, TextAlign, TextEllipsize, bool
    ) override {
      // Bold text is wider, as it is in a real font.
      const float natural = static_cast<float>(text.size()) * size * (font.weight == FontWeight::Bold ? 0.7F : 0.5F);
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

  FontWeight weight(const Node& menu, std::string_view text) {
    const auto* found = label(menu, text);
    TEST_CHECK(found != nullptr);
    return found ? found->font().weight : FontWeight::Normal;
  }

  const GlyphNode* firstGlyph(const Node& node) {
    if (const auto* glyph = dynamic_cast<const GlyphNode*>(&node)) {
      return glyph;
    }
    for (const auto& child : node.children()) {
      if (const auto* glyph = firstGlyph(*child)) {
        return glyph;
      }
    }
    return nullptr;
  }

  void checkToggle(const Node& menu, std::string_view text, std::string_view name) {
    const auto* item = label(menu, text);
    TEST_CHECK(item && item->parent());
    const auto* glyph = firstGlyph(*item->parent());
    TEST_CHECK(glyph && glyph->codepoint() == GlyphRegistry::lookup(name));
  }

  float videoMenuLabelPosition(bool iconsEnabled, bool looping) {
    MetricsRenderer renderer;
    std::vector<ContextMenuControlEntry> entries{
        {.id = 1, .label = "Stop", .glyph = "player-stop-filled"},
        {.id = 2, .label = "Mute", .checkmark = true, .toggleState = 0},
        {.id = 3, .label = "Loop Video", .checkmark = true, .toggleState = looping},
    };
    ContextMenuControl menu;
    applyContextMenuIconPreference(menu, entries, iconsEnabled);
    menu.setEntries(entries);
    menu.layout(renderer);
    const auto* stop = label(menu, "Stop");
    const auto* mute = label(menu, "Mute");
    const auto* loop = label(menu, "Loop Video");
    TEST_CHECK(stop && mute && loop);
    TEST_CHECK(mute->x() == stop->x() && loop->x() == stop->x());
    TEST_CHECK(entries[0].glyph.empty() == !iconsEnabled);
    if (iconsEnabled) {
      TEST_CHECK(entries[1].glyph.empty() && entries[2].glyph == (looping ? "check" : ""));
    } else {
      TEST_CHECK(entries[2].checkmark && entries[2].toggleState == looping);
    }
    return stop->x();
  }

  void checkChosenRadioIsBold() {
    MetricsRenderer renderer;
    std::vector<ContextMenuControlEntry> entries{
        {.id = 1, .label = "Name", .radio = true, .toggleState = 0, .shortcut = "Ctrl+1"},
        {.id = 2, .label = "Type", .radio = true, .toggleState = 1, .shortcut = "Ctrl+2"},
        {.label = "", .separator = true},
        {.id = 3, .label = "Ascending", .radio = true, .toggleState = 0},
        {.id = 4, .label = "Descending", .radio = true, .toggleState = 1},
        {.label = "", .separator = true},
        {.id = 5, .label = "Folders First", .checkmark = true, .toggleState = 1},
        {.label = "Group By", .enabled = false, .header = true},
    };
    ContextMenuControl menu;
    applyContextMenuIconPreference(menu, entries, true);
    menu.setEntries(entries);
    const float width = ContextMenuControl::preferredWidth(renderer, entries);
    menu.setMenuWidth(width);
    menu.layout(renderer);
    checkToggle(menu, "Name", "circle");
    checkToggle(menu, "Type", "circle-dot-filled");
    checkToggle(menu, "Ascending", "circle");
    checkToggle(menu, "Descending", "circle-dot-filled");
    checkToggle(menu, "Folders First", "check");
    TEST_CHECK(weight(menu, "Type") == FontWeight::Bold && weight(menu, "Ctrl+2") == FontWeight::Bold);
    TEST_CHECK(weight(menu, "Descending") == FontWeight::Bold);
    TEST_CHECK(weight(menu, "Name") == FontWeight::Normal && weight(menu, "Ctrl+1") == FontWeight::Normal);
    TEST_CHECK(weight(menu, "Ascending") == FontWeight::Normal);
    TEST_CHECK(weight(menu, "Folders First") == FontWeight::Normal && weight(menu, "Group By") == FontWeight::Bold);
    // The bold row is measured bold: its label is shown whole, not cut short.
    const auto* chosen = label(menu, "Descending");
    TEST_CHECK(
        chosen
        && chosen->width() >= static_cast<Renderer&>(renderer)
                                  .measureText(
                                      "Descending", chosen->fontSize(),
                                      TextFont{.weight = FontWeight::Bold, .family = {}, .features = {}}
                                  )
                                  .width
    );
  }
} // namespace

int main() {
  setPalette(luciole::defaultPalette(luciole::ColorScheme::Dark));
  for (bool iconsEnabled : {true, false}) {
    TEST_CHECK(videoMenuLabelPosition(iconsEnabled, true) == videoMenuLabelPosition(iconsEnabled, false));
  }
  checkChosenRadioIsBold();
}
