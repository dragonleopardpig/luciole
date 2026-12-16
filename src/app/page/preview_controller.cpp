#include "app/page/preview_controller.h"

#include "app/page/active_popup.h"
#include "app/page/application_chooser_controller.h"
#include "app/page/page_context.h"
#include "app/page/scratchpad_controller.h"
#ifdef LUCIOLE_EMBEDDED_VIDEO
#include "app/page/video_preview.h"
#endif
#include "browser/browser_controller.h"
#include "config/settings.h"
#include "core/deferred_call.h"
#include "core/input/key_symbols.h"
#include "fs/file_metadata.h"
#include "i18n/i18n.h"
#include "platform/desktop_integration.h"
#include "platform/file_launcher.h"
#include "render/render_context.h"
#include "thumbnails/document_provider.h"
#include "thumbnails/preview_service.h"
#include "thumbnails/thumbnail_service.h"
#include "ui/browser/action_shortcuts.h"
#include "ui/browser/preview_layout.h"
#include "ui/builders.h"
#include "ui/controls/file_preview_view.h"
#include "wayland/popup_surface.h"
#include "wayland/wayland_seat.h"

#include <algorithm>
#include <utility>
#include <wayland-client-protocol.h>

using Action = luciole::BrowserAction;

PreviewController::PreviewController(
    PageContext& page, luciole::PreviewService& preview, luciole::ThumbnailService& thumbnails,
    luciole::FileIconCache& icons, RenderContext& renderer, ApplicationChooserController& applications,
    ScratchpadController& scratchpad, luciole::FileLauncher& launcher
)
    : m_page(page), m_preview(preview), m_thumbnails(thumbnails), m_icons(icons), m_renderer(renderer),
      m_applications(applications), m_scratchpad(scratchpad), m_launcher(launcher), m_sourceEditor(page) {}

PreviewController::~PreviewController() = default;

void PreviewController::setMarkdownEditor(const std::string& desktopId) {
  const auto before = m_markdownEditor ? m_markdownEditor->id : std::string();
  const bool same = desktopId == m_markdownEditorId;
  m_markdownEditorId = desktopId;
  auto found = desktopId.empty()                ? luciole::defaultApplication("text/markdown")
      : desktopId == luciole::kNoMarkdownEditor ? std::nullopt
                                                : luciole::installedApplication(desktopId);
  // Luciole is no Markdown editor, even when it is made the default for Markdown files.
  if (found && found->id.starts_with("dev.noctalia.luciole")) {
    found.reset();
  }
  m_markdownEditor = found ? std::make_unique<luciole::ApplicationChoice>(std::move(*found)) : nullptr;
  if (same && before == (m_markdownEditor ? m_markdownEditor->id : std::string())) {
    return;
  }
  bool shown = false;
  for (auto* view : {m_view, m_quickPreview}) {
    if (view) {
      view->setVisualEditor(visualEditorTooltip());
      shown = true;
    }
  }
  if (shown) {
    m_page.requestSync();
  }
}

std::string PreviewController::visualEditorTooltip() const {
  if (!m_markdownEditor) {
    return {};
  }
  return m_markdownEditorId.empty() ? i18n::tr("preview.edit.visual-default", "app", m_markdownEditor->name)
                                    : i18n::tr("preview.edit.visual", "app", m_markdownEditor->name);
}

