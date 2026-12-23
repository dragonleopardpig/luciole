#include "app/page/video_preview.h"

#include "app/page/page_context.h"
#include "app/page/submenu_controller.h"
#include "app/page/video_player_options.h"
#include "core/deferred_call.h"
#include "core/input/key_symbols.h"
#include "i18n/i18n.h"
#include "platform/desktop_integration.h"
#include "render/render_context.h"
#include "render/scene/image_node.h"
#include "render/scene/input_dispatcher.h"
#include "ui/builders.h"
#include "ui/controls/button.h"
#include "wayland/wayland_seat.h"

#include <EGL/egl.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <linux/input-event-codes.h>
#include <mpv/client.h>
#include <mpv/render_gl.h>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <xkbcommon/xkbcommon.h>

namespace {
  constexpr float kPlaySize = 52.0F;

  // libmpv can change the viewport and scissor box behind the renderer's
  // state cache. Keep both in sync across the offscreen pass.
  class PlayerPass {
  public:
    explicit PlayerPass(RenderContext& renderer) {
      renderer.backend().setBlendMode(RenderBlendMode::Disabled);
      renderer.backend().disableScissor();
      glGetIntegerv(GL_VIEWPORT, m_viewport);
      glGetIntegerv(GL_SCISSOR_BOX, m_scissor);
    }
    ~PlayerPass() {
      GlesFramebuffer::bindDefault();
      glViewport(m_viewport[0], m_viewport[1], m_viewport[2], m_viewport[3]);
      glScissor(m_scissor[0], m_scissor[1], m_scissor[2], m_scissor[3]);
    }

  private:
    GLint m_viewport[4]{}, m_scissor[4]{};
  };

  std::string playerKey(const KeyboardEvent& event) {
    switch (event.sym) {
    case XKB_KEY_Escape:
      return "ESC";
    case XKB_KEY_space:
      return "SPACE";
    case XKB_KEY_Return:
    case XKB_KEY_KP_Enter:
      return event.modifiers & KeyMod::Shift ? "Shift+ENTER" : "ENTER";
    case XKB_KEY_BackSpace:
      return "BS";
    case XKB_KEY_Delete:
      return "DEL";
    case XKB_KEY_Left:
      return "LEFT";
    case XKB_KEY_Right:
      return "RIGHT";
    case XKB_KEY_Up:
      return "UP";
    case XKB_KEY_Down:
      return "DOWN";
    case XKB_KEY_Home:
      return "HOME";
    case XKB_KEY_End:
      return "END";
    case XKB_KEY_Tab:
      return "TAB";
    default:
      break;
    }
    char text[8]{};
    if (xkb_keysym_to_utf8(event.sym, text, sizeof(text)) < 2 || static_cast<unsigned char>(text[0]) < 32) {
      return {};
    }
    return (event.modifiers & KeyMod::Ctrl ? std::string("Ctrl+") : std::string()) + text;
  }
} // namespace

