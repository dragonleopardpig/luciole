#pragma once

#include "fs/location.h"

#include <string>
#include <sys/stat.h>

namespace luciole {
  struct EditableText {
    enum class Encoding { Utf8, Utf8Bom, Utf16Le, Utf16Be, Latin1 };

    Location location;
    std::string text;
    std::string etag;
    struct stat revision;
    Encoding encoding;
    bool crlf;
  };

  // Called on a worker. Read the complete, bounded document, including an encoding marker if present.
  EditableText readEditableText(const Location& location);
  void saveEditableText(const EditableText& document, std::string text);
} // namespace luciole
