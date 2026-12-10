#include "core/input/key_modifiers.h"
#include "core/text_clipboard.h"
#include "i18n/i18n.h"
#include "render/scene/input_dispatcher.h"
#include "test_check.h"
#include "ui/controls/terminal_view.h"
#include "wayland/wayland_seat.h"

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <glib.h>
#include <linux/input-event-codes.h>
#include <memory>
#include <optional>
#include <print>
#include <sstream>
#include <string>
#include <string_view>
#include <termios.h>
#include <unistd.h>
#include <vector>
#include <xkbcommon/xkbcommon-keysyms.h>

// The embedded terminal runs $SHELL on a real PTY. These checks point $SHELL at this test binary through a symbolic
// link named for a scripted role, so the "shell" can write escape sequences and record what the terminal sends back.
namespace {
  constexpr std::string_view kRolePrefix = "fake-shell-";
  constexpr auto kDirectoryVariable = "LUCIOLE_TERMINAL_TEST_DIR";
  // Default geometry before the first layout: 80x24 cells of 8x17 pixels inside 6 pixels of padding.
  constexpr float kPadding = 6.0F, kCellWidth = 8.0F, kCellHeight = 17.0F;

  namespace shell {
    void writeAll(std::string_view text) {
      while (!text.empty()) {
        const auto count = ::write(STDOUT_FILENO, text.data(), text.size());
        if (count < 0 && errno == EINTR) {
          continue;
        }
        if (count <= 0) {
          _exit(1);
        }
        text.remove_prefix(static_cast<std::size_t>(count));
      }
    }

    bool readByte(char& byte) {
      for (;;) {
        const auto count = ::read(STDIN_FILENO, &byte, 1);
        if (count == 1) {
          return true;
        }
        if (count < 0 && errno == EINTR) {
          continue;
        }
        return false;
      }
    }

    // The terminal answers a primary device attributes query only after it handled everything written before it.
    void sync() {
      writeAll("\x1b[c");
      char byte = 0;
      while (readByte(byte) && byte != 'c') {
      }
    }

    // Publishes the shell's pid under `name` in one rename, so the test never reads a partial file.
    void mark(const std::filesystem::path& directory, const std::string& name) {
      const auto temporary = directory / (name + ".tmp");
      std::ofstream(temporary) << getpid();
      std::filesystem::rename(temporary, directory / name);
    }

    [[noreturn]] void record(const std::filesystem::path& directory) {
      const int log = ::open((directory / "input.log").c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
      char byte = 0;
      while (log >= 0 && readByte(byte)) {
        [[maybe_unused]] const auto written = ::write(log, &byte, 1);
      }
      _exit(0);
    }

    [[noreturn]] void run(std::string_view role) {
      // A failed check exits the test without closing its terminals; never outlive it.
      alarm(30);
      if (role == "exit") {
        _exit(0);
      }
      termios mode{};
      tcgetattr(STDIN_FILENO, &mode);
      cfmakeraw(&mode);
      tcsetattr(STDIN_FILENO, TCSANOW, &mode);
      const std::filesystem::path directory = std::getenv(kDirectoryVariable);
      if (role == "idle") {
        mark(directory, "ready");
        record(directory);
      } else if (role == "mouse") {
        // Button-event tracking with SGR coordinates.
        writeAll("\x1b[?1002h\x1b[?1006h");
        sync();
        mark(directory, "ready");
        record(directory);
      } else if (role == "size") {
        writeAll("\x1b[18t\x1b[14t\x1b[16t");
        record(directory);
      } else if (role == "scroll") {
        for (int line = 0; line < 30; ++line) {
          writeAll(std::format("a{:02}\r\n", line));
        }
        sync();
        mark(directory, "ready");
        char byte = 0;
        (void)readByte(byte);
        for (int line = 0; line < 5; ++line) {
          writeAll(std::format("b{}\r\n", line));
        }
        sync();
        mark(directory, "scrolled");
        record(directory);
      } else if (role == "stubborn") {
        signal(SIGHUP, SIG_IGN);
        mark(directory, "ready");
        for (;;) {
          pause();
        }
      }
      _exit(2);
    }
  } // namespace shell

  class FakeClipboard final : public TextClipboard {
  public:
    std::optional<std::string> text;
    std::optional<std::string> clipboardText() override { return text; }
    void setClipboardText(std::string value) override { text = std::move(value); }
  };

  std::filesystem::path g_executable, g_root, g_directory;