VideoPreview::VideoPreview(
    PageContext& page, RenderContext& renderer, Node& stage, std::string path, Neighbours neighbours
)
    : m_page(page), m_renderer(renderer), m_stage(stage), m_path(std::move(path)), m_neighbours(std::move(neighbours)) {
  const auto requestPlay = [this] {
    DeferredCall::callLater([weak = weak_from_this()] {
      if (auto view = weak.lock()) {
        view->start();
      }
    });
  };
  auto play = ui::button(
      {.out = &m_play,
       .glyph = "player-play-filled",
       .glyphSize = 28.0F,
       .controlHeight = kPlaySize,
       .variant = ButtonVariant::Primary,
       .tooltip = i18n::tr("preview.controls.play"),
       .minWidth = kPlaySize,
       .padding = 0.0F,
       .onClick = requestPlay}
  );
  play->setParticipatesInLayout(false);
  m_stage.addChild(
      ui::inputArea(
          {.out = &m_still,
           .acceptedButtons = InputArea::buttonMask({BTN_LEFT, BTN_RIGHT}),
           .zIndex = 1,
           .participatesInLayout = false,
           .onClick =
               [this, requestPlay](const auto& event) {
                 if (event.button == BTN_RIGHT) {
                   showMenu(event);
                 } else {
                   requestPlay();
                 }
               }},
          std::move(play)
      )
  );

  auto area = std::make_unique<InputArea>();
  m_area = area.get();
  area->setParticipatesInLayout(false);
  area->setVisible(false);
  area->setFocusable(true);
  area->setRetainsFocusOnPointerRelease(true);
  area->setAcceptedButtons(InputArea::buttonMask({BTN_LEFT, BTN_RIGHT, BTN_MIDDLE}));
  area->setOnEnter([this](const auto& event) { pointer(event); });
  area->setOnMotion([this](const auto& event) { pointer(event); });
  area->setOnLeave([this] { send({"mouse", "-1", "-1"}); });
  area->setOnPress([this](const auto& event) {
    if (event.button != BTN_RIGHT) {
      pointer(event);
      send({event.pressed ? "keydown" : "keyup", event.button == BTN_MIDDLE ? "MBTN_MID" : "MBTN_LEFT"});
    }
  });
  area->setOnClick([this](const auto& event) {
    if (event.button == BTN_RIGHT) {
      showMenu(event);
    }
  });
  area->setOnCancel([this] { send({"keyup"}); });
  area->setOnAxisHandler([this](const auto& event) {
    pointer(event);
    const auto steps = event.scrollSteps();
    for (int i = 0; i < std::abs(steps); ++i) {
      send({"keypress", steps < 0 ? "WHEEL_UP" : "WHEEL_DOWN"});
    }
    return true;
  });
  auto image = std::make_unique<ImageNode>();
  m_frame = image.get();
  area->addChild(std::move(image));
  area->setZIndex(2);
  m_stage.addChild(std::move(area));
}

VideoPreview::~VideoPreview() {
  stop();
  m_stage.removeChild(m_still);
  m_stage.removeChild(m_area);
}

void VideoPreview::start(bool muted) {
  if (m_player || !m_renderer.makeCurrent(m_page.surface().renderTarget())) {
    return;
  }
  m_player = mpv_create();
  if (m_player) {
    luciole::setPlayerOptions(m_player, std::getenv("LUCIOLE_MPV_SCRIPTS"));
    m_scale = m_page.surface().renderTarget().renderer().renderScale();
    luciole::addScriptOptions(m_player, luciole::playerScaleOptions(luciole::playerConfigDir(), m_scale));
    if (mpv_initialize(m_player) >= 0) {
      luciole::keepPlayerEmbedded(m_player);
      mpv_opengl_init_params gl{
          .get_proc_address = [](void*, const char* name) { return reinterpret_cast<void*>(eglGetProcAddress(name)); },
          .get_proc_address_ctx = nullptr
      };
      mpv_render_param params[] = {
          {MPV_RENDER_PARAM_API_TYPE, const_cast<char*>(MPV_RENDER_API_TYPE_OPENGL)},
          {MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &gl},
          {}
      };
      PlayerPass pass(m_renderer);
      mpv_render_context_create(&m_render, m_player, params);
    }
  }
  if (!m_render) {
    stop();
    m_page.actionError(i18n::tr("preview.error.video"));
    return;
  }
  m_still->setVisible(false);
  m_area->setVisible(true);
  m_page.dispatcher().setFocus(m_area);
  layout();
  if (muted) {
    send({"set", "mute", "yes"});
  }
  mpv_observe_property(m_player, 0, "fullscreen", MPV_FORMAT_FLAG);
  mpv_observe_property(m_player, 0, "pause", MPV_FORMAT_FLAG);
  mpv_observe_property(m_player, 0, "mute", MPV_FORMAT_FLAG);
  mpv_observe_property(m_player, 0, "loop-file", MPV_FORMAT_STRING);
  mpv_observe_property(m_player, 0, "speed", MPV_FORMAT_DOUBLE);
  mpv_observe_property(m_player, 0, "playlist-playing-pos", MPV_FORMAT_INT64);
  m_subtitles = {};
  m_subtitles.observe(m_player);
  mpv_set_wakeup_callback(m_player, wake, this);
  mpv_render_context_set_update_callback(m_render, wake, this);
  // Let mpv's on-screen controls and the user's input.conf take precedence over clicks on the picture.
  send({"define-section", "luciole-preview", "MBTN_LEFT cycle pause", "default"});
  send({"enable-section", "luciole-preview"});
  // The playlist is the folder's videos, so the player's Next and Previous go to the next video in the view.
  m_playlist = m_neighbours.videos ? m_neighbours.videos() : std::vector<std::string>{};
  auto at = std::ranges::find(m_playlist, m_path);
  if (at == m_playlist.end()) {
    m_playlist = {m_path};
    at = m_playlist.begin();
  }
  // mpv 0.41 can still be starting up when we queue the playlist. Its startup selection would then override
  // playlist-play-index with the first file. Give both paths the same index before adding any files.
  const auto index = std::to_string(at - m_playlist.begin());
  mpv_set_property_string(m_player, "playlist-start", index.c_str());
  for (const auto& video : m_playlist) {
    send({"loadfile", video.c_str(), "append"});
  }
  send({"playlist-play-index", index.c_str()});
}

