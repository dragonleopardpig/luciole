#include "thumbnails/strata_icons.h"

#include "core/files/resource_paths.h"
#include "fs/directory_entries.h"
#include "fs/file_icon_source.h"
#include "imaging/svg_rasterizer.h"
#include "render/text/glyph_registry.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <glib.h>
#include <nlohmann/json.hpp>
#include <span>
#include <string>
#include <unordered_map>

namespace {
  using Strings = std::unordered_map<std::string, std::string>;
  constexpr std::string_view kAssets = "icons/strata/";
  constexpr std::string_view kBrandPrefix = "strata-ctp-";

  nlohmann::json loadJson(std::string_view filename) {
    std::ifstream input(paths::assetPath(std::string(kAssets) + std::string(filename)));
    return nlohmann::json::parse(input, nullptr, false);
  }

  bool iconName(std::string_view name) {
    return name.starts_with("strata-")
        && std::ranges::all_of(name, [](char c) { return g_ascii_isalnum(c) || c == '-' || c == '_'; });
  }

  Strings strings(const nlohmann::json& input, bool iconIds = false) {
    Strings result;
    if (input.is_object()) {
      for (const auto& [key, value] : input.items()) {
        if (const auto* text = value.get_ptr<const std::string*>(); text && (!iconIds || iconName(*text))) {
          result.emplace(key, *text);
        }
      }
    }
    return result;
  }

  struct IconIndex {
    Strings names;
    Strings extensions;
    std::vector<std::array<std::string, 3>> patterns;
  };

  const IconIndex& iconIndex() {
    static const auto index = [] {
      const auto data = loadJson("associations.json");
      IconIndex result;
      if (data.is_object()) {
        result.names = strings(data.value("names", nlohmann::json{}), true);
        result.extensions = strings(data.value("extensions", nlohmann::json{}), true);
        const auto patterns = data.value("patterns", nlohmann::json{});
        for (const auto& pattern : patterns) {
          if (pattern.is_array()
              && pattern.size() == 3
              && std::ranges::all_of(pattern, [](const auto& part) { return part.is_string(); })
              && iconName(pattern[2].get_ref<const std::string&>())) {
            result.patterns.push_back(pattern.get<std::array<std::string, 3>>());
          }
        }
      }
      return result;
    }();
    return index;
  }

  std::string_view associatedIcon(std::string_view filename) {
    const auto& index = iconIndex();
    std::string lower(filename);
    std::ranges::transform(lower, lower.begin(), [](char c) { return g_ascii_tolower(c); });
    if (const auto name = index.names.find(lower); name != index.names.end()) {
      return name->second;
    }
    for (const auto& [prefix, suffix, icon] : index.patterns) {
      if (filename.starts_with(prefix) && filename.ends_with(suffix)) {
        return icon;
      }
    }
    for (auto dot = lower.find('.'); dot != std::string::npos; dot = lower.find('.', dot + 1)) {
      if (const auto extension = index.extensions.find(lower.substr(dot + 1)); extension != index.extensions.end()) {
        return extension->second;
      }
    }
    return {};
  }

  void replaceAll(std::string& source, std::string_view original, std::string_view replacement) {
    for (auto pos = source.find(original); pos != std::string::npos;
         pos = source.find(original, pos + replacement.size())) {
      source.replace(pos, original.size(), replacement);
    }
  }

  void scaleStrokeWidths(std::string& source, double weight) {
    constexpr std::string_view attribute = "stroke-width=\"";
    const auto endOfRoot = source.find('>');
    if (source.find(attribute) >= endOfRoot && source.starts_with("<svg ")) {
      // The brand assets normally inherit the SVG default width of 1 from the root.
      source.insert(5, "stroke-width=\"1\" ");
    }
    for (auto pos = source.find(attribute); pos != std::string::npos; pos = source.find(attribute, pos)) {
      pos += attribute.size();
      const auto end = source.find('"', pos);
      if (end == std::string::npos) {
        break;
      }
      double width = 0;
      const auto parsed = std::from_chars(source.data() + pos, source.data() + end, width);
      if (parsed.ec == std::errc{} && parsed.ptr == source.data() + end) {
        const auto scaled = std::format("{:.4f}", width * weight);
        source.replace(pos, end - pos, scaled);
        pos += scaled.size() + 1;
      } else {
        pos = end + 1;
      }
    }
  }

