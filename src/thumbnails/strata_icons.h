#pragma once

#include "render/core/color.h"
#include "render/core/image_decoder.h"

#include <functional>
#include <optional>
#include <string_view>

namespace luciole {
  struct DirectoryEntry;
  struct FileIconSource;

  struct StrataIconStyle {
    Color accent;
    bool light = false;
    bool brandColors = true;
    bool operator==(const StrataIconStyle&) const = default;
  };

  std::string_view strataFileIcon(const DirectoryEntry& entry);
  std::string_view strataPlaceIcon(const FileIconSource& source);
  std::optional<LoadedImageFile>
  renderStrataIcon(std::string_view name, int pixels, int logicalSize, bool grid, const StrataIconStyle& style);
  std::function<std::optional<LoadedImageFile>(char32_t, int)> strataGlyphArtwork();
} // namespace luciole