void VideoPreview::stop() {
  if (!m_player) {
    return;
  }
  mpv_set_wakeup_callback(m_player, nullptr, nullptr);
  setFullscreen(false);
  m_frame->setTextureId({});
  if (m_render) {
    mpv_render_context_set_update_callback(m_render, nullptr, nullptr);
    const bool current = m_renderer.makeCurrent(m_page.surface().renderTarget());
    // mpv frees its GL objects in the current context: without the window's surface, at least the same context.
    if (!current) {
      (void)m_renderer.backend().makeCurrentNoSurface();
    }
    mpv_render_context_free(m_render);
    m_render = nullptr;
    if (current) {
      m_buffer.destroy();
    } else {
      m_buffer.abandon();
    }
  }
  mpv_terminate_destroy(m_player);
  m_player = nullptr;
  const bool focused = m_area->focused();
  m_area->setVisible(false);
  m_still->setVisible(true);
  if (focused) {
    // The hidden player would keep the keyboard: after mpv's q or a failed file, keys go to the file list again.
    m_page.focusFileList();
  }
  m_page.surface().requestRedraw();
}

void VideoPreview::setFullscreen(bool enabled) {
  if (enabled == m_fullscreen) {
    return;
  }
  auto& window = m_page.surface();
  auto* parent = enabled ? m_page.sceneRoot().parent() : &m_stage;
  if (!parent) {
    return;
  }
  if (enabled) {
    m_restoreWindow = !window.fullscreen();
  }
  m_fullscreen = enabled;
  auto area = m_area->parent()->removeChild(m_area);
  area->setZIndex(enabled ? 200 : 2);
  parent->addChild(std::move(area));
  m_page.dispatcher().setFocus(m_area);
  if (m_restoreWindow && window.fullscreen() != enabled) {
    window.toggleFullscreen();
  }
  window.requestLayout();
}

