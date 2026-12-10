#pragma once

#include "fs/directory_session.h"

namespace luciole {
  // Default-context GIO traversal, one directory and one 64-entry batch in flight. With `contents`, each batch's
  // regular files whose names do not match are read on GIO's worker pool (see fileContainsText) before the next batch.
  class RecursiveSearch {
  public:
    RecursiveSearch();
    ~RecursiveSearch();
    RecursiveSearch(const RecursiveSearch&) = delete;
    RecursiveSearch& operator=(const RecursiveSearch&) = delete;

    // `recursive` false searches the root folder only.
    void start(
        const Location& root, const std::string& query, bool showHidden, bool showBackups = true, bool recursive = true,
        bool contents = false
    );
    void cancel();
    void setChangedCallback(std::function<void()> callback);
    const DirectorySnapshot& snapshot() const;
    std::size_t skippedFolders() const;

  private:
    struct State;
    std::shared_ptr<State> m_state;
  };
} // namespace luciole
