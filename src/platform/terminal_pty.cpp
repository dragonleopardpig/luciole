#include "platform/terminal_pty.h"

#include "fs/gio_ptr.h"

#include <array>
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <filesystem>
#include <glib-unix.h>
#include <memory>
#include <pty.h>
#include <pwd.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <utility>

namespace {
  constexpr std::size_t kInputLimit = 1U << 20;

  winsize windowSize(luciole::TerminalSize size) { return {size.rows, size.columns, size.width, size.height}; }

  std::string userShell() {
    if (const auto* shell = g_getenv("SHELL"); shell && shell[0] == '/') {
      return shell;
    }
    const auto* entry = getpwuid(getuid());
    return entry && entry->pw_shell && entry->pw_shell[0] == '/' ? entry->pw_shell : "/bin/sh";
  }

  gchar** shellEnvironment() {
    auto* env = g_get_environ();
    for (const auto* name :
         {"COLUMNS", "LINES", "TMUX", "TMUX_PANE", "STY", "TERM_PROGRAM", "TERM_PROGRAM_VERSION", "VTE_VERSION",
          "KITTY_WINDOW_ID", "KITTY_PID", "KITTY_LISTEN_ON", "WEZTERM_PANE", "ALACRITTY_WINDOW_ID", "KONSOLE_VERSION",
          "XDG_ACTIVATION_TOKEN", "DESKTOP_STARTUP_ID"}) {
      env = g_environ_unsetenv(env, name);
    }
    env = g_environ_setenv(env, "TERM", "xterm-256color", true);
    return g_environ_setenv(env, "COLORTERM", "truecolor", true);
  }
} // namespace

struct luciole::TerminalPty::Child {
  TerminalPty* owner;
  GPid pid;
  Fd pidfd;
  // Read end of a close-on-exec pipe: the child writes errno here only when chdir or execve fails.
  Fd status;
  unsigned hangupTimeout = 0;

  [[nodiscard]] bool started() const {
    int error = 0;
    return !status.valid() || ::read(status.get(), &error, sizeof(error)) != sizeof(error);
  }
};

luciole::TerminalPty::TerminalPty(
    std::function<void(std::span<const std::uint8_t>)> output, std::function<void(bool started)> exited
)
    : m_output(std::move(output)), m_exited(std::move(exited)) {}

luciole::TerminalPty::~TerminalPty() { close(); }

bool luciole::TerminalPty::start(const std::string& directory, TerminalSize size) {
  if (m_child) {
    return running();
  }
  const auto shell = userShell();
  auto name = std::filesystem::path(shell).filename().string();
  std::array<char*, 2> args{name.data(), nullptr};
  const std::unique_ptr<gchar*, decltype(&g_strfreev)> env(shellEnvironment(), g_strfreev);
  const auto* executable = shell.c_str();
  const auto* path = directory.c_str();
  auto* argv = args.data();
  auto* environment = env.get();
  const auto geometry = windowSize(size);
  // A shell that cannot start exits at once, like one the user ended, so the child reports the failure here.
  std::array<int, 2> statusPipe{-1, -1};
  if (pipe2(statusPipe.data(), O_CLOEXEC | O_NONBLOCK) != 0) {
    return false;
  }
  Fd status(statusPipe[0]), statusWrite(statusPipe[1]);
  // Descriptors 0-2 become the terminal in the child; a pipe there cannot report.
  const int report = statusWrite.get() > STDERR_FILENO ? statusWrite.get() : -1;
  int master = -1;
  const auto pid = forkpty(&master, nullptr, nullptr, &geometry);
  if (pid == 0) {
    // The application has worker threads. Use async-signal-safe operations until exec.
    if (report < 0) {
      closefrom(3);
    } else {
      if (report > 3) {
        (void)close_range(3, static_cast<unsigned>(report) - 1, 0);
      }
      (void)close_range(static_cast<unsigned>(report) + 1, ~0U, 0);
    }
    sigset_t signals;
    sigemptyset(&signals);
    sigprocmask(SIG_SETMASK, &signals, nullptr);
    for (int signalNumber = 1; signalNumber < NSIG; ++signalNumber) {
      signal(signalNumber, SIG_DFL);
    }
    if (chdir(path) == 0) {
      execve(executable, argv, environment);
    }
    if (report >= 0) {
      const int error = errno;
      [[maybe_unused]] const auto written = ::write(report, &error, sizeof(error));
    }
    _exit(127);
  }
  statusWrite.close();
  if (pid < 0) {
    return false;
  }
  m_fd = Fd(master);
  m_child = new Child{this, pid, Fd(static_cast<int>(syscall(SYS_pidfd_open, pid, 0))), std::move(status)};
  g_child_watch_add_full(
      G_PRIORITY_DEFAULT, pid,
      [](GPid pid, gint, gpointer data) {
        auto& child = *static_cast<Child*>(data);
        if (auto* owner = child.owner) {
          owner->m_child = nullptr;
          owner->readReady();
          owner->closeTransport();
          owner->m_exited(child.started());
        }
        g_spawn_close_pid(pid);
      },
      m_child,
      [](gpointer data) {
        std::unique_ptr<Child> child(static_cast<Child*>(data));
        if (child->hangupTimeout) {
          g_source_remove(child->hangupTimeout);
        }
      }
  );
  const int flags = fcntl(master, F_GETFL);
  if (flags < 0 || fcntl(master, F_SETFL, flags | O_NONBLOCK) < 0 || fcntl(master, F_SETFD, FD_CLOEXEC) < 0) {
    close();
    return false;
  }
  m_readSource = g_unix_fd_add(
      master, static_cast<GIOCondition>(G_IO_IN | G_IO_HUP | G_IO_ERR),
      [](int, GIOCondition, gpointer data) -> gboolean {
        auto& pty = *static_cast<TerminalPty*>(data);
        pty.readReady();
        return pty.running();
      },
      this
  );
  return true;
}