void VideoPreview::layout() {
  auto& window = m_page.surface();
  const auto width = m_fullscreen ? static_cast<float>(window.width()) : m_stage.width();
  const auto height = m_fullscreen ? static_cast<float>(window.height()) : m_stage.height();
  if (!m_render) {
    m_still->setSize(width, height);
    m_play->arrange(
        window.renderTarget().renderer(), {(width - kPlaySize) / 2, (height - kPlaySize) / 2, kPlaySize, kPlaySize}
    );
    return;
  }
  m_area->setSize(width, height);
  // mpv draws at the window's own pixels, not at logical ones: a picture stretched to a scaled display is soft.
  const float scale = window.renderTarget().renderer().renderScale();
  if (scale != m_scale) {
    m_scale = scale;
    for (const auto& option : luciole::playerScaleOptions(luciole::playerConfigDir(), m_scale)) {
      send({"change-list", "script-opts", "append", option.c_str()});
    }
  }
  m_pixelWidth = static_cast<int>(std::max(1L, std::lround(width * m_scale)));
  m_pixelHeight = static_cast<int>(std::max(1L, std::lround(height * m_scale)));
  m_frame->setSize(static_cast<float>(m_pixelWidth) / m_scale, static_cast<float>(m_pixelHeight) / m_scale);
  if (std::cmp_not_equal(m_pixelWidth, m_buffer.width()) || std::cmp_not_equal(m_pixelHeight, m_buffer.height())) {
    m_resized = true;
    wake(this);
  }
}

void VideoPreview::send(std::initializer_list<const char*> args) {
  if (m_player) {
    std::vector<const char*> command(args);
    command.push_back(nullptr);
    mpv_command_async(m_player, 0, command.data());
  }
}

void VideoPreview::pointer(const InputArea::PointerData& event) {
  const auto x = std::to_string(std::lround(event.localX * m_scale));
  const auto y = std::to_string(std::lround(event.localY * m_scale));
  send({"mouse", x.c_str(), y.c_str()});
}

