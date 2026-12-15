#pragma once

using mpv_handle = struct mpv_handle;

namespace luciole {
  // The preview pane's player, before mpv_initialize: the desktop player's config and bindings, drawn through libmpv.
  // `scripts` (LUCIOLE_MPV_SCRIPTS) replaces mpv's own OSC; null keeps it.
  void setPlayerOptions(mpv_handle* player, const char* scripts);
  // After mpv_initialize, which reads the user's mpv.conf over the options above: what the pane needs to draw.
  void keepPlayerEmbedded(mpv_handle* player);
} // namespace luciole
