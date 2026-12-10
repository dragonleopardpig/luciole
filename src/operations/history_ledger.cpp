#include "operations/history_ledger.h"

#include "fs/posix_fd.h"

#include <cstddef>
#include <map>
#include <mutex>
#include <utility>

namespace {
  using Key = std::pair<dev_t, ino_t>;
  Key key(const struct stat& value) { return {value.st_dev, value.st_ino}; }
  struct Successor {
    struct stat original;
    Key created;
  };
  // Undo and Redo hold at most 50 entries of at most a few thousand items each. Forgetting only makes an earlier
  // entry refuse, as it did before history held several entries.
  constexpr std::size_t kMaxEntries = 65536;
  struct Ledger {
    std::mutex mutex;
    std::map<Key, struct stat> revisions, removed;
    std::map<Key, Successor> successors;
  };
  Ledger& ledger() {
    static Ledger instance;
    return instance;
  }
  template <typename Map> void bound(Map& map) {
    if (map.size() >= kMaxEntries) {
      map.clear();
    }
  }
  // Everything our own history operations keep: identity, type, mode, ownership and, for anything but a folder,
  // size, link count and modification time.
  bool sameApartFromOwnChanges(const struct stat& recorded, const struct stat& actual) {
    auto expected = recorded;
    expected.st_ctim = actual.st_ctim;
    if (S_ISDIR(recorded.st_mode)) {
      expected.st_mtim = actual.st_mtim;
      expected.st_nlink = actual.st_nlink;
      expected.st_size = actual.st_size;
    }
    return luciole::sameFileRevision(expected, actual);
  }
} // namespace

void luciole::history::noteRevision(const struct stat& revision) {
  auto& state = ledger();
  const std::scoped_lock lock(state.mutex);
  if (!state.revisions.contains(key(revision))) {
    bound(state.revisions);
  }
  state.revisions[key(revision)] = revision;
}

void luciole::history::noteRevisionOf(int fd) {
  struct stat value{};
  if (::fstat(fd, &value) == 0) {
    noteRevision(value);
  }
}

void luciole::history::noteRemoved(const struct stat& verified) {
  auto& state = ledger();
  const std::scoped_lock lock(state.mutex);
  if (!state.removed.contains(key(verified))) {
    bound(state.removed);
  }
  state.removed[key(verified)] = verified;
  state.revisions.erase(key(verified));
}

void luciole::history::noteRecreated(const struct stat& original, const struct stat& created) {
  auto& state = ledger();
  const std::scoped_lock lock(state.mutex);
  const auto found = state.removed.find(key(original));
  if (found == state.removed.end() || sameIdentity(original, created)) {
    return;
  }
  bound(state.successors);
  state.successors[key(original)] = {.original = found->second, .created = key(created)};
}

bool luciole::history::sameRevision(const struct stat& recorded, const struct stat& actual) {
  if (sameFileRevision(recorded, actual)) {
    return true;
  }
  auto& state = ledger();
  const std::scoped_lock lock(state.mutex);
  const auto found = state.revisions.find(key(actual));
  return found != state.revisions.end()
      && sameFileRevision(found->second, actual)
      && sameApartFromOwnChanges(recorded, actual);
}

bool luciole::history::recreated(const struct stat& recorded, const struct stat& current) {
  auto& state = ledger();
  const std::scoped_lock lock(state.mutex);
  const auto successor = state.successors.find(key(recorded));
  const auto revision = state.revisions.find(key(current));
  if (successor == state.successors.end()
      || successor->second.created != key(current)
      || revision == state.revisions.end()
      || !sameFileRevision(revision->second, current)
      || !sameApartFromOwnChanges(recorded, successor->second.original)) {
    return false;
  }
  // The new item has its own identity and times; a file keeps its size because Redo copies the held content.
  auto expected = current;
  expected.st_mode = recorded.st_mode;
  expected.st_uid = recorded.st_uid;
  expected.st_gid = recorded.st_gid;
  if (!S_ISDIR(recorded.st_mode)) {
    expected.st_size = recorded.st_size;
  }
  return sameFileRevision(expected, current);
}
