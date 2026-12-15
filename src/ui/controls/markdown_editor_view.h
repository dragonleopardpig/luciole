#pragma once

#include "ui/controls/flex.h"
#include "ui/controls/markdown_editor_surface.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace luciole::markdown {
  class Editor;
}
class Button;
class Input;
class InputArea;
class Label;
class ScrollView;

// The preview pane's formatted Markdown editor: a toolbar of styles and block kinds over the text drawn as it
// reads, and Save. Nobody types Markdown: a selection and the Bold button make bold text, and the editor writes
// the Markdown for it.
class MarkdownEditorView final : public Flex {
public:
  struct Actions {
    // After each edit: the Save button and the unsaved state follow it.
    std::function<void()> changed;
    std::function<void()> save;
    std::function<void()> close;
    std::function<void()> discard;
    // Gives keyboard focus to one of the view's inputs.
    std::function<void(InputArea*)> focus;
    // Reads the pictures of the note's images; without it they show only their descriptions.
    MarkdownEditorSurface::PictureLoader picture;
  };

  // `popup` styles it as the quick preview's dialog; otherwise it fills the preview pane.
  MarkdownEditorView(bool popup, const std::string& title, std::string location, Actions actions);
  ~MarkdownEditorView() override;
  MarkdownEditorView(const MarkdownEditorView&) = delete;
  MarkdownEditorView& operator=(const MarkdownEditorView&) = delete;

  // Shows the file's Markdown; edits and undo start from here.
  void load(std::string_view markdown);
  [[nodiscard]] bool loaded() const noexcept { return m_loaded; }
  [[nodiscard]] std::string markdown() const;
  [[nodiscard]] bool modified() const;
  void markSaved();
  [[nodiscard]] luciole::markdown::Editor& editor() const { return *m_editor; }
  [[nodiscard]] MarkdownEditorSurface& surface() const { return *m_surface; }
  [[nodiscard]] InputArea* editorInput() const;
  [[nodiscard]] bool ownsInput(const InputArea* focus) const;
  // The image row's description box: for tests.
  [[nodiscard]] InputArea* descriptionInput() const;
  void sync(bool busy, const std::string& message, bool confirmDiscard);
  // A save is running: edits wait until it ends.
  [[nodiscard]] bool busy() const noexcept { return m_busy; }
  // Whether a point of the window is over the text, where dropped pictures go.
  [[nodiscard]] bool overText(float x, float y) const;
  // Pictures dropped at a point of the window: images there, each described by its file's name. `targets` are
  // addresses from the note's folder.
  void dropPictures(float x, float y, const std::vector<std::string>& targets);

private:
  struct Tool {
    Button* button = nullptr;
    std::function<bool()> active;
    // Works on the table the caret is in.
    bool table = false;
  };

  void addTool(
      Flex& row, std::string glyph, std::string tooltip, std::function<void()> action, std::function<bool()> active = {}
  );
  // Runs a toolbar edit on the editor and shows it.
  void apply(const std::function<void()>& edit);
  // After an edit or a caret move: the tools show the styles at the caret, and edits are reported.
  void edited();
  void refreshTools();
  bool shortcut(std::uint32_t sym, std::uint32_t modifiers);
  void addLinkRow();
  void addImageRow();
  void openLink();
  void closeLink();
  void applyLink(bool remove);
  void openImage();
  void closeImage();
  void applyImage(bool remove);

  Actions m_actions;
  std::unique_ptr<luciole::markdown::Editor> m_editor;
  MarkdownEditorSurface* m_surface = nullptr;
  ScrollView* m_scroll = nullptr;
  Flex* m_linkRow = nullptr;
  Input* m_linkInput = nullptr;
  Flex* m_imageRow = nullptr;
  Input* m_imageInput = nullptr;
  Input* m_descriptionInput = nullptr;
  Label* m_message = nullptr;
  Button* m_save = nullptr;
  Button* m_discard = nullptr;
  std::vector<Tool> m_tools;
  Button* m_undo = nullptr;
  Button* m_redo = nullptr;
  bool m_busy = false;
  bool m_loaded = false;
  // The editor's revision the last `changed` reported: caret moves alone report nothing.
  std::uint64_t m_revision = 0;
};