void luciole::TerminalPty::readReady() {
  std::array<std::uint8_t, 16384> buffer;
  // Bound each wakeup so a shell flooding the PTY leaves time for input and painting.
  for (int batch = 0; running() && batch < 16; ++batch) {
    const auto count = ::read(m_fd.get(), buffer.data(), buffer.size());
    if (count > 0) {
      m_output(std::span(buffer).first(static_cast<std::size_t>(count)));
    } else if (count == 0 || (errno != EAGAIN && errno != EINTR)) {
      closeTransport();
    } else if (errno == EAGAIN) {
      break;
    }
  }
}

void luciole::TerminalPty::resize(TerminalSize size) {
  if (running()) {
    const auto geometry = windowSize(size);
    (void)ioctl(m_fd.get(), TIOCSWINSZ, &geometry);
  }
}

bool luciole::TerminalPty::send(std::string_view input) {
  if (!running() || input.size() > kInputLimit - (m_pending.size() - m_sent)) {
    return false;
  }
  if (m_sent > 0) {
    m_pending.erase(0, std::exchange(m_sent, 0));
  }
  m_pending.append(input);
  writeReady();
  if (!m_pending.empty() && !m_writeSource) {
    m_writeSource = g_unix_fd_add(
        m_fd.get(), static_cast<GIOCondition>(G_IO_OUT | G_IO_HUP | G_IO_ERR),
        [](int, GIOCondition, gpointer data) -> gboolean {
          auto& pty = *static_cast<TerminalPty*>(data);
          pty.writeReady();
          return pty.m_writeSource != 0;
        },
        this
    );
  }
  return running();
}

void luciole::TerminalPty::writeReady() {
  while (m_sent < m_pending.size()) {
    const auto count = ::write(m_fd.get(), m_pending.data() + m_sent, m_pending.size() - m_sent);
    if (count > 0) {
      m_sent += static_cast<std::size_t>(count);
    } else if (count < 0 && errno == EAGAIN) {
      return;
    } else if (count == 0 || errno != EINTR) {
      closeTransport();
      return;
    }
  }
  m_sent = 0;
  m_pending.clear();
  if (m_writeSource) {
    g_source_remove(std::exchange(m_writeSource, 0));
  }
}

void luciole::TerminalPty::closeTransport() {
  if (m_readSource) {
    g_source_remove(std::exchange(m_readSource, 0));
  }
  if (m_writeSource) {
    g_source_remove(std::exchange(m_writeSource, 0));
  }
  if (running()) {
    m_fd.close();
  }
  m_pending.clear();
  m_sent = 0;
}

void luciole::TerminalPty::close() {
  if (auto* child = std::exchange(m_child, nullptr)) {
    child->owner = nullptr;
    if (child->pidfd.valid()) {
      (void)syscall(SYS_pidfd_send_signal, child->pidfd.get(), SIGHUP, nullptr, 0);
      child->hangupTimeout = g_timeout_add(
          500,
          [](gpointer data) -> gboolean {
            auto& child = *static_cast<Child*>(data);
            child.hangupTimeout = 0;
            (void)syscall(SYS_pidfd_send_signal, child.pidfd.get(), SIGKILL, nullptr, 0);
            return G_SOURCE_REMOVE;
          },
          child
      );
    } else {
      (void)kill(child->pid, SIGHUP);
    }
  }
  closeTransport();
}

std::string luciole::TerminalPty::currentDirectory() const {
  if (!m_child) {
    return {};
  }
  std::error_code error;
  const auto path = std::filesystem::read_symlink("/proc/" + std::to_string(m_child->pid) + "/cwd", error);
  return error ? std::string() : path.native();
}

bool luciole::TerminalPty::inDirectory(const std::string& directory) const {
  if (!m_child) {
    return false;
  }
  // The kernel reports the resolved path, so compare identities rather than the names.
  std::error_code error;
  return currentDirectory() == directory
      || std::filesystem::equivalent("/proc/" + std::to_string(m_child->pid) + "/cwd", directory, error);
}