  // Runs the main loop until `done` holds or ten seconds pass.
  bool waitFor(const std::function<bool()>& done) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    const auto tick = g_timeout_add(5, [](gpointer) -> gboolean { return G_SOURCE_CONTINUE; }, nullptr);
    bool result = done();
    while (!result && std::chrono::steady_clock::now() < deadline) {
      g_main_context_iteration(nullptr, TRUE);
      result = done();
    }
    g_source_remove(tick);
    return result;
  }

  std::string readFile(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    std::ostringstream text;
    text << file.rdbuf();
    return text.str();
  }

  // A fresh directory and $SHELL for one check.
  std::filesystem::path prepare(const std::string& name, std::string_view role) {
    g_directory = g_root / name;
    std::filesystem::create_directories(g_directory);
    const auto shell = g_directory / std::format("{}{}", kRolePrefix, role);
    std::filesystem::create_symlink(g_executable, shell);
    g_setenv("SHELL", shell.c_str(), TRUE);
    g_setenv(kDirectoryVariable, g_directory.c_str(), TRUE);
    return g_directory;
  }

  bool exists(const std::string& name) { return std::filesystem::exists(g_directory / name); }

  struct Harness {
    FakeClipboard clipboard;
    std::vector<std::string> errors;
    bool exited = false;
    std::unique_ptr<luciole::TerminalView> view = std::make_unique<luciole::TerminalView>(
        clipboard,
        luciole::TerminalView::Actions{
            .exited = [this] { exited = true; },
            .error = [this](std::string message) { errors.push_back(std::move(message)); },
            .confirmPaste = [](std::function<void()> paste) { paste(); },
            .modifiers = []() -> std::uint32_t { return 0; },
        }
    );
    InputDispatcher input;

    Harness() {
      view->setSize(2 * kPadding + 80 * kCellWidth, 2 * kPadding + 24 * kCellHeight);
      input.setSceneRoot(view.get());
    }

    static float x(int column) { return kPadding + (static_cast<float>(column) + 0.5F) * kCellWidth; }
    static float y(int row) { return kPadding + (static_cast<float>(row) + 0.5F) * kCellHeight; }
    void press(int column, int row, bool pressed) {
      input.pointerButton(x(column), y(row), BTN_LEFT, pressed, 1, 0, false);
    }
    void move(int column, int row) { input.pointerMotion(x(column), y(row), 1); }
    void key(std::uint32_t sym, std::uint32_t utf32, std::uint32_t modifiers) {
      view->key(
          KeyboardEvent{
              .sym = sym,
              .utf32 = utf32,
              .key = 0,
              .modifiers = modifiers,
              .pressed = true,
              .preedit = false,
              .repeat = false
          }
      );
    }
  };

  // Closing a terminal ends its shell, also one that ignores the hangup.
  void closingEndsTheShell() {
    const auto directory = prepare("close", "stubborn");
    Harness terminal;
    TEST_CHECK(terminal.view->start(directory));
    TEST_CHECK(waitFor([] { return exists("ready"); }));
    const auto pid = std::stoi(readFile(directory / "ready"));
    TEST_CHECK(kill(pid, 0) == 0);
    terminal.input.setSceneRoot(nullptr);
    terminal.view.reset();
    TEST_CHECK(waitFor([pid] { return kill(pid, 0) != 0 && errno == ESRCH; }));
    TEST_CHECK(!terminal.exited && terminal.errors.empty());
  }

  // A TUI that asks for button-event tracking (mode 1002) learns about drags only when motion names the held button.
  void dragsReportTheHeldButton() {
    const auto directory = prepare("drag", "mouse");
    Harness terminal;
    TEST_CHECK(terminal.view->start(directory));
    TEST_CHECK(waitFor([] { return exists("ready"); }));
    terminal.press(2, 3, true);
    terminal.move(5, 4);
    terminal.press(5, 4, false);
    const auto log = [] { return readFile(g_directory / "input.log"); };
    TEST_CHECK(waitFor([&] { return log().contains("\x1b[<0;6;5m"); }));
    TEST_CHECK(log() == "\x1b[<0;3;4M\x1b[<32;6;5M\x1b[<0;6;5m");
  }

  // Programs size their layout and images with XTWINOPS; an unanswered query leaves them waiting for a timeout.
  void sizeQueriesAreAnswered() {
    const auto directory = prepare("size", "size");
    Harness terminal;
    TEST_CHECK(terminal.view->start(directory));
    const auto log = [] { return readFile(g_directory / "input.log"); };
    TEST_CHECK(waitFor([&] { return log().contains("\x1b[6;"); }));
    TEST_CHECK(log() == "\x1b[8;24;80t\x1b[4;408;640t\x1b[6;17;8t");
  }