void PreviewController::sync() {
  auto* surface = m_page.popupSurface();
  const bool quick = m_quickPreview && surface;
  if ((!quick && (!m_bounds || m_scratchpad.docked() || m_sourceEditor.docked()))
      || !m_page.active()
      || m_page.overlay()
      || m_page.thumbnailsPaused()) {
    m_preview.clear();
    return;
  }
  auto& model = (m_column && !quick ? m_page.locationBrowser() : m_page.browser()).model();
  const auto selected = model.selectedIds();
  const auto* item = selected.size() == 1 && model.selectionAvailable() ? model.entry(selected.front()) : nullptr;
  // A Recent item previews the file it stands for.
  const auto file = item && item->recentTarget() ? std::optional(item->atRecentTarget()) : std::nullopt;
  const auto* entry = file ? &*file : item;
  if (entry && (entry->metadataPending || entry->metadataFailed)) {
    m_preview.clear();
    return;
  }
  const auto documentLocation = entry
          && entry->contentType
          && luciole::previewDocumentFormat(*entry->contentType, entry->name) != luciole::DocumentFormat::None
      ? std::optional(entry->location())
      : std::nullopt;
  if (documentLocation != m_documentLocation) {
    m_documentLocation = documentLocation;
    m_sideDocumentPage = m_quickDocumentPage = 1;
  }
  auto& documentPage = quick ? m_quickDocumentPage : m_sideDocumentPage;
  const auto& current = m_preview.snapshot();
  if (documentLocation
      && current.entry
      && current.entry->location() == *documentLocation
      && current.documentPages > 0) {
    documentPage = std::min(documentPage, current.documentPages);
  }
  const auto prepared = entry && documentPage == 1 ? m_thumbnails.prepared(*entry) : nullptr;
  const auto image = entry
          && current.entry
          && entry->id == current.entry->id
          && entry->location() == current.entry->location()
          && (!documentLocation || documentPage == current.documentPage)
          && current.image
          && current.image->pixels
      ? current.image
      : prepared;
  const auto* pixels = image && image->pixels ? &*image->pixels : nullptr;
  const auto size = quick ? quickPreviewSize() : std::pair{m_bounds->width, m_bounds->height};
  const auto& renderer = quick ? surface->renderTarget().renderer() : m_page.surface().renderTarget().renderer();
  const bool zoomable = entry && entry->contentType && (documentLocation || entry->contentType->starts_with("image/"));
  const float scale = renderer.renderScale()
      * (zoomable ? static_cast<float>(quick ? m_quickImageZoom : m_sideImageZoom) / 100.0F : 1.0F);
  const int pixelSide = luciole::previewImagePixels(
      pixels ? pixels->width : 0, pixels ? pixels->height : 0, size.first, size.second, scale, quick
  );
  m_preview.show(entry ? std::optional(*entry) : std::nullopt, pixelSide, prepared, documentPage);
}

void PreviewController::showDocumentPage(bool quick, int page) {
  const auto& snapshot = m_preview.snapshot();
  if (!m_page.active() || quick != (m_quickPreview != nullptr) || page < 1 || page > snapshot.documentPages) {
    return;
  }
  auto& current = quick ? m_quickDocumentPage : m_sideDocumentPage;
  if (page != current) {
    current = page;
    sync();
  }
}

void PreviewController::openPreviewed(bool with) {
  const auto entry = m_preview.snapshot().entry;
  if (!entry) {
    return;
  }
  if (m_column && !m_quickPreview) {
    m_page.focusCurrentColumn();
  }
  const auto request = m_page.requestFor({*entry});
  const std::weak_ptr<int> lifetime = m_lifetime;
  DeferredCall::callLater([this, lifetime, request, entry, with] {
    if (lifetime.expired() || !m_page.active()) {
      return;
    }
    if (!m_page.actionState(with ? Action::OpenWith : Action::Open, request).enabled) {
      m_page.actionError(i18n::tr("preview.error.source-changed"));
      return;
    }
    if (with) {
      m_applications.show(*entry);
    } else {
      m_page.dismissPopup();
      m_page.dispatchAction(Action::Open, request);
    }
  });
}

void PreviewController::editPreviewed(bool quick, bool formatted) {
  const auto entry = m_preview.snapshot().entry;
  if (!entry || m_page.choosing()) {
    return;
  }
  const auto location = entry->location();
  const std::weak_ptr<int> alive = m_lifetime;
  DeferredCall::callLater([this, alive, location, quick, formatted] {
    if (!alive.expired() && m_page.active() && (!quick || m_quickPreview)) {
      const auto& current = m_preview.snapshot().entry;
      if (current && current->location() == location) {
        m_sourceEditor.open(location, quick, formatted);
      }
    }
  });
}

void PreviewController::editVisually(bool quick) {
  // The system's default may have changed since the button was shown: open the one it has now.
  if (m_markdownEditorId.empty()) {
    setMarkdownEditor(m_markdownEditorId);
  }
  const auto entry = m_preview.snapshot().entry;
  if (!entry || m_page.choosing() || !m_markdownEditor) {
    return;
  }
  if (m_column && !quick) {
    m_page.focusCurrentColumn();
  }
  const auto request = m_page.requestFor({*entry});
  const std::weak_ptr<int> lifetime = m_lifetime;
  DeferredCall::callLater([this, lifetime, request, entry, quick] {
    if (lifetime.expired() || !m_page.active() || !m_markdownEditor || (quick && !m_quickPreview)) {
      return;
    }
    if (!m_page.actionState(Action::OpenWith, request).enabled) {
      m_page.actionError(i18n::tr("preview.error.source-changed"));
      return;
    }
    if (quick) {
      m_page.dismissPopup();
    }
    m_launcher.openWith(entry->location(), *m_markdownEditor);
  });
}

