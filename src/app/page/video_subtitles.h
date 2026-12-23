#pragma once

#include <cstdint>
#include <vector>

using mpv_event = struct mpv_event;
using mpv_handle = struct mpv_handle;

namespace luciole {
  // The menu's Subtitles tick. A player's subtitles are off in two ways: hidden, or with no track chosen, as in uosc's
  // Subtitles list. Both read as off, and turning them on undoes both.
  class VideoSubtitles {
  public:
    // After mpv_initialize: asks `player` to report what `event` reads.
    void observe(mpv_handle* player);
    void event(const mpv_event& event);
    // The film has subtitles to show.
    bool available() const { return !m_tracks.empty(); }
    bool shown() const { return m_visible && m_track != 0; }
    // Turning on brings back the track last shown in this film, else its default one, else its first.
    void toggle(mpv_handle* player) const;

  private:
    struct Track {
      std::int64_t id = 0;
      bool isDefault = false;
    };
    std::vector<Track> m_tracks;
    // The chosen track, and the last one chosen in this film. mpv counts from 1; 0 is none.
    std::int64_t m_track = 0;
    std::int64_t m_last = 0;
    bool m_visible = true;
  };
} // namespace luciole
