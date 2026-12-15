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

  // The snippet of the first line of `text` holding the query; `startsFile` and `endsFile` when the text begins at the
  // file's start or reaches its end.
  std::string matchedLine(std::string_view raw, std::string_view foldedQuery, bool startsFile, bool endsFile) {
    const auto continuation = [](char c) { return (static_cast<unsigned char>(c) & 0xC0U) == 0x80U; };
    // A read starts and stops at any byte, so the text can begin or end inside a character; drop those pieces.
    if (!startsFile) {
      while (!raw.empty() && continuation(raw.front())) {
        raw.remove_prefix(1);
      }
    }
    if (!endsFile) {
      std::size_t lead = raw.size();
      while (lead > 0 && raw.size() - lead < 4 && continuation(raw[lead - 1])) {
        --lead;
      }
      if (lead > 0) {
        const auto first = static_cast<unsigned char>(raw[lead - 1]);
        const std::size_t length = first >= 0xF0U ? 4 : first >= 0xE0U ? 3 : first >= 0xC0U ? 2 : 1;
        if (raw.size() - (lead - 1) < length) {
          raw = raw.substr(0, lead - 1);
        }
      }
    }
    // Anything else invalid (a Latin-1 byte in an old log) shows as U+FFFD, so the line around the match still shows.
    const luciole::GString valid(g_utf8_make_valid(raw.data(), static_cast<gssize>(raw.size())));
    const std::string_view text(valid.get());
    for (std::size_t start = 0; start <= text.size();) {
      auto end = text.find('\n', start);
      // A line that runs to the end of what was read may go on in the file.
      const bool open = end == std::string_view::npos && !endsFile;
      end = end == std::string_view::npos ? text.size() : end;
      const auto line = text.substr(start, end - start);
      if (const auto matches = luciole::matchedNameRanges(line, foldedQuery); !matches.empty()) {
        return luciole::textLineSnippet(line, matches.front(), start == 0 && !startsFile, open);
      }
      start = end + 1;
    }
    return {};
  }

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

std::string luciole::textLineSnippet(
    std::string_view line, NameRange match, bool cutBefore, bool cutAfter, std::size_t before, std::size_t length
) {
  match.end = std::min(match.end, line.size());
  match.begin = std::min(match.begin, match.end);
  std::size_t begin = 0;
  std::size_t end = line.size();
  if (line.size() > length || match.begin > before) {
    begin = match.begin > before ? match.begin - before : 0;
    end = std::min(line.size(), std::max(begin + length, match.end));
  }
  const auto continuation = [&line](std::size_t at) {
    return at < line.size() && (static_cast<unsigned char>(line[at]) & 0xC0U) == 0x80U;
  };
  while (continuation(begin)) {
    --begin;
  }
  while (continuation(end)) {
    ++end;
  }
  cutBefore = cutBefore || begin > 0;
  cutAfter = cutAfter || end < line.size();
  std::string text(line.substr(begin, end - begin));
  std::ranges::replace_if(text, [](unsigned char c) { return c < 0x20 || c == 0x7F; }, ' ');
  const auto first = text.find_first_not_of(' ');
  const auto last = text.find_last_not_of(' ');
  text = first == std::string::npos ? std::string{} : text.substr(first, last - first + 1);
  const GString valid(g_utf8_make_valid(text.data(), static_cast<gssize>(text.size())));
  return (cutBefore ? "\u2026" : "") + std::string(valid.get()) + (cutAfter ? "\u2026" : "");
}

bool luciole::fileContainsText(const std::string& path, std::string_view foldedQuery, GCancellable* cancellable) {
  return findTextLine(path, foldedQuery, cancellable).has_value();
}

std::optional<std::string> luciole::findTextLine(
    const std::string& path, std::string_view foldedQuery, GCancellable* cancellable, std::uint64_t readLimit
) {
  if (foldedQuery.empty()) {
    return std::nullopt;
  }
  // O_NONBLOCK: a FIFO put in a file's place since the folder was listed must not block the search.
  const FileDescriptor file(::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY));
  struct stat status{};
  if (file.get() < 0
      || ::fstat(file.get(), &status) != 0
      || !S_ISREG(status.st_mode)
      || static_cast<std::uint64_t>(status.st_size) > kMaxContentSearchBytes) {
    return std::nullopt;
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
      return std::nullopt;
    }
    const std::string_view data(buffer.data(), static_cast<std::size_t>(count));
    if (first && data.substr(0, kBinaryProbe).contains('\0')) {
      return std::nullopt;
    }
    total += static_cast<std::uint64_t>(count);
    if (total > kMaxContentSearchBytes) {
      return std::nullopt;
    }
    text.append(data);
    // Plain ASCII text folds by lowercasing; any other byte may fold to ASCII (ß to ss), so it takes full folding.
    if (plain(text)) {
      std::string lowered = text;
      std::ranges::transform(lowered, lowered.begin(), [](char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
      });
      if (lowered.contains(foldedQuery)) {
        return matchedLine(text, foldedQuery, first, total >= static_cast<std::uint64_t>(status.st_size));
      }
    } else {
      // Folding stops at NUL; a partial character at the end folds to U+FFFD now and whole on the next read.
      std::string clean = text;
      std::ranges::replace(clean, '\0', ' ');
      if (foldedDisplayText(clean).contains(foldedQuery)) {
        return matchedLine(text, foldedQuery, first, total >= static_cast<std::uint64_t>(status.st_size));
      }
    }
    if (total >= readLimit) {
      return std::nullopt;
    }
    if (text.size() > keep) {
      text.erase(0, text.size() - keep);
    }
    first = false;
  }
  return std::nullopt;
}
