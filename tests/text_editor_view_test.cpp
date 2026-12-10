#include "render/scene/input_dispatcher.h"
#include "test_check.h"
#include "ui/controls/input.h"
#include "ui/controls/text_editor_view.h"

#include <print>
#include <stdexcept>
#include <string>
#include <xkbcommon/xkbcommon-keysyms.h>

namespace {
  // The source editor and scratchpads freeze their editor while a save runs. A disabled Input still took keys and
  // input-method text, so what was typed then was accepted and lost when the save closed the editor.
  void typingWhileSavingIsRefused() {
    int textChanges = 0, nameChanges = 0;
    std::string text, name;
    TextEditorView view(
        false, "Scratchpad", "/tmp", std::string("note.txt"), "draft",
        TextEditorView::Actions{
            .nameChanged =
                [&](std::string value) {
                  name = std::move(value);
                  ++nameChanges;
                },
            .textChanged =
                [&](std::string value) {
                  text = std::move(value);
                  ++textChanges;
                },
            .save = {},
            .close = {},
            .discard = {},
        }
    );
    view.setSize(400, 300);
    InputDispatcher input;
    input.setSceneRoot(&view);
    const auto type = [&](char c) {
      input.keyEvent(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(c), 0, true);
      input.keyEvent(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(c), 0, false);
    };

    input.setFocus(view.editor().inputArea());
    type('!');
    TEST_CHECK(textChanges == 1 && text == "draft!" && view.editor().value() == "draft!");

    view.sync(true, true, "");
    TEST_CHECK(view.busy());
    type('x');
    type('y');
    TEST_CHECK(textChanges == 1 && text == "draft!");
    TEST_CHECK(view.editor().value() == "draft!");

    view.sync(false, true, "");
    TEST_CHECK(!view.busy());
    type('z');
    TEST_CHECK(textChanges == 2 && text == "draft!z");
    TEST_CHECK(nameChanges == 0 && name.empty());
  }
} // namespace

int main() {
  try {
    typingWhileSavingIsRefused();
    std::println("Text editor view checks passed");
    return 0;
  } catch (const std::exception& error) {
    std::println(stderr, "{}", error.what());
    return 1;
  }
}
