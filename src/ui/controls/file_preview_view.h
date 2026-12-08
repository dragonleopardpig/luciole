#pragma once

#include "model/directory_options.h"
#include "thumbnails/preview_service.h"
#include "ui/browser/file_icon.h"
#include "ui/controls/flex.h"
#include "ui/signal.h"

class Label;
class Button;
class InputArea;
class ScrollView;
class FileMetadataView;
class SelectableLabel;
class FilePreviewView final : public Flex {
public:
  struct Actions {
    std::function<void()> close, open, openWith, toggleExpanded, scratchpad, edit;
    std::function<void(int)> showDocumentPage;
  };
  // `quick` builds the quick preview dialog (dialog chrome, the file name as title, Open as the primary action);
  // otherwise the flush docked pane. Both show the file facts in a Details card.
  FilePreviewView(luciole::FileIconCache& icons, bool quick, int& textZoom, Actions actions);
  void sync(
      const luciole::PreviewSnapshot& snapshot, float width, float height, std::string_view typeLabel = {},
      luciole::TimeFormat timeFormat = luciole::TimeFormat::Hour24, bool expanded = false
  );
  // False while the image row is hidden (no selection, or a text preview); only then may its texture be released.
  [[nodiscard]] bool showsImage() const;
  void clear(Renderer& renderer);
  bool selectionKey(std::uint32_t sym, std::uint32_t modifiers);
  bool adjustmentWheel(float x, float y, float steps, bool zoom);

private:
  void updateTextHighlights();
  void setTextZoom(int zoom);
  void stepDocument(int direction);

  luciole::FileIcon* m_image;
  Label *m_heading, *m_name, *m_status;
  SelectableLabel* m_text;
  InputArea* m_documentFocus;
  FileMetadataView* m_metadata;
  Flex *m_documentControls, *m_zoomControls;
  Label* m_pageNumber;
  Button *m_previousPage, *m_nextPage, *m_zoomOut, *m_zoomReset, *m_zoomIn;
  Button* m_expandPreview = nullptr;
  Button* m_edit = nullptr;
  bool m_expanded = false;
  // The fixed preview box, the text page shown in it in place of the image, and the status badge on Details.
  Flex *m_details, *m_stage, *m_page, *m_statusPill;
  Button *m_open, *m_openWith;
  ScrollView *m_scroll, *m_textScroll;
  std::string m_location;
  bool m_quick;
  int& m_textZoom;
  int m_documentPage = 0, m_documentPages = 0;
  float m_wheelSteps = 0.0F;
  std::function<void(int)> m_showDocumentPage;
  std::shared_ptr<const std::vector<luciole::PreviewHighlightSpan>> m_highlights;
  std::string m_sourceText;
  Signal<>::ScopedConnection m_paletteConn;
};