void VideoPreview::showMenu(const InputArea::PointerData& event) {
  if (m_player && (m_page.keyboardModifiers() & KeyMod::Shift)) {
    pointer(event);
    send({"keypress", "MBTN_RIGHT"});
    return;
  }
  enum Action : std::uint8_t {
    Play = 1,
    PlayMuted,
    PlayFullscreen,
    TogglePause,
    Stop,
    Back,
    Forward,
    Previous,
    Next,
    Mute,
    Loop,
    Subtitles,
    Speed,
    Screenshot,
    Fullscreen
  };
  std::vector<ContextMenuControlEntry> entries;
  if (!m_player) {
    entries = {
        {.id = Play, .label = i18n::tr("preview.video.play"), .glyph = "player-play-filled"},
        {.id = PlayMuted, .label = i18n::tr("preview.video.play-muted"), .glyph = "volume-off"},
        {.id = PlayFullscreen, .label = i18n::tr("preview.video.play-fullscreen"), .glyph = "arrows-maximize"}
    };
  } else {
    const auto at = std::ranges::find(m_playlist, m_path);
    entries = {
        {.id = TogglePause,
         .label = m_paused ? i18n::tr("preview.video.resume") : i18n::tr("preview.video.pause"),
         .glyph = m_paused ? "player-play-filled" : "player-pause-filled"},
        {.id = Stop, .label = i18n::tr("preview.video.stop"), .glyph = "player-stop-filled"},
        {.label = "", .separator = true},
        {.id = Back, .label = i18n::tr("preview.video.back"), .glyph = "player-skip-back"},
        {.id = Forward, .label = i18n::tr("preview.video.forward"), .glyph = "player-skip-forward"},
        {.id = Previous,
         .label = i18n::tr("preview.video.previous"),
         .enabled = at != m_playlist.end() && at != m_playlist.begin(),
         .glyph = "player-track-prev"},
        {.id = Next,
         .label = i18n::tr("preview.video.next"),
         .enabled = at != m_playlist.end() && at + 1 != m_playlist.end(),
         .glyph = "player-track-next"},
        {.label = "", .separator = true},
        {.id = Mute, .label = i18n::tr("preview.video.mute"), .checkmark = true, .toggleState = m_muted},
        {.id = Loop, .label = i18n::tr("preview.video.loop"), .checkmark = true, .toggleState = m_looping},
        {.id = Subtitles,
         .label = i18n::tr("preview.video.subtitles"),
         .enabled = m_subtitles.available(),
         .checkmark = true,
         .toggleState = m_subtitles.shown()},
        {.id = Speed,
         .label = i18n::tr("preview.video.speed", "speed", std::format("{:g}", m_speed)),
         .hasSubmenu = true,
         .glyph = "gauge"},
        {.label = "", .separator = true},
        {.id = Screenshot, .label = i18n::tr("preview.video.screenshot"), .glyph = "camera"},
        {.id = Fullscreen,
         .label = m_fullscreen ? i18n::tr("preview.video.exit-fullscreen") : i18n::tr("preview.video.fullscreen"),
         .glyph = m_fullscreen ? "arrows-minimize" : "arrows-maximize",
         .shortcut = "F11"}
    };
  }
  const auto speedRow = std::ranges::find(entries, Speed, &ContextMenuControlEntry::id) - entries.begin();
  const auto weak = weak_from_this();
  m_page.showContextMenu(
      std::move(entries),
      [weak](int id) {
        const auto view = weak.lock();
        if (!view) {
          return;
        }
        switch (id) {
        case Play:
        case PlayMuted:
        case PlayFullscreen:
          view->start(id == PlayMuted);
          if (id == PlayFullscreen) {
            view->send({"set", "fullscreen", "yes"});
          }
          break;
        case TogglePause:
          view->send({"cycle", "pause"});
          break;
        case Stop:
          view->stop();
          break;
        case Back:
        case Forward:
          view->send({"seek", id == Back ? "-5" : "5", "relative+exact"});
          break;
        case Previous:
        case Next:
          view->send({id == Previous ? "playlist-prev" : "playlist-next"});
          break;
        case Mute:
          view->send({"cycle", "mute"});
          break;
        case Loop:
          view->send({"set", "loop-file", view->m_looping ? "no" : "inf"});
          break;
        case Subtitles:
          if (view->m_player) {
            view->m_subtitles.toggle(view->m_player);
          }
          break;
        case Screenshot:
          view->send({"osd-msg", "screenshot", "video"});
          break;
        case Fullscreen:
          view->send({"cycle", "fullscreen"});
          break;
        }
      },
      {event.sceneX, event.sceneY, 1, 1}
  );
  if (m_player) {
    m_page.submenus().attach(speedRow, Speed, [weak] {
      if (auto view = weak.lock()) {
        view->showSpeeds();
      }
    });
  }
}

void VideoPreview::showSpeeds() {
  std::vector<ContextMenuControlEntry> entries;
  for (int percent = 25; percent <= 200; percent += 25) {
    const double speed = percent / 100.0;
    entries.push_back(
        {.id = percent,
         .label = i18n::tr("preview.video.rate", "speed", std::format("{}", speed)),
         .radio = true,
         .toggleState = m_speed == speed}
    );
  }
  m_page.submenus().show(
      std::move(entries),
      [weak = weak_from_this()](int percent) {
        if (auto view = weak.lock()) {
          view->send({"set", "speed", std::format("{}", percent / 100.0).c_str()});
        }
      },
      144.0F
  );
}

bool VideoPreview::keyboard(const KeyboardEvent& event) {
  if (!m_render
      || (!m_fullscreen && !m_area->focused())
      || event.preedit
      || (event.modifiers & (KeyMod::Alt | KeyMod::Super))) {
    return false;
  }
  // In the pane, Ctrl shortcuts stay Luciole's (new tab, close pane, location); full screen gives mpv every key.
  if (!m_fullscreen && (event.modifiers & KeyMod::Ctrl)) {
    return false;
  }
  if (event.sym == XKB_KEY_F11) {
    if (event.pressed && !event.repeat) {
      send({"cycle", "fullscreen"});
    }
    return true;
  }
  const auto key = playerKey(event);
  if (key.empty()) {
    return m_fullscreen;
  }
  if (event.pressed) {
    send({"keypress", key.c_str()});
  }
  return true;
}