  // The kernel reports a shell's directory resolved, so a pane opened through a symbolic link never found the shell
  // it had started there and started another one each time, up to the tab limit.
  void symbolicLinkDirectoryMatches() {
    const auto directory = prepare("symlink", "idle");
    std::filesystem::create_directory(directory / "real");
    std::filesystem::create_directory_symlink("real", directory / "link");
    Harness terminal;
    TEST_CHECK(terminal.view->start(directory / "link"));
    TEST_CHECK(waitFor([] { return exists("ready"); }));
    TEST_CHECK(terminal.view->currentDirectory() == std::filesystem::canonical(directory / "real").native());
    TEST_CHECK(terminal.view->inDirectory((directory / "link").native()));
    TEST_CHECK(terminal.view->inDirectory((directory / "link/").native()));
    TEST_CHECK(terminal.view->inDirectory((directory / "real").native()));
    TEST_CHECK(!terminal.view->inDirectory(directory.native()));
    TEST_CHECK(!terminal.view->inDirectory((directory / "gone").native()));
  }

  // A shell that cannot start ends at once, like one the user exited. The pane closes it either way, so the failure
  // must reach the window as an error.
  void startFailuresAreReported() {
    {
      const auto directory = prepare("missing-shell", "idle");
      g_setenv("SHELL", (directory / "no-such-shell").c_str(), TRUE);
      Harness terminal;
      TEST_CHECK(terminal.view->start(directory));
      TEST_CHECK(waitFor([&] { return terminal.exited; }));
      TEST_CHECK(terminal.errors == std::vector{i18n::tr("terminal.error.start")});
    }
    {
      const auto directory = prepare("missing-directory", "idle");
      Harness terminal;
      TEST_CHECK(terminal.view->start(directory / "gone"));
      TEST_CHECK(waitFor([&] { return terminal.exited; }));
      TEST_CHECK(terminal.errors == std::vector{i18n::tr("terminal.error.start")});
    }
    {
      const auto directory = prepare("clean-exit", "exit");
      Harness terminal;
      TEST_CHECK(terminal.view->start(directory));
      TEST_CHECK(waitFor([&] { return terminal.exited; }));
      TEST_CHECK(terminal.errors.empty());
    }
  }

  // Output that scrolls the text during a drag selection must not move where the selection started.
  void dragAnchorFollowsScrolledText() {
    const auto directory = prepare("scroll", "scroll");
    Harness terminal;
    TEST_CHECK(terminal.view->start(directory));
    TEST_CHECK(waitFor([] { return exists("ready"); }));
    // Thirty lines and the cursor line leave a07 at the top, so row 3 holds a10.
    terminal.press(0, 3, true);
    terminal.key('x', 'x', 0);
    TEST_CHECK(waitFor([] { return exists("scrolled"); }));
    // Five more lines scrolled the text up by five rows: row 10 now holds a22.
    terminal.move(2, 10);
    terminal.press(2, 10, false);
    terminal.key(XKB_KEY_C, 'C', KeyMod::Ctrl | KeyMod::Shift);
    TEST_CHECK(terminal.clipboard.text.has_value());
    TEST_CHECK(terminal.clipboard.text->starts_with("a10\n"));
    TEST_CHECK(terminal.clipboard.text->ends_with("a21\na22"));
  }
} // namespace

int main(int, char** argv) {
  if (const auto name = std::filesystem::path(argv[0]).filename().native(); name.starts_with(kRolePrefix)) {
    shell::run(std::string_view(name).substr(kRolePrefix.size()));
  }
  // Only the test sets this; a shell started under another name must not run the checks again.
  if (std::getenv(kDirectoryVariable)) {
    return 2;
  }
  std::error_code error;
  g_executable = std::filesystem::read_symlink("/proc/self/exe", error);
  TEST_CHECK(!error);
  auto* root = g_dir_make_tmp("luciole-terminal-XXXXXX", nullptr);
  TEST_CHECK(root != nullptr);
  g_root = root;
  g_free(root);
  closingEndsTheShell();
  dragsReportTheHeldButton();
  sizeQueriesAreAnswered();
  symbolicLinkDirectoryMatches();
  startFailuresAreReported();
  dragAnchorFollowsScrolledText();
  std::filesystem::remove_all(g_root);
  std::println("Terminal view checks passed");
  return 0;
}
