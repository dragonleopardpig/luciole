#pragma once

#include "render/core/image_decoder.h"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <gio/gio.h>
#include <string>
#include <string_view>

namespace luciole {
  enum class DocumentFormat : std::uint8_t {
    None,
    Pdf,
    Epub,
    Mobi,
    FictionBook,
    CompressedFictionBook,
    ComicZip,
    ComicTar,
    Xps,
    OpenXps,
    DjVu
  };

  // MIME detection may report a generic archive type, especially for comic books and compressed FictionBook.
  DocumentFormat previewDocumentFormat(std::string_view mime, std::string_view name);

  // The thread owns the checked source fd and a private output directory throughout the provider run.
  std::expected<void, std::string> probeDocumentProvider(
      DocumentFormat format, int source, const std::filesystem::path& work, int capture, GCancellable* cancel
  );
  std::expected<LoadedImageFile, std::string> renderDocumentProvider(
      DocumentFormat format, int source, const std::filesystem::path& work, int side, int page, std::size_t outputLimit,
      GCancellable* cancel
  );
} // namespace luciole