// Both callbacks run on mpv threads. Coalesce work on the Wayland thread, where
// Luciole owns the EGL context, and ignore queued updates after selection changes.
void VideoPreview::wake(void* data) {
  auto& view = *static_cast<VideoPreview*>(data);
  if (!view.m_pending.exchange(true)) {
    DeferredCall::callLater([weak = view.weak_from_this()] {
      if (auto player = weak.lock()) {
        player->m_pending = false;
        player->update();
      }
    });
  }
}

void VideoPreview::update() {
  if (!m_render) {
    return;
  }
  for (;;) {
    const auto* event = mpv_wait_event(m_player, 0);
    if (event->event_id == MPV_EVENT_NONE) {
      break;
    }
    m_subtitles.event(*event);
    if (event->event_id == MPV_EVENT_SHUTDOWN) {
      stop();
      return;
    }
    if (event->event_id == MPV_EVENT_END_FILE) {
      const auto* file = static_cast<mpv_event_end_file*>(event->data);
      if (file->reason == MPV_END_FILE_REASON_ERROR) {
        const std::string error = mpv_error_string(file->error);
        stop();
        m_page.actionError(error);
        return;
      }
    }
    if (event->event_id == MPV_EVENT_PROPERTY_CHANGE) {
      const auto* prop = static_cast<mpv_event_property*>(event->data);
      const std::string_view name(prop->name);
      if (prop->format == MPV_FORMAT_FLAG) {
        const bool enabled = *static_cast<int*>(prop->data) != 0;
        if (name == "fullscreen") {
          setFullscreen(enabled);
        } else if (name == "pause") {
          m_paused = enabled;
        } else if (name == "mute") {
          m_muted = enabled;
        }
      } else if (prop->format == MPV_FORMAT_STRING && name == "loop-file") {
        m_looping = std::string_view(*static_cast<char**>(prop->data)) != "no";
      } else if (prop->format == MPV_FORMAT_DOUBLE && name == "speed") {
        m_speed = *static_cast<double*>(prop->data);
      } else if (prop->format == MPV_FORMAT_INT64 && name == "playlist-playing-pos") {
        moved(*static_cast<std::int64_t*>(prop->data));
      }
    }
  }
  if (m_renderer.makeCurrent(m_page.surface().renderTarget())
      && ((mpv_render_context_update(m_render) & MPV_RENDER_UPDATE_FRAME) || m_resized)) {
    draw();
  }
}

void VideoPreview::moved(std::int64_t position) {
  if (position < 0 || std::cmp_greater_equal(position, m_playlist.size())) {
    return;
  }
  auto& video = m_playlist[static_cast<std::size_t>(position)];
  if (video == m_path) {
    return;
  }
  m_path = video;
  if (m_neighbours.moved) {
    m_neighbours.moved(m_path);
  }
}

void VideoPreview::draw() {
  auto& surface = m_page.surface();
  PlayerPass pass(m_renderer);
  if (m_resized) {
    m_resized = false;
    if (!m_buffer.create(m_renderer.textureManager(), m_pixelWidth, m_pixelHeight)) {
      stop();
      m_page.actionError(i18n::tr("preview.error.video"));
      return;
    }
    m_frame->setTextureId(m_buffer.colorTexture());
  }
  // Draw into a normal scene texture so the pane's scroll clip still applies.
  mpv_opengl_fbo fbo{static_cast<int>(m_buffer.id()), m_pixelWidth, m_pixelHeight, 0};
  int block = 0;
  mpv_render_param params[] = {
      {MPV_RENDER_PARAM_OPENGL_FBO, &fbo}, {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &block}, {}
  };
  if (mpv_render_context_render(m_render, params) < 0) {
    stop();
    m_page.actionError(i18n::tr("preview.error.video"));
    return;
  }
  m_frame->markPaintDirty();
  surface.requestRedraw();
}
