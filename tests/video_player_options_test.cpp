#include "app/page/video_player_options.h"
#include "test_check.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mpv/client.h>
#include <string>
#include <unistd.h>

// The preview pane's player reads the user's mpv.conf (their keys, scripts and looping), which mpv applies during
// mpv_initialize over the options set before it. A vo there must not take the video out of the pane.
namespace {
  std::string property(mpv_handle* player, const char* name) {
    char* value = mpv_get_property_string(player, name);
    std::string result = value ? value : "";
    mpv_free(value);
    return result;
  }

  // A player as the pane makes one, reading `conf` as the user's mpv.conf; `keep` applies the after-init options.
  std::string playerVo(const std::filesystem::path& home, const std::string& conf, bool keep) {
    std::ofstream(home / "mpv.conf") << conf;
    mpv_handle* player = mpv_create();
    TEST_CHECK(player != nullptr);
    luciole::setPlayerOptions(player, nullptr);
    mpv_set_option_string(player, "config-dir", home.c_str());
    mpv_set_option_string(player, "ao", "null");
    mpv_set_option_string(player, "terminal", "no");
    TEST_CHECK(mpv_initialize(player) >= 0);
    if (keep) {
      luciole::keepPlayerEmbedded(player);
    }
    auto vo = property(player, "vo");
    mpv_terminate_destroy(player);
    return vo;
  }
} // namespace

int main() {
  // No player window may reach the desktop the tests run on.
  ::unsetenv("WAYLAND_DISPLAY");
  ::unsetenv("DISPLAY");
  char pattern[] = "/tmp/luciole-mpv-options-XXXXXX";
  const char* made = ::mkdtemp(pattern);
  TEST_CHECK(made != nullptr);
  const std::filesystem::path home(made);
  // No vo in mpv.conf: the pane's libmpv stays.
  TEST_CHECK(playerVo(home, "keep-open=yes\n", true) == "libmpv");
  // mpv.conf's vo wins over the option set before mpv_initialize...
  TEST_CHECK(playerVo(home, "vo=gpu-next\n", false) == "gpu-next");
  // ...and the pane sets it back before anything plays.
  TEST_CHECK(playerVo(home, "vo=gpu-next\n", true) == "libmpv");
  std::filesystem::remove_all(home);
}
