#include "app/page/video_player_options.h"

#include <mpv/client.h>

void luciole::setPlayerOptions(mpv_handle* player, const char* scripts) {
  // libmpv normally ignores the desktop player's config and keyboard bindings.
  mpv_set_option_string(player, "config", "yes");
  mpv_set_option_string(player, "input-default-bindings", "yes");
  mpv_set_option_string(player, "input-cursor", "yes");
  mpv_set_option_string(player, "vo", "libmpv");
  mpv_set_option_string(player, "idle", "yes");
  mpv_set_option_string(player, "keep-open", "yes");
  mpv_set_option_string(player, "loop-file", "inf");
  mpv_set_option_string(player, "screenshot-dir", "~~desktop/");
  // Avoid multi-pass scaling artifacts on GLES when switching preview sizes.
  mpv_set_option_string(player, "scale", "bicubic_fast");
  mpv_set_option_string(player, "dscale", "bilinear");
  mpv_set_option_string(player, "cscale", "bilinear");
  if (scripts != nullptr) {
    mpv_set_option_string(player, "scripts", scripts);
    mpv_set_option_string(player, "osc", "no");
  } else {
    mpv_set_option_string(player, "osc", "yes");
  }
}

void luciole::keepPlayerEmbedded(mpv_handle* player) {
  // Options set before mpv_initialize lose to the config files it reads: a vo=gpu-next in mpv.conf would open mpv's
  // own window. The pane draws only through libmpv, and no window is forced.
  mpv_set_property_string(player, "vo", "libmpv");
  mpv_set_property_string(player, "force-window", "no");
}
