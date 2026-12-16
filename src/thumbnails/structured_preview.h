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

  // A paragraph inside lists or quotes. `within` names them, outermost first: 'l' for a list, 'q' for a quote. An
  // item's first paragraph hangs its bullet, number or task box in `marker`, beside its innermost list; its later
  // paragraphs have none. A tight one follows the block before it closely, as the items of a list written without
  // blank lines between them do.
  struct PreviewItem {
    std::string markup;
    std::string marker;
    std::string within = "l";
    bool tight = false;
  };

  using PreviewBlock = std::variant<std::string, PreviewTable, std::shared_ptr<const LoadedImageFile>, PreviewItem>;
  struct StructuredPreview {
    std::vector<PreviewBlock> blocks;
    bool monospace = false;
    bool truncated = false;
  };

  PreviewSource previewSource(std::string_view name, std::string_view mime);
  // Worker-only. The picture an image in a Markdown file shows: a data: URI, or a relative path beneath the file's
  // folder, as the preview reads them. Nothing for any other address.
  std::shared_ptr<const LoadedImageFile>
  markdownImage(const std::string& nativePath, std::string_view uri, GCancellable* cancel);
  // Worker-only. Reads permitted relative illustrations next to the supplied native file.
  StructuredPreview renderStructuredPreview(
      PreviewSource format, std::string_view input, const std::string& nativePath, bool truncated, GCancellable* cancel
  );
} // namespace luciole
