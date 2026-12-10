#pragma once

#include "browser/directory_model.h"
#include "config/state_store.h"
#include "fs/file_filter.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace luciole {
  struct ChooserMode {
    bool directory = false;
    bool multiple = false;
  };
  struct ChooserDecision {
    enum class Kind : std::uint8_t { Unavailable, Enter, Accept };
    Kind kind = Kind::Unavailable;
    std::vector<Location> locations;
    std::string_view reasonKey; // empty when nothing needs explaining
  };
  // Size a file picker opens at, in logical pixels. The size it last closed at returns, kept within the largest screen;
  // otherwise two thirds of the smallest screen's width and three quarters of its height, at least 900x600 where the
  // screen has room. Screens are logical sizes; one not yet described (0x0) is skipped. Without screens, 1080x720.
  WindowSize chooserWindowSize(std::optional<WindowSize> saved, std::span<const WindowSize> screens);
  // Decides based on each entry's resolved type; callers resolve selected links asynchronously via chosenType().
  ChooserDecision
  chooserDecision(ChooserMode mode, const std::optional<Location>& folder, std::span<const DirectoryEntry> entries);
  // Whether choosing `entry` depends on a link target that chosenType() has to read.
  bool isLink(const DirectoryEntry& entry);
  // The kind a chooser treats `entry` as: a link counts as its native target's kind, or stays a link when that cannot
  // be read. Following a link can block on a slow or hung mount.
  FileType chosenType(const DirectoryEntry& entry);
  // Whether selecting an item of the chosen kind while saving offers its name to save over; folders are entered.
  bool offersSaveName(FileType chosen);
  // The selected entries of `model`, in row order.
  std::vector<DirectoryEntry> chooserSelection(const DirectoryModel& model);
  // Why `name` (raw bytes) cannot name a new item in a folder; empty when it can.
  std::string fileNameProblem(std::string_view name);
  // Byte length of `name` before any trailing extension.
  std::size_t chooserStemLength(std::string_view name, std::span<const FileFilter> filters);
  // Replaces or appends `active`'s primary extension on `name` unless `name` already matches `active`.
  std::string
  applyChooserFilterExtension(std::string_view name, const FileFilter& active, std::span<const FileFilter> filters);
  // Appends `active`'s primary extension when `name` has no extension of its own.
  std::string completeChooserSaveName(std::string_view name, const FileFilter& active);
  // Index of the filter matching `name`'s extension: `active` when it has a concrete extension and matches, else the
  // narrowest such filter, else (with `allowWildcard`) the first matching filter without one; std::nullopt otherwise.
  std::optional<std::size_t> matchingChooserFilter(
      std::string_view name, std::span<const FileFilter> filters, std::size_t active, bool allowWildcard = false
  );
} // namespace luciole
