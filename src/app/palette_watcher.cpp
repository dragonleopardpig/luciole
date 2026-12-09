#include "app/palette_watcher.h"

#include "core/log.h"
#include "fs/directory_watch.h"
#include "render/core/color.h"
#include "ui/palette_file.h"
#include "ui/strata_palettes.h"

#include <algorithm>
#include <glib.h>

namespace {
  constexpr auto kLog = Logger("palette");
}

luciole::PaletteWatcher::PaletteWatcher(ColorScheme scheme, std::string_view light, std::string_view dark)
    : m_path(palettePath()), m_scheme(scheme), m_light(light), m_dark(dark) {
  watch();
  reload();
}

luciole::PaletteWatcher::~PaletteWatcher() {
  if (m_debounce) {
    g_source_destroy(m_debounce);
    g_source_unref(m_debounce);
  }
}

void luciole::PaletteWatcher::setScheme(ColorScheme scheme, std::string_view light, std::string_view dark) {
  if (scheme == m_scheme && light == m_light && dark == m_dark) {
    return;
  }
  m_scheme = scheme;
  m_light = light;
  m_dark = dark;
  reload();
}

void luciole::PaletteWatcher::reload() {
  const auto palette = loadPalette(m_path, m_scheme);
  if (!palette) {
    kLog.warn("{}", palette.error());
    return;
  }
  const auto mode = m_scheme == ColorScheme::Auto
      ? (relativeLuminance(palette->surface) > 0.179F ? ColorScheme::Light : ColorScheme::Dark)
      : m_scheme;
  const auto& selected = mode == ColorScheme::Light ? m_light : m_dark;
  const StrataPalette* chosen = nullptr;
  if (!selected.empty()) {
    const auto& choices = strataPalettes();
    const auto found =
        std::ranges::find_if(choices, [&](const auto& choice) { return choice.id == selected && choice.mode == mode; });
    if (found != choices.end()) {
      chosen = &*found;
    }
  }
  applyStrataPalette(chosen, *palette);
}

void luciole::PaletteWatcher::scheduleReload() {
  // Template writers may truncate, write and rename in quick succession; apply the settled file once.
  if (m_debounce) {
    g_source_destroy(m_debounce);
    g_source_unref(m_debounce);
  }
  m_debounce = g_timeout_source_new(100);
  g_source_set_callback(
      m_debounce,
      [](gpointer data) -> gboolean {
        auto* self = static_cast<PaletteWatcher*>(data);
        g_source_unref(std::exchange(self->m_debounce, nullptr));
        self->watch();
        self->reload();
        return G_SOURCE_REMOVE;
      },
      this, nullptr
  );
  g_source_attach(m_debounce, g_main_context_default());
}

void luciole::PaletteWatcher::watch() {
  const auto folder = m_path.parent_path();
  std::error_code error;
  const auto target = std::filesystem::is_directory(folder, error) ? folder : folder.parent_path();
  if (target == m_watched && m_monitor) {
    return;
  }
  m_watched = target;
  m_monitor = DirectoryWatch::start(target, [this, folder](const std::filesystem::path& path) {
    if (path == m_path || path == folder) {
      scheduleReload();
    }
  });
}
