#pragma once

#include "render/core/image_decoder.h"

#include <gio/gio.h>
#include <memory>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace luciole {
  enum class PreviewSource { Plain, Markdown, Html, Svg, Csv, Tsv, Json };

  struct PreviewTable {
    std::vector<std::vector<std::string>> rows;
  };

  using PreviewBlock = std::variant<std::string, PreviewTable, std::shared_ptr<const LoadedImageFile>>;
  struct StructuredPreview {
    std::vector<PreviewBlock> blocks;
    bool monospace = false;
    bool truncated = false;
  };

  PreviewSource previewSource(std::string_view name, std::string_view mime);
  // Worker-only. Reads permitted relative illustrations next to the supplied native file.
  StructuredPreview renderStructuredPreview(
      PreviewSource format, std::string_view input, const std::string& nativePath, bool truncated, GCancellable* cancel
  );
} // namespace luciole
