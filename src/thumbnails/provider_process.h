#pragma once

#include <chrono>
#include <cstdint>
#include <expected>
#include <gio/gio.h>
#include <string>
#include <vector>

namespace luciole {
  // Isolate helpers with a read-only view of their runtime. A nonempty input path binds descriptor 3 there.
  // Callers with captured bytes can provide a --ro-bind-data mount instead.
  std::vector<std::string> sandboxProviderCommand(
      const std::string& sandbox, const std::vector<std::string>& command, const std::string& input,
      std::vector<std::string> mounts = {}
  );
  // Private writable memory per helper. This, not a pixel count, bounds how large a source image can be decoded.
  inline constexpr std::uint64_t kProviderMemoryBytes = 768U * 1024U * 1024U;
  // Worker-only execution with descriptor 3 as input and CPU, memory, time and file limits.
  // Optional stdout capture duplicates the supplied descriptor; the caller retains ownership.
  std::expected<void, std::string> runProviderProcess(
      std::vector<std::string> args, int input, GCancellable* cancellable, std::uint64_t fileBytes = 8U * 1024U * 1024U,
      unsigned maxCpus = 0, int output = -1, std::chrono::milliseconds timeout = std::chrono::seconds(8)
  );
} // namespace luciole
