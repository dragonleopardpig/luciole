#pragma once

#include "fs/location.h"
#include "render/scene/node.h"

#include <memory>
#include <optional>
#include <string>

class OperationJob;
class PageContext;
class TextEditorView;
struct KeyboardEvent;

// One draft belongs to each browsing pane. Hiding the editor keeps its text and its original destination.
class ScratchpadController {
public:
  explicit ScratchpadController(PageContext& page) : m_page(page) {}

  bool available();
  bool docked() const { return m_docked; }
  bool pendingChanges() const { return !m_text.empty() || m_name != m_defaultName; }
  bool saving() const { return m_job != nullptr; }
  void discard();
  void toggle(bool useDock);
  void layout(const std::optional<LayoutRect>& bounds);
  bool keyboard(const KeyboardEvent& event);
  bool creationChanged(OperationJob& job);

private:
  void close();
  void save();
  void sync();
  bool canSave() const;
  std::unique_ptr<TextEditorView> makeView(bool popup);

  PageContext& m_page;
  std::optional<luciole::Location> m_folder;
  std::string m_name, m_defaultName, m_text, m_error;
  std::shared_ptr<OperationJob> m_job;
  TextEditorView* m_dock = nullptr;
  TextEditorView* m_popup = nullptr;
  bool m_docked = false, m_focus = false;
  std::shared_ptr<int> m_lifetime = std::make_shared<int>(0);
};
