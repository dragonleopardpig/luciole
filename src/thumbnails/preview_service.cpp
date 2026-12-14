#include "thumbnails/preview_service.h"

#include "fs/entry_access.h"
#include "fs/gio_interop.h"
#include "i18n/i18n.h"
#include "thumbnails/document_provider.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <fcntl.h>
#include <format>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <limits>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

namespace {
  bool sameSource(const luciole::DirectoryEntry& a, const luciole::DirectoryEntry& b) {
    return a.id == b.id
        && a.location() == b.location()
        && a.displayName() == b.displayName()
        && luciole::sameIcon(a.icon, b.icon)
        && a.access.read == b.access.read
        && a.identity() == b.identity()
        && a.etag() == b.etag()
        && a.size == b.size
        && a.modifiedSeconds == b.modifiedSeconds
        && a.contentRevision == b.contentRevision
        && a.contentType == b.contentType
        && a.type == b.type
        && a.symlink == b.symlink;
  }
  std::string stamp(const struct stat& s) {
    return std::format(
        "{}:{}:{}:{}:{}:{}:{}", s.st_dev, s.st_ino, s.st_size, s.st_mtim.tv_sec, s.st_mtim.tv_nsec, s.st_ctim.tv_sec,
        s.st_ctim.tv_nsec
    );
  }
  struct TextResult {
    std::string text, message;
    bool error = false;
    // The preview is ready: it has text, or the file is empty.
    bool shown = false;
    std::shared_ptr<const std::vector<luciole::PreviewHighlightSpan>> highlights = nullptr;
    std::shared_ptr<const luciole::StructuredPreview> rendered = nullptr;
    bool truncated = false;
    std::uint64_t pages = 0;
  };

