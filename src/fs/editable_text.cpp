#include "fs/editable_text.h"

#include "fs/file_error.h"
#include "fs/gio_ptr.h"
#include "fs/posix_fd.h"
#include "i18n/i18n.h"

#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <gio/gio.h>
#include <string_view>
#include <sys/file.h>
#include <unistd.h>

namespace {
  using namespace luciole;
  using Encoding = EditableText::Encoding;
  using LineEndings = EditableText::LineEndings;
  constexpr std::size_t kMaxBytes = 1024 * 1024;

  [[noreturn]] void unsupported() { throwFileError(FileErrorKind::Unsupported, i18n::tr("preview.edit.unsupported")); }

  [[noreturn]] void changed() { throwFileError(FileErrorKind::Changed, i18n::tr("preview.edit.changed")); }

  struct stat revisionAt(const std::string& path) {
    struct stat revision{};
    if (::lstat(path.c_str(), &revision) != 0) {
      throwErrno(errno);
    }
    return revision;
  }

  bool editableFile(const struct stat& revision) {
    return S_ISREG(revision.st_mode)
        && revision.st_nlink == 1
        && revision.st_size >= 0
        && static_cast<std::uintmax_t>(revision.st_size) <= kMaxBytes;
  }

  std::string convert(std::string_view bytes, const char* to, const char* from) {
    gsize length = 0;
    const luciole::GString converted(
        g_convert(bytes.data(), static_cast<gssize>(bytes.size()), to, from, nullptr, &length, nullptr)
    );
    if (!converted) {
      throwFileError(FileErrorKind::InvalidArgument, i18n::tr("preview.edit.encoding"));
    }
    return {converted.get(), length};
  }

  bool validText(std::string_view text) {
    return std::ranges::none_of(text, [](unsigned char byte) {
      return (byte < 32 && byte != '\n' && byte != '\r' && byte != '\t' && byte != '\f') || byte == 127;
    });
  }

  EditableText::LineEndings lineEndingStyle(std::string_view text) {
    bool lf = false, crlf = false;
    for (std::size_t i = 0; i < text.size(); ++i) {
      if (text[i] == '\r') {
        if (i + 1 >= text.size() || text[i + 1] != '\n') {
          return EditableText::LineEndings::Mixed; // A lone CR: normalizing would lose or move it.
        }
        crlf = true;
        ++i;
      } else if (text[i] == '\n') {
        lf = true;
      }
    }
    if (lf && crlf) {
      return EditableText::LineEndings::Mixed;
    }
    return crlf ? EditableText::LineEndings::Crlf : EditableText::LineEndings::Lf;
  }

  std::string lineEndings(std::string_view text, bool crlf) {
    std::string normalized;
    normalized.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
      if (text[i] == '\r' && i + 1 < text.size() && text[i + 1] == '\n') {
        continue;
      }
      if (crlf && text[i] == '\n') {
        normalized += '\r';
      }
      normalized += text[i];
    }
    return normalized;
  }
} // namespace

