#pragma once

#include <filesystem>
#include <string>
#include <vector>

using mpv_handle = struct mpv_handle;

namespace luciole {
  // The preview pane's player, before mpv_initialize: the desktop player's config and bindings, drawn through libmpv.
  // `scripts` (LUCIOLE_MPV_SCRIPTS) replaces mpv's own OSC; null keeps it.
  void setPlayerOptions(mpv_handle* player, const char* scripts);
  // After mpv_initialize, which reads the user's mpv.conf over the options above: what the pane needs to draw.
  void keepPlayerEmbedded(mpv_handle* player);
  // mpv's own config folder, where the user's script-opts are.
  std::filesystem::path playerConfigDir();
  // uosc and thumbfast size their controls in the player's pixels and learn a display's scale from mpv's window, which
  // the pane has not. These script-opts (`name=value`) are the user's sizes, or the scripts' own, times `scale`.
  std::vector<std::string> playerScaleOptions(const std::filesystem::path& config, double scale);
  // Before mpv_initialize: adds script-opts to the ones mpv starts with. Setting the list itself would drop those.
  void addScriptOptions(mpv_handle* player, const std::vector<std::string>& options);
} // namespace luciole
