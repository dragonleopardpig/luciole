#pragma once

#include "model/directory_options.h"
#include "thumbnails/preview_service.h"
#include "ui/browser/file_icon.h"
#include "ui/controls/flex.h"
#include "ui/signal.h"

class Label;
class Button;
class ScrollView;
class FileMetadataView;
class SelectableLabel;
class StructuredPreviewView;
class FilePreviewView final : public Flex {
public:
  struct Actions {
    std::function<void()> close, open, openWith, toggleExpanded, scratchpad, edit, editVisually, editFormatted,
        imageZoomChanged, presentationChanged;
    std::function<void(int)> showDocumentPage;
    std::function<void(std::uint64_t)> showTextPage;
  };
  // `quick` builds the quick preview dialog (dialog chrome, the file name as title);
  // otherwise the flush docked pane. Both show the file facts in a Details card.
  FilePreviewView(luciole::FileIconCache& icons, bool quick, int& textZoom, int& imageZoom, Actions actions);
  // The docked pane's close button; Column view's preview column has none, as in HyprFM.
  void setClosable(bool closable);
  // The Edit in… button's tooltip, naming the app that edits Markdown in its own window; empty hides the button.
  void setVisualEditor(const std::string& tooltip);
  void sync(
      const luciole::PreviewSnapshot& snapshot, float width, float height, std::string_view typeLabel = {},
      luciole::TimeFormat timeFormat = luciole::TimeFormat::Hour24, bool expanded = false
  );
  // The docked pane's arrange: after laying out, the stage takes the height left under the facts (never less than
  // the size sync() gave it), so the preview reaches the bottom of the pane like HyprFM's preview column.
  void arrangeFilling(Renderer& renderer, const LayoutRect& rect);
  Node& stage() { return *m_stage; }
  // False while the image row is hidden (no selection, or a text preview); only then may its texture be released.
  [[nodiscard]] bool showsImage() const;
  void clear(Renderer& renderer);
  bool selectionKey(std::uint32_t sym, std::uint32_t modifiers);
  bool adjustmentWheel(float x, float y, float steps, bool zoom);

private:
  class ImageArea;
  void buildHeader(Actions& actions);
  void fitDockHeader(float width);
  void buildPageControls();
  void updateTextHighlights();
  void updateZoomControls();
  void setZoom(int requested);
  int zoom() const;
  void stepDocument(int direction);
  void setStageHeight(float height);

  luciole::FileIcon* m_image;
  Label *m_heading, *m_name, *m_status;
  SelectableLabel* m_text;
  StructuredPreviewView* m_rendered;
  ImageArea* m_imageArea;
  FileMetadataView* m_metadata;
  Flex* m_dockHeader = nullptr;
  Flex* m_dockTitle = nullptr;
  Flex *m_documentControls, *m_zoomControls;
  Label* m_pageNumber;
  Button *m_firstPage, *m_previousPage, *m_nextPage, *m_lastPage, *m_zoomOut, *m_zoomReset, *m_zoomIn;
  Button* m_expandPreview = nullptr;
  Button* m_edit = nullptr;
  Button* m_editVisually = nullptr;
  Button* m_editFormatted = nullptr;
  std::string m_visualEditor;
  Button* m_close = nullptr;
  Button* m_sourceToggle = nullptr;
  Button* m_fullText = nullptr;
  bool m_expanded = false;
  // The stage height sync() set, and whether the stage shows an image (sized to the stage) or an icon.
  float m_baseStageHeight = 0.0F;
  bool m_stageImage = false;
  bool m_showSource = false;
  // The fixed preview box, the text page shown in it in place of the image, and the status badge on Details.
  Flex *m_details, *m_stage, *m_page, *m_statusPill;
  Button *m_open, *m_openWith;
  ScrollView *m_scroll, *m_textScroll;
  std::string m_location;
  bool m_quick;
  int& m_textZoom;
  int& m_imageZoom;
  bool m_zoomImage = false;
  int m_documentPage = 0, m_documentPages = 0;
  std::uint64_t m_textPage = 0, m_textPages = 0;
  float m_zoomWheelSteps = 0.0F, m_pageWheelSteps = 0.0F;
  std::function<void()> m_imageZoomChanged;
  std::function<void()> m_presentationChanged;
  std::function<void(int)> m_showDocumentPage;
  std::function<void(std::uint64_t)> m_showTextPage;
  std::shared_ptr<const std::vector<luciole::PreviewHighlightSpan>> m_highlights;
  std::string m_sourceText;
  Signal<>::ScopedConnection m_paletteConn;
};
