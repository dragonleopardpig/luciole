#pragma once

#include "clipboard/text_clipboard.h"
#include "fs/editable_text.h"
#include "render/scene/node.h"

#include <memory>
#include <optional>
#include <string>

class Flex;
class InputArea;
class PageContext;
struct KeyboardEvent;

// Edits a previewed text file in the preview pane, or in the quick preview's dialog: its source as text, or a
// Markdown file formatted, with a toolbar, where the editor writes the Markdown.
class SourceEditorController {
public:
  explicit SourceEditorController(PageContext& page) : m_page(page) {}

  void open(luciole::Location location, bool popup, bool formatted = false);
  bool layout(const std::optional<LayoutRect>& bounds);
  bool keyboard(const KeyboardEvent& event);
  bool docked() const { return m_location.has_value() && !m_popupMode; }
  bool pendingChanges() const { return m_saving || (m_document && m_document->text != m_text); }
  bool saving() const { return m_saving; }
  // The open editor is the formatted Markdown one.
  bool formatted() const { return m_location.has_value() && m_formatted; }
  // Picture files dropped on the formatted editor in the pane go in as images where they drop: those under the
  // note's folder as they are, others copied to an images folder beside the note. Nothing elsewhere.
  std::optional<luciole::FileDropTarget> pictureDrop(float x, float y);
  void close();

private:
  std::unique_ptr<Flex> makeView();
  // Puts the file's text in a view once it is read.
  void load(Flex& view) const;
  [[nodiscard]] InputArea* focusTarget(Flex& view) const;
  [[nodiscard]] bool ownsInput(Flex& view, const InputArea* focus) const;
  [[nodiscard]] bool busy(Flex& view) const;
  void syncView(Flex& view) const;
  void focus(InputArea* area);
  void save();
  void requestClose();
  void sync();

  PageContext& m_page;
  std::optional<luciole::Location> m_location;
  std::optional<luciole::EditableText> m_document;
  std::string m_text, m_message;
  Flex* m_dock = nullptr;
  Flex* m_popup = nullptr;
  // The views are formatted Markdown editors; set when the editor opens, which drops the dock of the last one.
  bool m_formatted = false;
  bool m_popupMode = false, m_focus = false, m_saving = false, m_confirmDiscard = false;
  std::shared_ptr<int> m_request;
};
