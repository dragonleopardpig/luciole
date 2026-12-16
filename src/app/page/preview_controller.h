#pragma once

#include "app/page/source_editor_controller.h"
#include "render/scene/node.h"

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace luciole {
  struct ApplicationChoice;
  class BrowserController;
  struct DirectoryEntry;
  class FileIconCache;
  class FileLauncher;
  class PreviewService;
  class ThumbnailService;
} // namespace luciole

struct KeyboardEvent;
struct PointerEvent;
class ApplicationChooserController;
class FilePreviewView;
class PageContext;
class RenderContext;
class ScratchpadController;
class VideoPreview;

// File preview: the preview pane beside the file list and the quick preview dialog.
class PreviewController {
public:
  PreviewController(
      PageContext& page, luciole::PreviewService& preview, luciole::ThumbnailService& thumbnails,
      luciole::FileIconCache& icons, RenderContext& renderer, ApplicationChooserController& applications,
      ScratchpadController& scratchpad, luciole::FileLauncher& launcher
  );
  ~PreviewController();

  // The markdown_editor setting: the desktop file id of the visual Markdown editor; empty or not installed hides
  // the Edit in… button.
  // The app the Edit in… button opens Markdown files with: a desktop file id, empty for the system's default
  // Markdown app, or kNoMarkdownEditor for none.
  void setMarkdownEditor(const std::string& desktopId);

  // Asks the preview service for the selected item at the size the pane or popup shows it.
  void sync();
  void showQuickPreview();
  bool selectionKey(const KeyboardEvent& event);
  bool adjustmentWheel(const PointerEvent& event, bool quick, std::uint32_t modifiers);
  bool editorKey(const KeyboardEvent& event) { return m_sourceEditor.keyboard(event); }
  // Pictures dropped on the pane's formatted Markdown editor: images in the note.
  std::optional<luciole::FileDropTarget> pictureDrop(float x, float y) { return m_sourceEditor.pictureDrop(x, y); }
  bool editorDocked() const { return m_sourceEditor.docked(); }
  bool pendingEdits() const { return m_sourceEditor.pendingChanges(); }
  bool savingEdits() const { return m_sourceEditor.saving(); }
  void discardEdits() { m_sourceEditor.close(); }
  bool quickPreviewExpanded() const;
  // Keyboard hook in BrowserPage::keyboard() while the popup is shown: the quick preview closes and steps through
  // items.
  bool quickPreviewKey(const KeyboardEvent& event);
  // Layout hook in BrowserPage::prepare(): shows and arranges the pane when `show`, hides it otherwise.
  void layoutPane(bool show);
  // BrowserPage::deactivate(): hides the pane and clears its image.
  void hidePane();
  void stopVideo() { m_video.reset(); }
  bool videoFullscreen() const;
  bool videoKey(const KeyboardEvent& event);
  // Dialog frame hook, before the dialog measures itself: sizes and syncs the quick preview.
  void layoutQuickPreview();

  // Pane rectangle the workspace reserves; empty while no pane fits.
  const std::optional<LayoutRect>& bounds() const { return m_bounds; }
  // `column`: the bounds are Column view's third column, where the preview has no close button.
  void setBounds(std::optional<LayoutRect> bounds, bool column = false) {
    m_bounds = bounds;
    m_column = column;
  }

private:
  static bool video(const luciole::DirectoryEntry& entry);
  // The browser whose selection the pane previews: Column view's current column, or the file list.
  luciole::BrowserController& shownBrowser();
  // The videos the shown browser lists, in its order, for the player's Next and Previous; and the one to select
  // after either.
  std::vector<std::string> videos();
  void selectVideo(const std::string& path);
  void openPreviewed(bool with);
  // Opens the previewed file in the editor here: its source, or `formatted` Markdown with a toolbar.
  void editPreviewed(bool quick, bool formatted = false);
  // Opens the previewed Markdown file in the visual editor's own window; the preview follows its saves.
  void editVisually(bool quick);
  // The Edit in… button's tooltip, or empty when no app edits Markdown.
  [[nodiscard]] std::string visualEditorTooltip() const;
  void toggleQuickPreviewExpanded();
  void showDocumentPage(bool quick, int page);
  std::unique_ptr<FilePreviewView> makeView(bool quick);
  // The quick preview's content size within the window.
  std::pair<float, float> quickPreviewSize() const;

  PageContext& m_page;
  luciole::PreviewService& m_preview;
  luciole::ThumbnailService& m_thumbnails;
  luciole::FileIconCache& m_icons;
  RenderContext& m_renderer;
  ApplicationChooserController& m_applications;
  ScratchpadController& m_scratchpad;
  luciole::FileLauncher& m_launcher;
  SourceEditorController m_sourceEditor;
  std::string m_markdownEditorId;
  std::unique_ptr<luciole::ApplicationChoice> m_markdownEditor;
  FilePreviewView* m_view = nullptr;
  FilePreviewView* m_quickPreview = nullptr;
  std::shared_ptr<VideoPreview> m_video;
  bool m_expandQuickPreview = false;
  int m_sideTextZoom = 100, m_quickTextZoom = 100;
  int m_sideImageZoom = 100, m_quickImageZoom = 100;
  int m_sideDocumentPage = 1, m_quickDocumentPage = 1;
  std::optional<luciole::Location> m_documentLocation;
  std::optional<LayoutRect> m_bounds;
  bool m_column = false;
  std::shared_ptr<int> m_lifetime = std::make_shared<int>(0);
};
