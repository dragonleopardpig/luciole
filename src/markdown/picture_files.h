#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace luciole::markdown {
  // A file whose name says it is a picture a note can show: PNG, JPEG, GIF, WebP, BMP, SVG, AVIF or TIFF.
  bool pictureFile(const std::filesystem::path& path);
  // The address of each picture from the note's folder `folder`: as it is when under that folder, else a copy
  // made in the folder's `images` folder, named apart from what is there, `cat (2).png`. Pictures that are no
  // regular file or cannot be copied are left out. Blocking: run it off the main thread.
  std::vector<std::string>
  pictureTargets(const std::filesystem::path& folder, const std::vector<std::filesystem::path>& files);
} // namespace luciole::markdown
