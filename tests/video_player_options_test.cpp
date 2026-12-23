#include "app/page/video_player_options.h"
#include "test_check.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mpv/client.h>
#include <string>
#include <unistd.h>
#include <vector>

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

  using Options = std::vector<std::string>;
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

  // On a scaled display the player draws more pixels, so its controls take as many more to keep their size: the
  // scripts' own sizes...
  TEST_CHECK(
      luciole::playerScaleOptions(home, 1.25)
      == Options(
          {"uosc-scale=1.25", "uosc-scale_fullscreen=1.625", "thumbfast-max_width=250", "thumbfast-max_height=250"}
      )
  );
  // ...or the user's, read as the scripts read them: comments and other options do not count.
  std::filesystem::create_directory(home / "script-opts");
  std::ofstream(home / "script-opts/uosc.conf") << "#scale=9\ntime_precision=1\nscale=1.5\r\nscale_fullscreen=wide\n";
  std::ofstream(home / "script-opts/thumbfast.conf") << "max_height=161\nmax_width=256\n";
  TEST_CHECK(
      luciole::playerScaleOptions(home, 1.25)
      == Options(
          {"uosc-scale=1.875", "uosc-scale_fullscreen=1.625", "thumbfast-max_width=320", "thumbfast-max_height=201"}
      )
  );
  TEST_CHECK(
      luciole::playerScaleOptions(home, 1.0)
      == Options({"uosc-scale=1.5", "uosc-scale_fullscreen=1.3", "thumbfast-max_width=256", "thumbfast-max_height=161"})
  );
  // mpv adds them to its own before it starts and while it plays, and loses none.
  const auto scriptOptions = [&home](const Options& before, const char* after) {
    mpv_handle* player = mpv_create();
    TEST_CHECK(player != nullptr);
    luciole::setPlayerOptions(player, nullptr);
    mpv_set_option_string(player, "config-dir", home.c_str());
    mpv_set_option_string(player, "terminal", "no");
    luciole::addScriptOptions(player, before);
    TEST_CHECK(mpv_initialize(player) >= 0);
    const char* change[] = {"change-list", "script-opts", "append", after, nullptr};
    TEST_CHECK(after == nullptr || mpv_command(player, change) >= 0);
    const auto set = property(player, "script-opts");
    mpv_terminate_destroy(player);
    return set;
  };
  const auto own = scriptOptions({}, nullptr);
  const auto separator = own.empty() ? "" : ",";
  TEST_CHECK(
      scriptOptions({"uosc-scale=1.875", "thumbfast-max_width=320"}, nullptr)
      == own + separator + "uosc-scale=1.875,thumbfast-max_width=320"
  );
  const auto changed = scriptOptions({"uosc-scale=1.875", "thumbfast-max_width=320"}, "uosc-scale=1.5");
  TEST_CHECK(changed.contains("uosc-scale=1.5") && !changed.contains("1.875"));
  TEST_CHECK(changed.contains("thumbfast-max_width=320") && changed.contains(own));

  // The user's options are where mpv looks for them.
  ::setenv("HOME", "/home/user", 1);
  ::unsetenv("MPV_HOME");
  ::unsetenv("XDG_CONFIG_HOME");
  TEST_CHECK(luciole::playerConfigDir() == "/home/user/.config/mpv");
  ::setenv("XDG_CONFIG_HOME", "/config", 1);
  TEST_CHECK(luciole::playerConfigDir() == "/config/mpv");
  ::setenv("MPV_HOME", "/own", 1);
  TEST_CHECK(luciole::playerConfigDir() == "/own");
  std::filesystem::remove_all(home);
}
