#include "render/core/color.h"
#include "test_check.h"
#include "ui/palette_file.h"
#include "ui/strata_palettes.h"

#include <algorithm>
#include <expected>
#include <print>
#include <set>
#include <string_view>

namespace {
  using luciole::ColorScheme;
  using luciole::defaultPalette;
  using luciole::parsePalette;

  constexpr std::string_view kBothSchemes = "[colors]\nsurface = \"#101010\"\n"
                                            "[dark]\nsurface = \"#202020\"\n"
                                            "[light]\nsurface = \"#e0e0e0\"\n";
  constexpr std::string_view kColorsOnly = "[colors]\nsurface = \"#101010\"\n";

  void testSchemeTables() {
    for (const auto& [scheme, surface] :
         {std::pair{ColorScheme::Auto, "#101010"}, {ColorScheme::Dark, "#202020"}, {ColorScheme::Light, "#e0e0e0"}}) {
      const auto palette = parsePalette(kBothSchemes, "test", scheme);
      TEST_CHECK(palette && palette->surface == hex(surface));
      TEST_CHECK(palette->primary == defaultPalette(scheme).primary);
    }
  }

  void testColorsOnlyFile() {
    const auto automatic = parsePalette(kColorsOnly, "test", ColorScheme::Auto);
    TEST_CHECK(automatic && automatic->surface == hex("#101010"));
    const auto dark = parsePalette(kColorsOnly, "test", ColorScheme::Dark);
    TEST_CHECK(dark && *dark == defaultPalette(ColorScheme::Dark));
    const auto light = parsePalette(kColorsOnly, "test", ColorScheme::Light);
    TEST_CHECK(light && *light == defaultPalette(ColorScheme::Light));
    TEST_CHECK(defaultPalette(ColorScheme::Light) != defaultPalette(ColorScheme::Dark));
  }

  void testErrors() {
    TEST_CHECK(!parsePalette("[dark]\nsurface = \"#000000\"\n", "test", ColorScheme::Auto));
    TEST_CHECK(!parsePalette("[light]\nsurface = \"blue\"\n", "test", ColorScheme::Light));
  }

  void testStrataCatalog() {
    constexpr auto catalog = R"TOML(
[[themes]]
id = "blue-night"
name = "Blue Night"
background = "#101018"
surface = "#20202c"
text = "#dadbe3"
dim_text = "#333344"
accent = "#79a5ff"
danger = "#ff5656"
highlight = "#2e3141"
border = "#404052"
syntax_type = "#7fc2aa"
syntax_keyword = "#ea94fc"
syntax_string = "#95d28a"
syntax_preprocessor = "#9cbae9"
[[themes]]
id = "incomplete"
name = "Incomplete"
background = "#ffffff"
)TOML";
    const auto themes = luciole::parseStrataPalettes(catalog);
    TEST_CHECK(themes.size() == 1);
    const auto& theme = themes.front();
    TEST_CHECK(theme.id == "strata-blue-night" && theme.name == "Blue Night" && theme.mode == ColorScheme::Dark);
    TEST_CHECK(theme.colors.surface == hex("#101018") && theme.colors.primary == hex("#79a5ff"));
    TEST_CHECK(theme.colors.onSurfaceVariant != hex("#333344"));
    TEST_CHECK(theme.ansi[2] == hex("#95d28a") && theme.ansi[10] == theme.ansi[2]);
    TEST_CHECK(luciole::parseStrataPalettes("invalid [[").empty());

