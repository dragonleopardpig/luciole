#include "ui/controls/structured_preview_view.h"

#include "core/input/key_modifiers.h"
#include "core/text_clipboard.h"
#include "thumbnails/preview_service.h"
#include "ui/browser/file_icon.h"
#include "ui/builders.h"
#include "ui/controls/input.h"
#include "ui/controls/scroll_view.h"

#include <algorithm>
#include <atomic>
#include <xkbcommon/xkbcommon-keysyms.h>

StructuredPreviewView::StructuredPreviewView(luciole::FileIconCache& icons) : m_icons(icons) {
  setDirection(FlexDirection::Vertical);
  setAlign(FlexAlign::Stretch);
}

void StructuredPreviewView::setDocument(
    std::shared_ptr<const luciole::StructuredPreview> document, std::shared_ptr<const luciole::PreviewTextPage> fullText
) {
  if (document == m_document && fullText == m_fullText) {
    return;
  }
  m_labels.clear();
  m_images.clear();
  while (!children().empty()) {
    removeChild(children().back().get());
  }
  m_document = std::move(document);
  m_fullText = std::move(fullText);
  setPadding(m_fullText ? 0.0F : Style::spaceSm, 0.0F);
  setGap(m_fullText ? 0.0F : Style::spaceSm);
  if (m_fullText) {
    addFullText(m_fullText->text);
    setPresentation(m_width, m_zoom);
    return;
  }
  if (!m_document) {
    return;
  }
  for (const auto& block : m_document->blocks) {
    if (const auto* markup = std::get_if<std::string>(&block)) {
      SelectableLabel* label = nullptr;
      addChild(ui::selectableLabel({.out = &label, .label = {.fontFamily = m_document->monospace ? "monospace" : ""}}));
      label->setText(*markup, true);
      m_labels.push_back({label, "\n"});
    } else if (const auto* table = std::get_if<luciole::PreviewTable>(&block)) {
      addTable(*table);
    } else {
      addIllustration(std::get<std::shared_ptr<const LoadedImageFile>>(block));
    }
  }
  setPresentation(m_width, m_zoom);
}

void StructuredPreviewView::addFullText(std::string_view text) {
  // The renderer caps a label at 500 wrapped lines. Keep even one-character-wide wraps below that limit.
  while (!text.empty()) {
    const char* end = text.data();
    const char* lineEnd = nullptr;
    int lines = 0;
    for (int i = 0; i < 400 && end < text.data() + text.size() && lines < 80; ++i) {
      if (*end == '\n') {
        lineEnd = end + 1;
        ++lines;
      }
      end = g_utf8_next_char(end);
    }
    if (end != text.data() + text.size()) {
      if (lineEnd) {
        end = lineEnd;
      } else if (end[-1] == '\r' && *end == '\n') {
        ++end;
      }
    }
    auto part = text.substr(0, static_cast<std::size_t>(end - text.data()));
    text.remove_prefix(part.size());
    if (part.ends_with('\n')) {
      part.remove_suffix(part.ends_with("\r\n") ? 2 : 1);
    }
    SelectableLabel* label = nullptr;
    addChild(ui::selectableLabel({.out = &label, .label = {.fontFamily = "monospace"}}));
    label->setText(part.empty() ? " " : part);
    m_labels.push_back({label, ""});
  }
}

