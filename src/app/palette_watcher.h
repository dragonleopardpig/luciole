#pragma once

#include "model/directory_options.h"

#include <filesystem>
#include <glib.h>
#include <memory>
#include <string>
#include <string_view>

namespace luciole {
  class DirectoryWatch;

  // Follows the Noctalia template while applying any selected palette for the current light or dark mode.
  class PaletteWatcher {
  public:
    PaletteWatcher(ColorScheme scheme, std::string_view light, std::string_view dark);
    ~PaletteWatcher();
    PaletteWatcher(const PaletteWatcher&) = delete;
    PaletteWatcher& operator=(const PaletteWatcher&) = delete;
    void setScheme(ColorScheme scheme, std::string_view light, std::string_view dark);

  private:
    void reload();
    void scheduleReload();
    // Watches the config folder, or its parent until the folder exists.
    void watch();

    std::filesystem::path m_path;
    ColorScheme m_scheme;
    std::string m_light;
    std::string m_dark;
    std::filesystem::path m_watched;
    std::unique_ptr<DirectoryWatch> m_monitor;
    GSource* m_debounce = nullptr;
  };
} // namespace luciole