std::unique_ptr<FilePreviewView> PreviewController::makeView(bool quick) {
  std::function<void()> scratchpad;
  if (quick && m_scratchpad.available()) {
    scratchpad = [this] {
      const std::weak_ptr<int> alive = m_lifetime;
      DeferredCall::callLater([this, alive] {
        if (!alive.expired() && m_quickPreview) {
          m_scratchpad.toggle(false);
        }
      });
    };
  }
  std::function<void()> edit, visualEdit, formattedEdit;
  if (!m_page.choosing()) {
    edit = [this, quick] { editPreviewed(quick); };
    visualEdit = [this, quick] { editVisually(quick); };
#ifdef LUCIOLE_VISUAL_MARKDOWN
    formattedEdit = [this, quick] { editPreviewed(quick, true); };
#endif
  }
  auto view = std::make_unique<FilePreviewView>(
      m_icons, quick, quick ? m_quickTextZoom : m_sideTextZoom, quick ? m_quickImageZoom : m_sideImageZoom,
      FilePreviewView::Actions{
          .close =
              [this, quick] {
                if (quick) {
                  m_page.dismissPopup();
                } else {
                  m_page.dispatchAction(Action::ShowPreview);
                }
              },
          .open = [this] { openPreviewed(false); },
          .openWith = [this] { openPreviewed(true); },
          .toggleExpanded = [this] { toggleQuickPreviewExpanded(); },
          .scratchpad = std::move(scratchpad),
          .edit = std::move(edit),
          .editVisually = std::move(visualEdit),
          .editFormatted = std::move(formattedEdit),
          .imageZoomChanged = [this] { sync(); },
          .presentationChanged =
              [this, quick] {
                if (quick && m_page.popupSurface()) {
                  m_page.popupSurface()->requestLayout();
                } else {
                  m_page.requestSync();
                }
              },
          .showDocumentPage = [this, quick](int page) { showDocumentPage(quick, page); },
          .showTextPage = [this](std::uint64_t page) { m_preview.showTextPage(page); }
      }
  );
  view->setVisualEditor(visualEditorTooltip());
  return view;
}

bool PreviewController::quickPreviewExpanded() const {
  const auto& view = m_preview.snapshot();
  return m_quickPreview
      && m_expandQuickPreview
      && view.entry
      && (!view.text.empty()
          || (view.status == luciole::PreviewStatus::Loading
              && view.entry->contentType
              && luciole::contentTypeIsText(*view.entry->contentType)));
}

void PreviewController::toggleQuickPreviewExpanded() {
  if (m_quickPreview && m_page.popupSurface() && !m_preview.snapshot().text.empty()) {
    m_expandQuickPreview = !m_expandQuickPreview;
    m_page.popupSurface()->requestLayout();
  }
}

std::pair<float, float> PreviewController::quickPreviewSize() const {
  const auto windowHeight = static_cast<float>(m_page.surface().height());
  if (quickPreviewExpanded()) {
    return {m_page.dialogWidth(DialogWidth::Large), std::max(1.0F, windowHeight - 64.0F)};
  }
  return {m_page.dialogWidth(DialogWidth::Medium), std::max(1.0F, std::min(620.0F, windowHeight - 48.0F))};
}

void PreviewController::showQuickPreview() {
  m_expandQuickPreview = false;
  const auto height = quickPreviewSize().second;
  auto view = makeView(true);
  auto* control = view.get();
  view->setFlexGrow(1);
  m_page.showDialog(
      ui::column({.align = FlexAlign::Stretch, .minHeight = height, .maxHeight = height}, std::move(view)),
      DialogWidth::Medium, PopupDismiss::OutsideClick
  );
  if (m_page.popupSurface()) {
    m_page.activePopup().bind(ActivePopup::Kind::QuickPreview, [this] { m_quickPreview = nullptr; });
    m_quickPreview = control;
    sync();
  }
}

