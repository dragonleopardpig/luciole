#include "app/page/video_subtitles.h"
#include "test_check.h"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mpv/client.h>
#include <string>
#include <unistd.h>
#include <utility>

// The video menu's Subtitles tick follows a real player, and choosing it turns the subtitles off and on.
namespace {
  using luciole::VideoSubtitles;

  std::string property(mpv_handle* player, const char* name) {
    char* value = mpv_get_property_string(player, name);
    std::string result = value ? value : "";
    mpv_free(value);
    return result;
  }

  // Hands the player's events to `subtitles` until `ready` with none left. A property read here is newer than its
  // event, and the player reports two quick changes as one, so the next step must not overtake the event.
  bool wait(mpv_handle* player, VideoSubtitles& subtitles, const std::function<bool()>& ready) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (std::chrono::steady_clock::now() < end) {
      const mpv_event* event = mpv_wait_event(player, 0.05);
      subtitles.event(*event);
      if (event->event_id == MPV_EVENT_NONE && ready()) {
        return true;
      }
    }
    return false;
  }
} // namespace

int main() {
  // No player window may reach the desktop the tests run on.
  ::unsetenv("WAYLAND_DISPLAY");
  ::unsetenv("DISPLAY");
  char pattern[] = "/tmp/luciole-subtitles-XXXXXX";
  const char* made = ::mkdtemp(pattern);
  TEST_CHECK(made != nullptr);
  const std::filesystem::path home(made);
  const auto words = (home / "words.srt").string();
  std::ofstream(words) << "1\n00:00:00,000 --> 00:00:09,000\nHello\n";

  mpv_handle* player = mpv_create();
  TEST_CHECK(player != nullptr);
  for (const auto& [name, value] :
       {std::pair{"vo", "null"},
        {"ao", "null"},
        {"terminal", "no"},
        {"idle", "yes"},
        {"pause", "yes"},
        {"config", "no"},
        {"sub-auto", "no"}}) {
    TEST_CHECK(mpv_set_option_string(player, name, value) >= 0);
  }
  TEST_CHECK(mpv_initialize(player) >= 0);
  VideoSubtitles subtitles;
  subtitles.observe(player);
  const auto load = [player] {
    const char* command[] = {"loadfile", "av://lavfi:color=size=64x64:rate=10:duration=9", nullptr};
    TEST_CHECK(mpv_command(player, command) >= 0);
  };
  const auto add = [&](const char* flag) {
    const char* command[] = {"sub-add", words.c_str(), flag, nullptr};
    TEST_CHECK(mpv_command(player, command) >= 0);
  };
  const auto expect = [&](bool shown, const char* sid) {
    TEST_CHECK(wait(player, subtitles, [&] { return subtitles.shown() == shown && property(player, "sid") == sid; }));
  };

  // A film without subtitles: the entry is greyed.
  load();
  TEST_CHECK(wait(player, subtitles, [&] { return property(player, "track-list/count") == "1"; }));
  expect(false, "no");
  TEST_CHECK(!subtitles.available());
  // One with subtitles that are not on yet: turning on takes the first.
  add("auto");
  add("auto");
  TEST_CHECK(wait(player, subtitles, [&] { return subtitles.available(); }));
  expect(false, "no");
  subtitles.toggle(player);
  expect(true, "1");
  // Off hides them, on shows them again.
  subtitles.toggle(player);
  expect(false, "1");
  subtitles.toggle(player);
  expect(true, "1");
  // Another track, then none, chosen in the player's own list: on brings back the one last seen.
  TEST_CHECK(mpv_set_property_string(player, "sid", "2") >= 0);
  expect(true, "2");
  TEST_CHECK(mpv_set_property_string(player, "sid", "no") >= 0);
  expect(false, "no");
  subtitles.toggle(player);
  expect(true, "2");
  // Hidden and none chosen at once.
  TEST_CHECK(mpv_set_property_string(player, "sub-visibility", "no") >= 0);
  TEST_CHECK(mpv_set_property_string(player, "sid", "no") >= 0);
  expect(false, "no");
  subtitles.toggle(player);
  expect(true, "2");
  // The next film has its own tracks.
  load();
  TEST_CHECK(wait(player, subtitles, [&] { return !subtitles.available(); }));
  expect(false, "no");
  add("auto");
  add("auto");
  TEST_CHECK(wait(player, subtitles, [&] { return subtitles.available(); }));
  subtitles.toggle(player);
  expect(true, "1");
  mpv_terminate_destroy(player);
  std::filesystem::remove_all(home);
}
