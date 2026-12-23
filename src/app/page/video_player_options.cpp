#include "app/page/video_player_options.h"

#include "fs/posix_fd.h"
#include "util/string_utils.h"

#include <cmath>
#include <cstdlib>
#include <format>
#include <fstream>
#include <mpv/client.h>
#include <string_view>
#include <sys/mman.h>
#include <unistd.h>

namespace {
  struct ScriptSize {
    std::string_view script;
    std::string_view name;
    double value;
    bool whole; // thumbfast counts whole pixels.
  };
  // The scripts' own values, used where the user sets none.
  constexpr ScriptSize kScriptSizes[] = {
      {"uosc", "scale", 1.0, false},
      {"uosc", "scale_fullscreen", 1.3, false},
      {"thumbfast", "max_width", 200.0, true},
      {"thumbfast", "max_height", 200.0, true},
  };

  double userSize(const std::filesystem::path& config, const ScriptSize& size) {
    std::ifstream file(config / "script-opts" / std::format("{}.conf", size.script));
    double value = size.value;
    for (std::string line; std::getline(file, line);) {
      const auto equals = line.find('=');
      if (equals != std::string::npos && std::string_view(line).substr(0, equals) == size.name) {
        value = StringUtils::parseDotDecimal<double>(std::string_view(line).substr(equals + 1)).value_or(value);
      }
    }
    return value;
  }
} // namespace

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

std::filesystem::path luciole::playerConfigDir() {
  const auto folder = [](const char* variable) {
    const char* value = std::getenv(variable);
    return std::filesystem::path(value ? value : "");
  };
  if (auto own = folder("MPV_HOME"); !own.empty()) {
    return own;
  }
  const auto config = folder("XDG_CONFIG_HOME");
  return (config.empty() ? folder("HOME") / ".config" : config) / "mpv";
}

std::vector<std::string> luciole::playerScaleOptions(const std::filesystem::path& config, double scale) {
  std::vector<std::string> options;
  for (const auto& size : kScriptSizes) {
    const double scaled = userSize(config, size) * scale;
    options.push_back(std::format("{}-{}={:g}", size.script, size.name, size.whole ? std::round(scaled) : scaled));
  }
  return options;
}

void luciole::addScriptOptions(mpv_handle* player, const std::vector<std::string>& options) {
  // Only a config file or a running player can add to a list, and a script reads its options once, as it starts.
  std::string text;
  for (const auto& option : options) {
    text += std::format("script-opts-append={}\n", option);
  }
  const Fd config(::memfd_create("luciole-mpv-options", MFD_CLOEXEC));
  if (config.valid() && ::pwrite(config.get(), text.data(), text.size(), 0) == static_cast<ssize_t>(text.size())) {
    mpv_load_config_file(player, std::format("/proc/self/fd/{}", config.get()).c_str());
  }
}