void StructuredPreviewView::addTable(const luciole::PreviewTable& table) {
  std::vector<float> widths;
  for (const auto& row : table.rows) {
    widths.resize(std::max(widths.size(), row.size()), 84.0F);
    for (std::size_t i = 0; i < row.size(); ++i) {
      const float width = 18.0F + 7.0F * static_cast<float>(g_utf8_strlen(row[i].c_str(), -1));
      widths[i] = std::clamp(width, widths[i], 220.0F);
    }
  }
  auto horizontal = ui::scrollView(
      {.orientation = ScrollOrientation::Horizontal,
       .viewportPaddingH = 0.0F,
       .viewportPaddingV = 0.0F,
       .fillWidth = true}
  );
  auto grid = ui::column({.align = FlexAlign::Stretch, .gap = 1.0F});
  for (std::size_t y = 0; y < table.rows.size(); ++y) {
    auto row = ui::row(
        {.align = FlexAlign::Start,
         .gap = Style::spaceSm,
         .padding = Style::spaceXs,
         .fill = colorSpecFromRole(
             y == 0      ? ColorRole::SurfaceContainerHighest
                 : y % 2 ? ColorRole::SurfaceContainerLow
                         : ColorRole::SurfaceContainer
         )}
    );
    for (std::size_t x = 0; x < widths.size(); ++x) {
      SelectableLabel* label = nullptr;
      row->addChild(
          ui::selectableLabel(
              {.out = &label, .label = {.fontWeight = y == 0 ? FontWeight::SemiBold : FontWeight::Normal}}
          )
      );
      if (x < table.rows[y].size()) {
        label->setText(table.rows[y][x]);
      }
      m_labels.push_back({label, x + 1 == widths.size() ? "\n" : "\t", widths[x]});
    }
    grid->addChild(std::move(row));
  }
  horizontal->content()->addChild(std::move(grid));
  addChild(std::move(horizontal));
}

void StructuredPreviewView::addIllustration(const std::shared_ptr<const LoadedImageFile>& image) {
  static std::atomic<std::uint64_t> nextArtwork = 0;
  auto icon = std::make_unique<luciole::FileIcon>(m_icons, 128.0F);
  icon->setPreparedImage(
      std::make_shared<const luciole::FileIconImage>(luciole::FileIconImage{
          .pixels = image,
          .path = {},
          .ready = true,
          .sourceKey = "preview-illustration:" + std::to_string(++nextArtwork),
          .revision = "rendered-v1"
      })
  );
  m_images.push_back({icon.get(), image.get()});
  addChild(ui::row({.justify = FlexJustify::Center}, std::move(icon)));
}

void StructuredPreviewView::setPresentation(float width, int zoom) {
  m_width = width;
  m_zoom = zoom;
  const auto scale = static_cast<float>(zoom) / 100.0F;
  for (const auto& [label, separator, columnWidth] : m_labels) {
    (void)separator;
    auto& content = label->label();
    content.setFontSize((m_fullText || m_document->monospace ? Style::fontSizeCaption : Style::fontSizeBody) * scale);
    const float wrap = columnWidth > 0 ? columnWidth * scale : width;
    content.setMaxWidth(wrap);
    if (columnWidth > 0) {
      content.setMinWidth(wrap);
    }
  }
  for (const auto& [icon, image] : m_images) {
    const auto sourceWidth = static_cast<float>(image->sourceWidth > 0 ? image->sourceWidth : image->width);
    const auto desired = std::clamp(sourceWidth * scale, 8.0F, width);
    icon->setIconSize(desired);
    icon->setPreviewHeight(desired * image->height / image->width);
  }
}

bool StructuredPreviewView::hasTextFocus() const {
  return std::ranges::any_of(m_labels, [](const Text& text) { return text.label->focused(); });
}

bool StructuredPreviewView::selectionKey(std::uint32_t sym, std::uint32_t modifiers) {
  if (modifiers != KeyMod::Ctrl || !hasTextFocus()) {
    return false;
  }
  if (sym == XKB_KEY_a || sym == XKB_KEY_A) {
    for (const auto& text : m_labels) {
      text.label->selectAll();
    }
    return true;
  }
  if (sym != XKB_KEY_c && sym != XKB_KEY_C) {
    return false;
  }
  if (std::ranges::all_of(m_labels, [](const Text& text) {
        return text.label->selectedText() == text.label->displayedText();
      })) {
    if (auto* clipboard = Input::textClipboard()) {
      if (m_fullText) {
        clipboard->setClipboardText(m_fullText->text);
        return true;
      }
      std::string copy;
      for (const auto& [label, separator, width] : m_labels) {
        (void)width;
        copy += label->displayedText();
        copy += separator;
      }
      clipboard->setClipboardText(std::move(copy));
    }
    return true;
  }
  return std::ranges::any_of(m_labels, [sym, modifiers](const Text& text) {
    return text.label->selectionKey(sym, modifiers);
  });
}
