#pragma once

#include "model/directory_options.h"
#include "thumbnails/document_provider.h"
#include "thumbnails/preview_metadata.h"

#include <gio/gio.h>

namespace luciole {
  // Worker-only source validation and bounded format providers. Missing information is omitted.
  MetadataFields probePreviewMetadata(
      const DirectoryEntry& entry, ThumbnailOptions options, GCancellable* cancel,
      TimeFormat timeFormat = TimeFormat::Hour24
  );
  MetadataFields parseMediaMetadata(std::string_view data);
  MetadataFields parsePdfMetadata(std::string_view data);
  MetadataFields parseDocumentMetadata(DocumentFormat format, std::string_view data);
} // namespace luciole
