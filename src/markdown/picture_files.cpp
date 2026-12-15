#include "markdown/picture_files.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <string_view>
#include <system_error>

namespace luciole::markdown {
  bool pictureFile(const std::filesystem::path& path) {
    constexpr std::array kPictures{".png", ".jpg", ".jpeg", ".gif", ".webp", ".bmp", ".svg", ".avif", ".tif", ".tiff"};
    auto extension = path.extension().string();
    std::ranges::transform(extension, extension.begin(), [](unsigned char c) { return std::tolower(c); });
    return std::ranges::contains(kPictures, extension);
  }

  std::vector<std::string>
  pictureTargets(const std::filesystem::path& folder, const std::vector<std::filesystem::path>& files) {
    namespace fs = std::filesystem;
    std::vector<std::string> targets;
    std::error_code error;
    const auto base = fs::weakly_canonical(folder, error);
    for (const auto& file : files) {
      const auto source = fs::weakly_canonical(file, error);
      if (error || !fs::is_regular_file(source, error)) {
        continue;
      }
      if (const auto relative = source.lexically_relative(base); !relative.empty() && *relative.begin() != "..") {
        targets.push_back(relative.generic_string());
        continue;
      }
      const auto images = base / "images";
      fs::create_directories(images, error);
      auto name = source.filename();
      for (int copy = 2; fs::exists(images / name, error) && copy < 1000; ++copy) {
        name = source.stem().string() + " (" + std::to_string(copy) + ")" + source.extension().string();
      }
      if (!fs::copy_file(source, images / name, fs::copy_options::none, error) || error) {
        error.clear();
        continue;
      }
      targets.push_back((fs::path("images") / name).generic_string());
    }
    return targets;
  }
} // namespace luciole::markdown