    const auto& bundled = luciole::strataPalettes();
    TEST_CHECK(bundled.size() == 95);
    std::set<std::string> ids;
    for (const auto& entry : bundled) {
      TEST_CHECK(ids.insert(entry.id).second);
      const auto ink = relativeLuminance(entry.colors.onSurface);
      for (const auto panel :
           {entry.colors.surface, entry.colors.surfaceContainer, entry.colors.surfaceContainerHighest}) {
        const auto fill = relativeLuminance(panel);
        TEST_CHECK((std::max(ink, fill) + 0.05F) / (std::min(ink, fill) + 0.05F) >= 4.499F);
      }
    }
    const auto light = std::ranges::find(bundled, "strata-catppuccin-latte", &luciole::StrataPalette::id);
    const auto dark = std::ranges::find(bundled, "strata-tokyo-night", &luciole::StrataPalette::id);
    TEST_CHECK(light != bundled.end() && light->mode == ColorScheme::Light && light->colors.surface == hex("#eff1f5"));
    TEST_CHECK(dark != bundled.end() && dark->mode == ColorScheme::Dark && dark->colors.surface == hex("#16161e"));
  }

  // What the palette watcher applies. A Strata palette chosen for the scheme needs nothing from colors.toml, so it
  // applies even when the file cannot be read; Automatic then counts as Dark.
  void testSchemeWithUnreadableFile() {
    using luciole::activeStrataPalette;
    using luciole::applyColorScheme;
    const std::expected<Palette, std::string> broken = std::unexpected(std::string("colors.toml:1: invalid"));
    const auto& bundled = luciole::strataPalettes();
    const auto latte = std::ranges::find(bundled, "strata-catppuccin-latte", &luciole::StrataPalette::id);
    const auto tokyo = std::ranges::find(bundled, "strata-tokyo-night", &luciole::StrataPalette::id);
    TEST_CHECK(latte != bundled.end() && tokyo != bundled.end());
    TEST_CHECK(applyColorScheme(ColorScheme::Light, broken, latte->id, tokyo->id));
    TEST_CHECK(activeStrataPalette() == &*latte && palette == latte->colors);
    TEST_CHECK(applyColorScheme(ColorScheme::Dark, broken, latte->id, tokyo->id));
    TEST_CHECK(activeStrataPalette() == &*tokyo && palette == tokyo->colors);
    TEST_CHECK(applyColorScheme(ColorScheme::Light, broken, latte->id, ""));
    TEST_CHECK(applyColorScheme(ColorScheme::Auto, broken, latte->id, tokyo->id));
    TEST_CHECK(activeStrataPalette() == &*tokyo && palette == tokyo->colors);
    // Without a Strata palette for the mode, an unreadable file leaves the colors on screen.
    TEST_CHECK(!applyColorScheme(ColorScheme::Light, broken, "", tokyo->id));
    TEST_CHECK(!applyColorScheme(ColorScheme::Dark, broken, "", latte->id));
    TEST_CHECK(activeStrataPalette() == &*tokyo && palette == tokyo->colors);
    // A readable file: the desktop palette, or the Strata palette chosen for its mode.
    const auto light = defaultPalette(ColorScheme::Light);
    TEST_CHECK(applyColorScheme(ColorScheme::Light, light, "", tokyo->id));
    TEST_CHECK(activeStrataPalette() == nullptr && palette == light);
    TEST_CHECK(applyColorScheme(ColorScheme::Auto, light, latte->id, tokyo->id));
    TEST_CHECK(activeStrataPalette() == &*latte && palette == latte->colors);
    TEST_CHECK(applyColorScheme(ColorScheme::Auto, defaultPalette(ColorScheme::Dark), latte->id, ""));
    TEST_CHECK(activeStrataPalette() == nullptr && palette == defaultPalette(ColorScheme::Dark));
  }

  // The toolbar theme button: all three schemes in turn, the first click from Automatic always changing the colors.
  void testThemeButtonCycle() {
    using luciole::nextColorScheme;
    for (const auto automatic : {ColorScheme::Dark, ColorScheme::Light}) {
      const auto other = automatic == ColorScheme::Dark ? ColorScheme::Light : ColorScheme::Dark;
      TEST_CHECK(nextColorScheme(ColorScheme::Auto, automatic) == other);
      TEST_CHECK(nextColorScheme(other, automatic) == automatic);
      TEST_CHECK(nextColorScheme(automatic, automatic) == ColorScheme::Auto);
    }
    // Every scheme is reached from Automatic in three clicks, and the third returns to it.
    std::set<ColorScheme> seen;
    auto scheme = ColorScheme::Auto;
    for (int click = 0; click < 3; ++click) {
      scheme = nextColorScheme(scheme, ColorScheme::Dark);
      seen.insert(scheme);
    }
    TEST_CHECK(scheme == ColorScheme::Auto && seen.size() == 3);
    TEST_CHECK(luciole::paletteMode(defaultPalette(ColorScheme::Light)) == ColorScheme::Light);
    TEST_CHECK(luciole::paletteMode(defaultPalette(ColorScheme::Dark)) == ColorScheme::Dark);
  }
} // namespace

int main() {
  testThemeButtonCycle();
  testSchemeTables();
  testColorsOnlyFile();
  testErrors();
  testStrataCatalog();
  testSchemeWithUnreadableFile();
  std::println("palette file checks passed");
  return 0;
}
