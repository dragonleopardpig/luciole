#pragma once

#include "render/scene/input_area.h"
#include "ui/text_input_client.h"

#include <memory>

struct KeyboardEvent;
class TextClipboard;

namespace luciole {
  class TerminalView final : public InputArea, private TextInputClient {
  public:
    struct Actions {
      std::function<void()> exited;
      std::function<void(std::string)> error;
      std::function<void(std::function<void()>)> confirmPaste;
      std::function<std::uint32_t()> modifiers;
    };

    TerminalView(TextClipboard& clipboard, Actions actions);
    ~TerminalView() override;
    bool start(const std::string& directory);
    void key(const KeyboardEvent& event);
    [[nodiscard]] std::string currentDirectory() const;
    // Also matches when the shell reached the directory through a symbolic link.
    [[nodiscard]] bool inDirectory(const std::string& directory) const;

  private:
    void doArrange(Renderer& renderer, const LayoutRect& rect) override;
    TextInputState textInputState() const override;
    void textInputApplyEdit(const TextInputEdit& edit) override;
    void textInputResetPreedit() override;
    void textInputActivated(TextInputService& service) override;
    void textInputDeactivated(TextInputService& service) override;

    struct State;
    std::unique_ptr<State> m_state;
  };
} // namespace luciole