  // Adjacent pages see the same bytes before their shared boundary. Prefer a whole line, falling back to a
  // character boundary for long lines. This also lets the last page be read without scanning the file first.
  constexpr std::size_t kTextPageBytes = 128U * 1024U;
  constexpr std::size_t kLookBehind = 1024;
  std::size_t pageBoundary(std::string_view prefix) {
    const auto tail = prefix.substr(prefix.size() - kLookBehind);
    if (const auto newline = tail.rfind('\n'); newline != tail.npos) {
      return prefix.size() - tail.size() + newline + 1;
    }
    const char* end = prefix.data() + prefix.size();
    const auto* last = g_utf8_find_prev_char(tail.data(), end);
    if (last && g_utf8_get_char_validated(last, end - last) == static_cast<gunichar>(-2)) {
      return static_cast<std::size_t>(last - prefix.data());
    }
    return prefix.size() - static_cast<std::size_t>(prefix.back() == '\r');
  }
  bool knownText(const luciole::DirectoryEntry& entry, luciole::PreviewSource source) {
    if (source != luciole::PreviewSource::Plain) {
      return source != luciole::PreviewSource::Svg;
    }
    return entry.contentType
        && luciole::previewDocumentFormat(*entry.contentType, entry.name) == luciole::DocumentFormat::None
        && luciole::contentTypeIsText(*entry.contentType);
  }
  bool supportsTextFallback(const luciole::DirectoryEntry& entry) {
    if (!entry.contentType) {
      return true;
    }
    const auto& mime = *entry.contentType;
    if (luciole::previewDocumentFormat(mime, entry.name) != luciole::DocumentFormat::None) {
      return false;
    }
    if (!mime.starts_with("image/")) {
      return !mime.starts_with("video/") && !mime.starts_with("audio/");
    }
    if (mime == "image/svg+xml") {
      return false;
    }
    const std::unique_ptr<GSList, decltype(&g_slist_free)> formats(gdk_pixbuf_get_formats(), g_slist_free);
    for (const auto* format = formats.get(); format; format = format->next) {
      auto* decoder = static_cast<GdkPixbufFormat*>(format->data);
      if (gdk_pixbuf_format_is_disabled(decoder)) {
        continue;
      }
      const std::unique_ptr<char*, decltype(&g_strfreev)> types(gdk_pixbuf_format_get_mime_types(decoder), g_strfreev);
      if (types && g_strv_contains(types.get(), mime.c_str())) {
        return false;
      }
    }
    return true;
  }
  TextResult readText(
      const luciole::DirectoryEntry& entry, GCancellable* cancel, bool inferred, luciole::PreviewSource source,
      std::uint64_t page
  ) {
    using namespace luciole;
    if (inferred && !supportsTextFallback(entry)) {
      return {};
    }
    const auto location = entry.location();
    const auto path = location.nativePath();
    if (!path) {
      return {{}, i18n::tr("preview.status.remote-file")};
    }
    const GioPtr<GFileInfo> fs(
        g_file_query_filesystem_info(gioFile(location).get(), G_FILE_ATTRIBUTE_FILESYSTEM_REMOTE, cancel, nullptr)
    );
    if (!fs
        || !g_file_info_has_attribute(fs.get(), G_FILE_ATTRIBUTE_FILESYSTEM_REMOTE)
        || g_file_info_get_attribute_boolean(fs.get(), G_FILE_ATTRIBUTE_FILESYSTEM_REMOTE)) {
      return {{}, i18n::tr("preview.status.remote-file")};
    }
    struct File {
      int fd;
      ~File() {
        if (fd >= 0) {
          ::close(fd);
        }
      }
    } file{::open(path->c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)};
    struct stat before{};
    if (file.fd < 0 || ::fstat(file.fd, &before) < 0) {
      return {{}, i18n::tr("preview.status.read-error"), true};
    }
    if (!S_ISREG(before.st_mode)) {
      return {{}, i18n::tr("preview.status.no-text")};
    }
    if ((entry.size && *entry.size != static_cast<std::uint64_t>(before.st_size))
        || (entry.modifiedSeconds && *entry.modifiedSeconds != static_cast<std::uint64_t>(before.st_mtim.tv_sec))) {
      return {{}, i18n::tr("preview.status.file-changed")};
    }
    const GioPtr<GFileInfo> info(g_file_query_info(
        gioFile(location).get(),
        G_FILE_ATTRIBUTE_ID_FILE "," G_FILE_ATTRIBUTE_ID_FILESYSTEM "," G_FILE_ATTRIBUTE_ETAG_VALUE
                                 "," G_FILE_ATTRIBUTE_TIME_CHANGED
                                 ",time::changed-nsec," G_FILE_ATTRIBUTE_TIME_CHANGED_USEC,
        G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, cancel, nullptr
    ));
    const auto identity = entry.identity();
    const auto etag = entry.etag();
    if (!info
        || (identity && readFileIdentity(info.get()) != identity)
        || (etag && (!g_file_info_get_etag(info.get()) || *etag != g_file_info_get_etag(info.get())))) {
      return {{}, i18n::tr("preview.status.file-changed")};
    }
    if (entry.contentRevision && readChangeRevision(info.get()) != entry.contentRevision) {
      return {{}, i18n::tr("preview.status.file-changed")};
    }
    const bool literalSource = source != PreviewSource::Plain;
    const auto size = static_cast<std::uint64_t>(before.st_size);
    const auto pages = (size + kTextPageBytes - 1) / kTextPageBytes;
    if (page > pages) {
      return {{}, i18n::tr("preview.status.file-changed")};
    }
    const auto overlap = page > 1 ? kLookBehind : 0U;
    const auto offset = page > 1 ? (page - 1) * kTextPageBytes - overlap : 0U;
    const std::size_t limit = page ? kTextPageBytes + overlap : (literalSource ? 256U : 64U) * 1024U;
    if (offset && ::lseek(file.fd, static_cast<off_t>(offset), SEEK_SET) < 0) {
      return {{}, i18n::tr("preview.status.read-error"), true};
    }
    std::string bytes;
    std::array<char, 4096> buffer{};
    while (bytes.size() < limit && !g_cancellable_is_cancelled(cancel)) {
      const auto count = ::read(file.fd, buffer.data(), std::min(buffer.size(), limit - bytes.size()));
      if (count < 0 && errno == EINTR) {
        continue;
      }
      if (count < 0) {
        return {{}, i18n::tr("preview.status.read-error"), true};
      }
      if (!count) {
        break;
      }
      bytes.append(buffer.data(), static_cast<std::size_t>(count));
    }
    struct stat after{}, named{};
    if (g_cancellable_is_cancelled(cancel)) {
      return {};
    }
    if (::fstat(file.fd, &after) < 0
        || ::lstat(path->c_str(), &named) < 0
        || stamp(before) != stamp(after)
        || stamp(before) != stamp(named)) {
      return {{}, i18n::tr("preview.status.file-changed")};
    }
    bool truncated = size > bytes.size();
    if (page) {
      if (bytes.size() != std::min<std::uint64_t>(limit, size - offset)) {
        return {{}, i18n::tr("preview.status.read-error"), true};
      }
      if (page < pages) {
        bytes.resize(pageBoundary(bytes));
      }
      if (overlap) {
        bytes.erase(0, pageBoundary(std::string_view(bytes).substr(0, overlap)));
      }
      truncated = false;
    }
    if (!offset && bytes.starts_with("\xEF\xBB\xBF")) {
      bytes.erase(0, 3);
    }
    const auto control = [](unsigned char byte) {
      return (byte < 0x20 && byte != '\t' && byte != '\n' && byte != '\r') || byte == 0x7f;
    };
    // Control bytes mark an unfamiliar format as binary. A known format keeps its preview over a stray one, such as a
    // DOS end-of-file mark or a form feed, which is dropped as the text preview drops it; NUL fails the UTF-8 check.
    if (inferred && std::ranges::any_of(bytes, control)) {
      return {};
    }
    if (literalSource || page) {
      std::erase_if(bytes, [&](char byte) { return byte != '\0' && control(static_cast<unsigned char>(byte)); });
    }
    const char* end = nullptr;
    if (!g_utf8_validate(bytes.data(), static_cast<gssize>(bytes.size()), &end)) {
      if (!truncated
          || bytes.data() + bytes.size() - end > 3
          || g_utf8_get_char_validated(end, bytes.data() + bytes.size() - end) != static_cast<gunichar>(-2)) {
        return {{}, i18n::tr("preview.status.not-utf8")};
      }
      bytes.resize(static_cast<std::size_t>(end - bytes.data()));
    }
    if (page) {
      return {.text = std::move(bytes), .message = {}, .shown = true, .pages = pages};
    }
    std::shared_ptr<const StructuredPreview> rendered;
    if (literalSource && source != PreviewSource::Svg) {
      auto document = renderStructuredPreview(source, bytes, *path, truncated, cancel);
      truncated |= document.truncated;
      if (!document.blocks.empty()) {
        rendered = std::make_shared<const StructuredPreview>(std::move(document));
      }
    }
    std::string text;
    std::size_t lines = 0, columns = 0;
    for (const char* p = bytes.c_str(); *p; p = g_utf8_next_char(p)) {
      if (text.size() >= (literalSource ? 24U * 1024U : 8192U) || lines >= 200) {
        truncated = true;
        break;
      }
      const auto character = g_utf8_get_char(p);
      if (character == '\n') {
        ++lines;
        columns = 0;
        text += '\n';
      } else if (literalSource || columns++ < 240) {
        if (character == '\t') {
          text += literalSource ? "\t" : "    ";
        } else if (!g_unichar_iscntrl(character)) {
          text.append(p, static_cast<std::size_t>(g_utf8_next_char(p) - p));
        }
      } else if (columns == 241) {
        text += "…";
        truncated = true;
      }
    }
    // Preview status labels are short: the view shows them as a badge on the Details card. A file that changed
    // under the listing is a passing state the watcher resolves, not an error.
    const bool shown = !text.empty() || bytes.empty();
    auto spans = highlightPreview(text, entry.name, cancel);
    return {
        std::move(text),
        truncated           ? i18n::tr("preview.status.truncated")
            : bytes.empty() ? i18n::tr("preview.status.empty")
                            : "",
        false,
        shown,
        spans.empty() ? nullptr : std::make_shared<const std::vector<PreviewHighlightSpan>>(std::move(spans)),
        std::move(rendered),
        truncated,
    };
  }