bool PreviewController::selectionKey(const KeyboardEvent& event) {
  auto* view = m_page.popupSurface() ? m_quickPreview : m_view;
  return view && event.pressed && !event.preedit && view->selectionKey(event.sym, event.modifiers);
}

bool PreviewController::adjustmentWheel(const PointerEvent& event, bool quick, std::uint32_t modifiers) {
  auto* view = quick ? m_quickPreview : m_view;
  if (!view || (modifiers != 0 && modifiers != KeyMod::Ctrl) || event.axis != WL_POINTER_AXIS_VERTICAL_SCROLL) {
    return false;
  }
  const float steps = event.axisValue120 != 0 ? static_cast<float>(event.axisValue120) / 120.0F
      : event.axisDiscrete != 0               ? static_cast<float>(event.axisDiscrete)
                                              : static_cast<float>(event.axisValue) / 15.0F;
  return view->adjustmentWheel(
      static_cast<float>(event.sx), static_cast<float>(event.sy), steps, modifiers == KeyMod::Ctrl
  );
}

bool PreviewController::quickPreviewKey(const KeyboardEvent& event) {
  if (!m_quickPreview || !event.pressed || event.preedit) {
    return false;
  }
  using K = luciole::KeybindCommand;
  const bool cancel = luciole::keybindMatches(K::Cancel, event.sym, event.modifiers);
  const bool up = luciole::keybindMatches(K::MoveUp, event.sym, event.modifiers);
  const bool down = luciole::keybindMatches(K::MoveDown, event.sym, event.modifiers);
  const bool left = luciole::keybindMatches(K::MoveLeft, event.sym, event.modifiers);
  const bool right = luciole::keybindMatches(K::MoveRight, event.sym, event.modifiers);
  const bool navigation = up || down || left || right;
  const bool quickPreview = luciole::shortcutMatches(Action::QuickPreview, event.sym, event.modifiers);
  if (!cancel && !navigation && !quickPreview && event.modifiers != 0) {
    return false;
  }
  if (cancel || quickPreview) {
    m_page.dismissPopup();
    return true;
  }
  // Navigation walks the files as in the view behind: one item left/right, one list row or grid row up/down.
  const bool vertical = up || down;
  const bool previous = left || up;
  if (navigation) {
    auto& model = m_page.browser().model();
    const auto& rows = model.rows();
    const auto selected = model.selectedIds();
    if (selected.size() == 1) {
      const auto found = std::ranges::find(rows, selected.front());
      if (found != rows.end()) {
        if (m_page.viewMode() == luciole::ViewMode::Compact && !vertical && m_page.fileList()) {
          // The grid counts the rows of its last layout, which can precede a removal: stay inside the model's rows.
          const auto index = std::min(
              m_page.fileList()->horizontalIndex(static_cast<std::size_t>(found - rows.begin()), left ? -1 : 1),
              rows.size() - 1
          );
          model.select(rows[index]);
          sync();
          m_page.popupSurface()->requestLayout();
          return true;
        }
        const auto stride = vertical && m_page.viewMode() == luciole::ViewMode::Grid && m_page.fileList()
            ? static_cast<std::ptrdiff_t>(std::max<std::size_t>(1, m_page.fileList()->layoutColumnCount()))
            : 1;
        // Clamped like the grid: Down from the last full row lands on the last item.
        const auto index = std::clamp(
            static_cast<std::ptrdiff_t>(found - rows.begin()) + (previous ? -stride : stride), std::ptrdiff_t{0},
            static_cast<std::ptrdiff_t>(rows.size()) - 1
        );
        model.select(rows[static_cast<std::size_t>(index)]);
      }
    }
    sync();
    m_page.popupSurface()->requestLayout();
    return true;
  }
  return false;
}

bool PreviewController::videoFullscreen() const {
#ifdef LUCIOLE_EMBEDDED_VIDEO
  return m_video && m_video->fullscreen();
#else
  return false;
#endif
}

bool PreviewController::videoKey(const KeyboardEvent& event) {
#ifdef LUCIOLE_EMBEDDED_VIDEO
  return m_video && m_video->keyboard(event);
#else
  (void)event;
  return false;
#endif
}

