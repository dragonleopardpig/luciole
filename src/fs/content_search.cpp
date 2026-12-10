#include "fs/content_search.h"

#include "fs/name_matching.h"

#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace {
  constexpr std::size_t kChunk = std::size_t{64} << 10;
  constexpr std::size_t kBinaryProbe = std::size_t{8} << 10;

  class FileDescriptor {
  public:
    explicit FileDescriptor(int fd) : m_fd(fd) {}
    ~FileDescriptor() {
      if (m_fd >= 0) {
        ::close(m_fd);
      }
    }
    FileDescriptor(const FileDescriptor&) = delete;
    FileDescriptor& operator=(const FileDescriptor&) = delete;
    int get() const { return m_fd; }

  private:
    int m_fd;
  };
} // namespace

bool luciole::fileContainsText(const std::string& path, std::string_view foldedQuery, GCancellable* cancellable) {
  if (foldedQuery.empty()) {
    return false;
  }
  // O_NONBLOCK: a FIFO put in a file's place since the folder was listed must not block the search.
  const FileDescriptor file(::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY));
  struct stat status{};
  if (file.get() < 0
      || ::fstat(file.get(), &status) != 0
      || !S_ISREG(status.st_mode)
      || static_cast<std::uint64_t>(status.st_size) > kMaxContentSearchBytes) {
    return false;
  }
  // Raw bytes carried into the next read, so text across the boundary is found: a folded match takes at most four
  // bytes per folded byte.
  const std::size_t keep = foldedQuery.size() * 4 + 8;
  const auto plain = [](std::string_view part) {
    return std::ranges::all_of(part, [](unsigned char c) { return c != 0 && c < 0x80; });
  };
  std::vector<char> buffer(kChunk);
  std::string text;
  std::uint64_t total = 0;
  bool first = true;
  while (cancellable == nullptr || !g_cancellable_is_cancelled(cancellable)) {
    const auto count = ::read(file.get(), buffer.data(), buffer.size());
    if (count < 0 && errno == EINTR) {
      continue;
    }
    if (count <= 0) {
      return false;
    }
    const std::string_view data(buffer.data(), static_cast<std::size_t>(count));
    if (std::exchange(first, false) && data.substr(0, kBinaryProbe).contains('\0')) {
      return false;
    }
    total += static_cast<std::uint64_t>(count);
    if (total > kMaxContentSearchBytes) {
      return false;
    }
    text.append(data);
    // Plain ASCII text folds by lowercasing; any other byte may fold to ASCII (ß to ss), so it takes full folding.
    if (plain(text)) {
      std::string lowered = text;
      std::ranges::transform(lowered, lowered.begin(), [](char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
      });
      if (lowered.contains(foldedQuery)) {
        return true;
      }
    } else {
      // Folding stops at NUL; a partial character at the end folds to U+FFFD now and whole on the next read.
      std::string clean = text;
      std::ranges::replace(clean, '\0', ' ');
      if (foldedDisplayText(clean).contains(foldedQuery)) {
        return true;
      }
    }
    if (text.size() > keep) {
      text.erase(0, text.size() - keep);
    }
  }
  return false;
}