luciole::EditableText luciole::readEditableText(const Location& location) {
  const auto path = location.nativePath();
  if (!path || !editableFile(revisionAt(*path))) {
    unsupported();
  }
  const auto fd = checkedFd(::open(path->c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC));
  const auto revision = statFd(fd.get());
  if (!editableFile(revision)) {
    unsupported();
  }
  std::string bytes(static_cast<std::size_t>(revision.st_size), '\0');
  std::size_t offset = 0;
  while (offset < bytes.size()) {
    const auto count = ::read(fd.get(), bytes.data() + offset, bytes.size() - offset);
    if (count < 0 && errno == EINTR) {
      continue;
    }
    if (count < 0) {
      throwErrno(errno);
    }
    if (count == 0) {
      changed();
    }
    offset += static_cast<std::size_t>(count);
  }
  const GioPtr<GFile> file(g_file_new_for_path(path->c_str()));
  const GioPtr<GFileInfo> info(
      g_file_query_info(file.get(), G_FILE_ATTRIBUTE_ETAG_VALUE, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, nullptr, nullptr)
  );
  if (!info || !sameFileRevision(revision, revisionAt(*path))) {
    changed();
  }
  const char* etag = g_file_info_get_etag(info.get());
  if (!etag || !*etag) {
    unsupported();
  }

  const std::string_view view(bytes);
  auto encoding = Encoding::Utf8;
  if (view.starts_with("\xEF\xBB\xBF")) {
    encoding = Encoding::Utf8Bom;
    bytes.erase(0, 3);
    if (!g_utf8_validate(bytes.data(), static_cast<gssize>(bytes.size()), nullptr)) {
      unsupported();
    }
  } else if (view.starts_with("\xFF\xFE") || view.starts_with("\xFE\xFF")) {
    encoding = view.starts_with("\xFF\xFE") ? Encoding::Utf16Le : Encoding::Utf16Be;
    bytes = convert(view.substr(2), "UTF-8", encoding == Encoding::Utf16Le ? "UTF-16LE" : "UTF-16BE");
  } else if (!g_utf8_validate(bytes.data(), static_cast<gssize>(bytes.size()), nullptr)) {
    encoding = Encoding::Latin1;
    bytes = convert(view, "UTF-8", "ISO-8859-1");
  }
  // The 1 MiB limit is the size on disk, checked above and again on save; decoded UTF-8 may be larger.
  if (!validText(bytes)) {
    unsupported();
  }
  const auto style = lineEndingStyle(bytes);
  auto text = style == LineEndings::Mixed ? std::move(bytes) : lineEndings(bytes, false);
  return {location, std::move(text), etag, revision, encoding, style};
}

void luciole::saveEditableText(const EditableText& document, std::string text) {
  auto bytes = document.lineEndings == LineEndings::Mixed
      ? std::move(text)
      : lineEndings(text, document.lineEndings == LineEndings::Crlf);
  switch (document.encoding) {
  case Encoding::Utf8:
    break;
  case Encoding::Utf8Bom:
    bytes.insert(0, "\xEF\xBB\xBF");
    break;
  case Encoding::Utf16Le:
    bytes = "\xFF\xFE" + convert(bytes, "UTF-16LE", "UTF-8");
    break;
  case Encoding::Utf16Be:
    bytes = "\xFE\xFF" + convert(bytes, "UTF-16BE", "UTF-8");
    break;
  case Encoding::Latin1:
    bytes = convert(bytes, "ISO-8859-1", "UTF-8");
    break;
  }
  if (bytes.size() > kMaxBytes) {
    throwFileError(FileErrorKind::InvalidArgument, i18n::tr("preview.edit.too-large"));
  }
  const auto path = document.location.nativePath();
  if (!path) {
    unsupported();
  }
  const auto fd = checkedFd(::open(path->c_str(), O_RDWR | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC));
  // Lock the original inode through replacement. Late writers also have to recheck the revision at the name.
  if (::flock(fd.get(), LOCK_EX | LOCK_NB) != 0) {
    if (errno == EWOULDBLOCK) {
      changed();
    }
    throwErrno(errno);
  }
  if (!sameFileRevision(document.revision, statFd(fd.get()))
      || !sameFileRevision(document.revision, revisionAt(*path))) {
    changed();
  }
  const GioPtr<GFile> file(g_file_new_for_path(path->c_str()));
  GError* raw = nullptr;
  const bool saved = g_file_replace_contents(
      file.get(), bytes.data(), bytes.size(), document.etag.c_str(), false, G_FILE_CREATE_NONE, nullptr, nullptr, &raw
  );
  const GErrorPtr error(raw);
  if (!saved) {
    if (error && g_error_matches(error.get(), G_IO_ERROR, G_IO_ERROR_WRONG_ETAG)) {
      changed();
    }
    throwFileError(FileErrorKind::Other, error ? error->message : i18n::tr("preview.edit.save-error"));
  }
}
