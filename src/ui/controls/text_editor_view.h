#pragma once

#include "ui/controls/flex.h"

#include <functional>
#include <optional>
#include <string>

class Button;
class Input;
class InputArea;
class Label;

class TextEditorView final : public Flex {
public:
  struct Actions {
    std::function<void(std::string)> nameChanged;
    std::function<void(std::string)> textChanged;
    std::function<void()> save;
    std::function<void()> close;
    std::function<void()> discard;
  };

  TextEditorView(
      bool popup, std::string title, std::string location, std::optional<std::string> name, std::string text,
      Actions actions
  );
  Input& editor() const { return *m_editor; }
  bool ownsInput(const InputArea* focus) const;
  void sync(bool busy, bool canSave, const std::string& message, bool canEdit = true, bool confirmDiscard = false);
  // A save is running: the inputs take no keys or input-method text until it ends.
  [[nodiscard]] bool busy() const { return m_busy; }

private:
  // Forwards an edit, or while busy puts the accepted text back: a disabled Input still edits.
  void edited(
      Input& input, std::string& accepted, const std::string& value, const std::function<void(std::string)>& changed
  );

  Actions m_actions;
  bool m_busy = false;
  std::string m_acceptedName;
  std::string m_acceptedText;
  Input* m_name = nullptr;
  Input* m_editor = nullptr;
  Label* m_message = nullptr;
  Button* m_save = nullptr;
  Button* m_discard = nullptr;
};
