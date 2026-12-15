#pragma once

#include "fs/name_matching.h"

#include <cstdint>
#include <gio/gio.h>
#include <optional>
#include <string>
#include <string_view>

namespace luciole {
  // Largest file whose contents a search reads; bigger files are found by name only.
  inline constexpr std::uint64_t kMaxContentSearchBytes = std::uint64_t{64} << 20;

  // Whether the file at `path` contains `foldedQuery` (foldedDisplayText of the typed text), ignoring case as name
  // matching does. Regular text files only: links, special files, unreadable files, files over kMaxContentSearchBytes
  // and binary files (a NUL byte in the first 8 KiB) never match. Stops when `cancellable` is cancelled. Any thread.
  bool fileContainsText(const std::string& path, std::string_view foldedQuery, GCancellable* cancellable = nullptr);
  // How far a search reads a file already listed by its name, for the line to show under it, so a large file whose
  // name matches is never read through.
  inline constexpr std::uint64_t kNameMatchReadBytes = std::uint64_t{1} << 20;

  // As fileContainsText, with the line of the first match as textLineSnippet shows it; bytes that are not UTF-8 show
  // as U+FFFD. Reading stops after about `readLimit` bytes (whole 64 KiB reads), then nothing is found.
  std::optional<std::string> findTextLine(
      const std::string& path, std::string_view foldedQuery, GCancellable* cancellable = nullptr,
      std::uint64_t readLimit = kMaxContentSearchBytes
  );
  // A line shown under a file found by its contents: `length` bytes from `before` bytes ahead of `match`, whole
  // characters, control characters as spaces, the ends trimmed; an ellipsis marks each side cut from the line or the
  // file's read.
  std::string textLineSnippet(
      std::string_view line, NameRange match, bool cutBefore = false, bool cutAfter = false, std::size_t before = 40,
      std::size_t length = 120
  );
} // namespace luciole
