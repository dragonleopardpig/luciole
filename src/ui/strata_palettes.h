#pragma once

#include "model/directory_options.h"
#include "ui/palette.h"

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace luciole {
  struct StrataPalette {
    std::string id;
    std::string name;
    ColorScheme mode;
    Palette colors;
    std::array<Color, 16> ansi;
  };

  // Only the bundled catalog is selectable. The identifiers in settings are never opened as paths.
  const std::vector<StrataPalette>& strataPalettes();
  std::vector<StrataPalette> parseStrataPalettes(std::string_view text);
  const StrataPalette* activeStrataPalette();
  // The selected entry, when present, comes from strataPalettes(). Both calls run on the main thread.
  void applyStrataPalette(const StrataPalette* theme, const Palette& desktop);
} // namespace luciole
