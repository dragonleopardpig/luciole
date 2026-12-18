#include "render/core/renderer.h"
#include "render/scene/input_area.h"
#include "render/scene/input_dispatcher.h"
#include "test_check.h"
#include "thumbnails/preview_service.h"
#include "thumbnails/structured_preview.h"
#include "ui/controls/button.h"
#include "ui/controls/file_preview_view.h"
#include "ui/palette_file.h"

#include <cstdlib>
#include <linux/input-event-codes.h>
#include <memory>
#include <string>
#include <string_view>
#include <variant>

// Exercise the preview's edit buttons and image drags through the pointer dispatcher after layout.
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

  constexpr float kWidth = 420.0F, kHeight = 640.0F;

  luciole::PreviewSnapshot snapshot(std::string_view name, std::string_view mime, luciole::PreviewSource source) {
    luciole::PreviewSnapshot result;
    result.entry = luciole::DirectoryEntry{
        .id = 1,
        .place = luciole::Location::fromPath(std::string("/tmp/luciole-preview-edit/") + std::string(name)),
        .name = std::string(name),
        .type = luciole::FileType::Regular,
        .size = 24,
        .modifiedSeconds = std::nullopt,
        .contentType = mime,
    };
    result.status = luciole::PreviewStatus::Ready;
    result.text = "# Notes\n\nSome *text*.\n";
    result.source = source;
    if (source == luciole::PreviewSource::Markdown) {
      result.rendered = std::make_shared<const luciole::StructuredPreview>(
          luciole::StructuredPreview{.blocks = {std::string("<b>Notes</b>")}, .monospace = false, .truncated = false}
      );
    }
    return result;
  }

  bool shown(const Node* node) {
    for (; node; node = node->parent()) {
      if (!node->visible()) {
        return false;
      }
    }
    return true;
  }

  // The shown tool button whose tooltip reads `tooltip`, as the pointer finds it.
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

  void press(InputDispatcher& input, const Button& button) {
    float left = 0, top = 0, right = 0, bottom = 0;
    Node::transformedBounds(button.inputArea(), left, top, right, bottom);
    TEST_CHECK(right > left && bottom > top);
    const float x = (left + right) / 2.0F, y = (top + bottom) / 2.0F;
    input.pointerEnter(x, y, 1);
    input.pointerMotion(x, y, 2);
    input.pointerButton(x, y, BTN_LEFT, true, 3, 10, false);
    input.pointerButton(x, y, BTN_LEFT, false, 4, 20, false);
    input.pointerLeave();
  }

  void checkPane(bool quick) {
    MetricsRenderer renderer;
    luciole::FileIconCache icons;
    int textZoom = 100, imageZoom = 100;
    int visual = 0, source = 0;
    Node root;
    root.setSize(kWidth, kHeight);
    FilePreviewView::Actions actions;
    actions.edit = [&] { ++source; };
    actions.editVisually = [&] { ++visual; };
    auto owned = std::make_unique<FilePreviewView>(icons, quick, textZoom, imageZoom, std::move(actions));
    auto* view = owned.get();
    root.addChild(std::move(owned));
    InputDispatcher input;
    input.setSceneRoot(&root);
    const auto show = [&](const luciole::PreviewSnapshot& shown) {
      view->sync(shown, kWidth, kHeight);
      view->arrange(renderer, {0.0F, 0.0F, kWidth, kHeight});
    };
    const auto markdown = snapshot("notes.md", "text/markdown", luciole::PreviewSource::Markdown);
    const auto plain = snapshot("notes.txt", "text/plain", luciole::PreviewSource::Plain);

    view->setVisualEditor("Edit in default Markdown editor (MarkText)");
    show(markdown);
    const auto* editVisually = tool(*view, "Edit in default Markdown editor (MarkText)");
    const auto* editSource = tool(*view, "Edit source");
    TEST_CHECK(editVisually != nullptr && editSource != nullptr && editVisually != editSource);
    if (editVisually && editSource) {
      press(input, *editVisually);
      TEST_CHECK(visual == 1 && source == 0);
      press(input, *editSource);
      TEST_CHECK(visual == 1 && source == 1);
    }

    // Plain text has only its source to edit.
    show(plain);
    TEST_CHECK(!tool(*view, "Edit in default Markdown editor (MarkText)") && tool(*view, "Edit source"));

    // Another app named in markdown_editor names the button; none, or no app found, hides it.
    view->setVisualEditor("Edit in Typora");
    show(markdown);
    TEST_CHECK(tool(*view, "Edit in Typora") && !tool(*view, "Edit in default Markdown editor (MarkText)"));
    view->setVisualEditor("");
    show(markdown);
    TEST_CHECK(!tool(*view, "Edit in Typora") && tool(*view, "Edit source"));
  }

  // Column view and the side pane both grow the stage after measuring Details. At 125% a square
  // overflows sideways only in that final layout, and a tall picture can travel farther vertically.
  void checkImageDrag(bool portrait) {
    constexpr float height = 960.0F;
    MetricsRenderer renderer;
    luciole::FileIconCache icons;
    int textZoom = 100, imageZoom = 125;
    FilePreviewView view(icons, false, textZoom, imageZoom, {});
    auto picture = snapshot("picture.png", "image/png", luciole::PreviewSource::Plain);
    picture.text.clear();
    auto pixels = std::make_shared<LoadedImageFile>();
    pixels->width = portrait ? 8 : 32;
    pixels->height = 32;
    pixels->rgba.resize(pixels->width * pixels->height * 4);
    auto asset = std::make_shared<luciole::FileIconImage>();
    asset->pixels = pixels;
    picture.image = asset;
    const auto layout = [&] {
      view.sync(picture, kWidth, height);
      view.arrangeFilling(renderer, {0, 0, kWidth, height});
    };
    layout();
    InputDispatcher input;
    input.setSceneRoot(&view);
    float left = 0, top = 0, right = 0, bottom = 0;
    Node::transformedBounds(&view.stage(), left, top, right, bottom);
    const float x = (left + right) / 2, y = (top + bottom) / 2;
    input.pointerEnter(x, y, 1);
    const auto* area = input.hoveredArea();
    TEST_CHECK(area && area->height() > area->width() * 1.25F && !area->children().empty());
    const auto* image = dynamic_cast<const luciole::FileIcon*>(area->children().front().get());
    TEST_CHECK(image);
    const float startX = image->x(), startY = image->y();
    input.pointerButton(x, y, BTN_LEFT, true, 2, 10, false);
    input.pointerMotion(x + 20, y + 20, 3);
    layout();
    TEST_NEAR(image->x(), startX + (portrait ? 0 : 20), 0.01F);
    TEST_NEAR(image->y(), startY + (portrait ? 20 : 0), 0.01F);
    input.pointerMotion(x + 160, y + 160, 4);
    layout();
    input.pointerButton(x + 160, y + 160, BTN_LEFT, false, 5, 20, false);
    layout();
    TEST_NEAR(image->x(), portrait ? startX : 0.0F, 0.01F);
    TEST_NEAR(image->y(), portrait ? 0.0F : startY, 0.01F);

    // Resetting to fit clears the pan, even if the next zoom uses the same magnification.
    imageZoom = 100;
    layout();
    imageZoom = 125;
    layout();
    TEST_NEAR(image->x(), startX, 0.01F);
    TEST_NEAR(image->y(), startY, 0.01F);
  }

  // The file picker passes no edit actions: neither editor is offered there.
  void checkPicker() {
    luciole::FileIconCache icons;
    int textZoom = 100, imageZoom = 100;
    FilePreviewView view(icons, false, textZoom, imageZoom, {});
    view.setVisualEditor("Edit in default Markdown editor (MarkText)");
    view.sync(snapshot("notes.md", "text/markdown", luciole::PreviewSource::Markdown), kWidth, kHeight);
    TEST_CHECK(!tool(view, "Edit in default Markdown editor (MarkText)") && !tool(view, "Edit source"));
  }
} // namespace

int main() {
  setPalette(luciole::defaultPalette(luciole::ColorScheme::Dark));
  checkPane(false);
  checkPane(true);
  checkPicker();
  checkImageDrag(false);
  checkImageDrag(true);
}
