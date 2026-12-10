#pragma once

#include <cstdint>
#include <gio/gio.h>
#include <string>
#include <string_view>

namespace luciole {
  // Largest file whose contents a search reads; bigger files are found by name only.
  inline constexpr std::uint64_t kMaxContentSearchBytes = std::uint64_t{64} << 20;

  // Whether the file at `path` contains `foldedQuery` (foldedDisplayText of the typed text), ignoring case as name
  // matching does. Regular text files only: links, special files, unreadable files, files over kMaxContentSearchBytes
  // and binary files (a NUL byte in the first 8 KiB) never match. Stops when `cancellable` is cancelled. Any thread.
  bool fileContainsText(const std::string& path, std::string_view foldedQuery, GCancellable* cancellable = nullptr);
} // namespace luciole
