#pragma once

#include "fs/editable_text.h"
#include "render/scene/node.h"

#include <memory>
#include <optional>
#include <string>

class PageContext;
class TextEditorView;
struct KeyboardEvent;

class SourceEditorController {
public:
  explicit SourceEditorController(PageContext& page) : m_page(page) {}

  void open(luciole::Location location, bool popup);
  bool layout(const std::optional<LayoutRect>& bounds);
  bool keyboard(const KeyboardEvent& event);
  bool docked() const { return m_location.has_value() && !m_popupMode; }
  bool pendingChanges() const { return m_saving || (m_document && m_document->text != m_text); }
  bool saving() const { return m_saving; }
  void close();

private:
  std::unique_ptr<TextEditorView> makeView();
  void save();
  void requestClose();
  void sync();

  PageContext& m_page;
  std::optional<luciole::Location> m_location;
  std::optional<luciole::EditableText> m_document;
  std::string m_text, m_message;
  TextEditorView* m_dock = nullptr;
  TextEditorView* m_popup = nullptr;
  bool m_popupMode = false, m_focus = false, m_saving = false, m_confirmDiscard = false;
  std::shared_ptr<int> m_request;
};
