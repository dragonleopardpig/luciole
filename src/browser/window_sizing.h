#pragma once

#include "config/state_store.h"

#include <optional>
#include <span>

namespace luciole {
  // Size a window opens at, in logical pixels. The size such a window last closed at returns, kept within the largest
  // screen; otherwise two thirds of the smallest screen's width and three quarters of its height, at least
  // `comfortable` where the screen has room. Screens are logical sizes; one not yet described (0x0) is skipped. Without
  // screens, 1080x720. Never below kMinimumWindowSize.
  WindowSize
  openingWindowSize(std::optional<WindowSize> saved, std::span<const WindowSize> screens, WindowSize comfortable);
  // A file picker: at least 900x600.
  inline WindowSize chooserWindowSize(std::optional<WindowSize> saved, std::span<const WindowSize> screens) {
    return openingWindowSize(saved, screens, {.width = 900, .height = 600});
  }
  // A browsing window: at least 1080x720.
  inline WindowSize browsingWindowSize(std::optional<WindowSize> saved, std::span<const WindowSize> screens) {
    return openingWindowSize(saved, screens, {.width = 1080, .height = 720});
  }
} // namespace luciole
