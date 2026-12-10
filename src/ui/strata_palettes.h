#pragma once

#include "model/directory_options.h"
#include "ui/palette.h"

#include <array>
#include <expected>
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
  // Applies what `scheme` shows: the Strata palette whose id `light` or `dark` selects for its mode, otherwise
  // `desktop`, the colors.toml palette or its load error. A selected Strata palette needs nothing from colors.toml and
  // applies even when the file cannot be read; Auto then counts as Dark, as automaticColorScheme() does. Without one,
  // an unreadable file changes nothing and this returns false.
  bool applyColorScheme(
      ColorScheme scheme, const std::expected<Palette, std::string>& desktop, std::string_view light,
      std::string_view dark
  );
} // namespace luciole
