#include "browser/window_sizing.h"

#include <algorithm>

luciole::WindowSize luciole::openingWindowSize(
    std::optional<WindowSize> saved, std::span<const WindowSize> screens, WindowSize comfortable
) {
  std::optional<WindowSize> smallest;
  std::optional<WindowSize> largest;
  for (const auto& screen : screens) {
    if (screen.width == 0 || screen.height == 0) {
      continue;
    }
    smallest = smallest ? WindowSize{std::min(smallest->width, screen.width), std::min(smallest->height, screen.height)}
                        : screen;
    largest =
        largest ? WindowSize{std::max(largest->width, screen.width), std::max(largest->height, screen.height)} : screen;
  }
  const auto atLeastMinimum = [](WindowSize size) {
    return WindowSize{std::max(size.width, kMinimumWindowSize.width), std::max(size.height, kMinimumWindowSize.height)};
  };
  if (saved) {
    if (largest) {
      saved->width = std::min(saved->width, largest->width);
      saved->height = std::min(saved->height, largest->height);
    }
    return atLeastMinimum(*saved);
  }
  if (!smallest) {
    return WindowSize{.width = 1080, .height = 720};
  }
  return atLeastMinimum({
      .width = std::min(std::max(smallest->width * 2 / 3, comfortable.width), smallest->width),
      .height = std::min(std::max(smallest->height * 3 / 4, comfortable.height), smallest->height),
  });
}
