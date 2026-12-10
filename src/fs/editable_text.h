#pragma once

#include "fs/location.h"

#include <string>
#include <sys/stat.h>

namespace luciole {
  struct EditableText {
    enum class Encoding { Utf8, Utf8Bom, Utf16Le, Utf16Be, Latin1 };
    // Crlf and Lf files are edited with LF and saved in their style. Mixed files (both, or a lone CR) are edited as
    // they are, so lines the user leaves alone keep their own endings.
    enum class LineEndings { Lf, Crlf, Mixed };

    Location location;
    std::string text;
    std::string etag;
    struct stat revision;
    Encoding encoding;
    LineEndings lineEndings;
  };

  // Called on a worker. Read the complete, bounded document, including an encoding marker if present.
  EditableText readEditableText(const Location& location);
  void saveEditableText(const EditableText& document, std::string text);
} // namespace luciole
