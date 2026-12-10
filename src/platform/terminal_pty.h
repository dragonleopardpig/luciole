#pragma once

#include "fs/posix_fd.h"

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>

namespace luciole {
  struct TerminalSize {
    std::uint16_t columns = 80, rows = 24, width = 0, height = 0;
    bool operator==(const TerminalSize&) const = default;
  };

  // Main-loop PTY transport. The child watch owns reaping even if the pane closes first.
  class TerminalPty {
  public:
    // `exited` learns whether the shell ran: false when it could not enter the directory or be executed.
    TerminalPty(std::function<void(std::span<const std::uint8_t>)> output, std::function<void(bool started)> exited);
    ~TerminalPty();
    bool start(const std::string& directory, TerminalSize size);
    void resize(TerminalSize size);
    bool send(std::string_view input);
    void close();
    [[nodiscard]] bool running() const { return m_fd.valid(); }
    [[nodiscard]] std::string currentDirectory() const;
    // The shell's working directory is `directory`, also when either path goes through a symbolic link.
    [[nodiscard]] bool inDirectory(const std::string& directory) const;

  private:
    struct Child;
    void readReady();
    void writeReady();
    void closeTransport();

    std::function<void(std::span<const std::uint8_t>)> m_output;
    std::function<void(bool)> m_exited;
    Fd m_fd;
    Child* m_child = nullptr;
    unsigned m_readSource = 0, m_writeSource = 0;
    std::string m_pending;
    std::size_t m_sent = 0;
  };
} // namespace luciole
