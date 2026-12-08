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

private:
  Actions m_actions;
  Input* m_name = nullptr;
  Input* m_editor = nullptr;
  Label* m_message = nullptr;
  Button* m_save = nullptr;
  Button* m_discard = nullptr;
};