void PreviewController::layoutPane(bool show) {
  auto& surface = m_page.surface();
  const bool editing = m_sourceEditor.layout(show ? m_bounds : std::nullopt);
  if (m_bounds && show && !editing) {
    if (!m_view) {
      auto view = makeView(false);
      m_view = view.get();
      view->setParticipatesInLayout(false);
      view->setZIndex(20);
      m_page.sceneRoot().addChild(std::move(view));
    }
    const auto& snapshot = m_preview.snapshot();
    m_view->setVisible(true);
    m_view->setClosable(!m_column);
    m_view->setFill(colorSpecFromRole(ColorRole::Surface, static_cast<float>(m_page.settings().backgroundOpacity)));
    m_view->sync(
        snapshot, m_bounds->width, m_bounds->height,
        snapshot.entry ? (m_column ? m_page.locationBrowser() : m_page.browser()).model().typeLabel(snapshot.entry->id)
                       : "",
        m_page.settings().presentation.timeFormat
    );
    // Releasing a shown fallback icon every layout would drop its texture before the async upload lands.
    if (!m_view->showsImage()) {
      m_view->clear(surface.renderTarget().renderer());
    }
    m_view->arrangeFilling(surface.renderTarget().renderer(), *m_bounds);
#ifdef LUCIOLE_EMBEDDED_VIDEO
    const auto& entry = snapshot.entry;
    const auto path = !m_quickPreview && entry && video(*entry) ? entry->location().nativePath() : std::nullopt;
    if (!path) {
      stopVideo();
    } else {
      // After the player's Next or Previous, the view selects the video it went on to, and the player plays on.
      if (!m_video || m_video->path() != *path) {
        stopVideo();
        m_video = std::make_shared<VideoPreview>(
            m_page, m_renderer, m_view->stage(), *path,
            VideoPreview::Neighbours{
                .videos = [this] { return videos(); }, .moved = [this](const std::string& moved) { selectVideo(moved); }
            }
        );
      }
      m_video->layout();
    }
#endif
  } else if (m_view) {
    stopVideo();
    m_view->setVisible(false);
    m_view->clear(surface.renderTarget().renderer());
  }
}

bool PreviewController::video(const luciole::DirectoryEntry& entry) {
  return entry.type == luciole::FileType::Regular && entry.contentType && entry.contentType->starts_with("video/");
}

luciole::BrowserController& PreviewController::shownBrowser() {
  return m_column ? m_page.locationBrowser() : m_page.browser();
}

std::vector<std::string> PreviewController::videos() {
  const auto& model = shownBrowser().model();
  std::vector<std::string> result;
  for (const auto id : model.rows()) {
    if (const auto* entry = model.entry(id); entry && video(*entry)) {
      if (auto path = entry->location().nativePath()) {
        result.push_back(std::move(*path));
      }
    }
  }
  return result;
}

void PreviewController::selectVideo(const std::string& path) {
  auto& model = shownBrowser().model();
  for (const auto id : model.rows()) {
    const auto* entry = model.entry(id);
    if (entry && entry->location().nativePath() == path) {
      if (model.select(id)) {
        m_page.revealRow(id);
      }
      return;
    }
  }
}

void PreviewController::hidePane() {
  stopVideo();
  m_preview.clear();
  m_sourceEditor.layout(std::nullopt);
  if (m_view) {
    m_view->setVisible(false);
  }
  if (m_view && m_renderer.makeCurrent(m_page.surface().renderTarget())) {
    m_view->clear(m_page.surface().renderTarget().renderer());
  }
}

void PreviewController::layoutQuickPreview() {
  if (!m_quickPreview) {
    return;
  }
  // Before the dialog measures itself: the preview has a fixed height that follows the window.
  const auto [width, height] = quickPreviewSize();
  auto* root = m_page.activePopup().root();
  root->setMinHeight(height);
  root->setMaxHeight(height);
  const auto& snapshot = m_preview.snapshot();
  m_quickPreview->sync(
      snapshot, width, height, snapshot.entry ? m_page.browser().model().typeLabel(snapshot.entry->id) : "",
      m_page.settings().presentation.timeFormat, quickPreviewExpanded()
  );
  if (!m_quickPreview->showsImage()) {
    m_quickPreview->clear(m_page.popupSurface()->renderTarget().renderer());
  }
}
