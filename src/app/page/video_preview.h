#pragma once

#include "app/page/video_subtitles.h"
#include "render/backend/gles_framebuffer.h"
#include "render/scene/input_area.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

class Button;
class ImageNode;
class PageContext;
class RenderContext;
struct KeyboardEvent;
struct mpv_handle;
struct mpv_render_context;

// The stage owns the controls. Only starting playback creates a decoder. Fullscreen
// moves the same video surface above the workspace, keeping the player alive.
class VideoPreview final : public std::enable_shared_from_this<VideoPreview> {
public:
  // The player's Next and Previous step through the videos beside this one, in the view's order: `videos` lists them,
  // this one among them, when Play starts the player, and `moved` hears which one the player went on to, so the view
  // selects it.
  struct Neighbours {
    std::function<std::vector<std::string>()> videos;
    std::function<void(const std::string&)> moved;
  };

  VideoPreview(PageContext& page, RenderContext& renderer, Node& stage, std::string path, Neighbours neighbours = {});
  ~VideoPreview();

  // The video playing, or to play: the one the player went on to after Next or Previous.
  const std::string& path() const { return m_path; }
  bool fullscreen() const { return m_fullscreen; }
  void layout();
  bool keyboard(const KeyboardEvent& event);

private:
  void start(bool muted = false);
  void stop();
  void showMenu(const InputArea::PointerData& event);
  void showSpeeds();
  void setFullscreen(bool enabled);
  void send(std::initializer_list<const char*> args);
  void pointer(const InputArea::PointerData& event);
  static void wake(void* data);
  void update();
  // The player went to its playlist's item `position`.
  void moved(std::int64_t position);
  void draw();

  PageContext& m_page;
  RenderContext& m_renderer;
  Node& m_stage;
  std::string m_path;
  Neighbours m_neighbours;
  // The player's playlist: the videos Next and Previous step through.
  std::vector<std::string> m_playlist;
  InputArea* m_still;
  Button* m_play;
  InputArea* m_area;
  ImageNode* m_frame;
  mpv_handle* m_player = nullptr;
  mpv_render_context* m_render = nullptr;
  GlesFramebuffer m_buffer;
  // The picture's size in the window's own pixels, and how many of them a logical pixel takes.
  int m_pixelWidth = 0;
  int m_pixelHeight = 0;
  float m_scale = 1.0F;
  bool m_fullscreen = false;
  bool m_paused = false;
  bool m_muted = false;
  bool m_looping = false;
  double m_speed = 1.0;
  luciole::VideoSubtitles m_subtitles;
  bool m_restoreWindow = false;
  bool m_resized = false;
  std::atomic_bool m_pending = false;
};
