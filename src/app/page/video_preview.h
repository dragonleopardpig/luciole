#pragma once

#include "render/backend/gles_framebuffer.h"
#include "render/scene/input_area.h"

#include <atomic>
#include <memory>
#include <string>

class Button;
class ImageNode;
class PageContext;
class RenderContext;
struct KeyboardEvent;
struct mpv_handle;
struct mpv_render_context;

// The stage owns the controls. Only a click on Play creates a decoder. Fullscreen
// moves the same video surface above the workspace, keeping the player alive.
class VideoPreview final : public std::enable_shared_from_this<VideoPreview> {
public:
  VideoPreview(PageContext& page, RenderContext& renderer, Node& stage, std::string path);
  ~VideoPreview();

  const std::string& path() const { return m_path; }
  bool fullscreen() const { return m_fullscreen; }
  void layout();
  bool keyboard(const KeyboardEvent& event);

private:
  void start();
  void stop();
  void setFullscreen(bool enabled);
  void send(std::initializer_list<const char*> args);
  void pointer(const InputArea::PointerData& event);
  static void wake(void* data);
  void update();
  void draw();

  PageContext& m_page;
  RenderContext& m_renderer;
  Node& m_stage;
  std::string m_path;
  Button* m_play;
  InputArea* m_area;
  ImageNode* m_frame;
  mpv_handle* m_player = nullptr;
  mpv_render_context* m_render = nullptr;
  GlesFramebuffer m_buffer;
  bool m_fullscreen = false;
  bool m_restoreWindow = false;
  bool m_resized = false;
  std::atomic_bool m_pending = false;
};
