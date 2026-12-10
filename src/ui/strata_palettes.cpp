#include "ui/strata_palettes.h"

#include "core/files/resource_paths.h"
#include "render/core/color.h"
#include "ui/palette_file.h"

#include <algorithm>
#include <array>
#include <fstream>
#include <iterator>
#include <optional>
#include <toml++/toml.hpp>
#include <utility>

namespace {
  const luciole::StrataPalette* g_activeStrataPalette = nullptr;

  float contrast(Color foreground, Color background) {
    const float a = relativeLuminance(foreground), b = relativeLuminance(background);
    return (std::max(a, b) + 0.05F) / (std::min(a, b) + 0.05F);
  }

  Color withContrast(Color color, Color against, Color fallback, float minimum) {
    if (contrast(color, against) >= minimum) {
      return color;
    }
    float low = 0.0F, high = 1.0F;
    for (int i = 0; i < 12; ++i) {
      const float midpoint = (low + high) / 2.0F;
      if (contrast(lerpColor(color, fallback, midpoint), against) >= minimum) {
        high = midpoint;
      } else {
        low = midpoint;
      }
    }
    return lerpColor(color, fallback, high);
  }

  Color ink(Color foreground, Color background, float minimum = 4.5F) {
    return withContrast(foreground, background, readableTextColorForBackground(background), minimum);
  }

  std::optional<luciole::StrataPalette> convert(const toml::table& entry) {
    const auto id = entry["id"].value<std::string>(), name = entry["name"].value<std::string>();
    if (!id || id->empty() || !name || name->empty()) {
      return {};
    }
    Color background{}, surface{}, text{}, dimText{}, accent{}, danger{}, highlight{}, border{}, secondary{},
        tertiary{}, syntaxString{}, syntaxPreprocessor{};
    const std::array fields{
        std::pair{"background", &background},
        std::pair{"surface", &surface},
        std::pair{"text", &text},
        std::pair{"dim_text", &dimText},
        std::pair{"accent", &accent},
        std::pair{"danger", &danger},
        std::pair{"highlight", &highlight},
        std::pair{"border", &border},
        std::pair{"syntax_type", &secondary},
        std::pair{"syntax_keyword", &tertiary},
        std::pair{"syntax_string", &syntaxString},
        std::pair{"syntax_preprocessor", &syntaxPreprocessor}
    };
    for (const auto& [key, color] : fields) {
      const auto value = entry[key].value<std::string_view>();
      if (!value || !tryParseHexColor(*value, *color) || color->a != 1.0F) {
        return {};
      }
    }

    const auto mode = relativeLuminance(background) > 0.179F ? luciole::ColorScheme::Light : luciole::ColorScheme::Dark;
    Palette colors = luciole::defaultPalette(mode);
    colors.surface = background;
    colors.onSurface = ink(text, background);
    // Strata highlights are sometimes strong enough to need their own ink. Luciole shares ink across raised surfaces.
    colors.surfaceContainer = withContrast(surface, colors.onSurface, background, 4.5F);
    colors.surfaceContainerHighest = withContrast(highlight, colors.onSurface, background, 4.5F);
    colors.surfaceContainerLow = lerpColor(background, colors.surfaceContainer, 0.5F);
    colors.surfaceContainerHigh = lerpColor(colors.surfaceContainer, colors.surfaceContainerHighest, 0.5F);
    colors.outlineVariant = border;
    colors.onSurfaceVariant = ink(ink(dimText, background), colors.surfaceContainer, 3.0F);
    const auto tone = [&](Color original, Color& color, Color& onColor, Color& container, Color& onContainer) {
      color = ink(original, background, 3.0F);
      onColor = ink(text, color);
      container = lerpColor(background, color, 0.25F);
      onContainer = ink(text, container);
    };
    tone(accent, colors.primary, colors.onPrimary, colors.primaryContainer, colors.onPrimaryContainer);
    tone(secondary, colors.secondary, colors.onSecondary, colors.secondaryContainer, colors.onSecondaryContainer);
    tone(tertiary, colors.tertiary, colors.onTertiary, colors.tertiaryContainer, colors.onTertiaryContainer);
    tone(danger, colors.error, colors.onError, colors.errorContainer, colors.onErrorContainer);
    colors.hover = colors.primary;
    colors.onHover = colors.onPrimary;
    const std::array ansi{background, danger, syntaxString, secondary, accent, tertiary, syntaxPreprocessor, text,
                          border,     danger, syntaxString, secondary, accent, tertiary, syntaxPreprocessor, text};
    return luciole::StrataPalette{.id = "strata-" + *id, .name = *name, .mode = mode, .colors = colors, .ansi = ansi};
  }
} // namespace

std::vector<luciole::StrataPalette> luciole::parseStrataPalettes(std::string_view text) {
  toml::table table;
  try {
    table = toml::parse(text);
  } catch (const toml::parse_error&) {
    return {};
  }
  std::vector<StrataPalette> result;
  if (const auto* themes = table["themes"].as_array()) {
    result.reserve(themes->size());
    for (const auto& theme : *themes) {
      if (const auto* entry = theme.as_table()) {
        if (auto palette = convert(*entry)) {
          result.push_back(std::move(*palette));
        }
      }
    }
  }
  std::ranges::sort(result, {}, &StrataPalette::name);
  return result;
}

const std::vector<luciole::StrataPalette>& luciole::strataPalettes() {
  static const auto palettes = [] {
    std::ifstream file(paths::assetPath("palettes/strata/catalog.toml"), std::ios::binary);
    const std::string source{std::istreambuf_iterator<char>(file), {}};
    return parseStrataPalettes(source);
  }();
  return palettes;
}

const luciole::StrataPalette* luciole::activeStrataPalette() { return g_activeStrataPalette; }

void luciole::applyStrataPalette(const StrataPalette* theme, const Palette& desktop) {
  const auto& colors = theme ? theme->colors : desktop;
  const bool onlyTerminalChanged = g_activeStrataPalette != theme && palette == colors;
  g_activeStrataPalette = theme;
  setPalette(colors);
  if (onlyTerminalChanged) {
    paletteChanged().emit();
  }
}

bool luciole::applyColorScheme(
    ColorScheme scheme, const std::expected<Palette, std::string>& desktop, std::string_view light,
    std::string_view dark
) {
  const auto mode = scheme != ColorScheme::Auto ? scheme : desktop ? paletteMode(*desktop) : ColorScheme::Dark;
  const auto selected = mode == ColorScheme::Light ? light : dark;
  const auto& choices = strataPalettes();
  const auto found = selected.empty()
      ? choices.end()
      : std::ranges::find_if(choices, [&](const auto& choice) { return choice.id == selected && choice.mode == mode; });
  const StrataPalette* chosen = found != choices.end() ? &*found : nullptr;
  if (chosen == nullptr && !desktop) {
    return false;
  }
  applyStrataPalette(chosen, chosen ? chosen->colors : *desktop);
  return true;
}
