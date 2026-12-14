#pragma once

#include "fs/folder_totals.h"
#include "model/directory_options.h"
#include "thumbnails/preview_highlight.h"
#include "thumbnails/preview_metadata.h"
#include "thumbnails/structured_preview.h"
#include "thumbnails/thumbnail_service.h"

namespace luciole {
  enum class PreviewStatus { Empty, Loading, Ready, Unavailable, Error };
  struct PreviewTextPage {
    std::string text;
    std::uint64_t number, count;
  };
  struct PreviewSnapshot {
    std::optional<DirectoryEntry> entry;
    PreviewStatus status = PreviewStatus::Empty;
    std::string text, message;
    std::shared_ptr<const std::vector<PreviewHighlightSpan>> highlights;
    std::shared_ptr<const StructuredPreview> rendered;
    bool truncated = false;
    std::shared_ptr<const PreviewTextPage> fullText;
    std::uint64_t requestedTextPage = 0;
    PreviewSource source = PreviewSource::Plain;
    std::shared_ptr<const FileIconImage> image;
    bool imageUpgradeFailed = false;
    int documentPage = 0, documentPages = 0;
    MetadataFields metadata;
    FolderTotalsSnapshot totals;
  };
  // One current selection, at most one text worker and, when folder totals are enabled, one folder-totals walk for a
  // selected directory. Superseded work never publishes. Images come from the shared ThumbnailService, whose owner
  // forwards its change notifications to thumbnailsChanged().
  class PreviewService {
  public:
    explicit PreviewService(ThumbnailService& thumbnails);
    ~PreviewService();
    void show(
        std::optional<DirectoryEntry> entry, int pixels, std::shared_ptr<const FileIconImage> prepared = {},
        int documentPage = 1
    );
    void clear();
    // Pages start at 1. Page 0 returns to the original preview.
    void showTextPage(std::uint64_t page);
    void thumbnailsChanged();
    void setFolderTotals(bool enabled);
    void setChangedCallback(std::function<void()> callback);
    // Counts the shown folder again under the new limit.
    void setFolderSizeLimit(std::size_t items);
    // Formats the shown entry's dates again under the new clock.
    void setTimeFormat(TimeFormat timeFormat);
    const PreviewSnapshot& snapshot() const;
    bool busy() const;

  private:
    struct State;
    std::shared_ptr<State> m_state;
  };
} // namespace luciole
