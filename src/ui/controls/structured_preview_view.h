#pragma once

#include "thumbnails/structured_preview.h"
#include "ui/controls/flex.h"

class Label;
class SelectableLabel;
namespace luciole {
  class FileIcon;
  class FileIconCache;
  struct PreviewTextPage;
} // namespace luciole

class StructuredPreviewView final : public Flex {
public:
  explicit StructuredPreviewView(luciole::FileIconCache& icons);
  void setDocument(
      std::shared_ptr<const luciole::StructuredPreview> document,
      std::shared_ptr<const luciole::PreviewTextPage> fullText = {}
  );
  void setPresentation(float width, int zoom);
  bool hasTextFocus() const;
  bool selectionKey(std::uint32_t sym, std::uint32_t modifiers);

private:
  struct Text {
    SelectableLabel* label;
    std::string_view separator;
    float columnWidth = 0.0F;
    // A list item's or quote's: how far in it stands, and what a copy of the whole preview writes before it.
    float indent = 0.0F;
    std::string prefix = {}; // NOLINT(readability-redundant-member-init)
  };
  // The room beside a paragraph in a list or quote: for a quote, its bar; for the innermost list, the item's marker.
  struct Gutter {
    Flex* cell;
    Label* marker;
    float width;
    float inset;
  };
  struct Illustration {
    luciole::FileIcon* icon;
    const LoadedImageFile* image;
  };
  void addFullText(std::string_view text);
  void addTable(const luciole::PreviewTable& table);
  void addIllustration(const std::shared_ptr<const LoadedImageFile>& image);
  void addItem(const luciole::PreviewItem& item);
  luciole::FileIconCache& m_icons;
  std::shared_ptr<const luciole::StructuredPreview> m_document;
  std::shared_ptr<const luciole::PreviewTextPage> m_fullText;
  std::vector<Text> m_labels;
  std::vector<Illustration> m_images;
  std::vector<Gutter> m_gutters;
  // The items of a tight list stand closer together than the preview's blocks: they share this column.
  Flex* m_items = nullptr;
  float m_width = 40.0F;
  int m_zoom = 100;
};
