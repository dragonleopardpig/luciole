#pragma once

#include "thumbnails/structured_preview.h"
#include "ui/controls/flex.h"

class SelectableLabel;
namespace luciole {
  class FileIcon;
  class FileIconCache;
} // namespace luciole

class StructuredPreviewView final : public Flex {
public:
  explicit StructuredPreviewView(luciole::FileIconCache& icons);
  void setDocument(std::shared_ptr<const luciole::StructuredPreview> document);
  void setPresentation(float width, int zoom);
  bool hasTextFocus() const;
  bool selectionKey(std::uint32_t sym, std::uint32_t modifiers);

private:
  struct Text {
    SelectableLabel* label;
    std::string_view separator;
    float columnWidth = 0.0F;
  };
  struct Illustration {
    luciole::FileIcon* icon;
    const LoadedImageFile* image;
  };
  void addTable(const luciole::PreviewTable& table);
  void addIllustration(const std::shared_ptr<const LoadedImageFile>& image);
  luciole::FileIconCache& m_icons;
  std::shared_ptr<const luciole::StructuredPreview> m_document;
  std::vector<Text> m_labels;
  std::vector<Illustration> m_images;
  float m_width = 40.0F;
  int m_zoom = 100;
};