  // The walk only counts native folders, so others get no contents row.
  bool countsFolderTotals(const luciole::DirectoryEntry& entry) {
    return entry.type == luciole::FileType::Directory && !entry.symlink && entry.location().isNative();
  }

  int pageCount(const luciole::MetadataFields& fields) {
    const auto found = std::ranges::find(fields, luciole::MetadataRole::DocumentPages, &luciole::MetadataField::role);
    if (found == fields.end()) {
      return 0;
    }
    const auto& text = found->value;
    int pages = 0;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), pages);
    return result.ec == std::errc{} && result.ptr == text.data() + text.size() && pages > 0 ? pages : 0;
  }
} // namespace

struct luciole::PreviewService::State : std::enable_shared_from_this<State> {
  explicit State(ThumbnailService& shared) : thumbnails(shared) {}
  PreviewSnapshot view;
  ThumbnailService& thumbnails;
  PreviewMetadataService metadata;
  FolderTotalsService totals;
  std::shared_ptr<const FileIconImage> pendingImage;
  GioPtr<GCancellable> cancel;
  std::function<void()> changed;
  std::uint64_t serial = 0;
  int pixels = 0;
  ThumbnailOptions options;
  std::size_t folderSizeLimit = std::numeric_limits<std::size_t>::max();
  TimeFormat timeFormat = TimeFormat::Hour24;
  bool running = false, pending = false, alive = true, folderTotals = true;
  void updateMetadata() {
    view.metadata = metadata.fields();
    view.documentPages = view.documentPage > 0 ? pageCount(view.metadata) : 0;
  }
  void resetSelection() {
    ++serial;
    pending = false;
    if (cancel) {
      g_cancellable_cancel(cancel.get());
    }
    view = {};
    pendingImage.reset();
    // Lets the shared service cancel the superseded decode now rather than at the next frame.
    thumbnails.endFrame();
  }
  void imageChanged() {
    if (!pendingImage || !pendingImage->ready) {
      return;
    }
    if (pendingImage->pixels) {
      view.image = pendingImage;
    }
    view.imageUpgradeFailed = !pendingImage->pixels;
    const bool sourceReady = view.source == PreviewSource::Svg && !view.text.empty();
    view.status = sourceReady || (view.image && view.image->pixels) ? PreviewStatus::Ready : PreviewStatus::Unavailable;
    if (!sourceReady) {
      view.message = !pendingImage->pixels && view.image ? i18n::tr("preview.status.low-resolution") : std::string();
    }
    pendingImage.reset();
    if (!view.image && view.documentPage > 1) {
      view.status = PreviewStatus::Error;
      view.message = i18n::tr("preview.status.page-unavailable");
    } else if (!view.image) {
      tryTextFallback();
    }
  }
  void tryTextFallback() {
    if (view.entry
        && view.documentPage == 0
        && view.entry->location().isNative()
        && view.source == PreviewSource::Plain) {
      view.status = PreviewStatus::Loading;
      pending = true;
      start();
    }
  }
  void notify() {
    if (changed) {
      changed();
    }
  }
  void publishTextPage(TextResult& result) {
    const auto page = std::exchange(view.requestedTextPage, 0);
    if (result.shown) {
      view.fullText = std::make_shared<const PreviewTextPage>(std::move(result.text), page, result.pages);
      view.message.clear();
    } else {
      // Keep the previous page or excerpt visible if this read failed.
      view.message = result.message.empty() ? i18n::tr("preview.status.no-text") : std::move(result.message);
    }
  }
  void start() {
    if (!alive || running || !pending || !view.entry) {
      return;
    }
    pending = false;
    running = true;
    cancel.reset(g_cancellable_new());
    struct Work {
      std::shared_ptr<State> owner;
      DirectoryEntry entry;
      std::uint64_t serial;
      bool inferred;
      PreviewSource source;
      std::uint64_t page;
    };
    auto* work = new Work{
        shared_from_this(),
        *view.entry,
        serial,
        view.source == PreviewSource::Plain && !knownText(*view.entry, view.source),
        view.source,
        view.requestedTextPage
    };
    const GioPtr<GTask> task(g_task_new(
        nullptr, cancel.get(),
        [](GObject*, GAsyncResult* result, gpointer) {
          auto* task = G_TASK(result);
          auto& work = *static_cast<Work*>(g_task_get_task_data(task));
          const auto state = work.owner;
          const std::unique_ptr<TextResult> text(static_cast<TextResult*>(g_task_propagate_pointer(task, nullptr)));
          state->running = false;
          if (state->alive && work.serial == state->serial && text) {
            if (work.page) {
              state->publishTextPage(*text);
            } else {
              state->view.text = std::move(text->text);
              state->view.truncated = text->truncated;
              if (!work.inferred || text->shown) {
                state->view.message = std::move(text->message);
              }
              state->view.highlights = std::move(text->highlights);
              state->view.rendered = std::move(text->rendered);
              state->view.status = text->shown || state->view.image ? PreviewStatus::Ready
                  : state->pendingImage                             ? PreviewStatus::Loading
                  : text->error && !work.inferred                   ? PreviewStatus::Error
                                                                    : PreviewStatus::Unavailable;
            }
            state->notify();
          }
          state->start();
        },
        nullptr
    ));
    g_task_set_task_data(task.get(), work, [](gpointer p) { delete static_cast<Work*>(p); });
    g_task_run_in_thread(task.get(), [](GTask* task, gpointer, gpointer data, GCancellable* cancel) {
      const auto& work = *static_cast<Work*>(data);
      std::unique_ptr<TextResult> result;
      try {
        result = std::make_unique<TextResult>(readText(work.entry, cancel, work.inferred, work.source, work.page));
      } catch (const std::exception&) {
        result = std::make_unique<TextResult>();
        result->error = true;
        result->message = i18n::tr("preview.status.read-error");
      }
      g_task_return_pointer(task, result.release(), [](gpointer p) { delete static_cast<TextResult*>(p); });
    });
  }
};
luciole::PreviewService::PreviewService(ThumbnailService& thumbnails) : m_state(std::make_shared<State>(thumbnails)) {
  const std::weak_ptr<State> weak = m_state;
  m_state->metadata.setChangedCallback([weak] {
    if (const auto state = weak.lock(); state && state->alive && state->view.entry) {
      state->updateMetadata();
      state->notify();
    }
  });
  m_state->totals.setChangedCallback([weak] {
    if (const auto state = weak.lock(); state && state->alive && state->view.entry) {
      state->view.totals = state->totals.snapshot();
      state->notify();
    }
  });
}
void luciole::PreviewService::thumbnailsChanged() {
  if (!m_state->alive || !m_state->pendingImage) {
    return;
  }
  m_state->imageChanged();
  m_state->notify();
}
void luciole::PreviewService::setFolderTotals(bool enabled) {
  m_state->folderTotals = enabled;
  if (!enabled && m_state->view.totals.phase != FolderTotalsPhase::Idle) {
    m_state->totals.clear();
    m_state->view.totals = {};
    m_state->notify();
  }
}
void luciole::PreviewService::setFolderSizeLimit(std::size_t items) {
  if (items == m_state->folderSizeLimit) {
    return;
  }
  m_state->folderSizeLimit = items;
  m_state->totals.setItemLimit(items);
  // The shown folder's totals were counted under the old limit; count it again under the new one.
  const auto& entry = m_state->view.entry;
  if (!m_state->folderTotals || !entry || !countsFolderTotals(*entry)) {
    return;
  }
  const std::array<DirectoryEntry, 1> root = {*entry};
  (void)m_state->totals.start(root);
  m_state->view.totals = m_state->totals.snapshot();
  m_state->notify();
}
void luciole::PreviewService::setTimeFormat(TimeFormat timeFormat) {
  if (timeFormat == m_state->timeFormat) {
    return;
  }
  m_state->timeFormat = timeFormat;
  if (m_state->view.entry) {
    m_state->metadata.show(*m_state->view.entry, m_state->options, timeFormat);
    m_state->updateMetadata();
    m_state->notify();
  }
}
luciole::PreviewService::~PreviewService() {
  clear();
  m_state->alive = false;
  m_state->changed = {};
}
void luciole::PreviewService::clear() {
  m_state->totals.clear();
  m_state->metadata.clear();
  if (!m_state->view.entry && !m_state->pendingImage && !m_state->pending) {
    return;
  }
  m_state->resetSelection();
}
void luciole::PreviewService::showTextPage(std::uint64_t page) {
  auto& view = m_state->view;
  if (!view.truncated || view.requestedTextPage || page > (view.fullText ? view.fullText->count : 1)) {
    return;
  }
  if (page == 0) {
    view.fullText.reset();
    view.message = i18n::tr("preview.status.truncated");
  } else {
    view.requestedTextPage = page;
    m_state->pending = true;
    m_state->start();
  }
  m_state->notify();
}
void luciole::PreviewService::show(
    std::optional<DirectoryEntry> entry, int pixels, std::shared_ptr<const FileIconImage> prepared, int documentPage
) {
  const bool document =
      entry && entry->contentType && previewDocumentFormat(*entry->contentType, entry->name) != DocumentFormat::None;
  pixels = ThumbnailService::pixelSizeClass(
      pixels,
      entry && entry->contentType && (entry->contentType->starts_with("image/") || document)
          ? ThumbnailPurpose::Preview
          : ThumbnailPurpose::Thumbnail
  );
  if (!entry) {
    if (m_state->view.entry) {
      clear();
      m_state->notify();
    }
    return;
  }
  const auto source = previewSource(entry->name, entry->contentType.value_or({}));
  const int page = document ? std::max(1, documentPage) : 0;
  if (page > 1) {
    // Prepared browsing thumbnails always show the first page.
    prepared.reset();
  }
  const auto& options = m_state->thumbnails.options();
  const bool unchanged = m_state->view.entry && sameSource(*entry, *m_state->view.entry) && options == m_state->options;
  const bool samePage = unchanged && page == m_state->view.documentPage;
  if (samePage && (m_state->view.fullText || m_state->view.requestedTextPage)) {
    return;
  }
  if (samePage
      && (pixels == m_state->pixels
          || (pixels < m_state->pixels && !m_state->view.imageUpgradeFailed)
          || knownText(*entry, source)
          || (source == PreviewSource::Plain && !m_state->view.text.empty()))) {
    if (prepared && prepared->pixels && (!m_state->view.image || !m_state->view.image->pixels)) {
      m_state->view.image = std::move(prepared);
      m_state->view.status = PreviewStatus::Ready;
      m_state->view.message =
          m_state->view.imageUpgradeFailed ? i18n::tr("preview.status.low-resolution") : std::string();
      m_state->notify();
    }
    return;
  }
  if (samePage && m_state->view.image && m_state->view.image->pixels) {
    prepared = m_state->view.image;
  }
  std::string retainedText;
  std::shared_ptr<const std::vector<PreviewHighlightSpan>> retainedHighlights;
  std::string retainedMessage;
  bool retainedTruncation = false;
  if (samePage && source == PreviewSource::Svg && !m_state->view.text.empty()) {
    retainedText = std::move(m_state->view.text);
    retainedHighlights = std::move(m_state->view.highlights);
    retainedMessage = std::move(m_state->view.message);
    retainedTruncation = m_state->view.truncated;
  }
  m_state->resetSelection();
  auto& state = *m_state;
  state.pixels = pixels;
  state.options = options;
  state.view.entry = *entry;
  state.view.source = source;
  state.view.text = std::move(retainedText);
  state.view.truncated = retainedTruncation;
  state.view.highlights = std::move(retainedHighlights);
  state.view.documentPage = page;
  state.metadata.show(*entry, options, state.timeFormat);
  state.updateMetadata();
  // Folder contents are calculated once per selection: a new selection supersedes the running walk, while the same
  // folder keeps its totals across preview size changes.
  if (state.folderTotals && countsFolderTotals(*entry)) {
    if (!unchanged) {
      const std::array<DirectoryEntry, 1> root = {*entry};
      (void)state.totals.start(root);
    }
    state.view.totals = state.totals.snapshot();
  } else {
    state.totals.clear();
  }
  state.view.status = PreviewStatus::Unavailable;
  // The view shows the type icon while loading or when nothing renders, and the Details card names the type, so
  // only real failures need a message.
  state.view.message = std::move(retainedMessage);
  if (entry->type == luciole::FileType::Regular && !entry->symlink && luciole::entryAccess(*entry).read != false) {
    state.view.status = PreviewStatus::Loading;
    if (knownText(*entry, source)) {
      state.pending = true;
      state.start();
    } else {
      if (prepared && prepared->pixels) {
        state.view.image = std::move(prepared);
        state.view.status = PreviewStatus::Ready;
      }
      state.pendingImage = state.thumbnails.request(*entry, pixels, true, ThumbnailPurpose::Preview, std::max(1, page));
      if (!state.pendingImage && !state.view.image) {
        state.view.status = page > 1 ? PreviewStatus::Error : PreviewStatus::Unavailable;
        if (page > 1) {
          state.view.message = i18n::tr("preview.status.page-unavailable");
        }
        state.tryTextFallback();
      } else {
        state.imageChanged();
      }
      if (source == PreviewSource::Svg && state.view.text.empty()) {
        state.pending = true;
        state.start();
      }
    }
  }
  state.notify();
}
void luciole::PreviewService::setChangedCallback(std::function<void()> callback) {
  m_state->changed = std::move(callback);
}
const luciole::PreviewSnapshot& luciole::PreviewService::snapshot() const { return m_state->view; }
bool luciole::PreviewService::busy() const {
  return m_state->metadata.busy() || m_state->running || m_state->pending || m_state->pendingImage != nullptr;
}