  std::string svgSource(std::string_view name) {
    const char* const folder = name.starts_with(kBrandPrefix) ? "catppuccin/" : "actions/";
    std::ifstream file(paths::assetPath(std::string(kAssets) + folder + std::string(name) + ".svg"), std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
  }

  std::optional<LoadedImageFile> rasterize(std::string_view source, int pixels) {
    if (source.empty()) {
      return std::nullopt;
    }
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(source.data());
    auto result = luciole::rasterizeSvg(std::span(bytes, source.size()), pixels, false, 512U * 512U);
    return result ? std::optional(std::move(*result)) : std::nullopt;
  }

  std::string accentHex(Color color) {
    const auto byte = [](float channel) {
      return static_cast<unsigned>(std::lround(std::clamp(channel, 0.0F, 1.0F) * 255));
    };
    return std::format("#{:02x}{:02x}{:02x}", byte(color.r), byte(color.g), byte(color.b));
  }
} // namespace

std::string_view luciole::strataPlaceIcon(const FileIconSource& source) {
  if (source.custom || !source.filePath.empty() || !source.desktopFile.empty() || source.names.empty()) {
    return {};
  }
  const auto& name = source.names.front();
  constexpr std::pair<std::string_view, std::string_view> places[] = {
      {"user-home", "strata-house"},
      {"user-desktop", "strata-monitor"},
      {"user-trash", "strata-trash"},
      {"folder-documents", "strata-file-text"},
      {"folder-download", "strata-download"},
      {"folder-music", "strata-music-2"},
      {"folder-pictures", "strata-image"},
      {"folder-videos", "strata-video"},
      {"folder-projects", "strata-folder"},
      {"drive-harddisk", "strata-hard-drive"},
      {"drive-removable-media", "strata-hard-drive"},
      {"drive-optical", "strata-disc"},
      {"network-workgroup", "strata-network"},
      {"network-server", "strata-network"},
      {"folder-remote", "strata-network"},
      {"inode-directory", "strata-folder"},
      {"folder", "strata-folder"},
  };
  for (const auto& [system, strata] : places) {
    if (name == system) {
      return strata;
    }
  }
  return {};
}

std::string_view luciole::strataFileIcon(const DirectoryEntry& entry) {
  const auto& source = iconSource(entry.icon);
  if (source.custom || !source.filePath.empty() || !source.desktopFile.empty()) {
    return {};
  }
  if (entry.linksToDirectory || entry.isFolderLink()) {
    const auto place = strataPlaceIcon(source);
    return place.empty() ? "strata-folder" : place;
  }
  if (entry.type != FileType::Regular && !entry.symlink) {
    return {};
  }
  if (const auto association = associatedIcon(entry.name); !association.empty()) {
    return association;
  }
  const auto mime = entry.contentType.value_or({});
  if (mime.starts_with("image/")) {
    return "strata-image";
  }
  if (mime.starts_with("audio/")) {
    return "strata-audio-lines";
  }
  if (mime.starts_with("video/")) {
    return "strata-video";
  }
  if (mime.contains("archive") || mime.contains("compressed") || mime.contains("zip")) {
    return "strata-file-archive";
  }
  if (mime.contains("spreadsheet")) {
    return "strata-file-spreadsheet";
  }
  if (mime.contains("presentation")) {
    return "strata-presentation";
  }
  if (mime.contains("executable") || mime.contains("package")) {
    return "strata-box";
  }
  return "strata-file-text";
}

std::optional<LoadedImageFile>
luciole::renderStrataIcon(std::string_view name, int pixels, int logicalSize, bool grid, const StrataIconStyle& style) {
  auto source = svgSource(name);
  const bool brand = name.starts_with(kBrandPrefix);
  const auto accent = accentHex(style.accent);
  if (brand) {
    static const auto palettes = [] {
      const auto data = loadJson("palettes.json");
      return data.is_object()
          ? std::array{strings(data.value("mocha", nlohmann::json{})), strings(data.value("latte", nlohmann::json{}))}
          : std::array<Strings, 2>{};
    }();
    for (const auto& [token, color] : palettes[style.light ? 1 : 0]) {
      replaceAll(source, "var(--vscode-ctp-" + token + ")", style.brandColors ? color : accent);
    }
  } else {
    for (const auto* original : {"#8bc9eb", "#22d3ee", "#2e3436"}) {
      replaceAll(source, original, accent);
    }
  }
  if (name == "strata-folder" || (brand && !style.brandColors)) {
    replaceAll(source, "fill=\"none\"", "fill=\"" + accent + "\" fill-opacity=\"0.15\"");
  }
  const double weight = (grid ? 0.5 : 1.0) * std::pow(64.0 / std::max(64, logicalSize), 0.35);
  scaleStrokeWidths(source, weight * (brand && grid ? 4.0 / 3.0 : 1.0));
  if ((!brand || !style.brandColors) && style.accent.a < 1.0F && source.starts_with("<svg ")) {
    source.insert(5, std::format(R"(opacity="{:.4f}" )", style.accent.a));
  }
  return rasterize(source, pixels);
}

std::function<std::optional<LoadedImageFile>(char32_t, int)> luciole::strataGlyphArtwork() {
  static const auto glyphs = [] {
    std::unordered_map<char32_t, std::string> result;
    const auto folder = paths::assetPath(std::string(kAssets) + "actions");
    std::error_code error;
    for (auto item = std::filesystem::directory_iterator(folder, error);
         !error && item != std::filesystem::directory_iterator{}; item.increment(error)) {
      const auto name = item->path().stem().string();
      if (item->path().extension() == ".svg" && iconName(name)) {
        const std::string_view glyph = std::string_view(name).substr(7);
        if (GlyphRegistry::contains(glyph)) {
          result.emplace(GlyphRegistry::lookup(glyph), svgSource(name));
        }
      }
    }
    constexpr std::pair<std::string_view, std::string_view> aliases[] = {
        {"home", "house"},
        {"layout-sidebar", "panel-left-symbolic"},
        {"layout-sidebar-right", "panel-right-close"},
        {"layout-grid", "icons"},
        {"layout-columns", "columns"},
        {"device-desktop", "monitor"},
        {"arrow-back-up", "undo-2"},
        {"file-description", "file-text"},
        {"photo", "image"},
        {"adjustments-horizontal", "sliders-horizontal"},
        {"filter", "funnel"},
        {"pinned", "pin"},
        {"player-play", "play"},
        {"player-pause", "pause"},
        {"alert-triangle", "triangle-alert"},
        {"sort-ascending", "arrow-down-wide-narrow"},
        {"sort-descending", "arrow-up-narrow-wide"},
        {"zoom-in", "plus"},
        {"zoom-out", "minus"},
        {"paint", "palette"},
    };
    for (const auto& [glyph, filename] : aliases) {
      if (GlyphRegistry::contains(glyph)) {
        if (auto source = svgSource("strata-" + std::string(filename)); !source.empty()) {
          result.insert_or_assign(GlyphRegistry::lookup(glyph), std::move(source));
        }
      }
    }
    return result;
  }();
  return [](char32_t codepoint, int pixels) {
    const auto found = glyphs.find(codepoint);
    return found == glyphs.end() ? std::nullopt : rasterize(found->second, pixels);
  };
}
