#include "app/page/video_subtitles.h"

#include <algorithm>
#include <mpv/client.h>
#include <span>
#include <string>
#include <string_view>

namespace {
  const mpv_node* field(const mpv_node& map, std::string_view name) {
    const auto& list = *map.u.list;
    for (int i = 0; i < list.num; ++i) {
      if (list.keys[i] == name) {
        return &list.values[i];
      }
    }
    return nullptr;
  }

  void set(mpv_handle* player, const char* name, const char* value) {
    const char* command[] = {"set", name, value, nullptr};
    mpv_command_async(player, 0, command);
  }
} // namespace

void luciole::VideoSubtitles::observe(mpv_handle* player) {
  mpv_observe_property(player, 0, "track-list", MPV_FORMAT_NODE);
  mpv_observe_property(player, 0, "sid", MPV_FORMAT_NODE);
  mpv_observe_property(player, 0, "sub-visibility", MPV_FORMAT_FLAG);
}

void luciole::VideoSubtitles::event(const mpv_event& event) {
  if (event.event_id == MPV_EVENT_START_FILE) {
    m_last = 0;
    return;
  }
  if (event.event_id != MPV_EVENT_PROPERTY_CHANGE) {
    return;
  }
  const auto& property = *static_cast<mpv_event_property*>(event.data);
  const std::string_view name(property.name);
  if (name == "sub-visibility" && property.format == MPV_FORMAT_FLAG) {
    m_visible = *static_cast<int*>(property.data) != 0;
  } else if (name == "sid") {
    // A number, or no track: "no" as a flag, "auto" as text until mpv has chosen.
    const auto* value = property.format == MPV_FORMAT_NODE ? static_cast<mpv_node*>(property.data) : nullptr;
    m_track = value && value->format == MPV_FORMAT_INT64 ? value->u.int64 : 0;
    m_last = m_track ? m_track : m_last;
  } else if (name == "track-list") {
    m_tracks.clear();
    const auto* list = property.format == MPV_FORMAT_NODE ? static_cast<mpv_node*>(property.data) : nullptr;
    if (!list || list->format != MPV_FORMAT_NODE_ARRAY) {
      return;
    }
    for (const auto& track : std::span(list->u.list->values, static_cast<std::size_t>(list->u.list->num))) {
      const auto* type = field(track, "type");
      const auto* id = field(track, "id");
      const auto* preferred = field(track, "default");
      if (type && id && std::string_view(type->u.string) == "sub") {
        m_tracks.push_back({.id = id->u.int64, .isDefault = preferred && preferred->u.flag != 0});
      }
    }
  }
}

void luciole::VideoSubtitles::toggle(mpv_handle* player) const {
  if (shown()) {
    set(player, "sub-visibility", "no");
    return;
  }
  if (m_track == 0 && !m_tracks.empty()) {
    auto track = std::ranges::find(m_tracks, m_last, &Track::id);
    if (track == m_tracks.end()) {
      track = std::ranges::find(m_tracks, true, &Track::isDefault);
    }
    set(player, "sid", std::to_string(track == m_tracks.end() ? m_tracks.front().id : track->id).c_str());
  }
  set(player, "sub-visibility", "yes");
}
